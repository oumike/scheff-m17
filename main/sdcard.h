#pragma once

#include <stdbool.h>
#include "sdkconfig.h"
#include "esp_err.h"

#if CONFIG_M17_LINUX
// The app's data directory (~/.local/share/scheff-m17), which main()
// makes the working directory.
#define SDCARD_MOUNT "."
#else
#define SDCARD_MOUNT "/sdcard"
#endif

// The Waveshare LR1121 has no microSD slot: sdcard_mount() always fails.
#if CONFIG_M17_BOARD_WAVESHARE_LR1121
#define SDCARD_SUPPORTED 0
#else
#define SDCARD_SUPPORTED 1
#endif

// Mounts the board's microSD card at /sdcard if it isn't already. Safe to call
// repeatedly: a card inserted after boot is picked up on the next call.
esp_err_t sdcard_mount(void);
bool sdcard_mounted(void);
