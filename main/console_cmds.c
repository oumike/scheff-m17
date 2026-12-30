#include "console_cmds.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include "esp_console.h"
#include "esp_heap_caps.h"
#include "lwip/inet.h"
#include "audio.h"
#include "board.h"
#include "m17_client.h"
#include "m17_hosts.h"
#include "net_wifi.h"
#include "onboard.h"
#include "qrz.h"
#include "server_list.h"
#include "settings.h"
#if CONFIG_M17_USB_AUDIO
#include "usb_audio.h"
#endif

// Join argv[from..] with spaces.
static void join(char *out, size_t len, int argc, char **argv, int from)
{
    out[0] = 0;
    for (int i = from; i < argc; i++) {
        if (i > from) strlcat(out, " ", len);
        strlcat(out, argv[i], len);
    }
}

static int on_off(const char *s, bool cur)
{
    if (!s) return !cur;
    return !strcasecmp(s, "on") || !strcmp(s, "1");
}

static int cmd_status(int argc, char **argv)
{
    static const char *states[] = {"idle", "linking", "linked"};
    static const char *hosts[] = {"waiting for network", "downloading", "loaded", "download failed, retrying"};
    m17_status_t st;
    m17_client_get_status(&st);
    net_wifi_print_status();
    printf("Callsign: %s\n", g_settings.callsign[0] ? g_settings.callsign : "(none)");
    printf("Reflectors: %u known, hostfile %s\n", (unsigned)server_list_count(), hosts[m17_hosts_state()]);
    printf("Link: %s", states[st.state]);
    if (st.state != M17_IDLE) {
        printf(" %s %c  %s  rx %lu / tx %lu frames", st.reflector, st.module,
               st.ptt ? "TX" : st.receiving ? "RX" : "--", (unsigned long)st.rx_frames, (unsigned long)st.tx_frames);
        if (st.receiving) printf("  talker %s", st.talker);
    } else if (st.end_reason[0]) {
        printf(" (last: %s)", st.end_reason);
    }
    printf("\n");
#if CONFIG_M17_USB_AUDIO
    printf("USB headset: mic %s, earphones %s\n", usb_audio_mic_ready() ? "in use" : "none",
           usb_audio_speaker_ready() ? "in use" : "none");
#endif
#if !CONFIG_M17_LINUX
    printf("Memory: internal %u KB free (largest %u KB), DMA %u KB, PSRAM %u KB\n",
           (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024),
           (unsigned)(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL) / 1024),
           (unsigned)(heap_caps_get_free_size(MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL) / 1024),
           (unsigned)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024));
#endif
    return 0;
}

static int cmd_set(int argc, char **argv)
{
    if (argc < 2) {
        settings_print();
        return 0;
    }
    char value[128];
    join(value, sizeof(value), argc, argv, 2);
    if (!strcmp(argv[1], "callsign")) {
        const char *err = NULL;
        if (onboard_save_account(value, &err) != ESP_OK) {
            printf("%s\n", err ? err : "Invalid value");
            return 1;
        }
        return 0;
    }
    esp_err_t err = settings_set(argv[1], value);
    if (err == ESP_ERR_NOT_FOUND) {
        printf("Unknown key '%s'. Keys:\n", argv[1]);
        settings_print();
        return 1;
    }
    if (err != ESP_OK) {
        printf("Invalid value\n");
        return 1;
    }
    settings_save();
    if (!strcmp(argv[1], "volume")) audio_set_volume(g_settings.volume);
    if (!strcmp(argv[1], "mic_gain")) audio_set_mic_gain(g_settings.mic_gain);
    if (!strncmp(argv[1], "wifi_", 5)) printf("Saved. Run 'wifi' to reconnect.\n");
    if (!strncmp(argv[1], "qrz_", 4)) qrz_settings_changed();
    return 0;
}

static int cmd_wifi(int argc, char **argv)
{
    if (argc >= 2) {
        strlcpy(g_settings.wifi_ssid, argv[1], sizeof(g_settings.wifi_ssid));
        strlcpy(g_settings.wifi_pass, argc >= 3 ? argv[2] : "", sizeof(g_settings.wifi_pass));
        settings_save();
    }
    if (!g_settings.wifi_ssid[0]) {
        net_wifi_print_status();
        printf("Usage: wifi <ssid> [password]\n");
        return 1;
    }
    return net_wifi_connect(g_settings.wifi_ssid, g_settings.wifi_pass) == ESP_OK ? 0 : 1;
}

static int cmd_refresh(int argc, char **argv)
{
    m17_hosts_refresh();
    printf("Downloading the reflector list...\n");
    return 0;
}

static int cmd_list(int argc, char **argv)
{
    enum { MAX = 400 };
    server_entry_t *list = malloc(MAX * sizeof(*list));
    if (!list) return 1;
    size_t n = argc >= 2 ? server_list_search(argv[1], list, MAX) : 0;
    if (argc < 2) {
        const char buckets[] = {SERVER_BUCKET_M17, SERVER_BUCKET_URF, SERVER_BUCKET_VEX, SERVER_BUCKET_OTHER};
        for (size_t b = 0; b < sizeof(buckets) && n < MAX; b++) n += server_list_get_bucket(buckets[b], list + n, MAX - n);
    }
    for (size_t i = 0; i < n; i++) {
        printf("%c %-10s %-26.26s %s:%u [%s]\n", list[i].favorite ? '*' : ' ', list[i].call, list[i].desc,
               list[i].host, (unsigned)list[i].port, list[i].modules[0] ? list[i].modules : "?");
    }
    printf("%u reflectors\n", (unsigned)n);
    free(list);
    return 0;
}

static int cmd_connect(int argc, char **argv)
{
    if (argc < 3 || strlen(argv[2]) != 1) {
        printf("Usage: connect <designator | host[:port]> <module>   e.g. connect M17-M17 A\n");
        return 1;
    }
    server_entry_t e;
    if (server_list_find(argv[1], &e)) {
        if (e.modules[0] && !strchr(e.modules, toupper((unsigned char)argv[2][0]))) {
            printf("%s lists modules %s; trying %c anyway\n", e.call, e.modules, toupper((unsigned char)argv[2][0]));
        }
        const char *host = e.host;
        char ip[16];
        if (!host[0] && e.ip) host = inet_ntoa_r(*(struct in_addr *)&e.ip, ip, sizeof(ip));
        return m17_client_connect(e.call, host, e.port, argv[2][0]) == ESP_OK ? 0 : 1;
    }
    char host[64];
    strlcpy(host, argv[1], sizeof(host));
    uint16_t port = 0;
    char *colon = strrchr(host, ':');
    if (colon) {
        *colon = 0;
        port = atoi(colon + 1);
    }
    return m17_client_connect(NULL, host, port, argv[2][0]) == ESP_OK ? 0 : 1;
}

static int cmd_disconnect(int argc, char **argv)
{
    m17_client_disconnect();
    return 0;
}

static int cmd_ptt(int argc, char **argv)
{
    m17_client_set_ptt(on_off(argc >= 2 ? argv[1] : NULL, m17_client_ptt()));
    return 0;
}

static int cmd_heard(int argc, char **argv)
{
    m17_heard_t heard[M17_HEARD_MAX];
    size_t n = m17_client_get_heard(heard, M17_HEARD_MAX);
    for (size_t i = 0; i < n; i++) {
        printf("  %-10s %s%lus ago, %lus\n", heard[i].call, heard[i].active ? "talking, " : "",
               (unsigned long)heard[i].seconds_ago, (unsigned long)heard[i].duration_s);
    }
    if (!n) printf("Nobody heard yet\n");
    return 0;
}

static void qrz_logged(bool ok, const char *msg)
{
    printf("%s\n", msg);
}

static int cmd_qrz(int argc, char **argv)
{
    static const char *const STATES[] = {"off (no username)", "waiting for Wi-Fi", "logging in", "logged in",
                                         "login failed"};
    if (argc >= 3 && !strcmp(argv[1], "log")) {
        m17_status_t st;
        m17_client_get_status(&st);
        qrz_qso_t q = {.start = time(NULL), .module = st.module};
        strlcpy(q.call, argv[2], sizeof(q.call));
        strlcpy(q.reflector, st.reflector, sizeof(q.reflector));
        qrz_info_t info;
        if (qrz_lookup(q.call, &info)) strlcpy(q.name, info.name, sizeof(q.name));
        esp_err_t err = qrz_log_qso(&q, qrz_logged);
        if (err == ESP_ERR_INVALID_STATE) printf("Set a Logbook API key first: set qrz_key <key>\n");
        else if (err != ESP_OK) printf("Busy, try again\n");
        return err == ESP_OK ? 0 : 1;
    }
    if (argc >= 2) {
        qrz_info_t info;
        if (qrz_lookup(argv[1], &info)) {
            printf("%s: %s, %s\n", info.call, info.name, info.location);
        } else {
            printf("Not known yet%s\n", qrz_state() == QRZ_READY ? "; looking it up, run again in a moment" : "");
        }
        return 0;
    }
    char err[96];
    qrz_error(err, sizeof(err));
    printf("Lookups: %s%s%s\n", STATES[qrz_state()], err[0] ? ": " : "", err);
    printf("Logbook: %s\n", qrz_logbook_enabled() ? "API key set" : "no API key");
    return 0;
}

static int cmd_loopback(int argc, char **argv)
{
    bool on = on_off(argc >= 2 ? argv[1] : NULL, audio_loopback());
    audio_set_loopback(on);
    printf("Mic->speaker loopback %s\n", on ? "on (keep the volume low to avoid howl)" : "off");
    return 0;
}

static void reg(const char *cmd, const char *help, const char *hint, esp_console_cmd_func_t fn)
{
    const esp_console_cmd_t c = {.command = cmd, .help = help, .hint = hint, .func = fn};
    ESP_ERROR_CHECK(esp_console_cmd_register(&c));
}

void console_start(void)
{
    esp_console_repl_t *repl = NULL;
    esp_console_repl_config_t rc = ESP_CONSOLE_REPL_CONFIG_DEFAULT();
    rc.prompt = "m17>";
    rc.max_cmdline_length = 256;

#if CONFIG_ESP_CONSOLE_UART_DEFAULT || CONFIG_ESP_CONSOLE_UART_CUSTOM
    esp_console_dev_uart_config_t hw = ESP_CONSOLE_DEV_UART_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_console_new_repl_uart(&hw, &rc, &repl));
#elif CONFIG_ESP_CONSOLE_USB_CDC
    esp_console_dev_usb_cdc_config_t hw = ESP_CONSOLE_DEV_CDC_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_console_new_repl_usb_cdc(&hw, &rc, &repl));
#elif CONFIG_M17_LINUX
    // stdin when run from a terminal; nothing under the launcher.
    ESP_ERROR_CHECK(esp_console_new_repl_stdio(&rc, &repl));
#elif CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG
    esp_console_dev_usb_serial_jtag_config_t hw = ESP_CONSOLE_DEV_USB_SERIAL_JTAG_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_console_new_repl_usb_serial_jtag(&hw, &rc, &repl));
#else
    printf("No console transport configured\n");
    return;
#endif

    esp_console_register_help_command();
    reg("status", "Show Wi-Fi, reflector list and link status", NULL, cmd_status);
    reg("set", "Show settings, or set one and save to flash", "[<key> <value>]", cmd_set);
    reg("wifi", "Connect to Wi-Fi (saves credentials)", "[<ssid> [<password>]]", cmd_wifi);
    reg("refresh", "Re-download the reflector list", NULL, cmd_refresh);
    reg("list", "List reflectors matching a filter", "[<filter>]", cmd_list);
    reg("connect", "Link to a reflector module", "<designator | host[:port]> <module>", cmd_connect);
    reg("c", "Alias for connect", "<designator | host[:port]> <module>", cmd_connect);
    reg("disconnect", "Unlink", NULL, cmd_disconnect);
    reg("dc", "Alias for disconnect", NULL, cmd_disconnect);
    reg("ptt", "Toggle transmit (or hold " BOARD_PTT_HINT ")", "[on|off]", cmd_ptt);
    reg("heard", "Stations heard on the linked module", NULL, cmd_heard);
    reg("qrz", "QRZ status, look up a callsign, or log a QSO now", "[<call> | log <call>]", cmd_qrz);
    reg("loopback", "Mic to speaker loopback test", "[on|off]", cmd_loopback);

    ESP_ERROR_CHECK(esp_console_start_repl(repl));
}
