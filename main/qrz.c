#include "qrz.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "esp_app_desc.h"
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "expat.h"
#include "net_wifi.h"
#include "sdkconfig.h"
#include "settings.h"
#include "mem_caps.h"

static const char *TAG = "qrz";

#define XML_URL       "https://xmldata.qrz.com/xml/current/"
#define LOGBOOK_URL   "https://logbook.qrz.com/api"
#define RESP_MAX      16384
#define CACHE_MAX     32
#define QUEUE_LEN     12
#define LOGIN_RETRY_MS 60000

typedef enum { REQ_LOOKUP, REQ_LOG } req_kind_t;

typedef struct {
    req_kind_t kind;
    char call[12];
    qrz_qso_t qso;
    qrz_log_cb_t cb;
} req_t;

typedef enum { E_FREE, E_PENDING, E_FOUND, E_MISSING } entry_state_t;

typedef struct {
    qrz_info_t info;
    entry_state_t state;
    uint32_t seq;
} entry_t;

static SemaphoreHandle_t s_lock;
static QueueHandle_t s_queue;
static entry_t s_cache[CACHE_MAX];
static uint32_t s_seq;
static volatile qrz_state_t s_state = QRZ_OFF;
static volatile bool s_relogin;
static char s_error[96];
static char s_key[48];         // XML session key (task only)
static bool s_login_blocked;   // bad credentials: wait for new ones
static TickType_t s_login_due;

// ---- small helpers ---------------------------------------------------------

void qrz_base_call(const char *in, char *out, size_t size)
{
    size_t o = 0;
    for (; in && *in == ' '; in++) {}
    for (; in && *in && *in != ' ' && *in != '-' && *in != '.' && o + 1 < size; in++) {
        out[o++] = toupper((unsigned char)*in);
    }
    out[o] = 0;
}

// A plausible amateur callsign: letters, digits and '/', with at least one
// of each kind of character.
static bool call_plausible(const char *call)
{
    size_t n = strlen(call);
    bool digit = false, alpha = false;
    for (const char *p = call; *p; p++) {
        if (isdigit((unsigned char)*p)) digit = true;
        else if (isalpha((unsigned char)*p)) alpha = true;
        else if (*p != '/') return false;
    }
    return n >= 3 && n <= 11 && digit && alpha;
}

static bool append(char *buf, size_t size, size_t *o, const char *s)
{
    size_t n = strlen(s);
    if (*o + n >= size) return false;
    memcpy(buf + *o, s, n + 1);
    *o += n;
    return true;
}

static bool append_enc(char *buf, size_t size, size_t *o, const char *s)
{
    static const char HEX[] = "0123456789ABCDEF";
    for (; *s; s++) {
        unsigned char c = *s;
        if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
            if (*o + 1 >= size) return false;
            buf[(*o)++] = c;
        } else {
            if (*o + 3 >= size) return false;
            buf[(*o)++] = '%';
            buf[(*o)++] = HEX[c >> 4];
            buf[(*o)++] = HEX[c & 15];
        }
    }
    buf[*o] = 0;
    return true;
}

static void url_decode(char *s)
{
    char *o = s;
    for (; *s; s++) {
        if (*s == '+') {
            *o++ = ' ';
        } else if (*s == '%' && isxdigit((unsigned char)s[1]) && isxdigit((unsigned char)s[2])) {
            char hex[3] = {s[1], s[2], 0};
            *o++ = (char)strtol(hex, NULL, 16);
            s += 2;
        } else {
            *o++ = *s;
        }
    }
    *o = 0;
}

// "FRED L" -> "Fred L"; names already in mixed case are kept.
static void title_case(char *s)
{
    for (const char *p = s; *p; p++) {
        if (islower((unsigned char)*p)) return;
    }
    bool start = true;
    for (; *s; s++) {
        unsigned char c = *s;
        if (isalpha(c)) {
            *s = start ? c : tolower(c);
            start = false;
        } else {
            start = c == ' ' || c == '-' || c == '\'';
        }
    }
}

// ---- HTTP ------------------------------------------------------------------

static char *http(const char *url, const char *body, int *status)
{
    char agent[64];
    char base[12];
    qrz_base_call(g_settings.callsign, base, sizeof(base));
    snprintf(agent, sizeof(agent), "scheff-m17/%s%s%s%s", esp_app_get_description()->version,
             base[0] ? " (" : "", base, base[0] ? ")" : "");
    esp_http_client_config_t cfg = {
        .url = url,
        .method = body ? HTTP_METHOD_POST : HTTP_METHOD_GET,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .timeout_ms = 10000,
        .buffer_size = 2048,
        .user_agent = agent,
    };
    *status = 0;
    esp_http_client_handle_t c = esp_http_client_init(&cfg);
    if (!c) return NULL;
    char *buf = NULL;
    size_t len = 0, body_len = body ? strlen(body) : 0;
    if (body) esp_http_client_set_header(c, "Content-Type", "application/x-www-form-urlencoded");
    if (esp_http_client_open(c, body_len) != ESP_OK) goto out;
    if (body && esp_http_client_write(c, body, body_len) != (int)body_len) goto out;
    esp_http_client_fetch_headers(c);
    *status = esp_http_client_get_status_code(c);
    buf = heap_caps_malloc(RESP_MAX + 1, MALLOC_CAP_LARGE);
    if (!buf) goto out;
    for (;;) {
        int n = esp_http_client_read(c, buf + len, RESP_MAX - len);
        if (n < 0) {
            free(buf);
            buf = NULL;
            goto out;
        }
        if (n == 0 || (len += n) == RESP_MAX) break;
    }
    buf[len] = 0;
out:
    esp_http_client_close(c);
    esp_http_client_cleanup(c);
    return buf;
}

// ---- the XML Data API ------------------------------------------------------

typedef struct {
    char key[48], error[96];
    char call[12], fname[40], name[40], nickname[40], addr2[40], state[8], country[40];
    char *cur;
    size_t cur_size, cur_len;
    int section;  // 1 Session, 2 Callsign
} qrz_xml_t;

static void xml_start(void *ctx, const char *el, const char **attr)
{
    qrz_xml_t *x = ctx;
    x->cur = NULL;
    if (!strcmp(el, "Session")) {
        x->section = 1;
        return;
    }
    if (!strcmp(el, "Callsign")) {
        x->section = 2;
        return;
    }
#define FIELD(sec, name, field) \
    if (x->section == sec && !strcmp(el, name)) { \
        x->cur = x->field; \
        x->cur_size = sizeof(x->field); \
    }
    FIELD(1, "Key", key)
    FIELD(1, "Error", error)
    FIELD(2, "call", call)
    FIELD(2, "fname", fname)
    FIELD(2, "name", name)
    FIELD(2, "nickname", nickname)
    FIELD(2, "addr2", addr2)
    FIELD(2, "state", state)
    FIELD(2, "country", country)
#undef FIELD
    if (x->cur) {
        x->cur[0] = 0;
        x->cur_len = 0;
    }
}

static void xml_end(void *ctx, const char *el)
{
    qrz_xml_t *x = ctx;
    x->cur = NULL;
    if (!strcmp(el, "Session") || !strcmp(el, "Callsign")) x->section = 0;
}

static void xml_text(void *ctx, const char *text, int len)
{
    qrz_xml_t *x = ctx;
    if (!x->cur) return;
    size_t n = len;
    if (x->cur_len + n >= x->cur_size) n = x->cur_size - 1 - x->cur_len;
    memcpy(x->cur + x->cur_len, text, n);
    x->cur_len += n;
    x->cur[x->cur_len] = 0;
}

// Fetches `url` and parses the answer into `x`. False if QRZ couldn't be
// reached or answered something unreadable.
static bool xml_get(const char *url, qrz_xml_t *x)
{
    memset(x, 0, sizeof(*x));
    int status;
    char *text = http(url, NULL, &status);
    if (!text) return false;
    bool ok = status == 200;
    if (ok) {
        XML_Parser p = XML_ParserCreate("UTF-8");
        if (p) {
            XML_SetUserData(p, x);
            XML_SetElementHandler(p, xml_start, xml_end);
            XML_SetCharacterDataHandler(p, xml_text);
            XML_SetParamEntityParsing(p, XML_PARAM_ENTITY_PARSING_NEVER);
            ok = XML_Parse(p, text, strlen(text), XML_TRUE) == XML_STATUS_OK;
            XML_ParserFree(p);
        } else {
            ok = false;
        }
    }
    if (!ok) ESP_LOGW(TAG, "bad answer (HTTP %d)", status);
    free(text);
    return ok;
}

static void set_error(const char *msg)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    strlcpy(s_error, msg, sizeof(s_error));
    xSemaphoreGive(s_lock);
}

static bool login(void)
{
    s_state = QRZ_LOGGING_IN;
    s_key[0] = 0;
    char url[256];
    size_t o = 0;
    bool fits = append(url, sizeof(url), &o, XML_URL "?username=") &&
                append_enc(url, sizeof(url), &o, g_settings.qrz_user) &&
                append(url, sizeof(url), &o, "&password=") &&
                append_enc(url, sizeof(url), &o, g_settings.qrz_pass) &&
                append(url, sizeof(url), &o, "&agent=scheff-m17");
    qrz_xml_t *x = malloc(sizeof(*x));
    bool ok = fits && x && xml_get(url, x);
    memset(url, 0, sizeof(url));
    if (!ok) {
        free(x);
        s_state = QRZ_FAILED;
        set_error("Couldn't reach QRZ.");
        s_login_due = xTaskGetTickCount() + pdMS_TO_TICKS(LOGIN_RETRY_MS);
        return false;
    }
    if (x->key[0]) {
        strlcpy(s_key, x->key, sizeof(s_key));
        set_error("");
        s_state = QRZ_READY;
        ESP_LOGI(TAG, "logged in as %s", g_settings.qrz_user);
    } else {
        set_error(x->error[0] ? x->error : "QRZ refused the login.");
        ESP_LOGW(TAG, "login failed: %s", s_error);
        s_state = QRZ_FAILED;
        s_login_blocked = true;  // until the settings change
    }
    free(x);
    return s_key[0] != 0;
}

static entry_t *cache_find(const char *call)
{
    for (size_t i = 0; i < CACHE_MAX; i++) {
        if (s_cache[i].state != E_FREE && !strcmp(s_cache[i].info.call, call)) return &s_cache[i];
    }
    return NULL;
}

static entry_t *cache_slot(void)
{
    entry_t *oldest = &s_cache[0];
    for (size_t i = 0; i < CACHE_MAX; i++) {
        if (s_cache[i].state == E_FREE) return &s_cache[i];
        if (s_cache[i].state != E_PENDING && (oldest->state == E_PENDING || s_cache[i].seq < oldest->seq)) {
            oldest = &s_cache[i];
        }
    }
    return oldest;
}

static void cache_store(const char *call, const qrz_info_t *info)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    entry_t *e = cache_find(call);
    if (e) {
        if (info) e->info = *info;
        e->state = info ? E_FOUND : E_MISSING;
    }
    xSemaphoreGive(s_lock);
}

// Forgets a pending lookup that couldn't be done, so it is asked again later.
static void cache_drop(const char *call)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    entry_t *e = cache_find(call);
    if (e && e->state == E_PENDING) e->state = E_FREE;
    xSemaphoreGive(s_lock);
}

static void do_lookup(const char *call)
{
    qrz_xml_t *x = malloc(sizeof(*x));
    if (!x) {
        cache_drop(call);
        return;
    }
    for (int attempt = 0; attempt < 2; attempt++) {
        if (!s_key[0] && !login()) {
            cache_drop(call);
            free(x);
            return;
        }
        char url[160];
        size_t o = 0;
        append(url, sizeof(url), &o, XML_URL "?s=");
        append_enc(url, sizeof(url), &o, s_key);
        append(url, sizeof(url), &o, "&callsign=");
        append_enc(url, sizeof(url), &o, call);
        if (!xml_get(url, x)) {
            cache_drop(call);
            free(x);
            return;
        }
        if (x->call[0]) {
            qrz_info_t info = {0};
            strlcpy(info.call, call, sizeof(info.call));
            const char *first = x->nickname[0] ? x->nickname : x->fname;
            snprintf(info.name, sizeof(info.name), "%s%s%s", first, first[0] && x->name[0] ? " " : "", x->name);
            title_case(info.name);
            bool states = !strcasecmp(x->country, "United States") || !strcasecmp(x->country, "Canada");
            const char *region = states && x->state[0] ? x->state : x->country;
            char city[sizeof(x->addr2)];
            strlcpy(city, x->addr2, sizeof(city));
            title_case(city);
            snprintf(info.location, sizeof(info.location), "%s%s%s", city, city[0] && region[0] ? ", " : "", region);
            ESP_LOGI(TAG, "%s: %s, %s", call, info.name, info.location);
            cache_store(call, &info);
            free(x);
            return;
        }
        // An expired session: log in again and retry once.
        if (strcasestr(x->error, "session") || strcasestr(x->error, "key")) {
            s_key[0] = 0;
            continue;
        }
        break;  // "Not found: ..." and the like
    }
    cache_store(call, NULL);
    free(x);
}

// ---- the Logbook API -------------------------------------------------------

static bool adif(char *buf, size_t size, size_t *o, const char *field, const char *value)
{
    if (!value[0]) return true;
    char tag[40];
    snprintf(tag, sizeof(tag), "<%s:%u>", field, (unsigned)strlen(value));
    return append(buf, size, o, tag) && append(buf, size, o, value);
}

static void do_log(const req_t *r)
{
    char msg[128];
    bool ok = false;
    const qrz_qso_t *q = &r->qso;
    char call[12], me[12];
    qrz_base_call(q->call, call, sizeof(call));
    qrz_base_call(g_settings.callsign, me, sizeof(me));
    if (!g_settings.qrz_key[0]) {
        strlcpy(msg, "Set a QRZ Logbook API key first.", sizeof(msg));
    } else if (q->start < 1600000000) {
        strlcpy(msg, "The clock isn't set yet.\nTry again in a minute.", sizeof(msg));
    } else if (!call_plausible(call)) {
        snprintf(msg, sizeof(msg), "%s isn't a callsign QRZ can log.", q->call);
    } else {
        struct tm tm;
        gmtime_r(&q->start, &tm);
        char date[12], time_on[8], comment[48];
        strftime(date, sizeof(date), "%Y%m%d", &tm);
        strftime(time_on, sizeof(time_on), "%H%M%S", &tm);
        snprintf(comment, sizeof(comment), "M17 reflector %s %c", q->reflector, q->module ? q->module : ' ');
        char rec[512];
        size_t o = 0;
        rec[0] = 0;
        bool fits = adif(rec, sizeof(rec), &o, "call", call) && adif(rec, sizeof(rec), &o, "qso_date", date) &&
                    adif(rec, sizeof(rec), &o, "time_on", time_on) &&
                    adif(rec, sizeof(rec), &o, "band", CONFIG_M17_QRZ_LOG_BAND) &&
                    adif(rec, sizeof(rec), &o, "mode", "DIGITALVOICE") &&
                    adif(rec, sizeof(rec), &o, "submode", "M17") &&
                    adif(rec, sizeof(rec), &o, "station_callsign", me) &&
                    adif(rec, sizeof(rec), &o, "name", q->name) &&
                    adif(rec, sizeof(rec), &o, "comment", comment) && append(rec, sizeof(rec), &o, "<eor>");
        char body[1024];
        size_t b = 0;
        fits = fits && append(body, sizeof(body), &b, "KEY=") &&
               append_enc(body, sizeof(body), &b, g_settings.qrz_key) &&
               append(body, sizeof(body), &b, "&ACTION=INSERT&ADIF=") && append_enc(body, sizeof(body), &b, rec);
        int status = 0;
        char *resp = fits ? http(LOGBOOK_URL, body, &status) : NULL;
        memset(body, 0, sizeof(body));
        if (!resp || status != 200) {
            strlcpy(msg, "Couldn't reach the QRZ Logbook.", sizeof(msg));
        } else {
            char result[16] = "", reason[96] = "";
            char *save, *pair;
            for (pair = strtok_r(resp, "&\r\n", &save); pair; pair = strtok_r(NULL, "&\r\n", &save)) {
                char *eq = strchr(pair, '=');
                if (!eq) continue;
                *eq = 0;
                url_decode(eq + 1);
                if (!strcmp(pair, "RESULT")) strlcpy(result, eq + 1, sizeof(result));
                else if (!strcmp(pair, "REASON")) strlcpy(reason, eq + 1, sizeof(reason));
            }
            if (!strcmp(result, "OK") || !strcmp(result, "REPLACE")) {
                ok = true;
                snprintf(msg, sizeof(msg), "Logged %s to QRZ.", call);
            } else if (!strcmp(result, "AUTH")) {
                strlcpy(msg, "QRZ refused the API key.\nCheck it, and your Logbook subscription.", sizeof(msg));
            } else {
                snprintf(msg, sizeof(msg), "QRZ didn't log %s:\n%s", call, reason[0] ? reason : "no reason given");
            }
        }
        free(resp);
        ESP_LOGI(TAG, "log %s: %s", call, msg);
    }
    if (r->cb) r->cb(ok, msg);
}

// ---- the task --------------------------------------------------------------

static void qrz_task(void *arg)
{
    for (;;) {
        req_t r;
        bool got = xQueueReceive(s_queue, &r, pdMS_TO_TICKS(1000)) == pdTRUE;
        if (s_relogin) {
            s_relogin = false;
            s_key[0] = 0;
            s_login_blocked = false;
            s_login_due = xTaskGetTickCount();
            xSemaphoreTake(s_lock, portMAX_DELAY);
            memset(s_cache, 0, sizeof(s_cache));
            s_error[0] = 0;
            xSemaphoreGive(s_lock);
        }
        bool online = net_wifi_has_ip();
        if (!g_settings.qrz_user[0]) {
            s_key[0] = 0;
            s_state = QRZ_OFF;
        } else if (!online) {
            if (!s_key[0]) s_state = QRZ_WAITING;
        } else if (!s_key[0] && !s_login_blocked && (int32_t)(xTaskGetTickCount() - s_login_due) >= 0) {
            login();
        }
        if (!got) continue;
        if (r.kind == REQ_LOG) {
            do_log(&r);
        } else if (online && s_state == QRZ_READY) {
            do_lookup(r.call);
        } else {
            cache_drop(r.call);
        }
    }
}

esp_err_t qrz_start(void)
{
    s_lock = xSemaphoreCreateMutex();
    s_queue = xQueueCreate(QUEUE_LEN, sizeof(req_t));
    if (!s_lock || !s_queue) return ESP_ERR_NO_MEM;
    return xTaskCreate(qrz_task, "qrz", 8192, NULL, 3, NULL) == pdPASS ? ESP_OK : ESP_ERR_NO_MEM;
}

void qrz_settings_changed(void)
{
    s_relogin = true;
}

qrz_state_t qrz_state(void)
{
    return s_state;
}

void qrz_error(char *out, size_t size)
{
    if (!s_lock) {
        if (size) out[0] = 0;
        return;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    strlcpy(out, s_error, size);
    xSemaphoreGive(s_lock);
}

bool qrz_lookup(const char *call, qrz_info_t *out)
{
    char base[12];
    qrz_base_call(call, base, sizeof(base));
    if (!s_lock || !call_plausible(base)) return false;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    entry_t *e = cache_find(base);
    if (e) {
        e->seq = ++s_seq;
        bool found = e->state == E_FOUND;
        if (found && out) *out = e->info;
        xSemaphoreGive(s_lock);
        return found;
    }
    if (s_state != QRZ_READY) {
        xSemaphoreGive(s_lock);
        return false;
    }
    e = cache_slot();
    memset(e, 0, sizeof(*e));
    strlcpy(e->info.call, base, sizeof(e->info.call));
    e->state = E_PENDING;
    e->seq = ++s_seq;
    xSemaphoreGive(s_lock);

    req_t r = {.kind = REQ_LOOKUP};
    strlcpy(r.call, base, sizeof(r.call));
    if (xQueueSend(s_queue, &r, 0) != pdTRUE) cache_drop(base);
    return false;
}

bool qrz_logbook_enabled(void)
{
    return g_settings.qrz_key[0] != 0;
}

esp_err_t qrz_log_qso(const qrz_qso_t *qso, qrz_log_cb_t cb)
{
    if (!qrz_logbook_enabled()) return ESP_ERR_INVALID_STATE;
    if (!s_queue) return ESP_ERR_INVALID_STATE;
    req_t r = {.kind = REQ_LOG, .qso = *qso, .cb = cb};
    return xQueueSend(s_queue, &r, 0) == pdTRUE ? ESP_OK : ESP_ERR_NO_MEM;
}
