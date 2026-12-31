// The Waveshare ESP32-S3-LR1121-OLED-1.54's UI: a 128x64 one-bit OLED and
// four buttons, built instead of the touch UI (ui*.c). Adapted from
// scheff-zello's port for the same board.
//
// Home:
//   PTT   hold to talk (ptt.c); wakes the screen and leaves any menu
//   MENU  the menu / long: Info
//   BOOT  volume down / long: screen off
//   PWR   volume up (held 3 s it is the hardware power switch)
//   MENU+BOOT held 3 s: the setup hotspot, for 10 minutes
//
// Menus (reflector, module, ...), BOOT being the left button and PWR the right:
//   BOOT  up / long: 10 up
//   MENU  select / long: back
//   PWR   down / long: 10 down (well short of PWR's 3 s power-off)
//
// One task polls the buttons every 10 ms and redraws when something changed
// or once a second. The timing rules live in oled_logic.c. Everything that
// needs typing (Wi-Fi, callsign, reflector edits) is on the web config page.

#include "ui.h"

#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "esp_app_desc.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "lvgl.h"
#include "nvs.h"

#include "audio.h"
#include "board.h"
#include "display.h"
#include "m17_client.h"
#include "mem_caps.h"
#include "net_wifi.h"
#include "oled_logic.h"
#include "onboard.h"
#include "server_list.h"
#include "settings.h"
#include "web_config.h"

static const char *TAG = "ui_oled";

#define POLL_MS 10
#define STATUS_EVERY 5          // polls between status reads (50 ms)
#define TICK_MS 1000
#define OVERLAY_MS 1500
#define NOTICE_MS 3000
#define INFO_MS 10000
#define MENU_IDLE_MS 30000
#define COMBO_AP_MS 600000u
#define SHIFT_MS 300000u        // burn-in shift period
#define CONNECT_TIMEOUT_MS 10000
#define VOLUME_STEP 10
// Text too long for its line (the reflector, a talker's name) scrolls by,
// about 2 characters a second.
#define SCROLL_PX_S 16
#define VIBRATE_MS 150
#define LIST_MAX 1000           // reflectors in one menu list
#define ITEMS_MAX 32            // entries in the other menus
#define ROWS 5
#define PAGE_JUMP 10
#define RECENT_MAX 6
#define NVS_NS "ui_oled"

// esp_lvgl_port lights an OLED pixel where LVGL draws dark: a white screen
// is a dark panel.
#define LIT  lv_color_black()
#define DARK lv_color_white()

typedef enum { AP_NONE, AP_FALLBACK, AP_COMBO } ap_mode_t;
typedef enum { VIEW_HOME, VIEW_MENU, VIEW_INFO, VIEW_VOLUME } view_t;
typedef enum { MENU_MAIN, MENU_BUCKETS, MENU_LIST, MENU_RECENT, MENU_MODULE } menu_kind_t;

typedef enum {
    A_LINK_LAST, A_UNLINK, A_FAVORITES, A_RECENT, A_REFLECTORS, A_VOLUME, A_INFO,
    A_HOTSPOT, A_HOTSPOT_STOP, A_EXIT, A_BUCKET, A_RECENT_ITEM, A_MODULE,
} action_t;

typedef struct {
    char text[24];
    action_t action;
    int arg;
} item_t;

// A reflector to link: designator, address and module.
typedef struct {
    char call[16];
    char host[64];
    uint16_t port;
    char module;
} target_t;

static atomic_bool s_dirty = true;
static atomic_bool s_wake;
static atomic_bool s_lit = true;
static atomic_bool s_connecting;

// Messages from the link task, shown by the input task.
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static char s_notice[24];
static bool s_notice_new;
static target_t s_linked;
static bool s_linked_new;

// LVGL objects; touched only with display_lock() held.
static lv_obj_t *s_home, *s_bar, *s_call, *s_bars[3], *s_battery, *s_where, *s_big, *s_status;
static lv_obj_t *s_page, *s_page_title, *s_lines[4];
static lv_obj_t *s_menu_page, *s_menu_title, *s_rows[ROWS], *s_row_text[ROWS];
static lv_obj_t *s_overlay, *s_overlay_text;

// Input task state.
static oled_saver_t s_saver;
static btn_t s_menu_btn, s_boot, s_pwr;
static pwr_key_t s_pwr_key;
static combo_t s_combo;
static wifi_fallback_t s_fallback;
static ap_mode_t s_ap_mode;
static view_t s_view;
static uint32_t s_combo_at, s_overlay_until, s_info_until, s_menu_at;
static bool s_overlay_on, s_onboarded, s_panel_lit = true;
static m17_status_t s_st;

// The menu being shown, and the way back up.
static menu_kind_t s_kind;
static int s_sel, s_count;
static char s_list_bucket;      // MENU_LIST: the bucket, or SERVER_BUCKET_FAVORITES
static int s_list_sel;          // MENU_LIST selection, for coming back from MENU_MODULE
static int s_main_sel;
static item_t s_items[ITEMS_MAX];
static server_entry_t *s_entries;  // MENU_LIST
static server_entry_t s_pick;      // MENU_MODULE: the reflector picked
static bool s_pick_from_list;      // MENU_MODULE: back goes to MENU_LIST (else MENU_RECENT)

// Recently linked reflectors, newest first, as "CALL M" (also in NVS).
static char s_recent[RECENT_MAX][20];

static uint32_t now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

static void mark_dirty(void)
{
    atomic_store(&s_dirty, true);
}

static void notice(const char *msg)
{
    taskENTER_CRITICAL(&s_mux);
    strlcpy(s_notice, msg, sizeof(s_notice));
    s_notice_new = true;
    taskEXIT_CRITICAL(&s_mux);
    mark_dirty();
}

// ---- recent reflectors -----------------------------------------------------

static void recent_load(void)
{
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READONLY, &h) != ESP_OK) return;
    char buf[RECENT_MAX * 20];
    size_t len = sizeof(buf);
    if (nvs_get_str(h, "recent", buf, &len) == ESP_OK) {
        int n = 0;
        for (char *save, *tok = strtok_r(buf, ",", &save); tok && n < RECENT_MAX; tok = strtok_r(NULL, ",", &save)) {
            strlcpy(s_recent[n++], tok, sizeof(s_recent[0]));
        }
    }
    nvs_close(h);
}

static void recent_push(const char *call, char module)
{
    char entry[20];
    snprintf(entry, sizeof(entry), "%s %c", call, module);
    if (strcmp(s_recent[0], entry) == 0) return;
    int from = RECENT_MAX - 1;
    for (int i = 0; i < RECENT_MAX; i++) {
        if (strcmp(s_recent[i], entry) == 0) {
            from = i;
            break;
        }
    }
    memmove(s_recent[1], s_recent[0], from * sizeof(s_recent[0]));
    strlcpy(s_recent[0], entry, sizeof(s_recent[0]));

    char buf[RECENT_MAX * 20] = "";
    for (int i = 0; i < RECENT_MAX && s_recent[i][0]; i++) {
        if (i) strlcat(buf, ",", sizeof(buf));
        strlcat(buf, s_recent[i], sizeof(buf));
    }
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) != ESP_OK) return;
    if (nvs_set_str(h, "recent", buf) == ESP_OK) nvs_commit(h);
    nvs_close(h);
}

// Splits "CALL M" back up.
static bool recent_split(const char *entry, char *call, size_t size, char *module)
{
    const char *sp = strrchr(entry, ' ');
    if (!sp || !sp[1] || (size_t)(sp - entry) >= size) return false;
    memcpy(call, entry, sp - entry);
    call[sp - entry] = 0;
    *module = sp[1];
    return true;
}

// ---- linking ---------------------------------------------------------------

static void connect_task(void *arg)
{
    target_t t = *(target_t *)arg;
    free(arg);
    char msg[48];
    if (!net_wifi_has_ip()) {
        notice("No Wi-Fi");
        goto out;
    }
    m17_status_t st;
    m17_client_get_status(&st);
    if (st.state != M17_IDLE) m17_client_disconnect();

    esp_err_t err = m17_client_connect(t.call, t.host, t.port, t.module);
    if (err != ESP_OK) {
        notice(err == ESP_ERR_INVALID_ARG ? "Set callsign: web"
               : err == ESP_ERR_NOT_FOUND ? "Host not found"
               : err == ESP_ERR_INVALID_STATE ? "Already linked"
                                              : "Link failed");
        goto out;
    }
    uint32_t start = now_ms();
    do {
        vTaskDelay(pdMS_TO_TICKS(100));
        m17_client_get_status(&st);
        mark_dirty();
    } while (st.state == M17_CONNECTING && now_ms() - start < CONNECT_TIMEOUT_MS);

    if (st.state == M17_CONNECTED) {
        snprintf(msg, sizeof(msg), "%s %c", t.call, t.module);
        notice(msg);
        taskENTER_CRITICAL(&s_mux);
        s_linked = t;
        s_linked_new = true;
        taskEXIT_CRITICAL(&s_mux);
    } else {
        if (st.state == M17_CONNECTING) m17_client_disconnect();
        if (st.state == M17_CONNECTING || !strcmp(st.end_reason, "no answer")) notice("No answer");
        else if (!strcmp(st.end_reason, "refused by the reflector")) notice("Refused");
        else notice(st.end_reason[0] ? st.end_reason : "Link failed");
    }
out:
    atomic_store(&s_connecting, false);
    mark_dirty();
    vTaskDelete(NULL);
}

static void link_to(const server_entry_t *e, char module)
{
    if (atomic_exchange(&s_connecting, true)) {
        notice("Busy linking");
        return;
    }
    target_t *t = calloc(1, sizeof(*t));
    if (!t) {
        atomic_store(&s_connecting, false);
        return;
    }
    strlcpy(t->call, e->call, sizeof(t->call));
    if (e->host[0]) {
        strlcpy(t->host, e->host, sizeof(t->host));
    } else {
        const uint8_t *ip = (const uint8_t *)&e->ip;  // network byte order
        snprintf(t->host, sizeof(t->host), "%u.%u.%u.%u", ip[0], ip[1], ip[2], ip[3]);
    }
    t->port = e->port;
    t->module = module;
    ESP_LOGI(TAG, "linking %s %c (%s)", t->call, module, t->host);
    if (xTaskCreate(connect_task, "ui_link", 6144, t, 5, NULL) != pdPASS) {
        free(t);
        atomic_store(&s_connecting, false);
        notice("No memory");
    }
}

static void link_recent(const char *entry)
{
    char call[16], module;
    server_entry_t e;
    if (!recent_split(entry, call, sizeof(call), &module) || !server_list_find(call, &e) ||
        (!e.host[0] && !e.ip)) {
        notice("Not in the list");
        return;
    }
    link_to(&e, module);
}

// ---- drawing ---------------------------------------------------------------

static lv_obj_t *box(lv_obj_t *parent, int32_t x, int32_t y, int32_t w, int32_t h, lv_color_t bg)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_size(o, w, h);
    lv_obj_set_style_bg_color(o, bg, 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    return o;
}

static lv_obj_t *text(lv_obj_t *parent, const lv_font_t *font, int32_t x, int32_t y, int32_t w,
                      lv_color_t color)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_obj_set_pos(l, x, y);
    // One line high: with a content height LVGL wraps rather than adding dots.
    lv_obj_set_size(l, w, lv_font_get_line_height(font));
    lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, color, 0);
    lv_label_set_text(l, "");
    return l;
}

static void show(lv_obj_t *o, bool on)
{
    if (on) lv_obj_remove_flag(o, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
}

static void build(void)
{
    lv_obj_t *scr = lv_screen_active();
    lv_obj_remove_style_all(scr);
    lv_obj_set_style_bg_color(scr, DARK, 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
    lv_obj_remove_flag(scr, LV_OBJ_FLAG_SCROLLABLE);

    // Home: inverted title bar, the reflector line, the big line, the status line.
    s_home = box(scr, 0, 0, DISPLAY_H_RES, DISPLAY_V_RES, DARK);
    s_bar = box(s_home, 0, 0, DISPLAY_H_RES, 10, LIT);
    // unscii_8 is 8 px a character: 9 for the callsign, 5 for "100%+".
    s_call = text(s_bar, &lv_font_unscii_8, 1, 1, 72, DARK);
    for (int i = 0; i < 3; i++) s_bars[i] = box(s_bar, 76 + i * 3, 7 - 2 * i, 2, 2 + 2 * i, DARK);
    s_battery = text(s_bar, &lv_font_unscii_8, 87, 1, 41, DARK);
    lv_obj_set_style_text_align(s_battery, LV_TEXT_ALIGN_RIGHT, 0);
    s_where = text(s_home, &lv_font_unscii_8, 0, 14, DISPLAY_H_RES, LIT);
    lv_obj_set_style_text_align(s_where, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(s_where, LV_LABEL_LONG_MODE_SCROLL_CIRCULAR);
    lv_obj_set_style_anim_duration(s_where, lv_anim_speed(SCROLL_PX_S), 0);
    s_big = text(s_home, &lv_font_unscii_16, 0, 29, DISPLAY_H_RES, LIT);
    lv_obj_set_style_text_align(s_big, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_anim_duration(s_big, lv_anim_speed(SCROLL_PX_S), 0);
    s_status = text(s_home, &lv_font_unscii_8, 0, 55, DISPLAY_H_RES, LIT);

    // Setup, Info and Volume: a title and four lines.
    s_page = box(scr, 0, 0, DISPLAY_H_RES, DISPLAY_V_RES, DARK);
    s_page_title = text(s_page, &lv_font_unscii_8, 0, 0, DISPLAY_H_RES, LIT);
    for (int i = 0; i < 4; i++) s_lines[i] = text(s_page, &lv_font_unscii_8, 0, 16 + i * 12, DISPLAY_H_RES, LIT);
    // The first line can hold a Wi-Fi name, up to 32 characters.
    lv_label_set_long_mode(s_lines[0], LV_LABEL_LONG_MODE_SCROLL_CIRCULAR);
    lv_obj_set_style_anim_duration(s_lines[0], lv_anim_speed(SCROLL_PX_S), 0);

    // Menus: an inverted title and five rows, the selected one inverted.
    s_menu_page = box(scr, 0, 0, DISPLAY_H_RES, DISPLAY_V_RES, DARK);
    lv_obj_t *title_bar = box(s_menu_page, 0, 0, DISPLAY_H_RES, 10, LIT);
    s_menu_title = text(title_bar, &lv_font_unscii_8, 1, 1, DISPLAY_H_RES - 2, DARK);
    for (int i = 0; i < ROWS; i++) {
        s_rows[i] = box(s_menu_page, 0, 13 + i * 10, DISPLAY_H_RES, 10, DARK);
        s_row_text[i] = text(s_rows[i], &lv_font_unscii_8, 1, 1, DISPLAY_H_RES - 2, LIT);
    }

    // The short overlay for a volume change or a link result.
    s_overlay = box(scr, 4, 20, DISPLAY_H_RES - 8, 24, DARK);
    lv_obj_set_style_border_color(s_overlay, LIT, 0);
    lv_obj_set_style_border_width(s_overlay, 1, 0);
    s_overlay_text = text(s_overlay, &lv_font_unscii_8, 2, 8, DISPLAY_H_RES - 12, LIT);
    lv_obj_set_style_text_align(s_overlay_text, LV_TEXT_ALIGN_CENTER, 0);
    show(s_overlay, false);
    show(s_page, false);
    show(s_menu_page, false);
}

static int wifi_bars(void)
{
    int rssi;
    if (!net_wifi_has_ip() || esp_wifi_sta_get_rssi(&rssi) != ESP_OK) return 0;
    return rssi > -60 ? 3 : rssi > -70 ? 2 : rssi > -80 ? 1 : 0;
}

static void draw_home(const m17_status_t *st, uint32_t now)
{
    // Inverted for the whole of a transmission.
    bool tx = st->ptt;
    lv_color_t fg = tx ? DARK : LIT, bg = tx ? LIT : DARK;
    lv_obj_set_style_bg_color(s_home, bg, 0);
    lv_obj_set_style_text_color(s_where, fg, 0);
    lv_obj_set_style_text_color(s_big, fg, 0);
    lv_obj_set_style_text_color(s_status, fg, 0);

    // Burn-in: the title bar and status line move 1 px every few minutes.
    int32_t shift = (now / SHIFT_MS) & 1;
    lv_obj_set_x(s_bar, shift);
    lv_obj_set_x(s_status, shift);

    lv_label_set_text(s_call, g_settings.callsign[0] ? g_settings.callsign : "no call");
    int bars = wifi_bars();
    for (int i = 0; i < 3; i++) show(s_bars[i], i < bars);
    uint8_t pct;
    char buf[48];
    if (board_battery_percent(&pct) == ESP_OK) {
        snprintf(buf, sizeof(buf), "%u%%%s", pct, board_charging() ? "+" : "");
    } else {
        buf[0] = 0;
    }
    lv_label_set_text(s_battery, buf);

    bool linked = st->state != M17_IDLE;
    if (linked) snprintf(buf, sizeof(buf), "%s %c", st->reflector, st->module);
    else snprintf(buf, sizeof(buf), "not linked");
    lv_label_set_text(s_where, buf);

    // unscii_16 fits 8 characters; anything longer drops to unscii_8 (16).
    if (st->ptt) snprintf(buf, sizeof(buf), "TX");
    else if (st->receiving) snprintf(buf, sizeof(buf), "%s", st->talker[0] ? st->talker : "RX");
    else if (st->state == M17_CONNECTING || atomic_load(&s_connecting)) snprintf(buf, sizeof(buf), "Linking");
    else if (st->state == M17_CONNECTED) snprintf(buf, sizeof(buf), "%s", st->talker[0] ? st->talker : "Linked");
    else snprintf(buf, sizeof(buf), "--");
    const lv_font_t *font = strlen(buf) > 8 ? &lv_font_unscii_8 : &lv_font_unscii_16;
    lv_obj_set_style_text_font(s_big, font, 0);
    lv_obj_set_height(s_big, lv_font_get_line_height(font));
    lv_obj_set_y(s_big, font == &lv_font_unscii_16 ? 29 : 33);
    // LVGL only scrolls when the name does not fit, and keeps its place when
    // the same text is set again on the next redraw.
    bool talker = !st->ptt && st->talker[0] && (st->receiving || st->state == M17_CONNECTED);
    lv_label_long_mode_t mode = talker ? LV_LABEL_LONG_MODE_SCROLL_CIRCULAR : LV_LABEL_LONG_MODE_DOTS;
    if (lv_label_get_long_mode(s_big) != mode) lv_label_set_long_mode(s_big, mode);
    lv_label_set_text(s_big, buf);

    // At most 8 characters before " vol 100", so it fits the 16-character line.
    const char *state;
    if (!net_wifi_has_ip()) state = "No Wi-Fi";
    else if (st->ptt) state = "TX";
    else if (st->receiving) state = "RX";
    else if (st->state == M17_CONNECTED) state = st->talker[0] ? "Last" : "Linked";
    else if (st->state == M17_CONNECTING || atomic_load(&s_connecting)) state = "Linking";
    else state = NULL;
    if (state) {
        snprintf(buf, sizeof(buf), "%s vol %u", state, g_settings.volume);
    } else if (st->end_reason[0] && strcmp(st->end_reason, "local") != 0) {
        snprintf(buf, sizeof(buf), "%s", st->end_reason);
    } else {
        snprintf(buf, sizeof(buf), "MENU: link");
    }
    lv_label_set_text(s_status, buf);
}

static void draw_setup(void)
{
    lv_label_set_text(s_page_title, "Setup");
    if (net_wifi_ap_active()) {
        lv_label_set_text(s_lines[0], net_wifi_ap_ssid());
        lv_label_set_text(s_lines[1], "192.168.4.1");
    } else {
        char ip[16];
        lv_label_set_text(s_lines[0], "Open in browser:");
        lv_label_set_text(s_lines[1], net_wifi_sta_ip(ip, sizeof(ip)) ? ip : "no Wi-Fi yet");
    }
    lv_label_set_text_fmt(s_lines[2], "code %s", web_config_access_code());
    const char *next = !onboard_wifi_done()      ? "next: Wi-Fi"
                       : !onboard_account_done() ? "next: callsign"
                                                 : "change settings";
    lv_label_set_text(s_lines[3], next);
}

static void draw_info(void)
{
    char ip[16];
    lv_label_set_text_fmt(s_page_title, "Info %s", g_settings.callsign);
    lv_label_set_text(s_lines[0], g_settings.wifi_ssid[0] ? g_settings.wifi_ssid : "no Wi-Fi");
    // Just the address: "http://" plus an IP is more than the 16 characters a
    // line holds, and browsers add it themselves.
    if (net_wifi_sta_ip(ip, sizeof(ip))) lv_label_set_text(s_lines[1], ip);
    else lv_label_set_text(s_lines[1], "no IP");
    lv_label_set_text_fmt(s_lines[2], "code %s", web_config_access_code());
    lv_label_set_text_fmt(s_lines[3], "v%s", esp_app_get_description()->version);
}

static void draw_volume(void)
{
    lv_label_set_text(s_page_title, "Volume");
    lv_label_set_text_fmt(s_lines[0], "%u%%", g_settings.volume);
    lv_label_set_text(s_lines[1], "BOOT  quieter");
    lv_label_set_text(s_lines[2], "PWR   louder");
    lv_label_set_text(s_lines[3], "MENU  done");
}

static void menu_row_text(int i, char *buf, size_t size)
{
    if (s_kind == MENU_LIST) {
        const server_entry_t *e = &s_entries[i];
        snprintf(buf, size, "%s%s %s", e->favorite && s_list_bucket != SERVER_BUCKET_FAVORITES ? "*" : "",
                 e->call, e->desc);
    } else {
        strlcpy(buf, s_items[i].text, size);
    }
}

static void draw_menu(void)
{
    static const char *const TITLES[] = {
        [MENU_MAIN] = "Menu", [MENU_BUCKETS] = "Reflectors", [MENU_LIST] = "",
        [MENU_RECENT] = "Recent", [MENU_MODULE] = "",
    };
    char buf[64];
    if (s_kind == MENU_LIST) {
        const char *name = s_list_bucket == SERVER_BUCKET_FAVORITES ? "Favourites"
                           : s_list_bucket == SERVER_BUCKET_M17     ? "M17-"
                           : s_list_bucket == SERVER_BUCKET_URF     ? "URF"
                           : s_list_bucket == SERVER_BUCKET_VEX     ? "VEX"
                                                                    : "Other";
        snprintf(buf, sizeof(buf), "%s %d/%d", name, s_count ? s_sel + 1 : 0, s_count);
    } else if (s_kind == MENU_MODULE) {
        snprintf(buf, sizeof(buf), "%s module", s_pick.call);
    } else {
        strlcpy(buf, TITLES[s_kind], sizeof(buf));
    }
    lv_label_set_text(s_menu_title, buf);

    int top = s_sel - ROWS / 2;
    if (top > s_count - ROWS) top = s_count - ROWS;
    if (top < 0) top = 0;
    for (int r = 0; r < ROWS; r++) {
        int i = top + r;
        bool on = i < s_count;
        show(s_rows[r], on || (r == 0 && s_count == 0));
        if (!on) {
            if (r == 0 && s_count == 0) {
                lv_obj_set_style_bg_color(s_rows[r], DARK, 0);
                lv_obj_set_style_text_color(s_row_text[r], LIT, 0);
                lv_label_set_text(s_row_text[r], s_kind == MENU_LIST ? "(none - web page)" : "(empty)");
            }
            continue;
        }
        bool sel = i == s_sel;
        lv_obj_set_style_bg_color(s_rows[r], sel ? LIT : DARK, 0);
        lv_obj_set_style_text_color(s_row_text[r], sel ? DARK : LIT, 0);
        menu_row_text(i, buf, sizeof(buf));
        lv_label_set_text(s_row_text[r], buf);
    }
}

static void redraw(uint32_t now)
{
    s_onboarded = onboard_complete();
    bool setup = s_view == VIEW_HOME && (!s_onboarded || s_ap_mode != AP_NONE);
    bool page = setup || s_view == VIEW_INFO || s_view == VIEW_VOLUME;
    if (!display_lock()) return;
    if (s_view == VIEW_MENU) draw_menu();
    else if (s_view == VIEW_INFO) draw_info();
    else if (s_view == VIEW_VOLUME) draw_volume();
    else if (setup) draw_setup();
    else draw_home(&s_st, now);
    show(s_menu_page, s_view == VIEW_MENU);
    show(s_page, page);
    show(s_home, s_view == VIEW_HOME && !setup);
    show(s_overlay, s_overlay_on);
    display_unlock();
}

static void overlay(const char *msg, uint32_t now, uint32_t ms)
{
    if (!display_lock()) return;
    lv_label_set_text(s_overlay_text, msg);
    display_unlock();
    s_overlay_on = true;
    s_overlay_until = now + ms;
    mark_dirty();
}

// ---- menus -----------------------------------------------------------------

static void add_item(action_t action, int arg, const char *fmt, ...)
{
    if (s_count >= ITEMS_MAX) return;
    item_t *it = &s_items[s_count++];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(it->text, sizeof(it->text), fmt, ap);
    va_end(ap);
    it->action = action;
    it->arg = arg;
}

static void menu_open(menu_kind_t kind, int sel)
{
    s_kind = kind;
    s_count = 0;
    switch (kind) {
    case MENU_MAIN: {
        m17_status_t st = s_st;
        if (st.state != M17_IDLE) add_item(A_UNLINK, 0, "Unlink %s %c", st.reflector, st.module);
        else if (s_recent[0][0]) add_item(A_LINK_LAST, 0, "Link %s", s_recent[0]);
        add_item(A_FAVORITES, 0, "Favourites");
        add_item(A_RECENT, 0, "Recent");
        add_item(A_REFLECTORS, 0, "All reflectors");
        add_item(A_VOLUME, 0, "Volume %u%%", g_settings.volume);
        add_item(A_INFO, 0, "Info / web page");
        if (s_ap_mode != AP_NONE) add_item(A_HOTSPOT_STOP, 0, "Stop hotspot");
        else if (!net_wifi_ap_active()) add_item(A_HOTSPOT, 0, "Setup hotspot");
        add_item(A_EXIT, 0, "Exit");
        break;
    }
    case MENU_BUCKETS:
        add_item(A_BUCKET, SERVER_BUCKET_M17, "M17-");
        add_item(A_BUCKET, SERVER_BUCKET_URF, "URF");
        add_item(A_BUCKET, SERVER_BUCKET_VEX, "VEX");
        add_item(A_BUCKET, SERVER_BUCKET_OTHER, "Other");
        break;
    case MENU_LIST:
        s_count = s_entries ? (int)server_list_get_bucket(s_list_bucket, s_entries, LIST_MAX) : 0;
        break;
    case MENU_RECENT:
        for (int i = 0; i < RECENT_MAX && s_recent[i][0]; i++) add_item(A_RECENT_ITEM, i, "%s", s_recent[i]);
        break;
    case MENU_MODULE: {
        const char *mods = s_pick.modules[0] ? s_pick.modules : "ABCDEFGHIJKLMNOPQRSTUVWXYZ";
        // Start on the module last used on this reflector, else the first.
        char last = 0;
        for (int i = 0; i < RECENT_MAX && s_recent[i][0] && !last; i++) {
            char call[16], m;
            if (recent_split(s_recent[i], call, sizeof(call), &m) && !strcasecmp(call, s_pick.call)) last = m;
        }
        for (const char *m = mods; *m; m++) {
            if (*m == last) sel = s_count;
            add_item(A_MODULE, *m, "Module %c", *m);
        }
        break;
    }
    }
    s_sel = sel < s_count ? sel : 0;
    if (s_sel < 0) s_sel = 0;
    s_view = VIEW_MENU;
    mark_dirty();
}

static void menu_back(void)
{
    switch (s_kind) {
    case MENU_MAIN: s_view = VIEW_HOME; break;
    case MENU_BUCKETS: menu_open(MENU_MAIN, s_main_sel); break;
    case MENU_RECENT: menu_open(MENU_MAIN, s_main_sel); break;
    case MENU_LIST:
        if (s_list_bucket == SERVER_BUCKET_FAVORITES) menu_open(MENU_MAIN, s_main_sel);
        else menu_open(MENU_BUCKETS, 0);
        break;
    case MENU_MODULE:
        if (s_pick_from_list) menu_open(MENU_LIST, s_list_sel);
        else menu_open(MENU_RECENT, 0);
        break;
    }
    mark_dirty();
}

static void open_list(char bucket)
{
    s_list_bucket = bucket;
    menu_open(MENU_LIST, 0);
}

static void change_volume(int delta, uint32_t now)
{
    int v = g_settings.volume + delta;
    if (v > 100) v = 100;
    if (v < 0) v = 0;
    g_settings.volume = v;
    audio_set_volume(v);
    if (settings_save() != ESP_OK) ESP_LOGW(TAG, "volume not saved");
    char buf[16];
    snprintf(buf, sizeof(buf), "vol %d", v);
    if (s_view == VIEW_HOME) overlay(buf, now, OVERLAY_MS);
    mark_dirty();
}

static void start_hotspot(uint32_t now)
{
    ESP_LOGI(TAG, "starting the setup hotspot");
    if (s_ap_mode != AP_NONE || web_config_hotspot_start() == ESP_OK) {
        s_ap_mode = AP_COMBO;
        s_combo_at = now;
    }
    s_view = VIEW_HOME;
    mark_dirty();
}

static void menu_select(uint32_t now)
{
    if (s_count == 0) return;
    if (s_kind == MENU_LIST) {
        s_pick = s_entries[s_sel];
        s_list_sel = s_sel;
        if (!s_pick.host[0] && !s_pick.ip) {
            overlay("No address", now, NOTICE_MS);
            return;
        }
        s_pick_from_list = true;
        menu_open(MENU_MODULE, 0);
        return;
    }
    const item_t *it = &s_items[s_sel];
    if (s_kind == MENU_MAIN) s_main_sel = s_sel;
    switch (it->action) {
    case A_LINK_LAST:
        s_view = VIEW_HOME;
        link_recent(s_recent[0]);
        break;
    case A_UNLINK:
        m17_client_disconnect();
        s_view = VIEW_HOME;
        overlay("Unlinked", now, OVERLAY_MS);
        break;
    case A_FAVORITES: open_list(SERVER_BUCKET_FAVORITES); break;
    case A_RECENT: menu_open(MENU_RECENT, 0); break;
    case A_REFLECTORS: menu_open(MENU_BUCKETS, 0); break;
    case A_VOLUME: s_view = VIEW_VOLUME; break;
    case A_INFO:
        s_view = VIEW_INFO;
        s_info_until = now + INFO_MS;
        break;
    case A_HOTSPOT: start_hotspot(now); break;
    case A_HOTSPOT_STOP:
        web_config_hotspot_stop();
        s_ap_mode = AP_NONE;
        s_view = VIEW_HOME;
        break;
    case A_EXIT: s_view = VIEW_HOME; break;
    case A_BUCKET: open_list((char)it->arg); break;
    case A_RECENT_ITEM: {
        char call[16], module;
        if (recent_split(s_recent[it->arg], call, sizeof(call), &module) && server_list_find(call, &s_pick)) {
            s_pick_from_list = false;
            menu_open(MENU_MODULE, 0);
        } else {
            overlay("Not in the list", now, NOTICE_MS);
        }
        break;
    }
    case A_MODULE:
        s_view = VIEW_HOME;
        link_to(&s_pick, (char)it->arg);
        break;
    }
    mark_dirty();
}

static void menu_move(int delta)
{
    if (s_count == 0) return;
    int sel = s_sel + delta;
    if (delta == 1 || delta == -1) {
        sel = (sel + s_count) % s_count;  // single steps wrap around
    } else {
        if (sel >= s_count) sel = s_count - 1;
        if (sel < 0) sel = 0;
    }
    s_sel = sel;
    mark_dirty();
}

// ---- actions ---------------------------------------------------------------

static void hotspots(uint32_t now)
{
    bool has_ip = net_wifi_has_ip();
    if (wifi_fallback_poll(&s_fallback, s_onboarded, has_ip, now) && s_ap_mode == AP_NONE) {
        ESP_LOGW(TAG, "no Wi-Fi for a minute: starting the setup hotspot");
        if (web_config_hotspot_start() == ESP_OK) s_ap_mode = AP_FALLBACK;
        mark_dirty();
    }
    if (s_ap_mode == AP_FALLBACK && has_ip) {
        web_config_hotspot_stop();
        s_ap_mode = AP_NONE;
        mark_dirty();
    }
    if (s_ap_mode == AP_COMBO && now - s_combo_at >= COMBO_AP_MS) {
        // Still without Wi-Fi, it carries on as the fallback hotspot.
        if (has_ip || !s_onboarded) {
            web_config_hotspot_stop();
            s_ap_mode = AP_NONE;
        } else {
            s_ap_mode = AP_FALLBACK;
        }
        mark_dirty();
    }
}

static void combo_fired(uint32_t now)
{
    // Before onboarding the setup hotspot is already up, and must stay up.
    if (!s_onboarded) return;
    ESP_LOGI(TAG, "MENU+BOOT");
    start_hotspot(now);
}

static void on_event(btn_event_t ev, char which, uint32_t now)
{
    if (ev == BTN_NONE) return;
    s_menu_at = now;
    mark_dirty();
    switch (s_view) {
    case VIEW_HOME:
        switch (which) {
        case 'M':
            if (ev == BTN_LONG) {
                s_view = VIEW_INFO;
                s_info_until = now + INFO_MS;
            } else {
                menu_open(MENU_MAIN, 0);
            }
            break;
        case 'B':
            if (ev == BTN_LONG) oled_saver_force_off(&s_saver);
            else change_volume(-VOLUME_STEP, now);
            break;
        case 'P':
            if (ev == BTN_SHORT) change_volume(VOLUME_STEP, now);
            break;
        }
        break;
    case VIEW_INFO:
        if (ev == BTN_SHORT) s_view = VIEW_HOME;
        break;
    case VIEW_VOLUME:
        if (which == 'P' && ev == BTN_SHORT) change_volume(VOLUME_STEP, now);
        else if (which == 'B' && ev == BTN_SHORT) change_volume(-VOLUME_STEP, now);
        else if (which == 'M') menu_open(MENU_MAIN, s_main_sel);
        break;
    case VIEW_MENU:
        switch (which) {
        case 'B': menu_move(ev == BTN_LONG ? -PAGE_JUMP : -1); break;
        case 'P': menu_move(ev == BTN_LONG ? PAGE_JUMP : 1); break;
        case 'M':
            if (ev == BTN_LONG) menu_back();
            else menu_select(now);
            break;
        }
        break;
    }
}

// ---- the task --------------------------------------------------------------

static void input_task(void *arg)
{
    uint32_t start = now_ms(), last_tick = start;
    oled_saver_init(&s_saver, start);
    pwr_key_init(&s_pwr_key, gpio_get_level(BOARD_PWR_BUTTON), start);
    unsigned polls = 0;
    bool was_rx = false;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(POLL_MS));
        uint32_t now = now_ms();

        if (polls++ % STATUS_EVERY == 0) {
            m17_status_t prev = s_st;
            m17_client_get_status(&s_st);
            if (s_st.receiving && !was_rx) board_vibrate(VIBRATE_MS);
            was_rx = s_st.receiving;
            if (prev.state != s_st.state || prev.receiving != s_st.receiving || prev.ptt != s_st.ptt ||
                strcmp(prev.talker, s_st.talker) != 0 || strcmp(prev.end_reason, s_st.end_reason) != 0) {
                mark_dirty();
            }
            oled_saver_receiving(&s_saver, s_st.receiving || s_st.ptt, now);
        }
        if (atomic_exchange(&s_wake, false)) {
            // PTT: wake, and back to the home screen to talk.
            oled_saver_button(&s_saver, now);
            if (s_view != VIEW_HOME) {
                s_view = VIEW_HOME;
                mark_dirty();
            }
        }

        char msg[sizeof(s_notice)];
        bool got_notice, got_linked;
        target_t linked;
        taskENTER_CRITICAL(&s_mux);
        got_notice = s_notice_new;
        s_notice_new = false;
        strlcpy(msg, s_notice, sizeof(msg));
        got_linked = s_linked_new;
        s_linked_new = false;
        linked = s_linked;
        taskEXIT_CRITICAL(&s_mux);
        if (got_notice) {
            overlay(msg, now, NOTICE_MS);
            oled_saver_button(&s_saver, now);
        }
        if (got_linked) recent_push(linked.call, linked.module);

        bool menu = gpio_get_level(BOARD_MENU_BUTTON) == 0;
        bool boot = gpio_get_level(BOARD_STRAP_BUTTON) == 0;
        bool pwr = pwr_key_down(&s_pwr_key, gpio_get_level(BOARD_PWR_BUTTON), now);
        bool fresh = (menu && !s_menu_btn.down) || (boot && !s_boot.down) || (pwr && !s_pwr.down);

        bool combo = combo_poll(&s_combo, menu, boot, now);
        btn_event_t ev_m = btn_poll(&s_menu_btn, menu, now);
        btn_event_t ev_b = btn_poll(&s_boot, boot, now);
        btn_event_t ev_p = btn_poll(&s_pwr, pwr, now);

        if (fresh) {
            // A press that finds the screen dark only wakes it.
            if (!s_panel_lit) {
                if (menu) btn_swallow(&s_menu_btn);
                if (boot) btn_swallow(&s_boot);
                if (pwr) btn_swallow(&s_pwr);
            }
            oled_saver_button(&s_saver, now);
        }
        if (combo_engaged(&s_combo)) {
            btn_swallow(&s_menu_btn);
            btn_swallow(&s_boot);
            ev_m = ev_b = BTN_NONE;
        }
        if (combo) combo_fired(now);
        on_event(ev_m, 'M', now);
        on_event(ev_b, 'B', now);
        on_event(ev_p, 'P', now);

        hotspots(now);
        if (s_view == VIEW_INFO && (int32_t)(now - s_info_until) >= 0) {
            s_view = VIEW_HOME;
            mark_dirty();
        }
        if ((s_view == VIEW_MENU || s_view == VIEW_VOLUME) && now - s_menu_at >= MENU_IDLE_MS) {
            s_view = VIEW_HOME;
            mark_dirty();
        }
        if (s_overlay_on && (int32_t)(now - s_overlay_until) >= 0) {
            s_overlay_on = false;
            mark_dirty();
        }

        bool lit = oled_saver_lit(&s_saver, now);
        atomic_store(&s_lit, lit);
        if (lit != s_panel_lit) {
            if (lit) redraw(now);  // a fresh frame before the panel lights
            if (display_lock()) {
                if (lit) lv_refr_now(NULL);
                display_backlight(lit);
                display_unlock();
            }
            if (!lit && s_view != VIEW_HOME) s_view = VIEW_HOME;
            s_panel_lit = lit;
        }

        if (now - last_tick >= TICK_MS) {
            last_tick = now;
            s_onboarded = onboard_complete();  // redraw() skips this while dark
            if (s_view == VIEW_HOME) mark_dirty();
        }
        if (atomic_exchange(&s_dirty, false) && s_panel_lit) redraw(now);
    }
}

static void list_changed(void)
{
    mark_dirty();
}

void ui_start(void)
{
    s_onboarded = onboard_complete();
    s_entries = heap_caps_calloc(LIST_MAX, sizeof(*s_entries), MALLOC_CAP_LARGE);
    if (!s_entries) ESP_LOGW(TAG, "no memory for the reflector list menu");
    recent_load();
    m17_client_get_status(&s_st);
    if (!display_lock()) return;
    build();
    display_unlock();
    redraw(now_ms());
    // The panel stays dark until the first frame is on it.
    if (display_lock()) {
        lv_refr_now(NULL);
        display_backlight(true);
        display_unlock();
    }

    onboard_set_ui_cb(mark_dirty);
    server_list_set_changed_cb(list_changed);
    if (xTaskCreate(input_task, "ui_oled", 4096, NULL, 5, NULL) != pdPASS) {
        ESP_LOGE(TAG, "no memory for the input task");
    }
}

void ui_oled_wake(void)
{
    atomic_store(&s_wake, true);
}

bool ui_saver_active(void)
{
    return !atomic_load(&s_lit);
}

void ui_hw_keyboard_present(void)
{
}

bool ui_text_field_focused(void)
{
    return false;
}

void ui_text_field_key(char c)
{
}
