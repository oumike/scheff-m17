#pragma once

#include <stdbool.h>
#include "sdkconfig.h"

// Touch UI. Call after display_init(), net_wifi_init() and server_list_init().
// Boots to Wi-Fi setup when no network is saved, otherwise to the home screen.
void ui_start(void);

// True while the screensaver (or the dark screen after it) is up.
bool ui_saver_active(void);

// A key on a physical keyboard was pressed. If the screensaver is up, wakes
// the UI and returns true: the key is used up. Call with the display lock held.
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

#if CONFIG_M17_BOARD_WAVESHARE_LR1121
// The PTT button was pressed: wake the OLED and leave any menu (talking is
// never blocked on this board). Safe to call from any task.
void ui_oled_wake(void);
#endif
