#include "server_list.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_vfs_fat.h"
#include "lwip/inet.h"
#include "lwip/sockets.h"
#include "wear_levelling.h"
#include "file_store.h"
#include "sdcard.h"
#include "xml.h"
#include "mem_caps.h"

static const char *TAG = "reflectors";

#define MOUNT_POINT    "/data"
#define PARTITION      "storage"
#define FILE_MAX_BYTES (2 * 1024 * 1024)

static SemaphoreHandle_t s_lock;
static server_entry_t *s_list;
static size_t s_count, s_cap;
static bool s_mounted;
// Where the two files live: the "storage" partition, or the SD card when the
// partition table has none (installed by bmorcelli's Launcher, whose table we
// run under). With neither, the list is kept in RAM only.
static const char *s_path = SERVER_LIST_PATH;
static const char *s_default_path = SERVER_LIST_DEFAULT_PATH;

#define SD_DIR          SDCARD_MOUNT "/m17"
#define SD_PATH         SD_DIR "/m17-reflectors.xml"
#define SD_DEFAULT_PATH SD_DIR "/m17-default-reflectors.xml"
static void (*s_changed_cb)(void);

static const char *const TYPE_NAMES[] = {"mrefd", "urfd", "vex", "other"};

// ---- helpers ---------------------------------------------------------------

static bool file_exists(const char *path)
{
    struct stat st;
    return stat(path, &st) == 0;
}

static int entry_cmp(const void *a, const void *b)
{
    const server_entry_t *x = a, *y = b;
    int c = strcasecmp(x->call, y->call);
    return c ? c : strcmp(x->call, y->call);
}

char server_list_bucket(const char *call)
{
    if (!strncasecmp(call, "M17-", 4)) return SERVER_BUCKET_M17;
    if (!strncasecmp(call, "URF", 3)) return SERVER_BUCKET_URF;
    if (!strncasecmp(call, "VEX", 3)) return SERVER_BUCKET_VEX;
    return SERVER_BUCKET_OTHER;
}

static server_type_t type_from_call(const char *call)
{
    switch (server_list_bucket(call)) {
    case SERVER_BUCKET_M17: return SERVER_MREFD;
    case SERVER_BUCKET_URF: return SERVER_URFD;
    case SERVER_BUCKET_VEX: return SERVER_VEX;
    default: return SERVER_OTHER;
    }
}

const char *server_type_name(server_type_t type)
{
    return type >= SERVER_MREFD && type <= SERVER_OTHER ? TYPE_NAMES[type] : "other";
}

server_type_t server_type_from_name(const char *name)
{
    for (int i = 0; i < 4; i++) {
        if (!strcmp(name, TYPE_NAMES[i])) return i;
    }
    return SERVER_OTHER;
}

typedef struct {
    server_entry_t *v;
    size_t n, cap;
} vec_t;

static bool vec_reserve(vec_t *vec, size_t n)
{
    if (n <= vec->cap) return true;
    size_t cap = vec->cap ? vec->cap : 256;
    while (cap < n) cap *= 2;
    server_entry_t *p = heap_caps_realloc(vec->v, cap * sizeof(*p), MALLOC_CAP_LARGE);
    if (!p) return false;
    vec->v = p;
    vec->cap = cap;
    return true;
}

static bool reserve(size_t n)
{
    vec_t vec = {s_list, s_count, s_cap};
    if (!vec_reserve(&vec, n)) return false;
    s_list = vec.v;
    s_cap = vec.cap;
    return true;
}

static void notify_changed(void)
{
    if (s_changed_cb) s_changed_cb();
}

// ---- XML -------------------------------------------------------------------

static char *xml_escape(char *out, const char *s)
{
    for (; *s; s++) {
        const char *entity;
        switch (*s) {
        case '&': entity = "&amp;"; break;
        case '<': entity = "&lt;"; break;
        case '>': entity = "&gt;"; break;
        case '"': entity = "&quot;"; break;
        case '\'': entity = "&apos;"; break;
        default:
            // Directory text is Latin-1-ish; keep the file valid UTF-8 by
            // dropping anything outside printable ASCII.
            if ((unsigned char)*s >= 0x20 && (unsigned char)*s < 0x7f) *out++ = *s;
            continue;
        }
        size_t len = strlen(entity);
        memcpy(out, entity, len);
        out += len;
    }
    *out = 0;
    return out;
}

static esp_err_t write_server_entry(server_list_write_cb_t write, void *ctx, const server_entry_t *entry)
{
    ESP_RETURN_ON_FALSE(entry->type >= SERVER_MREFD && entry->type <= SERVER_OTHER &&
                        strnlen(entry->call, sizeof(entry->call)) < sizeof(entry->call) &&
                        strnlen(entry->desc, sizeof(entry->desc)) < sizeof(entry->desc) &&
                        strnlen(entry->host, sizeof(entry->host)) < sizeof(entry->host) &&
                        strnlen(entry->modules, sizeof(entry->modules)) < sizeof(entry->modules),
                        ESP_ERR_INVALID_ARG, TAG, "invalid reflector entry");
    // Every string byte expands to at most six bytes; fixed fields fit in 192.
    char line[6 * (sizeof(entry->call) + sizeof(entry->desc) + sizeof(entry->host)) + 192];
    char *out = line;
    out += snprintf(out, sizeof(line), "  <reflector call=\"");
    out = xml_escape(out, entry->call);
    out += snprintf(out, sizeof(line) - (out - line), "\" type=\"%s\" port=\"%u\" modules=\"",
                    TYPE_NAMES[entry->type], (unsigned)entry->port);
    out = xml_escape(out, entry->modules);
    out += snprintf(out, sizeof(line) - (out - line), "\" desc=\"");
    out = xml_escape(out, entry->desc);
    char ip[16] = "";
    if (entry->ip) inet_ntop(AF_INET, &entry->ip, ip, sizeof(ip));
    out += snprintf(out, sizeof(line) - (out - line), "\" ip=\"%s\" host=\"", ip);
    out = xml_escape(out, entry->host);
    out += snprintf(out, sizeof(line) - (out - line), "\"%s%s/>\n",
                    entry->manual ? " manual=\"true\"" : "", entry->favorite ? " favorite=\"true\"" : "");
    return write(ctx, line, out - line);
}

static esp_err_t parse_server(void *ctx, const char **attributes)
{
    vec_t *out = ctx;
    server_entry_t entry = {0};
    if (xml_copy_attribute(attributes, "call", entry.call, sizeof(entry.call)) != 1 || !entry.call[0] ||
        xml_copy_attribute(attributes, "desc", entry.desc, sizeof(entry.desc)) < 0 ||
        xml_copy_attribute(attributes, "host", entry.host, sizeof(entry.host)) < 0 ||
        xml_copy_attribute(attributes, "modules", entry.modules, sizeof(entry.modules)) < 0) {
        return ESP_ERR_INVALID_ARG;
    }
    for (const char *m = entry.modules; *m; m++) {
        if (*m < 'A' || *m > 'Z') return ESP_ERR_INVALID_ARG;
    }
    const char *value = xml_attribute(attributes, "port");
    entry.port = 17000;
    if (value) {
        char *end;
        errno = 0;
        unsigned long port = strtoul(value, &end, 10);
        if (!isdigit((unsigned char)*value) || *end || errno || !port || port > 65535) return ESP_ERR_INVALID_ARG;
        entry.port = port;
    }
    value = xml_attribute(attributes, "ip");
    if (value && *value) {
        struct in_addr address;
        if (!inet_aton(value, &address)) return ESP_ERR_INVALID_ARG;
        entry.ip = address.s_addr;
    }
    value = xml_attribute(attributes, "type");
    entry.type = value ? server_type_from_name(value) : type_from_call(entry.call);
    value = xml_attribute(attributes, "manual");
    if (value && strcmp(value, "true") && strcmp(value, "false")) return ESP_ERR_INVALID_ARG;
    entry.manual = value && !strcmp(value, "true");
    value = xml_attribute(attributes, "favorite");
    if (value && strcmp(value, "true") && strcmp(value, "false")) return ESP_ERR_INVALID_ARG;
    entry.favorite = value && !strcmp(value, "true");
    if (!vec_reserve(out, out->n + 1)) return ESP_ERR_NO_MEM;
    out->v[out->n++] = entry;
    return ESP_OK;
}

static esp_err_t parse_xml(const char *buf, vec_t *out, bool *backup)
{
    out->n = 0;
    xml_document_t document;
    esp_err_t err = xml_read(buf, parse_server, out, &document);
    if (err != ESP_OK) return err;
    if (backup) *backup = document.backup;
    if (out->n > 1) qsort(out->v, out->n, sizeof(*out->v), entry_cmp);
    return ESP_OK;
}

static esp_err_t read_file(const char *path, char **out, size_t *len)
{
    return file_store_read_text(path, FILE_MAX_BYTES, out, len);
}

// Replaces the in-memory list with the contents of `path`. Call with s_lock.
static esp_err_t load_file(const char *path)
{
    char *buf;
    size_t len;
    esp_err_t err = read_file(path, &buf, &len);
    if (err != ESP_OK) return err;
    vec_t vec = {0};
    err = parse_xml(buf, &vec, NULL);
    free(buf);
    if (err != ESP_OK) {
        free(vec.v);
        return err;
    }
    free(s_list);
    s_list = vec.v;
    s_cap = vec.cap;
    s_count = vec.n;
    ESP_LOGI(TAG, "loaded %u entries from %s", (unsigned)s_count, path);
    return err;
}

typedef struct {
    const server_entry_t *entries;
    size_t count;
} server_xml_t;

static esp_err_t server_file_write(void *ctx, const char *data, size_t len)
{
    return fwrite(data, 1, len, ctx) == len ? ESP_OK : ESP_FAIL;
}

static esp_err_t write_server_file(FILE *f, void *ctx)
{
    const server_xml_t *data = ctx;
    char when[32] = "";
    time_t now = time(NULL);
    if (now > 1700000000) {
        struct tm tm;
        strftime(when, sizeof(when), "%Y-%m-%dT%H:%M:%SZ", gmtime_r(&now, &tm));
    }
    fprintf(f, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n");
    fprintf(f, "<m17-reflectors version=\"1\" generated=\"%s\">\n", when);
    for (size_t i = 0; i < data->count; i++) {
        esp_err_t err = write_server_entry(server_file_write, f, &data->entries[i]);
        if (err != ESP_OK) return err;
    }
    fprintf(f, "</m17-reflectors>\n");
    return ferror(f) ? ESP_FAIL : ESP_OK;
}

static esp_err_t save_list(const char *path, const server_entry_t *entries, size_t count)
{
    server_xml_t data = {.entries = entries, .count = count};
    esp_err_t err = file_store_write(path, write_server_file, &data);
    if (err == ESP_OK) ESP_LOGI(TAG, "saved %u entries to %s", (unsigned)count, path);
    return err;
}

static esp_err_t save_file(const char *path)
{
    if (!s_mounted) return ESP_ERR_INVALID_STATE;
    return save_list(path, s_list, s_count);
}

static server_entry_t *find_entry(const vec_t *vec, const char *call);
static esp_err_t commit_list_locked(vec_t *next);

// ---- public ----------------------------------------------------------------

esp_err_t server_list_init(void)
{
    s_lock = xSemaphoreCreateMutex();

    esp_vfs_fat_mount_config_t mcfg = {
        .format_if_mount_failed = true,
        .max_files = 4,
        .allocation_unit_size = CONFIG_WL_SECTOR_SIZE,
    };
    wl_handle_t wl;
    esp_err_t mount_err = esp_vfs_fat_spiflash_mount_rw_wl(MOUNT_POINT, PARTITION, &mcfg, &wl);
    if (mount_err != ESP_OK) {
        ESP_LOGW(TAG, "no \"" PARTITION "\" partition (%s); trying the SD card", esp_err_to_name(mount_err));
        if (sdcard_mount() != ESP_OK) {
            ESP_LOGW(TAG, "no SD card either: the reflector list lives in RAM until reboot");
            return ESP_OK;
        }
        mkdir(SD_DIR, 0775);
        s_path = SD_PATH;
        s_default_path = SD_DEFAULT_PATH;
    }
    s_mounted = true;

    esp_err_t default_recovery = file_store_recover(s_default_path);
    esp_err_t working_recovery = file_store_recover(s_path);
    if (default_recovery != ESP_OK || working_recovery != ESP_OK) {
        ESP_LOGE(TAG, "reflector list recovery failed");
    }

    xSemaphoreTake(s_lock, portMAX_DELAY);
    esp_err_t err = load_file(s_path);
    if (err == ESP_ERR_NOT_FOUND && load_file(s_default_path) == ESP_OK) {
        save_file(s_path);
    } else if (err != ESP_OK && err != ESP_ERR_NOT_FOUND) {
        ESP_LOGE(TAG, "%s unreadable: %s", s_path, esp_err_to_name(err));
    }
    xSemaphoreGive(s_lock);

    if (!s_count) ESP_LOGI(TAG, "no reflector list yet; it is created on the first hostfile download");
    return ESP_OK;
}

void server_list_on_hostfile(const server_entry_t *hosts, size_t count)
{
    if (!count) return;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    vec_t next = {0};
    if (!vec_reserve(&next, s_count + count)) {
        xSemaphoreGive(s_lock);
        return;
    }
    // Manual entries and favorites stay; other entries are only what the
    // hostfile lists now, so retired reflectors drop out.
    for (size_t i = 0; i < s_count; i++) {
        if (s_list[i].manual || s_list[i].favorite) next.v[next.n++] = s_list[i];
    }
    size_t added = 0, updated = 0;
    for (size_t i = 0; i < count; i++) {
        server_entry_t *cur = find_entry(&next, hosts[i].call);
        if (cur && cur->manual) continue;  // the hand-made entry wins
        if (cur) {
            bool fav = cur->favorite;
            *cur = hosts[i];
            cur->favorite = fav;
            updated++;
        } else {
            next.v[next.n] = hosts[i];
            next.v[next.n].manual = next.v[next.n].favorite = false;
            next.n++;
            added++;
        }
    }
    qsort(next.v, next.n, sizeof(*next.v), entry_cmp);
    bool changed = next.n != s_count;
    for (size_t i = 0; !changed && i < next.n; i++) changed = memcmp(&next.v[i], &s_list[i], sizeof(*s_list)) != 0;
    ESP_LOGI(TAG, "hostfile: %u reflectors (%u new, %u known), list now %u", (unsigned)count, (unsigned)added,
             (unsigned)updated, (unsigned)next.n);
    if (s_mounted) save_list(s_default_path, hosts, count);
    if (changed) {
        if (s_mounted) {
            commit_list_locked(&next);
        } else {
            free(s_list);
            s_list = next.v;
            s_count = next.n;
            s_cap = next.cap;
            next.v = NULL;
        }
    }
    xSemaphoreGive(s_lock);
    free(next.v);
    if (changed) notify_changed();
}

size_t server_list_count(void)
{
    return s_count;
}

size_t server_list_get_bucket(char bucket, server_entry_t *out, size_t max)
{
    size_t n = 0;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (size_t i = 0; i < s_count && n < max; i++) {
        bool match = bucket == SERVER_BUCKET_FAVORITES ? s_list[i].favorite
                                                       : server_list_bucket(s_list[i].call) == bucket;
        if (match) out[n++] = s_list[i];
    }
    xSemaphoreGive(s_lock);
    return n;
}

size_t server_list_search(const char *query, server_entry_t *out, size_t max)
{
    size_t n = 0;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (size_t i = 0; i < s_count && n < max; i++) {
        const server_entry_t *e = &s_list[i];
        bool match = strcasestr(e->call, query) || strcasestr(e->desc, query) || strcasestr(e->host, query);
        if (match) out[n++] = *e;
    }
    xSemaphoreGive(s_lock);
    return n;
}

bool server_list_find(const char *call, server_entry_t *out)
{
    bool found = false;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (size_t i = 0; i < s_count && !found; i++) {
        if (!strcasecmp(s_list[i].call, call)) {
            *out = s_list[i];
            found = true;
        }
    }
    xSemaphoreGive(s_lock);
    return found;
}

size_t server_list_favorite_count(void)
{
    size_t n = 0;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (size_t i = 0; i < s_count; i++) n += s_list[i].favorite;
    xSemaphoreGive(s_lock);
    return n;
}

static server_entry_t *find_entry(const vec_t *vec, const char *call)
{
    for (size_t i = 0; i < vec->n; i++) {
        if (!strcasecmp(vec->v[i].call, call)) return &vec->v[i];
    }
    return NULL;
}

static esp_err_t copy_list_locked(vec_t *copy, size_t extra)
{
    copy->n = s_count;
    copy->cap = s_count + extra;
    copy->v = copy->cap ? heap_caps_malloc(copy->cap * sizeof(*copy->v), MALLOC_CAP_LARGE) : NULL;
    ESP_RETURN_ON_FALSE(!copy->cap || copy->v, ESP_ERR_NO_MEM, TAG, "copy reflector list");
    if (s_count) memcpy(copy->v, s_list, s_count * sizeof(*s_list));
    return ESP_OK;
}

// Publish edits only after their replacement file is safely on disk.
static esp_err_t commit_list_locked(vec_t *next)
{
    esp_err_t err = save_list(s_path, next->v, next->n);
    if (err == ESP_OK) {
        free(s_list);
        s_list = next->v;
        s_count = next->n;
        s_cap = next->cap;
        next->v = NULL;
    }
    return err;
}

esp_err_t server_list_put(const char *orig_call, const server_entry_t *entry)
{
    ESP_RETURN_ON_FALSE(s_mounted, ESP_ERR_INVALID_STATE, TAG, "storage not mounted");
    ESP_RETURN_ON_FALSE(entry && entry->call[0] && strnlen(entry->call, sizeof(entry->call)) < sizeof(entry->call),
                        ESP_ERR_INVALID_ARG, TAG, "invalid callsign");

    xSemaphoreTake(s_lock, portMAX_DELAY);
    vec_t next = {0};
    esp_err_t err = copy_list_locked(&next, 1);
    if (err == ESP_OK) {
        server_entry_t *slot = orig_call && orig_call[0] ? find_entry(&next, orig_call) : NULL;
        // Renaming onto another callsign replaces it without keeping duplicates.
        server_entry_t *same = find_entry(&next, entry->call);
        if (slot && same && same != slot) {
            *same = next.v[--next.n];
            if (slot == &next.v[next.n]) slot = same;
        } else if (!slot) {
            slot = same;
        }
        if (!slot) slot = &next.v[next.n++];

        // Any user edit makes the entry manual, so hostfile updates keep it.
        *slot = *entry;
        slot->manual = true;
        if (slot->type == SERVER_OTHER) slot->type = type_from_call(slot->call);
        qsort(next.v, next.n, sizeof(*next.v), entry_cmp);
        err = commit_list_locked(&next);
    }
    xSemaphoreGive(s_lock);
    free(next.v);
    if (err == ESP_OK) notify_changed();
    return err;
}

esp_err_t server_list_set_favorite(const char *call, bool favorite)
{
    ESP_RETURN_ON_FALSE(s_mounted, ESP_ERR_INVALID_STATE, TAG, "storage not mounted");
    xSemaphoreTake(s_lock, portMAX_DELAY);
    vec_t next = {0};
    esp_err_t err = copy_list_locked(&next, 0);
    if (err == ESP_OK) {
        server_entry_t *e = find_entry(&next, call);
        err = ESP_ERR_NOT_FOUND;
        if (e) {
            e->favorite = favorite;
            err = commit_list_locked(&next);
        }
    }
    xSemaphoreGive(s_lock);
    free(next.v);
    if (err == ESP_OK) notify_changed();
    return err;
}

esp_err_t server_list_delete(const char *call)
{
    ESP_RETURN_ON_FALSE(s_mounted, ESP_ERR_INVALID_STATE, TAG, "storage not mounted");
    xSemaphoreTake(s_lock, portMAX_DELAY);
    vec_t next = {0};
    esp_err_t err = copy_list_locked(&next, 0);
    if (err == ESP_OK) {
        server_entry_t *e = find_entry(&next, call);
        err = ESP_ERR_NOT_FOUND;
        if (e) {
            memmove(e, e + 1, (next.v + next.n - (e + 1)) * sizeof(*e));
            next.n--;
            err = commit_list_locked(&next);
        }
    }
    xSemaphoreGive(s_lock);
    free(next.v);
    if (err == ESP_OK) notify_changed();
    return err;
}

esp_err_t server_list_import_buffer(const char *xml, size_t *count)
{
    ESP_RETURN_ON_FALSE(s_mounted, ESP_ERR_INVALID_STATE, TAG, "storage not mounted");
    vec_t vec = {0};
    bool backup = false;
    esp_err_t err = parse_xml(xml, &vec, &backup);
    // A complete backup may intentionally contain an empty list. A bare
    // reflector list still needs at least one entry to avoid accidental wipes.
    if (err == ESP_OK && !vec.n && !backup) err = ESP_ERR_NOT_FOUND;
    if (err != ESP_OK) {
        free(vec.v);
        return err;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    err = commit_list_locked(&vec);
    xSemaphoreGive(s_lock);
    if (err != ESP_OK) {
        free(vec.v);
        return err;
    }
    if (count) *count = vec.n;
    ESP_LOGI(TAG, "imported %u entries", (unsigned)vec.n);
    notify_changed();
    return err;
}

esp_err_t server_list_import_file(const char *path, size_t *count)
{
    ESP_RETURN_ON_FALSE(s_mounted, ESP_ERR_INVALID_STATE, TAG, "storage not mounted");
    char *buf;
    size_t len;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    esp_err_t err = read_file(path, &buf, &len);
    xSemaphoreGive(s_lock);
    if (err != ESP_OK) return err;
    err = server_list_import_buffer(buf, count);
    free(buf);
    return err;
}

esp_err_t server_list_export_file(const char *path)
{
    ESP_RETURN_ON_FALSE(s_mounted, ESP_ERR_INVALID_STATE, TAG, "storage not mounted");
    xSemaphoreTake(s_lock, portMAX_DELAY);
    esp_err_t err = save_file(path);
    xSemaphoreGive(s_lock);
    return err;
}

esp_err_t server_list_export_entries(server_list_write_cb_t write, void *ctx)
{
    ESP_RETURN_ON_FALSE(s_mounted, ESP_ERR_INVALID_STATE, TAG, "storage not mounted");
    ESP_RETURN_ON_FALSE(write, ESP_ERR_INVALID_ARG, TAG, "missing backup writer");
    xSemaphoreTake(s_lock, portMAX_DELAY);
    size_t count = s_count;
    server_entry_t *snapshot = count ? heap_caps_malloc(count * sizeof(*snapshot), MALLOC_CAP_LARGE) : NULL;
    if (count && snapshot) memcpy(snapshot, s_list, count * sizeof(*snapshot));
    xSemaphoreGive(s_lock);
    ESP_RETURN_ON_FALSE(!count || snapshot, ESP_ERR_NO_MEM, TAG, "allocate backup snapshot");
    esp_err_t err = ESP_OK;
    for (size_t i = 0; i < count && err == ESP_OK; i++) err = write_server_entry(write, ctx, &snapshot[i]);
    free(snapshot);
    return err;
}

void server_list_set_changed_cb(void (*cb)(void))
{
    s_changed_cb = cb;
}
