#pragma once

// The esp_http_client calls main/ makes (open, write, fetch_headers, read,
// close), over libcurl. The whole response is fetched by fetch_headers()
// (bounded by ESP_HTTP_CLIENT_MAX_BODY) and read() hands it out.

#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

#define ESP_HTTP_CLIENT_MAX_BODY (8 * 1024 * 1024)

typedef enum {
    HTTP_METHOD_GET = 0,
    HTTP_METHOD_POST,
} esp_http_client_method_t;

typedef struct {
    const char *url;
    esp_http_client_method_t method;
    int timeout_ms;
    int buffer_size;
    const char *user_agent;
    esp_err_t (*crt_bundle_attach)(void *conf);
} esp_http_client_config_t;

typedef struct esp_http_client *esp_http_client_handle_t;

#ifdef __cplusplus
extern "C" {
#endif
esp_http_client_handle_t esp_http_client_init(const esp_http_client_config_t *config);
esp_err_t esp_http_client_set_header(esp_http_client_handle_t c, const char *key, const char *value);
esp_err_t esp_http_client_open(esp_http_client_handle_t c, int write_len);
int esp_http_client_write(esp_http_client_handle_t c, const char *buf, int len);
// Returns the content length, or -1 on failure.
int64_t esp_http_client_fetch_headers(esp_http_client_handle_t c);
int esp_http_client_get_status_code(esp_http_client_handle_t c);
int esp_http_client_read(esp_http_client_handle_t c, char *buf, int len);
esp_err_t esp_http_client_close(esp_http_client_handle_t c);
esp_err_t esp_http_client_cleanup(esp_http_client_handle_t c);
#ifdef __cplusplus
}
#endif
