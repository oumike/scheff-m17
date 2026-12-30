#pragma once

#include <stdbool.h>
#include "esp_err.h"
#include "lvgl.h"

// The Tanmatsu's keyboard (read by its coprocessor, delivered by badge-bsp)
// as an LVGL keypad on `disp`, with focus handling for the touch-made UI.
esp_err_t tanmatsu_keys_start(lv_display_t *disp);

// True while the power button is held: the screensaver's screen button.
bool tanmatsu_keys_power_button(void);
