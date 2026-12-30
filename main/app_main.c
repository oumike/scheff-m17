// M17 reflector client shared by every board target.
// Board-specific display, audio and network code sits behind the common
// module APIs used here.

#include "esp_log.h"
#include "audio.h"
#include "board.h"
#include "console_cmds.h"
#include "display.h"
#include "m17_client.h"
#include "m17_hosts.h"
#include "qrz.h"
#include "net_wifi.h"
#include "ota.h"
#include "ptt.h"
#include "server_list.h"
#include "settings.h"
#include "ui.h"
#include "web_config.h"

static const char *TAG = "main";

void app_main(void)
{
    ESP_ERROR_CHECK(settings_load());
    ESP_ERROR_CHECK(board_init());

    // A dead display must not take the radio down with it: the serial
    // console still works without it.
    esp_err_t disp_err = display_init();
    if (disp_err != ESP_OK) ESP_LOGE(TAG, "display init failed: %s", esp_err_to_name(disp_err));
    if (server_list_init() != ESP_OK) ESP_LOGE(TAG, "reflector list storage unavailable");

    ESP_ERROR_CHECK(audio_init(m17_client_mic_frame));
    audio_set_volume(g_settings.volume);
    audio_set_mic_gain(g_settings.mic_gain);

    ESP_ERROR_CHECK(net_wifi_init());
#if !CONFIG_M17_LINUX
    // On Linux the OS (NetworkManager) brings Wi-Fi up.
    if (g_settings.wifi_ssid[0]) {
        net_wifi_connect(g_settings.wifi_ssid, g_settings.wifi_pass);
    } else {
        ESP_LOGW(TAG, "no Wi-Fi configured: set it up on screen, or use 'wifi <ssid> <password>'");
    }
#endif

    web_config_start();
    ota_start();

    ESP_ERROR_CHECK(m17_client_init());
    ESP_ERROR_CHECK(m17_hosts_start());
    ESP_ERROR_CHECK(qrz_start());
    ptt_button_start();
    if (disp_err == ESP_OK) ui_start();

    if (!g_settings.callsign[0]) ESP_LOGW(TAG, "no callsign configured: use 'set callsign <CALL>'");
    console_start();
}
