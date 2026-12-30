#pragma once

// The firmware version (linux/CMakeLists.txt's M17_VERSION, from VERSION).

typedef struct {
    char version[32];
} esp_app_desc_t;

static inline const esp_app_desc_t *esp_app_get_description(void)
{
    static const esp_app_desc_t desc = {.version = M17_VERSION};
    return &desc;
}
