#pragma once

#include "esp_err.h"

// libcurl checks servers against the system's CA certificates; this only
// keeps esp_http_client_config_t initialisers compiling.
static inline esp_err_t esp_crt_bundle_attach(void *conf)
{
    (void)conf;
    return ESP_OK;
}
