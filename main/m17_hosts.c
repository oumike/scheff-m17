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
#include "server_list.h"

static const char *TAG = "hosts";

#define HOSTFILE_MAX    (1024 * 1024)
#define RETRY_MS        60000
#define MAX_REFLECTORS  2000

static TaskHandle_t s_task;
static volatile m17_hosts_state_t s_state = M17_HOSTS_WAITING;

static void *psram_malloc(size_t size)
{
    void *p = heap_caps_malloc(size, MALLOC_CAP_SPIRAM);
    return p ? p : malloc(size);
}

static char *download(size_t *len_out)
{
    esp_http_client_config_t cfg = {
        .url = CONFIG_M17_HOSTFILE_URL,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .timeout_ms = 15000,
        .buffer_size = 2048,
        .user_agent = "scheff-m17",
    };
    esp_http_client_handle_t c = esp_http_client_init(&cfg);
    if (!c) return NULL;
    char *buf = NULL;
    size_t len = 0;
    if (esp_http_client_open(c, 0) != ESP_OK) goto out;
    esp_http_client_fetch_headers(c);
    int status = esp_http_client_get_status_code(c);
    if (status != 200) {
        ESP_LOGW(TAG, "HTTP %d", status);
        goto out;
    }
    buf = heap_caps_malloc(HOSTFILE_MAX + 1, MALLOC_CAP_SPIRAM);
    if (!buf) goto out;
    for (;;) {
        int n = esp_http_client_read(c, buf + len, HOSTFILE_MAX - len);
        if (n < 0) {
            free(buf);
            buf = NULL;
            goto out;
        }
        if (n == 0) break;
        len += n;
        if (len == HOSTFILE_MAX) {
            ESP_LOGW(TAG, "hostfile too large");
            free(buf);
            buf = NULL;
            goto out;
        }
    }
    buf[len] = 0;
    *len_out = len;
out:
    esp_http_client_close(c);
    esp_http_client_cleanup(c);
    return buf;
}

static const char *jstr(const cJSON *o, const char *key)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, key);
    return cJSON_IsString(v) && v->valuestring ? v->valuestring : "";
}

// Fills `out` from the hostfile JSON. Returns the count, or -1 if malformed.
static int parse(const char *text, size_t len, server_entry_t *out, size_t max)
{
    cJSON *root = cJSON_ParseWithLength(text, len);
    if (!root) return -1;
    const cJSON *list = cJSON_GetObjectItemCaseSensitive(root, "reflectors");
    if (!cJSON_IsArray(list)) {
        cJSON_Delete(root);
        return -1;
    }
    size_t n = 0;
    const cJSON *r;
    cJSON_ArrayForEach(r, list) {
        if (n == max) break;
        server_entry_t *e = &out[n];
        memset(e, 0, sizeof(*e));
        const char *des = jstr(r, "designator");
        if (!des[0] || strlen(des) >= sizeof(e->call)) continue;
        strlcpy(e->call, des, sizeof(e->call));
        strlcpy(e->desc, jstr(r, "name"), sizeof(e->desc));
        const char *ip = jstr(r, "ipv4");
        struct in_addr a;
        if (ip[0] && inet_aton(ip, &a)) e->ip = a.s_addr;
        const char *dns = jstr(r, "dns");
        strlcpy(e->host, dns[0] && strlen(dns) < sizeof(e->host) ? dns : ip, sizeof(e->host));
        if (!e->host[0]) continue;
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
        n++;
    }
    cJSON_Delete(root);
    return (int)n;
}

static bool fetch_once(void)
{
    size_t len = 0;
    char *text = download(&len);
    if (!text) return false;
    server_entry_t *list = heap_caps_malloc(MAX_REFLECTORS * sizeof(*list), MALLOC_CAP_SPIRAM);
    int n = list ? parse(text, len, list, MAX_REFLECTORS) : -1;
    free(text);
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
    // The hostfile parses into a few thousand cJSON nodes; keep them out of
    // internal RAM.
    cJSON_Hooks hooks = {.malloc_fn = psram_malloc, .free_fn = free};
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
