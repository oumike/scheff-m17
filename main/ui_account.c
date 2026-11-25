// M17 callsign. Part of onboarding after Wi-Fi, and editable later from
// Home > Account, together with the QRZ login and the SD card backup.

#include <stdio.h>
#include <string.h>
#include "onboard.h"
#include "qrz.h"
#include "settings.h"
#include "ui_internal.h"

static lv_obj_t *s_root, *s_call;
static lv_obj_t *s_qrz_user, *s_qrz_pass, *s_qrz_key, *s_qrz_status;
static lv_timer_t *s_qrz_timer;
static bool s_onboarding;

static void upper_focused(lv_event_t *e)
{
    lv_keyboard_set_mode(lv_event_get_user_data(e), LV_KEYBOARD_MODE_TEXT_UPPER);
}

static void build_fields(lv_obj_t *col, lv_obj_t *kb)
{
    s_call = ui_field(col, "Callsign", "e.g. N0CALL or N0CALL-7", kb);
    lv_textarea_set_max_length(s_call, sizeof(g_settings.callsign) - 1);
    lv_obj_add_event_cb(s_call, upper_focused, LV_EVENT_FOCUSED, kb);

    lv_textarea_set_text(s_call, g_settings.callsign);
}

static lv_obj_t *secret_field(lv_obj_t *col, const char *label, const char *placeholder, lv_obj_t *kb,
                              const char *value, size_t max)
{
    lv_obj_t *ta = ui_field(col, label, placeholder, kb);
    lv_textarea_set_password_mode(ta, true);
    lv_textarea_set_max_length(ta, max - 1);
    lv_textarea_set_text(ta, value);
    return ta;
}

static void build_qrz_fields(lv_obj_t *col, lv_obj_t *kb)
{
    s_qrz_user = ui_field(col, "QRZ username", "Usually your callsign; blank turns lookups off", kb);
    lv_textarea_set_max_length(s_qrz_user, sizeof(g_settings.qrz_user) - 1);
    lv_obj_add_event_cb(s_qrz_user, upper_focused, LV_EVENT_FOCUSED, kb);
    lv_textarea_set_text(s_qrz_user, g_settings.qrz_user);
    s_qrz_pass = secret_field(col, "QRZ password", "For callsign lookups", kb, g_settings.qrz_pass,
                              sizeof(g_settings.qrz_pass));
    s_qrz_key = secret_field(col, "QRZ Logbook API key", "XXXX-XXXX-XXXX-XXXX (optional)", kb, g_settings.qrz_key,
                             sizeof(g_settings.qrz_key));
    lv_obj_add_event_cb(s_qrz_key, upper_focused, LV_EVENT_FOCUSED, kb);
}

static void qrz_status_tick(lv_timer_t *t)
{
    if (!s_qrz_status) return;
    char err[96], text[160];
    qrz_error(err, sizeof(err));
    lv_color_t color = UI_COLOR_MUTED;
    switch (qrz_state()) {
    case QRZ_OFF: snprintf(text, sizeof(text), "Lookups off."); break;
    case QRZ_WAITING: snprintf(text, sizeof(text), "Lookups: waiting for Wi-Fi."); break;
    case QRZ_LOGGING_IN: snprintf(text, sizeof(text), "Lookups: logging in..."); break;
    case QRZ_READY:
        snprintf(text, sizeof(text), LV_SYMBOL_OK " Lookups: logged in as %s.", g_settings.qrz_user);
        color = UI_COLOR_GO_LIT;
        break;
    default:
        snprintf(text, sizeof(text), "Lookups: %s", err[0] ? err : "login failed.");
        color = UI_COLOR_WARN;
        break;
    }
    strlcat(text, qrz_logbook_enabled() ? "\nLogbook: API key set." : "\nLogbook: no API key.", sizeof(text));
    lv_label_set_text(s_qrz_status, text);
    lv_obj_set_style_text_color(s_qrz_status, color, 0);
}

// Validates and applies the form. Returns false (with a message up) if the
// form needs fixing.
static bool apply(void)
{
    const char *err = NULL;
    bool onboarding = s_onboarding;
    esp_err_t e = onboard_save_account(lv_textarea_get_text(s_call), &err);
    if (e == ESP_OK && s_qrz_user) {
        bool changed = strcmp(lv_textarea_get_text(s_qrz_user), g_settings.qrz_user) ||
                       strcmp(lv_textarea_get_text(s_qrz_pass), g_settings.qrz_pass) ||
                       strcmp(lv_textarea_get_text(s_qrz_key), g_settings.qrz_key);
        if (changed) {
            e = onboard_save_qrz(lv_textarea_get_text(s_qrz_user), lv_textarea_get_text(s_qrz_pass),
                                 lv_textarea_get_text(s_qrz_key), &err);
        }
    }
    if (e != ESP_OK) {
        ui_modal_message(err ? err : "Couldn't save.", UI_COLOR_WARN, true, NULL);
        return false;
    }
    // Onboarding moves on by itself (ui.c); an edit just closes.
    if (!onboarding) ui_account_destroy();
    return true;
}

void ui_account_destroy(void)
{
    lv_obj_t *root = s_root;
    s_root = NULL;
    if (!root) return;
    if (s_qrz_timer) lv_timer_delete(s_qrz_timer);
    s_qrz_timer = NULL;
    s_qrz_user = s_qrz_pass = s_qrz_key = s_qrz_status = NULL;
    if (s_onboarding) {
        lv_obj_delete_async(root);  // a screen: deleted once the next one is up
    } else {
        lv_obj_delete(root);  // an overlay on the top layer
    }
}

bool ui_account_is_open(void)
{
    return s_root != NULL;
}

// Saving advances onboarding (ui.c) and closes this form.
static void save_clicked(lv_event_t *e)
{
    apply();
}

static void cancel_clicked(lv_event_t *e)
{
    ui_account_destroy();
}

static void web_clicked(lv_event_t *e)
{
    ui_web_access_show();
}

static void backup_clicked(lv_event_t *e)
{
    ui_backup_save();
}

// A restore replaces what this screen was showing, so it closes after.
static void restore_clicked(lv_event_t *e)
{
    ui_backup_restore(ui_account_destroy);
}

// Two buttons side by side, sharing the width.
static void button_pair(lv_obj_t *col, const char *t0, lv_color_t c0, lv_event_cb_t cb0, const char *t1,
                        lv_color_t c1, lv_event_cb_t cb1)
{
    lv_obj_t *row = lv_obj_create(col);
    lv_obj_set_size(row, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_all(row, 0, 0);
    lv_obj_set_style_pad_column(row, UI_PAD * 4, 0);
    lv_obj_set_style_bg_opa(row, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(row, 0, 0);
    lv_obj_remove_flag(row, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_t *b[2] = {ui_button(row, t0, c0, cb0, NULL), ui_button(row, t1, c1, cb1, NULL)};
    for (int i = 0; i < 2; i++) {
        lv_obj_set_width(b[i], 0);
        lv_obj_set_flex_grow(b[i], 1);
    }
}

static lv_obj_t *spacer(lv_obj_t *col)
{
    lv_obj_t *sp = lv_obj_create(col);
    lv_obj_set_width(sp, LV_PCT(100));
    lv_obj_set_flex_grow(sp, 1);
    lv_obj_set_style_bg_opa(sp, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(sp, 0, 0);
    lv_obj_remove_flag(sp, LV_OBJ_FLAG_CLICKABLE);
    return sp;
}

void ui_account_onboard(void)
{
    lv_obj_t *kb;
    lv_obj_t *col = ui_screen_create(&s_root, &kb);
    s_onboarding = true;

    ui_title(col, "M17 Callsign");
    ui_label(col,
             "Enter your amateur radio callsign. It identifies you on every reflector; add a suffix such as -7 "
             "to tell your devices apart.",
             UI_FONT_SMALL, UI_COLOR_MUTED);
    ui_button(col, "Web access", UI_COLOR_PANEL, web_clicked, NULL);
    build_fields(col, kb);
    spacer(col);
    ui_button(col, "Continue", UI_COLOR_GO, save_clicked, NULL);
    ui_web_hint_update(ui_label(col, "", UI_FONT_SMALL, UI_COLOR_MUTED));
    lv_screen_load(s_root);
}

void ui_account_edit(void)
{
    if (s_root) return;
    lv_obj_t *kb;
    lv_obj_t *col = ui_layout_create(lv_layer_top(), &s_root, &kb);
    s_onboarding = false;

    ui_title(col, "Account");
    ui_button(col, "Web access", UI_COLOR_PANEL, web_clicked, NULL);
    build_fields(col, kb);
    ui_label(col, "The callsign takes effect on the next link to a reflector.", UI_FONT_SMALL, UI_COLOR_MUTED);

    ui_label(col, "QRZ", UI_FONT, UI_COLOR_ACCENT);
    build_qrz_fields(col, kb);
    ui_label(col,
             "The username and password look up who is talking (full details need a QRZ XML Data "
             "subscription). The Logbook API key, from your logbook's settings on qrz.com, lets Chat log "
             "stations you heard.",
             UI_FONT_SMALL, UI_COLOR_MUTED);
    s_qrz_status = ui_label(col, "", UI_FONT_SMALL, UI_COLOR_MUTED);
    qrz_status_tick(NULL);
    s_qrz_timer = lv_timer_create(qrz_status_tick, 1000, NULL);

    ui_label(col, "Backup", UI_FONT, UI_COLOR_ACCENT);
    button_pair(col, LV_SYMBOL_SD_CARD "  Back up", UI_COLOR_ACCENT, backup_clicked, LV_SYMBOL_DOWNLOAD "  Restore",
                UI_COLOR_PANEL, restore_clicked);
    ui_label(col,
             "Wi-Fi, the callsign, QRZ, the reflector list and every setting, to scheff-m17-backup.xml on the "
             "microSD card. Restore reads the newest backup there and replaces them.",
             UI_FONT_SMALL, UI_COLOR_MUTED);
    spacer(col);
    ui_button(col, LV_SYMBOL_SAVE "  Save", UI_COLOR_GO, save_clicked, NULL);
    ui_button(col, "Cancel", UI_COLOR_PANEL, cancel_clicked, NULL);
}
