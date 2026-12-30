// esp_http_client over libcurl, for the hostfile download and QRZ lookups.
// The request runs in fetch_headers(), after any body has been written, and
// the response is kept in memory for read().

#include <pthread.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <curl/curl.h>
#include "esp_http_client.h"
#include "esp_log.h"

static const char *TAG = "http";

struct esp_http_client {
    esp_http_client_config_t cfg;
    char *url, *agent;
    struct curl_slist *headers;
    char *body;
    size_t body_len, body_cap;
    char *resp;
    size_t resp_len, resp_cap, resp_pos;
    int status;
    bool performed;
};

static pthread_once_t s_curl_once = PTHREAD_ONCE_INIT;

static void curl_setup(void)
{
    curl_global_init(CURL_GLOBAL_DEFAULT);
}

static size_t on_data(char *data, size_t size, size_t n, void *ctx)
{
    struct esp_http_client *c = ctx;
    size_t len = size * n;
    if (c->resp_len + len > ESP_HTTP_CLIENT_MAX_BODY) return 0;
    if (c->resp_len + len > c->resp_cap) {
        size_t cap = c->resp_cap ? c->resp_cap : 16384;
        while (cap < c->resp_len + len) cap *= 2;
        char *p = realloc(c->resp, cap);
        if (!p) return 0;
        c->resp = p;
        c->resp_cap = cap;
    }
    memcpy(c->resp + c->resp_len, data, len);
    c->resp_len += len;
    return len;
}

esp_http_client_handle_t esp_http_client_init(const esp_http_client_config_t *config)
{
    pthread_once(&s_curl_once, curl_setup);
    if (!config || !config->url) return NULL;
    struct esp_http_client *c = calloc(1, sizeof(*c));
    if (!c) return NULL;
    c->cfg = *config;
    c->url = strdup(config->url);
    c->agent = config->user_agent ? strdup(config->user_agent) : NULL;
    if (!c->url || (config->user_agent && !c->agent)) {
        esp_http_client_cleanup(c);
        return NULL;
    }
    return c;
}

esp_err_t esp_http_client_set_header(esp_http_client_handle_t c, const char *key, const char *value)
{
    if (!c || !key || !value) return ESP_ERR_INVALID_ARG;
    char line[512];
    snprintf(line, sizeof(line), "%s: %s", key, value);
    struct curl_slist *h = curl_slist_append(c->headers, line);
    if (!h) return ESP_ERR_NO_MEM;
    c->headers = h;
    return ESP_OK;
}

esp_err_t esp_http_client_open(esp_http_client_handle_t c, int write_len)
{
    if (!c) return ESP_ERR_INVALID_ARG;
    free(c->body);
    c->body = NULL;
    c->body_len = 0;
    c->body_cap = write_len > 0 ? (size_t)write_len : 0;
    if (c->body_cap && !(c->body = malloc(c->body_cap))) return ESP_ERR_NO_MEM;
    c->performed = false;
    return ESP_OK;
}

int esp_http_client_write(esp_http_client_handle_t c, const char *buf, int len)
{
    if (!c || len < 0) return -1;
    size_t n = c->body_cap - c->body_len;
    if ((size_t)len < n) n = (size_t)len;
    memcpy(c->body + c->body_len, buf, n);
    c->body_len += n;
    return (int)n;
}

int64_t esp_http_client_fetch_headers(esp_http_client_handle_t c)
{
    if (!c) return -1;
    if (c->performed) return (int64_t)c->resp_len;
    c->performed = true;
    CURL *curl = curl_easy_init();
    if (!curl) return -1;
    curl_easy_setopt(curl, CURLOPT_URL, c->url);
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl, CURLOPT_MAXREDIRS, 5L);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    if (c->cfg.timeout_ms > 0) {
        curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT_MS, (long)c->cfg.timeout_ms);
        // A whole download (the hostfile) takes longer than one read would.
        curl_easy_setopt(curl, CURLOPT_LOW_SPEED_LIMIT, 1L);
        curl_easy_setopt(curl, CURLOPT_LOW_SPEED_TIME, (long)((c->cfg.timeout_ms + 999) / 1000));
    }
    if (c->agent) curl_easy_setopt(curl, CURLOPT_USERAGENT, c->agent);
    if (c->headers) curl_easy_setopt(curl, CURLOPT_HTTPHEADER, c->headers);
    if (c->cfg.method == HTTP_METHOD_POST) {
        curl_easy_setopt(curl, CURLOPT_POST, 1L);
        curl_easy_setopt(curl, CURLOPT_POSTFIELDS, c->body ? c->body : "");
        curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE, (long)c->body_len);
    }
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, on_data);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, c);
    CURLcode rc = curl_easy_perform(curl);
    long status = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
    curl_easy_cleanup(curl);
    if (rc != CURLE_OK) {
        ESP_LOGW(TAG, "%s: %s", c->url, curl_easy_strerror(rc));
        c->status = 0;
        return -1;
    }
    c->status = (int)status;
    return (int64_t)c->resp_len;
}

int esp_http_client_get_status_code(esp_http_client_handle_t c)
{
    return c ? c->status : 0;
}

int esp_http_client_read(esp_http_client_handle_t c, char *buf, int len)
{
    if (!c || len < 0) return -1;
    if (!c->performed && esp_http_client_fetch_headers(c) < 0) return -1;
    if (!c->status) return -1;
    size_t n = c->resp_len - c->resp_pos;
    if ((size_t)len < n) n = (size_t)len;
    memcpy(buf, c->resp + c->resp_pos, n);
    c->resp_pos += n;
    return (int)n;
}

esp_err_t esp_http_client_close(esp_http_client_handle_t c)
{
    return c ? ESP_OK : ESP_ERR_INVALID_ARG;
}

esp_err_t esp_http_client_cleanup(esp_http_client_handle_t c)
{
    if (!c) return ESP_ERR_INVALID_ARG;
    curl_slist_free_all(c->headers);
    free(c->url);
    free(c->agent);
    free(c->body);
    free(c->resp);
    free(c);
    return ESP_OK;
}
