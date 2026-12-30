#pragma once

#include <stdbool.h>

// Touch UI. Call after display_init(), net_wifi_init() and server_list_init().
// Boots to Wi-Fi setup when no network is saved, otherwise to the home screen.
void ui_start(void);

// True while the screensaver (or the dark screen after it) is up.
bool ui_saver_active(void);

// A key pressed on a physical keyboard: wakes the screen if the screensaver
// is up and returns true (the key is then spent). Call from LVGL's task (an
// input device's read callback).
bool ui_saver_key(void);

// A physical keyboard has answered (the T-Deck's): text fields stop opening
// the on-screen keyboard. Safe from any task.
void ui_hw_keyboard_present(void);

// True while a text field on the current screen has the focus. Takes the
// display lock.
bool ui_text_field_focused(void);

// Types into the focused text field: a character, '\b' to delete one, or
// '\n' to finish (as the on-screen keyboard's OK). Takes the display lock;
// does nothing when no field has the focus.
void ui_text_field_key(char c);
