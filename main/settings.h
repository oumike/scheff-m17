#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

typedef struct {
    char callsign[10];
    char wifi_ssid[33];
    char wifi_pass[65];
    char qrz_user[33];  // QRZ XML lookups: username (usually the callsign)
    char qrz_pass[65];  //   and password
    char qrz_key[40];   // QRZ Logbook API key, XXXX-XXXX-XXXX-XXXX
    uint8_t volume;    // 0-100
    uint8_t mic_gain;  // dB, 0-42
    uint8_t boost;     // dB of extra gain on received audio, 0-12 (SETTINGS_BOOST_MAX)
} settings_t;

#define SETTINGS_BOOST_MAX 24

// Loaded at boot from NVS, falling back to Kconfig defaults.
extern settings_t g_settings;

esp_err_t settings_load(void);
esp_err_t settings_save(void);

// Set a field by name from a string (used by the console). Returns
// ESP_ERR_NOT_FOUND for an unknown key, ESP_ERR_INVALID_ARG for a bad value.
esp_err_t settings_set(const char *key, const char *value);
void settings_print(void);
