// The screensaver, as on scheff-zello: after two idle minutes the UI is put
// away behind a schefflera bouncing slowly round a black screen, carrying one
// line of M17 status with it: the reflector and module, or who is talking
// (moving all of it keeps the panel from burning in). Ten minutes later the
// backlight goes off.
//
// The Tab5 has no spare button, so touch stands in for one: a tap on a dark
// screen lights the screensaver again, and a two-second hold wakes the UI,
// which is the one input a pocket doesn't produce. On the Tanmatsu (no touch)
// the power button is the screen button instead, as in scheff-zello: a tap
// puts the screensaver up or relights a dark screen, a hold wakes the UI; any
// key wakes it too.

#include <math.h>
#include <stdio.h>
#include <string.h>
#include "esp_log.h"
#include "display.h"
#include "m17_client.h"
#include "onboard.h"
#include "ui.h"
#include "ui_internal.h"
#if CONFIG_M17_BOARD_TANMATSU
#include "keys_tanmatsu.h"
#endif

static const char *TAG = "saver";

#define IDLE_MS        (2 * 60 * 1000)   // UI untouched this long: screensaver
#define DARK_MS        (10 * 60 * 1000)  // screensaver up this long: dark panel
#define HOLD_MS        2000
#define DEBOUNCE_MS    25
#define TICK_MS        25
#define MOVE_EVERY     2                 // ticks per bounce step
#define TEXT_EVERY     20                // ticks per status refresh

// Sized for the Tab5; smaller screens get a smaller plant and a narrower box.
#define PLANT LV_MIN(220, DISPLAY_V_RES / 2)
#define BOX_W LV_MIN(480, DISPLAY_H_RES)
#define STEP  2

typedef enum { SAVER_OFF, SAVER_ON, SAVER_DARK } saver_state_t;
static volatile saver_state_t s_state;

static lv_obj_t *s_overlay, *s_box, *s_status;
static uint32_t s_since;  // when the screensaver last lit
static int32_t s_x, s_y, s_dx, s_dy;  // set by the first show()
static uint32_t s_ticks;
static char s_status_cache[160];

// ---- the plant -------------------------------------------------------------

// A schefflera's palmate leaf: seven leaflets fanned round the top of a
// stalk, the middle one longest.
#define LEAFLETS 7
static const int16_t kAngle[LEAFLETS] = {-112, -75, -37, 0, 37, 75, 112};
static const uint8_t kLength[LEAFLETS] = {62, 82, 95, 100, 95, 82, 62};  // % of the longest
static lv_point_precise_t s_leaf_pts[LEAFLETS][2], s_rib_pts[LEAFLETS][2], s_stalk_pts[2];

static lv_obj_t *line(lv_obj_t *parent, const lv_point_precise_t *pts, int32_t width, lv_color_t color)
{
    lv_obj_t *l = lv_line_create(parent);
    lv_line_set_points(l, pts, 2);
    lv_obj_set_style_line_width(l, width, 0);
    lv_obj_set_style_line_color(l, color, 0);
    lv_obj_set_style_line_rounded(l, true, 0);
    lv_obj_set_pos(l, 0, 0);
    return l;
}

static lv_obj_t *plant_create(lv_obj_t *parent)
{
    const float hub_x = PLANT / 2.0f, hub_y = PLANT * 0.52f;
    const float longest = PLANT * 0.46f, start = PLANT * 0.06f;
    const int32_t leaf_w = PLANT * 15 / 100;
    const int32_t rib_w = PLANT / 70 > 1 ? PLANT / 70 : 1;
    const int32_t stalk_w = PLANT / 28 > 2 ? PLANT / 28 : 2;

    lv_obj_t *p = lv_obj_create(parent);
    lv_obj_remove_style_all(p);
    lv_obj_set_size(p, PLANT, PLANT);
    lv_obj_remove_flag(p, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);

    s_stalk_pts[0] = (lv_point_precise_t){hub_x, hub_y};
    s_stalk_pts[1] = (lv_point_precise_t){hub_x, PLANT - stalk_w};
    line(p, s_stalk_pts, stalk_w, lv_color_hex(0x7a8b3a));

    for (int i = 0; i < LEAFLETS; i++) {
        float a = kAngle[i] * (float)M_PI / 180.0f;
        float s = sinf(a), c = cosf(a);
        // The rounded caps reach half a width past each end.
        float tip = longest * kLength[i] / 100.0f - leaf_w / 2.0f;
        s_leaf_pts[i][0] = (lv_point_precise_t){hub_x + s * start, hub_y - c * start};
        s_leaf_pts[i][1] = (lv_point_precise_t){hub_x + s * tip, hub_y - c * tip};
        s_rib_pts[i][0] = s_leaf_pts[i][0];
        s_rib_pts[i][1] = (lv_point_precise_t){hub_x + s * tip * 0.9f, hub_y - c * tip * 0.9f};
        line(p, s_leaf_pts[i], leaf_w, lv_color_hex(i % 2 ? 0x2e8b4e : 0x3fa65f));
    }
    for (int i = 0; i < LEAFLETS; i++) {
        lv_obj_t *rib = line(p, s_rib_pts[i], rib_w, lv_color_hex(0xb9eac5));
        lv_obj_set_style_line_opa(rib, LV_OPA_70, 0);
    }

    lv_obj_t *hub = lv_obj_create(p);
    lv_obj_remove_style_all(hub);
    lv_obj_set_size(hub, leaf_w, leaf_w);
    lv_obj_set_pos(hub, (int32_t)hub_x - leaf_w / 2, (int32_t)hub_y - leaf_w / 2);
    lv_obj_set_style_radius(hub, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(hub, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(hub, lv_color_hex(0x2a6b3c), 0);
    return p;
}

// ---- status ----------------------------------------------------------------

static void refresh_text(bool force)
{
    char text[sizeof(s_status_cache)];
    lv_color_t color;
    ui_chat_describe(text, sizeof(text), &color);
    if (force || strcmp(text, s_status_cache)) {
        strlcpy(s_status_cache, text, sizeof(s_status_cache));
        lv_label_set_text(s_status, text);
        lv_obj_set_style_text_color(s_status, color, 0);
    }
}

// ---- states ----------------------------------------------------------------

static void show(const char *why)
{
    if (s_state != SAVER_OFF) return;
    if (m17_client_ptt()) m17_client_set_ptt(false);

    s_overlay = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(s_overlay);
    lv_obj_set_size(s_overlay, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(s_overlay, UI_COLOR_BG, 0);
    lv_obj_set_style_bg_opa(s_overlay, LV_OPA_COVER, 0);
    // Taps land here and go no further.
    lv_obj_add_flag(s_overlay, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(s_overlay, LV_OBJ_FLAG_SCROLLABLE);

    s_box = lv_obj_create(s_overlay);
    lv_obj_remove_style_all(s_box);
    lv_obj_set_size(s_box, BOX_W, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(s_box, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(s_box, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(s_box, UI_GAP, 0);
    lv_obj_remove_flag(s_box, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);

    plant_create(s_box);
    s_status = ui_label(s_box, "", UI_FONT, UI_COLOR_MUTED);
    lv_obj_set_size(s_status, LV_PCT(100), lv_font_get_line_height(UI_FONT));
    lv_label_set_long_mode(s_status, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_align(s_status, LV_TEXT_ALIGN_CENTER, 0);
    refresh_text(true);

    lv_obj_update_layout(s_box);
    s_x = (DISPLAY_H_RES - BOX_W) / 2;
    s_y = (DISPLAY_V_RES - lv_obj_get_height(s_box)) / 2;
    lv_obj_set_pos(s_box, s_x, s_y);
    if (!s_dx) s_dx = s_dy = STEP;

    s_state = SAVER_ON;
    s_since = lv_tick_get();
    ESP_LOGI(TAG, "screensaver on (%s)", why);
}

static void wake(const char *why)
{
    if (s_state == SAVER_OFF) return;
    if (s_state == SAVER_DARK) display_backlight(true);
    lv_obj_delete(s_overlay);
    s_overlay = s_box = s_status = NULL;
    s_state = SAVER_OFF;
    lv_display_trigger_activity(NULL);
    ESP_LOGI(TAG, "screen awake (%s)", why);
}

static void go_dark(void)
{
    lv_obj_add_flag(s_box, LV_OBJ_FLAG_HIDDEN);
    display_backlight(false);
    s_state = SAVER_DARK;
    ESP_LOGI(TAG, "screen dark");
}

static void relight(void)
{
    lv_obj_remove_flag(s_box, LV_OBJ_FLAG_HIDDEN);
    refresh_text(true);
    display_backlight(true);
    s_state = SAVER_ON;
    s_since = lv_tick_get();
    ESP_LOGI(TAG, "screensaver lit again");
}

bool ui_saver_active(void)
{
    return s_state != SAVER_OFF;
}

bool ui_saver_key(void)
{
    if (s_state == SAVER_OFF) return false;
    wake("key");
    return true;
}

// ---- the screen button -----------------------------------------------------

#if CONFIG_M17_BOARD_TANMATSU

static bool button_down(void)
{
    return tanmatsu_keys_power_button();
}

static void button_tap(void)
{
    if (s_state == SAVER_OFF) show("button");
    else if (s_state == SAVER_DARK) relight();
}

static void button_hold(void)
{
    // Already awake: the hold is spent, so letting go isn't a tap.
    if (s_state != SAVER_OFF) wake("button held");
}

#else

static lv_indev_t *touch_indev(void)
{
    for (lv_indev_t *i = lv_indev_get_next(NULL); i; i = lv_indev_get_next(i)) {
        if (lv_indev_get_type(i) == LV_INDEV_TYPE_POINTER) return i;
    }
    return NULL;
}

// No readable button: a touch on the screensaver stands in for one, so a tap
// relights a dark screen and a 2 s hold wakes it.
static bool button_down(void)
{
    if (s_state == SAVER_OFF) return false;
    lv_indev_t *touch = touch_indev();
    if (touch && lv_indev_get_state(touch) == LV_INDEV_STATE_PRESSED) return true;
#if CONFIG_M17_LINUX
    // The CardputerZero's LCD has no touch: any key held stands in for it.
    for (lv_indev_t *i = lv_indev_get_next(NULL); i; i = lv_indev_get_next(i)) {
        if (lv_indev_get_type(i) == LV_INDEV_TYPE_KEYPAD && lv_indev_get_state(i) == LV_INDEV_STATE_PRESSED) {
            return true;
        }
    }
#endif
    return false;
}

static void button_tap(void)
{
    if (s_state == SAVER_DARK) relight();
}

static void button_hold(void)
{
    if (s_state == SAVER_OFF) return;
    wake("held");
    // The finger that woke it is still down: don't let it press the UI.
    lv_indev_wait_release(touch_indev());
}

#endif

static void button_poll(void)
{
    static bool raw, stable, claimed;
    static uint32_t changed, pressed_at;

    bool now = button_down();
    if (now != raw) {
        raw = now;
        changed = lv_tick_get();
    }
    if (stable != raw && lv_tick_elaps(changed) >= DEBOUNCE_MS) {
        stable = raw;
        if (stable) {
            pressed_at = lv_tick_get();
            claimed = false;
        } else if (!claimed) {
            button_tap();
        }
    }
    if (stable && !claimed && lv_tick_elaps(pressed_at) >= HOLD_MS) {
        claimed = true;
        button_hold();
    }
}

// ---- timer -----------------------------------------------------------------

static void bounce(void)
{
    int32_t w = lv_obj_get_width(s_box), h = lv_obj_get_height(s_box);
    int32_t max_x = DISPLAY_H_RES - w, min_y = UI_SAFE_TOP, max_y = DISPLAY_V_RES - UI_SAFE_BOTTOM - h;
    if (max_x < 0) max_x = 0;
    if (max_y < min_y) max_y = min_y;
    s_x += s_dx;
    s_y += s_dy;
    if (s_x <= 0 || s_x >= max_x) s_dx = s_x <= 0 ? STEP : -STEP;
    if (s_y <= min_y || s_y >= max_y) s_dy = s_y <= min_y ? STEP : -STEP;
    s_x = LV_CLAMP(0, s_x, max_x);
    s_y = LV_CLAMP(min_y, s_y, max_y);
    lv_obj_set_pos(s_box, s_x, s_y);
}

static void tick(lv_timer_t *t)
{
    button_poll();
    s_ticks++;

    if (s_state == SAVER_OFF) {
        // Transmitting (on a button LVGL doesn't see) is using the device.
        if (m17_client_ptt()) lv_display_trigger_activity(NULL);
        // A desktop window leaves idling to the desktop's own screensaver.
        if (!UI_DESKTOP && onboard_complete() && lv_display_get_inactive_time(NULL) >= IDLE_MS) show("idle");
        return;
    }

    // Anything opened since (a modal, a busy spinner) stays behind it.
    lv_obj_t *top = lv_layer_top();
    if (lv_obj_get_index(s_overlay) != (int32_t)lv_obj_get_child_count(top) - 1) {
        lv_obj_move_foreground(s_overlay);
    }

    if (s_state == SAVER_DARK) return;
    if (lv_tick_elaps(s_since) >= DARK_MS) {
        go_dark();
        return;
    }
    if (s_ticks % TEXT_EVERY == 0) refresh_text(false);
    if (s_ticks % MOVE_EVERY == 0) bounce();
}

void ui_saver_init(void)
{
    lv_timer_create(tick, TICK_MS, NULL);
}
