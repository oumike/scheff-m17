#pragma once

#include "esp_err.h"

// Browser-based setup (Wi-Fi and callsign), on port 8573 on Linux
// and port 80 on ESP32. A fresh local access code is required each startup. Until
// onboarding is complete it also brings up a board-named open setup hotspot
// (no captive portal: browse to http://192.168.4.1). The hotspot turns off a minute after station Wi-Fi gets
// an IP; the web server itself remains available there. Call after
// net_wifi_init().
esp_err_t web_config_start(void);

// After onboarding the setup hotspot can also be
// started on request: the Waveshare LR1121's Wi-Fi fallback and its menu. Such
// a hotspot stays up until web_config_hotspot_stop() or a restart (saving
// Wi-Fi restarts). Stopping leaves an onboarding hotspot alone.
esp_err_t web_config_hotspot_start(void);
void web_config_hotspot_stop(void);

// For the device UI only; never include this in HTTP responses or backups.
const char *web_config_access_code(void);

#include <stdbool.h>
#include <stddef.h>
#include <time.h>

// The newest scheff-m17-backup*.xml at the root of the microSD card, for the
// device to offer during onboarding and from Home > Account. Mounts the card.
// Fills in the file name and its modification time; returns false if there is
// no card or no backup on it.
bool web_config_sd_backup_find(char *name, size_t size, time_t *mtime);

// Writes the complete backup to the SD card, as the web config's SD export
// does. `msg` gets a one-line result for the screen either way.
esp_err_t web_config_sd_backup_export(char *msg, size_t size);

// Imports a backup found above, exactly as the web config's SD import does.
// `msg` gets a one-line result for the screen either way.
esp_err_t web_config_sd_backup_import(const char *name, char *msg, size_t size);
