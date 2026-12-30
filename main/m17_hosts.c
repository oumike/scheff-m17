#include "m17_hosts.h"

#include <stdlib.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "cJSON.h"
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "lwip/inet.h"
#include "net_wifi.h"
#include "sdkconfig.h"
#include "hostfile_scan.h"
#include "mem_caps.h"
#include "server_list.h"

static const char *TAG = "hosts";

#define READ_CHUNK      2048
#define RETRY_MS        60000
// About 200 today. Without PSRAM the list has to stay small.
#if M17_LOW_MEMORY
#define MAX_REFLECTORS  600
#else
#define MAX_REFLECTORS  2000
#endif

static TaskHandle_t s_task;
static volatile m17_hosts_state_t s_state = M17_HOSTS_WAITING;

static void *large_malloc(size_t size)
{
    void *p = heap_caps_malloc(size, MALLOC_CAP_LARGE);
    return p ? p : malloc(size);
}

static const char *jstr(const cJSON *o, const char *key)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, key);
    return cJSON_IsString(v) && v->valuestring ? v->valuestring : "";
}

// Fills `e` from one reflector object of the hostfile. False if unusable.
static bool parse_reflector(const cJSON *r, server_entry_t *e)
{
    memset(e, 0, sizeof(*e));
    const char *des = jstr(r, "designator");
    if (!des[0] || strlen(des) >= sizeof(e->call)) return false;
    strlcpy(e->call, des, sizeof(e->call));
    strlcpy(e->desc, jstr(r, "name"), sizeof(e->desc));
    const char *ip = jstr(r, "ipv4");
    struct in_addr a;
    if (ip[0] && inet_aton(ip, &a)) e->ip = a.s_addr;
    const char *dns = jstr(r, "dns");
    strlcpy(e->host, dns[0] && strlen(dns) < sizeof(e->host) ? dns : ip, sizeof(e->host));
    if (!e->host[0]) return false;
    const cJSON *port = cJSON_GetObjectItemCaseSensitive(r, "port");
    e->port = cJSON_IsNumber(port) && port->valueint > 0 && port->valueint < 65536 ? port->valueint : 17000;
    const cJSON *mods = cJSON_GetObjectItemCaseSensitive(r, "modules"), *m;
    size_t mn = 0;
    cJSON_ArrayForEach(m, mods) {
        if (cJSON_IsString(m) && m->valuestring && m->valuestring[0] >= 'A' && m->valuestring[0] <= 'Z' &&
            !m->valuestring[1] && !memchr(e->modules, m->valuestring[0], mn) && mn < sizeof(e->modules) - 1) {
            e->modules[mn++] = m->valuestring[0];
        }
    }
    const char *src = jstr(r, "source");
    e->type = src[0] ? server_type_from_name(src) : SERVER_OTHER;
    return true;
}

typedef struct {
    server_entry_t *list;
    size_t count;
} collect_t;

// Each reflector object is parsed on its own as it arrives, so only one
// object's cJSON tree exists at a time.
static void on_reflector(const char *obj, size_t len, void *arg)
{
    collect_t *c = arg;
    if (c->count == MAX_REFLECTORS) return;
    cJSON *r = cJSON_ParseWithLength(obj, len);
    if (!r) return;
    if (parse_reflector(r, &c->list[c->count])) c->count++;
    cJSON_Delete(r);
}

// Downloads and parses the hostfile. Returns the reflector count, or -1.
static int download(server_entry_t *list)
{
    esp_http_client_config_t cfg = {
        .url = CONFIG_M17_HOSTFILE_URL,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .timeout_ms = 15000,
        .buffer_size = 2048,
        .user_agent = "scheff-m17",
    };
    char *obj = heap_caps_malloc(HOSTFILE_SCAN_OBJ_MAX, MALLOC_CAP_LARGE);
    char *chunk = malloc(READ_CHUNK);
    esp_http_client_handle_t c = obj && chunk ? esp_http_client_init(&cfg) : NULL;
    int result = -1;
    if (!c) goto out;
    if (esp_http_client_open(c, 0) != ESP_OK) goto out;
    esp_http_client_fetch_headers(c);
    int status = esp_http_client_get_status_code(c);
    if (status != 200) {
        ESP_LOGW(TAG, "HTTP %d", status);
        goto out;
    }
    collect_t col = {.list = list};
    hostfile_scan_t scan;
    hostfile_scan_init(&scan, obj, on_reflector, &col);
    for (;;) {
        int n = esp_http_client_read(c, chunk, READ_CHUNK);
        if (n < 0) goto out;
        if (n == 0) break;
        hostfile_scan_feed(&scan, chunk, n);
    }
    result = (int)col.count;
out:
    if (c) {
        esp_http_client_close(c);
        esp_http_client_cleanup(c);
    }
    free(chunk);
    free(obj);
    return result;
}

static bool fetch_once(void)
{
    server_entry_t *list = heap_caps_malloc(MAX_REFLECTORS * sizeof(*list), MALLOC_CAP_LARGE);
    int n = list ? download(list) : -1;
    if (n > 0) server_list_on_hostfile(list, n);
    free(list);
    if (n <= 0) ESP_LOGW(TAG, "hostfile unreadable");
    return n > 0;
}

static void hosts_task(void *arg)
{
    for (;;) {
        while (!net_wifi_has_ip()) {
            s_state = M17_HOSTS_WAITING;
            ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(1000));
        }
        s_state = M17_HOSTS_LOADING;
        bool ok = fetch_once();
        s_state = ok ? M17_HOSTS_OK : M17_HOSTS_FAILED;
        // After a success, wait for an explicit refresh; after a failure, retry.
        ulTaskNotifyTake(pdTRUE, ok ? portMAX_DELAY : pdMS_TO_TICKS(RETRY_MS));
    }
}

esp_err_t m17_hosts_start(void)
{
    // Keep cJSON's nodes out of internal RAM where there is PSRAM.
    cJSON_Hooks hooks = {.malloc_fn = large_malloc, .free_fn = free};
    cJSON_InitHooks(&hooks);
    return xTaskCreate(hosts_task, "m17_hosts", 8192, NULL, 4, &s_task) == pdPASS ? ESP_OK : ESP_ERR_NO_MEM;
}

void m17_hosts_refresh(void)
{
    if (s_task) xTaskNotifyGive(s_task);
}

m17_hosts_state_t m17_hosts_state(void)
{
    return s_state;
}
