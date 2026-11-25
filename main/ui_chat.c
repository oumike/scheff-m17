// Linking to a reflector module, and the Chat screen while linked: who is
// talking, who has been heard, a large hold-to-talk button (green: free to
// talk, red: someone else is talking) and Leave.

#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/inet.h"
#include "audio.h"
#include "display.h"
#include "m17_client.h"
#include "net_wifi.h"
#include "qrz.h"
#include "settings.h"
#include "ui_internal.h"

#if UI_HW_KEYBOARD
#define TALK_LABEL LV_SYMBOL_AUDIO "  HOLD SPACE TO TALK"
#define TX_LABEL LV_SYMBOL_AUDIO "  TRANSMITTING"
#define BUSY_LABEL LV_SYMBOL_VOLUME_MAX "  BUSY"
#else
#define TALK_LABEL LV_SYMBOL_AUDIO "  HOLD TO TALK"
#define TX_LABEL LV_SYMBOL_AUDIO "  TRANSMITTING\nrelease to listen"
#define BUSY_LABEL LV_SYMBOL_VOLUME_MAX "  BUSY\nsomeone else is talking"
#endif

#define CONNECT_TIMEOUT_MS 10000

static server_entry_t s_target;
static char s_module;
static bool s_connecting;

static lv_obj_t *s_scr, *s_title, *s_name, *s_talker, *s_talker_info, *s_heard, *s_volume_value, *s_talk,
    *s_talk_label;
static char s_heard_cache[768], s_talker_cache[48], s_talker_info_cache[96];
static char s_link_name[24];
static bool s_disconnected;

static void chat_show(void);

// ---- linking ---------------------------------------------------------------

static void connect_fail(const char *msg)
{
    display_lock();
    ui_modal_message(msg, UI_COLOR_STOP, true, NULL);
    s_connecting = false;
    display_unlock();
}

static void connected_continue(void)
{
    s_connecting = false;
    ui_chat_update();
}

static void connect_worker(void *arg)
{
    char err[160];
    if (!net_wifi_has_ip()) {
        connect_fail("Not connected to Wi-Fi.");
        return;
    }
    const char *host = s_target.host;
    char ip[16];
    if (!host[0] && s_target.ip) host = inet_ntoa_r(*(struct in_addr *)&s_target.ip, ip, sizeof(ip));
    esp_err_t e = m17_client_connect(s_target.call, host, s_target.port, s_module);
    if (e != ESP_OK) {
        if (e == ESP_ERR_INVALID_STATE) {
            connect_fail("Already linked. Leave first.");
        } else if (e == ESP_ERR_NOT_FOUND) {
            snprintf(err, sizeof(err), "Couldn't look up\n%s", host);
            connect_fail(err);
        } else if (e == ESP_ERR_INVALID_ARG) {
            connect_fail("Set a valid callsign first:\nHome > Account.");
        } else {
            connect_fail("Couldn't start the link.");
        }
        return;
    }

    m17_status_t st;
    TickType_t deadline = xTaskGetTickCount() + pdMS_TO_TICKS(CONNECT_TIMEOUT_MS);
    do {
        vTaskDelay(pdMS_TO_TICKS(100));
        m17_client_get_status(&st);
    } while (st.state == M17_CONNECTING && (int32_t)(deadline - xTaskGetTickCount()) > 0);

    if (st.state == M17_CONNECTED) {
        char msg[64];
        snprintf(msg, sizeof(msg), LV_SYMBOL_OK "  Linked!\n%s %c", s_target.call, s_module);
        display_lock();
        ui_modal_message(msg, UI_COLOR_GO_LIT, false, NULL);
        ui_modal_close_after(1000, connected_continue);
        display_unlock();
    } else {
        if (st.state == M17_CONNECTING) m17_client_disconnect();
        if (!strcmp(st.end_reason, "no answer") || st.state == M17_CONNECTING) {
            snprintf(err, sizeof(err), "%s didn't answer.\n\nIt may be down, or blocking this network.",
                     s_target.call);
        } else if (!strcmp(st.end_reason, "refused by the reflector")) {
            snprintf(err, sizeof(err), "%s refused the link to module %c.\n\nThe module may not exist, or "
                     "your callsign isn't allowed.", s_target.call, s_module);
        } else {
            snprintf(err, sizeof(err), "Link to %s ended:\n%s", s_target.call, st.end_reason);
        }
        connect_fail(err);
    }
}

static char s_modules[27];
static const char *s_module_items[26];
static char s_module_text[26][2];

static void module_picked(int index)
{
    if (s_connecting || index < 0 || index >= (int)strlen(s_modules)) return;
    s_connecting = true;
    s_module = s_modules[index];
    char msg[64];
    snprintf(msg, sizeof(msg), "Linking to\n%s %c...", s_target.call, s_module);
    ui_modal_busy(msg);
    if (!ui_run_async("m17_link", connect_worker, NULL)) {
        connect_fail("Couldn't start the link.\nTry again.");
    }
}

void ui_chat_connect(const server_entry_t *entry)
{
    if (s_connecting) return;
    s_target = *entry;
    strlcpy(s_modules, entry->modules[0] ? entry->modules : "ABCDEFGHIJKLMNOPQRSTUVWXYZ", sizeof(s_modules));
    size_t n = strlen(s_modules);
    for (size_t i = 0; i < n; i++) {
        s_module_text[i][0] = s_modules[i];
        s_module_text[i][1] = 0;
        s_module_items[i] = s_module_text[i];
    }
    if (n == 1) {
        module_picked(0);
        return;
    }
    char title[40];
    snprintf(title, sizeof(title), "%s module", entry->call);
    ui_modal_grid(title, entry->desc, s_module_items, n, module_picked);
}

// ---- chat screen -----------------------------------------------------------

static void chat_close(void)
{
    ui_home_show();
    if (s_scr) lv_obj_delete_async(s_scr);
    s_scr = NULL;
    s_title = s_name = s_talker = s_talker_info = s_heard = s_volume_value = s_talk = s_talk_label = NULL;
}

static void leave_clicked(lv_event_t *e)
{
    m17_client_disconnect();
    chat_close();
}

static void talk_event(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_PRESSED) {
        m17_status_t st;
        m17_client_get_status(&st);
        // Half duplex: don't key up over someone else.
        if (st.state == M17_CONNECTED && !st.receiving) m17_client_set_ptt(true);
    } else if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) {
        m17_client_set_ptt(false);
    }
}

static void set_talk(lv_color_t color, const char *text)
{
    lv_obj_set_style_bg_color(s_talk, color, 0);
    lv_obj_set_style_bg_color(s_talk, color, LV_STATE_PRESSED);
    lv_label_set_text(s_talk_label, text);
}

static void volume_event(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_VALUE_CHANGED) {
        int volume = lv_slider_get_value(lv_event_get_target(e));
        g_settings.volume = volume;
        audio_set_volume(volume);
        lv_label_set_text_fmt(s_volume_value, "%d%%", volume);
    }
    if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST ||
        (UI_HW_KEYBOARD && code == LV_EVENT_VALUE_CHANGED)) {
        if (settings_save() != ESP_OK) {
            ui_modal_message("Couldn't save the volume setting.", UI_COLOR_STOP, true, NULL);
        }
    }
}

static void fmt_ago(char *out, size_t size, uint32_t s)
{
    if (s < 60) snprintf(out, size, "%lus ago", (unsigned long)s);
    else if (s < 3600) snprintf(out, size, "%lum ago", (unsigned long)(s / 60));
    else snprintf(out, size, "%luh ago", (unsigned long)(s / 3600));
}

void ui_chat_describe(char *out, size_t size, lv_color_t *color)
{
    m17_status_t st;
    m17_client_get_status(&st);
    if (st.state == M17_CONNECTED && st.receiving) {
        snprintf(out, size, LV_SYMBOL_VOLUME_MAX " %s is talking", st.talker[0] ? st.talker : "Someone");
        *color = UI_COLOR_STOP;
    } else if (st.state == M17_CONNECTED && st.ptt) {
        snprintf(out, size, LV_SYMBOL_AUDIO " Transmitting on %s %c", st.reflector, st.module);
        *color = UI_COLOR_GO_LIT;
    } else if (st.state == M17_CONNECTED) {
        snprintf(out, size, "%s %c", st.reflector, st.module);
        *color = UI_COLOR_ACCENT;
    } else if (st.state == M17_CONNECTING) {
        snprintf(out, size, "Linking to %s %c...", st.reflector, st.module);
        *color = UI_COLOR_MUTED;
    } else {
        snprintf(out, size, "%s", g_settings.callsign[0] ? g_settings.callsign : "M17");
        *color = UI_COLOR_MUTED;
    }
}

void ui_chat_update(void)
{
    if (!s_scr && (s_connecting || !ui_home_is_active() || ui_account_is_open() || ui_modal_is_open())) return;

    m17_status_t st;
    m17_client_get_status(&st);
    if (!s_scr) {
        if (st.state != M17_CONNECTED) return;
        chat_show();
    }
    if (s_disconnected) return;

    if (st.state != M17_CONNECTED) {
        s_disconnected = true;
        char msg[96];
        snprintf(msg, sizeof(msg), "Unlinked from %s\n(%s)", s_link_name,
                 st.end_reason[0] ? st.end_reason : "link lost");
        ui_modal_message(msg, UI_COLOR_WARN, true, chat_close);
        return;
    }

    if (st.ptt) {
        set_talk(UI_COLOR_GO_LIT, TX_LABEL);
    } else if (st.receiving) {
        set_talk(UI_COLOR_STOP, BUSY_LABEL);
    } else {
        set_talk(UI_COLOR_GO, TALK_LABEL);
    }

    char name[sizeof(s_link_name)];
    snprintf(name, sizeof(name), "%s %c", st.reflector, st.module);
    if (strcmp(name, s_link_name)) {
        strlcpy(s_link_name, name, sizeof(s_link_name));
        lv_label_set_text(s_title, name);
        lv_label_set_text(s_name, !strcasecmp(st.reflector, s_target.call) ? s_target.desc : "");
    }

    char talker[sizeof(s_talker_cache)];
    lv_color_t talker_color = UI_COLOR_MUTED;
    if (st.ptt) {
        snprintf(talker, sizeof(talker), "%s", g_settings.callsign);
        talker_color = UI_COLOR_GO_LIT;
    } else if (st.receiving) {
        snprintf(talker, sizeof(talker), "%s", st.talker[0] ? st.talker : "?");
        talker_color = lv_color_white();
    } else {
        snprintf(talker, sizeof(talker), "Listening");
    }
    if (strcmp(talker, s_talker_cache)) {
        strlcpy(s_talker_cache, talker, sizeof(s_talker_cache));
        lv_label_set_text(s_talker, talker);
        lv_obj_set_style_text_color(s_talker, talker_color, 0);
    }

    // Who that is, from QRZ (looked up in the background).
    char info_text[sizeof(s_talker_info_cache)] = "";
    qrz_info_t info;
    if ((st.receiving || st.ptt) && qrz_lookup(st.ptt ? g_settings.callsign : st.talker, &info)) {
        snprintf(info_text, sizeof(info_text), "%s%s%s", info.name, info.name[0] && info.location[0] ? "\n" : "",
                 info.location);
    }
    if (strcmp(info_text, s_talker_info_cache)) {
        strlcpy(s_talker_info_cache, info_text, sizeof(s_talker_info_cache));
        lv_label_set_text(s_talker_info, info_text);
    }

    m17_heard_t heard[M17_HEARD_MAX];
    size_t n = m17_client_get_heard(heard, M17_HEARD_MAX);
    char text[sizeof(s_heard_cache)];
    size_t o = snprintf(text, sizeof(text), n ? "Heard" : "Nobody heard yet");
    for (size_t i = 0; i < n && o < sizeof(text); i++) {
        char ago[16];
        if (heard[i].active) strlcpy(ago, "now", sizeof(ago));
        else fmt_ago(ago, sizeof(ago), heard[i].seconds_ago);
        qrz_info_t who;
        bool known = qrz_lookup(heard[i].call, &who);
        o += snprintf(text + o, sizeof(text) - o, "\n%s%-9s  %s, %lus%s%s", heard[i].active ? LV_SYMBOL_VOLUME_MAX " " : "",
                      heard[i].call, ago, (unsigned long)heard[i].duration_s, known && who.name[0] ? "  -  " : "",
                      known ? who.name : "");
    }
    if (strcmp(text, s_heard_cache)) {
        strlcpy(s_heard_cache, text, sizeof(s_heard_cache));
        lv_label_set_text(s_heard, text);
    }
}

// ---- logging a QSO to QRZ --------------------------------------------------

static m17_heard_t s_log_heard[M17_HEARD_MAX];
static char s_log_text[M17_HEARD_MAX][64];
static const char *s_log_items[M17_HEARD_MAX];
static char s_log_reflector[16];
static char s_log_module;
static time_t s_log_now;

static void logged(bool ok, const char *msg)
{
    if (!display_lock()) return;
    ui_modal_message(msg, ok ? UI_COLOR_GO_LIT : UI_COLOR_STOP, true, NULL);
    display_unlock();
}

static void log_picked(int index)
{
    if (index < 0 || index >= M17_HEARD_MAX) return;
    const m17_heard_t *h = &s_log_heard[index];
    qrz_qso_t q = {.module = s_log_module};
    strlcpy(q.call, h->call, sizeof(q.call));
    strlcpy(q.reflector, s_log_reflector, sizeof(q.reflector));
    q.start = s_log_now - (time_t)h->seconds_ago - (time_t)h->duration_s;
    qrz_info_t info;
    if (qrz_lookup(h->call, &info)) strlcpy(q.name, info.name, sizeof(q.name));
    char msg[48];
    snprintf(msg, sizeof(msg), "Logging %s to QRZ...", h->call);
    ui_modal_busy(msg);
    if (qrz_log_qso(&q, logged) != ESP_OK) ui_modal_message("Couldn't queue the QSO. Try again.", UI_COLOR_STOP, true, NULL);
}

static void log_clicked(lv_event_t *e)
{
    m17_status_t st;
    m17_client_get_status(&st);
    size_t n = m17_client_get_heard(s_log_heard, M17_HEARD_MAX);
    if (!n) {
        ui_modal_message("Nobody heard yet.\nLog a station after you hear it.", UI_COLOR_WARN, true, NULL);
        return;
    }
    s_log_now = time(NULL);
    strlcpy(s_log_reflector, st.reflector, sizeof(s_log_reflector));
    s_log_module = st.module;
    lv_color_t colors[M17_HEARD_MAX];
    for (size_t i = 0; i < n; i++) {
        qrz_info_t info;
        bool known = qrz_lookup(s_log_heard[i].call, &info);
        snprintf(s_log_text[i], sizeof(s_log_text[i]), "%s%s%s", s_log_heard[i].call, known ? "  " : "",
                 known ? info.name : "");
        s_log_items[i] = s_log_text[i];
        colors[i] = UI_COLOR_ACCENT;
    }
    ui_modal_menu("Log which station?", s_log_items, colors, n, log_picked);
}

static void chat_show(void)
{
    if (s_scr) return;
    s_disconnected = false;
    s_heard_cache[0] = s_talker_cache[0] = s_talker_info_cache[0] = s_link_name[0] = 0;

    lv_obj_t *col = ui_screen_create(&s_scr, NULL);
    if (!UI_COMPACT) lv_obj_remove_flag(col, LV_OBJ_FLAG_SCROLLABLE);

    s_title = ui_title(col, "");
    lv_obj_set_style_text_color(s_title, UI_COLOR_ACCENT, 0);
    s_name = ui_label(col, "", UI_FONT_SMALL, UI_COLOR_MUTED);
    s_talker = ui_label(col, "Listening", UI_FONT_TITLE, UI_COLOR_MUTED);
    lv_obj_set_style_text_align(s_talker, LV_TEXT_ALIGN_CENTER, 0);
    s_talker_info = ui_label(col, "", UI_FONT_SMALL, UI_COLOR_MUTED);
    lv_obj_set_style_text_align(s_talker_info, LV_TEXT_ALIGN_CENTER, 0);

    // Stations heard on the module, most recent first.
    lv_obj_t *box = lv_obj_create(col);
    lv_obj_set_width(box, LV_PCT(100));
    if (UI_COMPACT) lv_obj_set_height(box, UI_COMPACT_INFO_H);
    else lv_obj_set_flex_grow(box, 1);
    lv_obj_set_style_bg_color(box, UI_COLOR_PANEL, 0);
    lv_obj_set_style_border_width(box, 0, 0);
    lv_obj_set_style_radius(box, UI_RADIUS, 0);
    lv_obj_set_style_pad_all(box, UI_PAD, 0);
    s_heard = ui_label(box, "Nobody heard yet", UI_FONT_SMALL, UI_COLOR_MUTED);

    lv_obj_t *volume_row = lv_obj_create(col);
    lv_obj_set_size(volume_row, LV_PCT(100), UI_FIELD_H);
    lv_obj_set_flex_flow(volume_row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(volume_row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_bg_opa(volume_row, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(volume_row, 0, 0);
    lv_obj_set_style_pad_all(volume_row, 0, 0);
    lv_obj_set_style_pad_column(volume_row, UI_GAP, 0);
    lv_obj_remove_flag(volume_row, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_t *volume_icon = lv_label_create(volume_row);
    lv_label_set_text(volume_icon, LV_SYMBOL_VOLUME_MAX);
    lv_obj_set_style_text_font(volume_icon, UI_FONT, 0);
    lv_obj_set_style_text_color(volume_icon, UI_COLOR_MUTED, 0);
    lv_obj_t *volume = lv_slider_create(volume_row);
    lv_slider_set_range(volume, 0, 100);
    lv_slider_set_value(volume, g_settings.volume, LV_ANIM_OFF);
    lv_obj_set_height(volume, UI_SLIDER_H);
    lv_obj_set_flex_grow(volume, 1);
    lv_obj_add_event_cb(volume, volume_event, LV_EVENT_ALL, NULL);
    s_volume_value = lv_label_create(volume_row);
    lv_label_set_text_fmt(s_volume_value, "%u%%", g_settings.volume);
    lv_obj_set_width(s_volume_value, UI_VOLUME_VALUE_W);
    lv_obj_set_style_text_font(s_volume_value, UI_FONT_SMALL, 0);
    lv_obj_set_style_text_color(s_volume_value, UI_COLOR_MUTED, 0);
    lv_obj_set_style_text_align(s_volume_value, LV_TEXT_ALIGN_RIGHT, 0);

    s_talk = lv_button_create(col);
    lv_obj_set_size(s_talk, LV_PCT(100), UI_CHAT_TALK_H);
    lv_obj_set_style_radius(s_talk, UI_RADIUS * 3, 0);
    lv_obj_add_event_cb(s_talk, talk_event, LV_EVENT_ALL, NULL);
    s_talk_label = lv_label_create(s_talk);
    lv_obj_set_style_text_font(s_talk_label, UI_FONT_TITLE, 0);
    lv_obj_set_style_text_align(s_talk_label, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_center(s_talk_label);
    set_talk(UI_COLOR_GO, TALK_LABEL);

    if (qrz_logbook_enabled()) ui_button(col, LV_SYMBOL_FILE "  Log QSO to QRZ", UI_COLOR_PANEL, log_clicked, NULL);
    ui_button(col, LV_SYMBOL_CLOSE "  Leave", UI_COLOR_PANEL, leave_clicked, NULL);

    lv_screen_load(s_scr);
}
