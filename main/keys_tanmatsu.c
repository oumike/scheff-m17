// The Tanmatsu's keyboard as an LVGL keypad. Its coprocessor scans the keys
// and badge-bsp turns them into events on a queue (characters, navigation
// keys with press and release, and actions such as the power button), as
// scheff-zello's main/input_keys.c reads them. The focus handling is the
// Cardputer-Adv's (keys_cardputer_adv.c): before each key the focus group is
// rebuilt, if the screen changed, from the focusable widgets of the top-most
// full-screen layer (a modal or form on lv_layer_top(), else the active
// screen). Then:
//   Up, Down            move the focus (pick in an open dropdown)
//   Left, Right         move a text cursor or a slider, else the focus
//   Tab, shift+Tab      next/previous
//   Enter               press the focused button, or leave a text field for
//                       the next one
//   Esc                 back: Cancel/Back/OK on the top layer, or close an
//                       open dropdown
//   Backspace           delete in a text field, else back
//   Volume keys, F5/F6  volume down/up
//   letters, digits     type, into the first text field if none has focus
//   Space               hold to talk, unless typing
//   F1                  hold to talk, even while typing
// While the screensaver is up, a key only wakes the screen.

#include "keys_tanmatsu.h"

#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "esp_check.h"
#include "esp_log.h"
#include "esp_lvgl_port.h"
#include "bsp/input.h"
#include "audio.h"
#include "m17_client.h"
#include "settings.h"
#include "ui.h"
#include "src/themes/lv_theme_private.h"

static const char *TAG = "keys";

#define MAX_FOCUSABLE 128
#define VOLUME_STEP   10
#define OUT_LEN       32

static QueueHandle_t s_events;
static bool s_ptt;          // Space or F1 is talking
static bool s_blocked;      // the talk key that woke the screen is still down
static bool s_power_down;

// ---- focus -----------------------------------------------------------------

static void press(uint32_t key);

static lv_group_t *s_group;
static lv_obj_t *s_focusable[MAX_FOCUSABLE];
static size_t s_focusable_count;
static lv_obj_t *s_last_root;

static bool is_type(lv_obj_t *o, const lv_obj_class_t *c)
{
    return o && lv_obj_check_type(o, c);
}

// The layer keys act on: the top-most visible full-width child of the top
// layer (a modal, or a form drawn over Home), else the active screen.
static lv_obj_t *top_root(void)
{
    lv_obj_t *top = lv_layer_top();
    int32_t w = lv_display_get_horizontal_resolution(lv_obj_get_display(top));
    for (int32_t i = (int32_t)lv_obj_get_child_count(top) - 1; i >= 0; i--) {
        lv_obj_t *c = lv_obj_get_child(top, i);
        if (lv_obj_has_flag(c, LV_OBJ_FLAG_HIDDEN)) continue;
        if (lv_obj_get_width(c) >= w) return c;
    }
    return lv_screen_active();
}

static void collect(lv_obj_t *o, lv_obj_t **out, size_t *n)
{
    uint32_t count = lv_obj_get_child_count(o);
    for (uint32_t i = 0; i < count; i++) {
        lv_obj_t *c = lv_obj_get_child(o, i);
        if (lv_obj_has_flag(c, LV_OBJ_FLAG_HIDDEN) || lv_obj_has_state(c, LV_STATE_DISABLED)) continue;
        if (is_type(c, &lv_button_class) || is_type(c, &lv_textarea_class) || is_type(c, &lv_dropdown_class) ||
            is_type(c, &lv_slider_class)) {
            if (*n < MAX_FOCUSABLE) out[(*n)++] = c;
        }
        if (!is_type(c, &lv_textarea_class) && !is_type(c, &lv_dropdown_class)) collect(c, out, n);
    }
}

static void refresh_group(void)
{
    lv_obj_t *root = top_root();
    // Static: too big for the LVGL task's stack, and only touched from it.
    static lv_obj_t *found[MAX_FOCUSABLE];
    size_t n = 0;
    collect(root, found, &n);
    if (root == s_last_root && n == s_focusable_count && n == lv_group_get_obj_count(s_group) &&
        !memcmp(found, s_focusable, n * sizeof(found[0])))
        return;

    lv_obj_t *prev = lv_group_get_focused(s_group);
    lv_group_remove_all_objs(s_group);
    bool keep = false;
    for (size_t i = 0; i < n; i++) {
        lv_group_add_obj(s_group, found[i]);
        if (found[i] == prev) keep = true;
    }
    if (keep) lv_group_focus_obj(prev);
    memcpy(s_focusable, found, n * sizeof(found[0]));
    s_focusable_count = n;
    s_last_root = root;
}

static lv_obj_t *focused(void)
{
    return lv_group_get_focused(s_group);
}

// The focusable below (dir 1) or above (dir -1) the focused one: the nearest
// row, then the nearest in that row.
static lv_obj_t *spatial(int dir)
{
    lv_obj_t *f = focused();
    if (!f) return NULL;
    lv_area_t a;
    lv_obj_get_coords(f, &a);
    int32_t cy = (a.y1 + a.y2) / 2, cx = (a.x1 + a.x2) / 2;
    lv_obj_t *best = NULL;
    int64_t best_score = INT64_MAX;
    for (size_t i = 0; i < s_focusable_count; i++) {
        lv_obj_t *o = s_focusable[i];
        if (o == f) continue;
        lv_area_t b;
        lv_obj_get_coords(o, &b);
        int32_t dy = ((b.y1 + b.y2) / 2 - cy) * dir;
        if (dy <= 2 || (dir > 0 ? b.y1 < a.y1 : b.y2 > a.y2)) continue;
        int32_t dx = LV_ABS((b.x1 + b.x2) / 2 - cx);
        int64_t score = (int64_t)dy * 4 + dx;
        if (score < best_score) {
            best_score = score;
            best = o;
        }
    }
    return best;
}

// Up/Down: the open dropdown's own keys, else spatial focus.
static void vertical(int dir, bool dd_open)
{
    if (dd_open) {
        press(dir > 0 ? LV_KEY_DOWN : LV_KEY_UP);
        return;
    }
    lv_obj_t *to = spatial(dir);
    if (to) lv_group_focus_obj(to);
    else if (!focused()) press(LV_KEY_NEXT);
}

static lv_obj_t *first_textarea(void)
{
    for (size_t i = 0; i < s_focusable_count; i++) {
        if (is_type(s_focusable[i], &lv_textarea_class)) return s_focusable[i];
    }
    return NULL;
}

static bool button_text_is(lv_obj_t *b, const char *want, bool suffix)
{
    for (uint32_t i = 0; i < lv_obj_get_child_count(b); i++) {
        lv_obj_t *l = lv_obj_get_child(b, i);
        if (!is_type(l, &lv_label_class)) continue;
        const char *t = lv_label_get_text(l);
        if (!t) continue;
        if (!suffix) return !strcmp(t, want);
        size_t lt = strlen(t), lw = strlen(want);
        return lt >= lw && !strcmp(t + lt - lw, want);
    }
    return false;
}

// Back: Cancel, then ...Back, then OK on the top layer. Never Leave: hanging
// up is a deliberate choice.
static void back_async(void *arg)
{
    refresh_group();
    lv_obj_t *f = focused();
    if (is_type(f, &lv_dropdown_class) && lv_dropdown_is_open(f)) {
        lv_dropdown_close(f);
        return;
    }
    static const struct {
        const char *text;
        bool suffix;
    } order[] = {{"Cancel", false}, {"Back", true}, {"OK", false}};
    for (size_t k = 0; k < sizeof(order) / sizeof(order[0]); k++) {
        for (size_t i = 0; i < s_focusable_count; i++) {
            lv_obj_t *b = s_focusable[i];
            if (is_type(b, &lv_button_class) && button_text_is(b, order[k].text, order[k].suffix)) {
                lv_obj_send_event(b, LV_EVENT_CLICKED, NULL);
                return;
            }
        }
    }
}

// The Chat screen's slider when it's up, so it follows; otherwise the setting
// alone.
static void volume_step(int step)
{
    int volume = LV_CLAMP(0, (int)g_settings.volume + step, 100);
    for (size_t i = 0; i < s_focusable_count; i++) {
        lv_obj_t *s = s_focusable[i];
        if (is_type(s, &lv_slider_class) && lv_slider_get_max_value(s) == 100) {
            lv_slider_set_value(s, volume, LV_ANIM_OFF);
            lv_obj_send_event(s, LV_EVENT_VALUE_CHANGED, NULL);
            return;
        }
    }
    g_settings.volume = volume;
    audio_set_volume(volume);
    if (settings_save() != ESP_OK) ESP_LOGW(TAG, "couldn't save the volume");
}

// ---- LVGL keypad -----------------------------------------------------------

// badge-bsp reports characters without a release, so every key goes to LVGL
// as a press and a release.
typedef struct {
    uint32_t key;
    lv_indev_state_t state;
} out_key_t;

static out_key_t s_out[OUT_LEN];
static unsigned s_out_head, s_out_tail;
static uint32_t s_last_key;

static void out_push(uint32_t key, lv_indev_state_t state)
{
    if (s_out_head - s_out_tail < OUT_LEN) s_out[s_out_head++ % OUT_LEN] = (out_key_t){key, state};
}

static void press(uint32_t key)
{
    out_push(key, LV_INDEV_STATE_PRESSED);
    out_push(key, LV_INDEV_STATE_RELEASED);
}

static void talk(bool down)
{
    if (down == s_ptt) return;
    s_ptt = down;
    m17_client_set_ptt(down);
}

static void on_char(char c, uint32_t modifiers)
{
    // Space, Tab and Backspace come as navigation keys too, handled there.
    if (c == ' ' || c == '\t' || c == '\b') return;
    if ((unsigned char)c < 0x20 || (unsigned char)c >= 0x7F) return;
    if (modifiers & (BSP_INPUT_MODIFIER_CTRL | BSP_INPUT_MODIFIER_ALT)) return;
    refresh_group();
    if (!is_type(focused(), &lv_textarea_class)) {
        lv_obj_t *ta = first_textarea();
        if (!ta) return;
        lv_group_focus_obj(ta);
    }
    press((uint32_t)(unsigned char)c);
}

static void on_navigation(const bsp_input_event_args_navigation_t *nav)
{
    bool talk_key = nav->key == BSP_INPUT_NAVIGATION_KEY_F1 || nav->key == BSP_INPUT_NAVIGATION_KEY_SPACE_L ||
                    nav->key == BSP_INPUT_NAVIGATION_KEY_SPACE_M || nav->key == BSP_INPUT_NAVIGATION_KEY_SPACE_R;
    if (!nav->state) {
        if (talk_key) {
            s_blocked = false;
            talk(false);
        }
        return;  // everything else acts on presses
    }

    refresh_group();
    lv_obj_t *f = focused();
    bool in_text = is_type(f, &lv_textarea_class);
    bool dd_open = is_type(f, &lv_dropdown_class) && lv_dropdown_is_open(f);
    bool own = in_text || dd_open || is_type(f, &lv_slider_class);

    switch (nav->key) {
    case BSP_INPUT_NAVIGATION_KEY_F1: talk(true); break;
    case BSP_INPUT_NAVIGATION_KEY_SPACE_L:
    case BSP_INPUT_NAVIGATION_KEY_SPACE_M:
    case BSP_INPUT_NAVIGATION_KEY_SPACE_R:
        if (in_text) press(' ');
        else talk(true);
        break;
    case BSP_INPUT_NAVIGATION_KEY_UP: vertical(-1, dd_open); break;
    case BSP_INPUT_NAVIGATION_KEY_DOWN: vertical(1, dd_open); break;
    case BSP_INPUT_NAVIGATION_KEY_LEFT: press(own ? LV_KEY_LEFT : LV_KEY_PREV); break;
    case BSP_INPUT_NAVIGATION_KEY_RIGHT: press(own ? LV_KEY_RIGHT : LV_KEY_NEXT); break;
    case BSP_INPUT_NAVIGATION_KEY_HOME: if (in_text) press(LV_KEY_HOME); break;
    case BSP_INPUT_NAVIGATION_KEY_END: if (in_text) press(LV_KEY_END); break;
    case BSP_INPUT_NAVIGATION_KEY_TAB:
        press(nav->modifiers & BSP_INPUT_MODIFIER_SHIFT ? LV_KEY_PREV : LV_KEY_NEXT);
        break;
    case BSP_INPUT_NAVIGATION_KEY_RETURN: press(in_text ? LV_KEY_NEXT : LV_KEY_ENTER); break;
    case BSP_INPUT_NAVIGATION_KEY_ESC: lv_async_call(back_async, NULL); break;
    case BSP_INPUT_NAVIGATION_KEY_BACKSPACE:
        if (in_text) press(LV_KEY_BACKSPACE);
        else lv_async_call(back_async, NULL);
        break;
    case BSP_INPUT_NAVIGATION_KEY_F6:
    case BSP_INPUT_NAVIGATION_KEY_VOLUME_UP: volume_step(VOLUME_STEP); break;
    case BSP_INPUT_NAVIGATION_KEY_F5:
    case BSP_INPUT_NAVIGATION_KEY_VOLUME_DOWN: volume_step(-VOLUME_STEP); break;
    default: break;
    }
}

static void handle(const bsp_input_event_t *ev)
{
    switch (ev->type) {
    case INPUT_EVENT_TYPE_KEYBOARD:
        if (ui_saver_key()) return;
        on_char(ev->args_keyboard.ascii, ev->args_keyboard.modifiers);
        break;
    case INPUT_EVENT_TYPE_NAVIGATION: {
        const bsp_input_event_args_navigation_t *nav = &ev->args_navigation;
        bool talk_key = nav->key == BSP_INPUT_NAVIGATION_KEY_F1 ||
                        nav->key == BSP_INPUT_NAVIGATION_KEY_SPACE_L ||
                        nav->key == BSP_INPUT_NAVIGATION_KEY_SPACE_M ||
                        nav->key == BSP_INPUT_NAVIGATION_KEY_SPACE_R;
        // A press while the screen is away only wakes it; a talk key has to
        // be let go before it can talk.
        if (nav->state && ui_saver_key()) {
            if (talk_key) s_blocked = true;
            return;
        }
        if (s_blocked && talk_key) {
            if (!nav->state) s_blocked = false;
            return;
        }
        on_navigation(nav);
        break;
    }
    case INPUT_EVENT_TYPE_ACTION:
        if (ev->args_action.type == BSP_INPUT_ACTION_TYPE_POWER_BUTTON) {
            s_power_down = ev->args_action.state;
        } else if (ev->args_action.type == BSP_INPUT_ACTION_TYPE_AUDIO_JACK) {
            // The coprocessor moves the sound between the speaker and the
            // headphone jack by itself; this is just for the log.
            ESP_LOGI(TAG, "headphones %s", ev->args_action.state ? "plugged in" : "unplugged");
        }
        break;
    default: break;
    }
}

static void read_cb(lv_indev_t *indev, lv_indev_data_t *data)
{
    bsp_input_event_t ev;
    // Leave room for a key's press and release.
    while (OUT_LEN - (s_out_head - s_out_tail) >= 2 && xQueueReceive(s_events, &ev, 0) == pdTRUE) handle(&ev);

    if (s_out_head != s_out_tail) {
        out_key_t o = s_out[s_out_tail++ % OUT_LEN];
        s_last_key = o.key;
        data->key = o.key;
        data->state = o.state;
    } else {
        data->key = s_last_key;
        data->state = LV_INDEV_STATE_RELEASED;
    }
    data->continue_reading = s_out_head != s_out_tail;
}

bool tanmatsu_keys_power_button(void)
{
    return s_power_down;
}

// ---- focus ring ------------------------------------------------------------

static lv_theme_t s_theme;
static lv_style_t s_focus_style;

static void theme_apply(lv_theme_t *th, lv_obj_t *o)
{
    (void)th;
    if (is_type(o, &lv_button_class) || is_type(o, &lv_textarea_class) || is_type(o, &lv_dropdown_class) ||
        is_type(o, &lv_slider_class))
        lv_obj_add_style(o, &s_focus_style, LV_STATE_FOCUS_KEY);
}

// The default theme's keypad focus is too faint to see.
static void focus_ring(lv_display_t *disp)
{
    lv_style_init(&s_focus_style);
    lv_style_set_outline_width(&s_focus_style, 3);
    lv_style_set_outline_pad(&s_focus_style, -3);  // inside, so lists don't clip it
    lv_style_set_outline_color(&s_focus_style, lv_color_hex(0xffc107));
    lv_style_set_outline_opa(&s_focus_style, LV_OPA_COVER);
    lv_theme_t *base = lv_display_get_theme(disp);
    if (!base) return;
    s_theme = *base;
    lv_theme_set_parent(&s_theme, base);
    lv_theme_set_apply_cb(&s_theme, theme_apply);
    lv_display_set_theme(disp, &s_theme);
}

esp_err_t tanmatsu_keys_start(lv_display_t *disp)
{
    ESP_RETURN_ON_ERROR(bsp_input_get_queue(&s_events), TAG, "input queue");
    ESP_RETURN_ON_FALSE(s_events, ESP_ERR_INVALID_STATE, TAG, "no input queue");
    bool jack = false;
    if (bsp_input_read_action(BSP_INPUT_ACTION_TYPE_AUDIO_JACK, &jack) == ESP_OK) {
        ESP_LOGI(TAG, "audio out: %s", jack ? "headphones" : "speaker");
    }

    lvgl_port_lock(0);
    focus_ring(disp);
    s_group = lv_group_create();
    lv_indev_t *kp = lv_indev_create();
    lv_indev_set_type(kp, LV_INDEV_TYPE_KEYPAD);
    lv_indev_set_read_cb(kp, read_cb);
    lv_indev_set_display(kp, disp);
    lv_indev_set_group(kp, s_group);
    lvgl_port_unlock();
    ui_hw_keyboard_present();
    ESP_LOGI(TAG, "Tanmatsu keyboard ready");
    return ESP_OK;
}
