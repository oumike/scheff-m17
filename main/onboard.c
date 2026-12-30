#include "onboard.h"

#include <ctype.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_system.h"
#include "m17_proto.h"
#include "qrz.h"
#include "settings.h"

static const char *TAG = "onboard";

#define WIFI_RESTART_DELAY_MS 3000

static void (*s_ui_cb)(void);
static void (*s_web_cb)(void);
static bool s_restart_pending;

static void wifi_restart_task(void *arg)
{
    vTaskDelay(pdMS_TO_TICKS(WIFI_RESTART_DELAY_MS));
    esp_restart();
}

static void notify(void)
{
    if (s_ui_cb) s_ui_cb();
    if (s_web_cb) s_web_cb();
}

bool onboard_wifi_done(void)
{
#if CONFIG_M17_LINUX
    // The OS (NetworkManager) owns Wi-Fi; the Wi-Fi screen is only for
    // joining another network from Home.
    return true;
#else
    return g_settings.wifi_ssid[0] != 0;
#endif
}

bool onboard_account_done(void)
{
    return g_settings.callsign[0] != 0;
}

esp_err_t onboard_save_wifi(const char *ssid, const char *pass)
{
    strlcpy(g_settings.wifi_ssid, ssid, sizeof(g_settings.wifi_ssid));
    strlcpy(g_settings.wifi_pass, pass ? pass : "", sizeof(g_settings.wifi_pass));
    esp_err_t err = settings_save();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "could not save Wi-Fi settings: %s", esp_err_to_name(err));
        return err;
    }
    notify();
    if (!s_restart_pending) {
        s_restart_pending = true;
        ESP_LOGI(TAG, "Wi-Fi onboarding complete; restarting in %d ms", WIFI_RESTART_DELAY_MS);
        if (xTaskCreate(wifi_restart_task, "wifi_restart", 2048, NULL, 3, NULL) != pdPASS) esp_restart();
    }
    return ESP_OK;
}

esp_err_t onboard_save_account(const char *call, const char **err)
{
    char up[sizeof(g_settings.callsign)];
    if (strlen(call ? call : "") >= sizeof(up)) {
        if (err) *err = "That callsign is too long (9 characters at most).";
        return ESP_ERR_INVALID_ARG;
    }
    strlcpy(up, call ? call : "", sizeof(up));
    for (char *c = up; *c; c++) *c = toupper((unsigned char)*c);

    if (!up[0]) {
        if (err) *err = "Enter your callsign.";
        return ESP_ERR_INVALID_ARG;
    }
    if (!m17_call_valid(up)) {
        if (err) *err = "Reflectors won't accept that callsign. Use your licensed callsign, e.g. N0CALL or N0CALL-7.";
        return ESP_ERR_INVALID_ARG;
    }

    strlcpy(g_settings.callsign, up, sizeof(g_settings.callsign));
    esp_err_t e = settings_save();
    if (e != ESP_OK) {
        if (err) *err = "Couldn't save the settings.";
        return e;
    }
    notify();
    return ESP_OK;
}

esp_err_t onboard_save_qrz(const char *user, const char *pass, const char *key, const char **err)
{
    char u[sizeof(g_settings.qrz_user)], k[sizeof(g_settings.qrz_key)];
    user = user ? user : "";
    if (strlen(user) >= sizeof(u)) {
        if (err) *err = "That QRZ username is too long.";
        return ESP_ERR_INVALID_ARG;
    }
    if (pass && strlen(pass) >= sizeof(g_settings.qrz_pass)) {
        if (err) *err = "That QRZ password is too long.";
        return ESP_ERR_INVALID_ARG;
    }
    strlcpy(u, user, sizeof(u));
    for (char *c = u; *c; c++) *c = toupper((unsigned char)*c);
    if (key) {
        if (strlen(key) >= sizeof(k)) {
            if (err) *err = "That API key is too long. It looks like XXXX-XXXX-XXXX-XXXX.";
            return ESP_ERR_INVALID_ARG;
        }
        size_t o = 0;
        for (const char *c = key; *c; c++) {
            if (*c == ' ') continue;
            if (!isalnum((unsigned char)*c) && *c != '-') {
                if (err) *err = "An API key has only letters, digits and dashes: XXXX-XXXX-XXXX-XXXX.";
                return ESP_ERR_INVALID_ARG;
            }
            k[o++] = toupper((unsigned char)*c);
        }
        k[o] = 0;
    }

    settings_t previous = g_settings;
    strlcpy(g_settings.qrz_user, u, sizeof(g_settings.qrz_user));
    if (!u[0]) g_settings.qrz_pass[0] = 0;
    else if (pass) strlcpy(g_settings.qrz_pass, pass, sizeof(g_settings.qrz_pass));
    if (key) strlcpy(g_settings.qrz_key, k, sizeof(g_settings.qrz_key));
    esp_err_t e = settings_save();
    if (e != ESP_OK) {
        g_settings = previous;
        if (err) *err = "Couldn't save the settings.";
        return e;
    }
    qrz_settings_changed();
    notify();
    return ESP_OK;
}

void onboard_settings_changed(void)
{
    qrz_settings_changed();
    notify();
}

void onboard_set_ui_cb(void (*cb)(void))
{
    s_ui_cb = cb;
}

void onboard_set_web_cb(void (*cb)(void))
{
    s_web_cb = cb;
}
