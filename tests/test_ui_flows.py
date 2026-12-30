"""Navigation regressions, executing the production UI with headless boundaries."""

from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

from host_harness import COMMON, header, implementation, run_c, source


BOUNDARIES = r"""
settings_t g_settings;
static m17_status_t host_m17;
static m17_heard_t host_heard[M17_HEARD_MAX];
static size_t host_heard_count;
static bool host_wifi = true;
static unsigned host_ap_starts, host_saves, host_restarts, host_disconnects, host_refreshes;
static char host_join_ssid[33], host_join_pass[65];
static char host_link_host[64];
static uint16_t host_link_port;
static net_join_result_t host_join_result = NET_JOIN_OK;

const char *web_config_access_code(void) { return "89AB"; }
static esp_err_t board_battery_percent(uint8_t *p) { *p = 75; return ESP_OK; }
static void esp_restart(void) { ++host_restarts; }
esp_err_t settings_save(void) { ++host_saves; return ESP_OK; }
void audio_set_volume(int volume) {}
bool net_wifi_has_ip(void) { return host_wifi; }
bool net_wifi_ap_active(void) { return false; }
const char *net_wifi_ap_ssid(void) { return "test-ap"; }
esp_err_t net_wifi_ap_start(void) { ++host_ap_starts; return ESP_OK; }
void net_wifi_ap_stop(void) {}
bool net_wifi_sta_ip(char *out, size_t size) {
    if (host_wifi) strlcpy(out, "192.0.2.1", size);
    return host_wifi;
}
int net_wifi_scan(net_wifi_ap_t *out, int max) {
    assert(max > 0);
    *out = (net_wifi_ap_t){.ssid = "Scanned network", .rssi = -42, .secure = false};
    return 1;
}
net_join_result_t net_wifi_join(const char *ssid, const char *pass, uint32_t timeout) {
    strlcpy(host_join_ssid, ssid, sizeof(host_join_ssid));
    strlcpy(host_join_pass, pass, sizeof(host_join_pass));
    return host_join_result;
}
#define inet_ntoa_r(addr, buf, size) (strlcpy((buf), inet_ntoa(addr), (size)), (buf))
m17_hosts_state_t m17_hosts_state(void) { return M17_HOSTS_OK; }
void m17_hosts_refresh(void) { ++host_refreshes; }
esp_err_t m17_client_connect(const char *designator, const char *host, uint16_t port, char module) {
    if (host_m17.state != M17_IDLE) return ESP_ERR_INVALID_STATE;
    host_m17 = (m17_status_t){.state = M17_CONNECTING, .module = module};
    strlcpy(host_m17.reflector, designator, sizeof(host_m17.reflector));
    strlcpy(host_link_host, host, sizeof(host_link_host));
    host_link_port = port;
    return ESP_OK;
}
void m17_client_disconnect(void) {
    ++host_disconnects;
    host_m17.state = M17_IDLE;
    host_m17.ptt = false;
}
void m17_client_set_ptt(bool on) { host_m17.ptt = on; }
bool m17_client_ptt(void) { return host_m17.ptt; }
void m17_client_get_status(m17_status_t *out) { *out = host_m17; }
size_t m17_client_get_heard(m17_heard_t *out, size_t max) {
    size_t n = host_heard_count < max ? host_heard_count : max;
    memcpy(out, host_heard, n * sizeof(*out));
    return n;
}
// The screensaver (ui_saver.c) only draws over the UI; these flows run awake.
void ui_saver_init(void) {}
bool ui_saver_active(void) { return false; }
bool ui_saver_key(void) { return false; }
size_t server_list_count(void) { return 0; }
size_t server_list_favorite_count(void) { return 0; }
size_t server_list_search(const char *query, server_entry_t *out, size_t max) { return 0; }
size_t server_list_get_bucket(char bucket, server_entry_t *out, size_t max) { return 0; }
char server_list_bucket(const char *call) { return call[0]; }
void server_list_set_changed_cb(void (*cb)(void)) {}
esp_err_t server_list_set_favorite(const char *call, bool favorite) { return ESP_OK; }
esp_err_t server_list_put(const char *orig_call, const server_entry_t *entry) { return ESP_OK; }
static unsigned host_qrz_changes;
void qrz_settings_changed(void) { ++host_qrz_changes; }
qrz_state_t qrz_state(void) { return g_settings.qrz_user[0] ? QRZ_READY : QRZ_OFF; }
void qrz_error(char *out, size_t size) { if (size) out[0] = 0; }
bool qrz_lookup(const char *call, qrz_info_t *out) { return false; }
bool qrz_logbook_enabled(void) { return g_settings.qrz_key[0] != 0; }
esp_err_t qrz_log_qso(const qrz_qso_t *qso, qrz_log_cb_t cb) { return ESP_OK; }
bool web_config_sd_backup_find(char *name, size_t size, time_t *mtime) { return false; }
esp_err_t web_config_sd_backup_export(char *msg, size_t size) { strlcpy(msg, "saved", size); return ESP_OK; }
esp_err_t web_config_sd_backup_import(const char *name, char *msg, size_t size) { strlcpy(msg, "restored", size); return ESP_OK; }
"""

HELPERS = r"""
static lv_obj_t *boot_home(void)
{
    strlcpy(g_settings.wifi_ssid, "Saved network", sizeof(g_settings.wifi_ssid));
    strlcpy(g_settings.wifi_pass, "saved pass", sizeof(g_settings.wifi_pass));
    strlcpy(g_settings.callsign, "N0LOCAL", sizeof(g_settings.callsign));
    g_settings.volume = 50;
    ui_start();
    assert(host_text(host_active, "N0LOCAL"));
    return host_active;
}

// A link made outside the touch UI (the console's "link" command).
static void console_link(const char *reflector, char module)
{
    host_m17 = (m17_status_t){.state = M17_CONNECTED, .module = module};
    strlcpy(host_m17.reflector, reflector, sizeof(host_m17.reflector));
}

static void outgoing_refused(void)
{
    host_m17.state = M17_IDLE;
    strlcpy(host_m17.end_reason, "refused by the reflector", sizeof(host_m17.end_reason));
    host_delay_hook = NULL;
}

static void outgoing_linked(void)
{
    host_m17.state = M17_CONNECTED;
    host_delay_hook = NULL;
}

// Taps a reflector offering modules A and C, picks C, and lets the link
// worker see the reflector's ACKN.
static void start_outgoing(void)
{
    server_entry_t entry = {.call = "M17-OUT", .desc = "Saved outgoing target", .host = "ref.example.org",
                            .port = 17001, .modules = "AC"};
    display_lock();
    ui_chat_connect(&entry);
    display_unlock();
    assert(host_text(lv_layer_top(), "M17-OUT module"));
    host_click(lv_layer_top(), "C");
    host_delay_hook = outgoing_linked;
    host_run_task("m17_link");
    assert(!strcmp(host_link_host, "ref.example.org") && host_link_port == 17001 && host_m17.module == 'C');
}
"""


def firmware():
    parts = [COMMON, source("tests/ui_host_fixture.h")]
    for path in ("settings", "server_list", "net_wifi", "m17_proto", "m17_client", "m17_hosts", "onboard",
                 "audio", "qrz", "web_config", "ui_internal"):
        parts.append(header(f"main/{path}.h"))
    parts.extend([
        BOUNDARIES, implementation("main/m17_proto.c"), implementation("main/onboard.c"),
        "#define malloc host_job_malloc\n", implementation("main/ui.c"), "#undef malloc\n",
    ])
    # Each controller is a separate translation unit on-device. Prefix only
    # colliding file-static names, leaving every production function unchanged.
    for path, names in (
        ("ui_home", ("s_scr", "s_kb")),
        ("ui_wifi", ("s_kb",)),
        ("ui_account", ()),
        ("ui_chat", ("s_scr",)),
    ):
        parts.extend(f"#define {name} {path}_{name}\n" for name in names)
        parts.append(implementation(f"main/{path}.c"))
        parts.extend(f"#undef {name}\n" for name in names)
    parts.append(HELPERS)
    return "\n".join(parts)


class UIFlowsTest(unittest.TestCase):
    def run_flow(self, body):
        # Keep all compiler artifacts in the project, including the shared
        # harness's per-case directory, and remove them after each execution.
        directory = Path(__file__).resolve().parent / ".ui-flows-build"
        directory.mkdir(exist_ok=True)
        try:
            with patch.object(tempfile, "tempdir", str(directory)):
                run_c(firmware() + '\n#line 1 "ui-flow-case.c"\nint main(void) {\n' + body + "\nreturn 0;\n}\n")
        finally:
            directory.rmdir()

    def test_web_access_code_is_reachable_from_account_without_saving_the_draft(self):
        self.run_flow(r"""
            lv_obj_t *home = boot_home();
            host_click(home, "Account");
            host_fill(lv_layer_top(), "Callsign", "N0DRAFT");
            host_click(lv_layer_top(), "Web access");
            assert(host_text(lv_layer_top(), LV_SYMBOL_SETTINGS " Web config: http://192.0.2.1"));
            assert(host_text(lv_layer_top(), "Access code"));
            assert(host_text(lv_layer_top(), "89AB"));
            host_click(lv_layer_top(), "OK");
            assert(!strcmp(host_field(lv_layer_top(), "Callsign")->text, "N0DRAFT"));
            host_click(lv_layer_top(), "Cancel");
            assert(host_active == home && host_saves == 0);
            assert(!strcmp(g_settings.callsign, "N0LOCAL"));
        """)

    def test_home_wifi_back_preserves_draft_across_settings_notifications(self):
        self.run_flow(r"""
            lv_obj_t *home = boot_home();
            host_wifi = false;
            host_tick(2000);
            assert(host_active == home && host_ap_starts == 0);
            host_click(home, "Wi-Fi");
            lv_obj_t *setup = host_active;
            assert(setup != home && host_text(setup, "Wi-Fi Setup"));
            assert(!strcmp(host_field(setup, "Network name (SSID)")->text, "Saved network"));
            host_fill(setup, "Network name (SSID)", "Unsaved draft");
            onboard_settings_changed();
            host_tick(1000);
            assert(host_active == setup);
            assert(!strcmp(host_field(setup, "Network name (SSID)")->text, "Unsaved draft"));
            host_click(setup, "Back");
            host_tick(1000);
            assert(host_active == home && host_screen_count == 1);
            assert(!strcmp(g_settings.wifi_ssid, "Saved network"));
            assert(host_saves == 0 && host_ap_starts == 0);
        """)

    def test_wifi_scan_completion_after_back_and_reopen_uses_live_widgets(self):
        self.run_flow(r"""
            lv_obj_t *home = boot_home();
            for (unsigned reopen = 0; reopen < 2; ++reopen) {
                host_click(host_active, "Wi-Fi");
                host_click(host_active, "Scan for networks");
                host_click(host_active, "Back");
                host_click(host_active, "Back");
                host_tick(1000);
                assert(host_active == home && host_screen_count == 1);
                if (reopen) {
                    host_click(home, "Wi-Fi");
                    host_click(host_active, "Scan for networks");
                    assert(host_text(host_active, "Scanning for networks..."));
                }
                host_run_task("wifi_scan");
                host_tick(1000);
                if (reopen) {
                    assert(host_text(host_active, "Scanned network"));
                    host_click(host_active, "Scanned network");
                    assert(!strcmp(host_field(host_active, "Network name (SSID)")->text, "Scanned network"));
                    host_click(host_active, "Back");
                    host_tick(1000);
                }
                assert(host_active == home && host_screen_count == 1);
            }
        """)

    def test_restoring_incomplete_settings_during_wifi_edit_keeps_onboarding_required(self):
        self.run_flow(r"""
            boot_home();
            host_click(host_active, "Wi-Fi");
            lv_obj_t *setup = host_active;
            host_fill(setup, "Network name (SSID)", "Recovery draft");
            g_settings.wifi_ssid[0] = 0;
            onboard_settings_changed();
            host_tick(1000);
            assert(host_active == setup && host_text(setup, "Wi-Fi Setup"));
            assert(!strcmp(host_field(setup, "Network name (SSID)")->text, "Recovery draft"));
            assert(!host_button(setup, "Back"));
        """)

    def test_manual_wifi_join_still_saves_and_schedules_reboot(self):
        self.run_flow(r"""
            boot_home();
            host_click(host_active, "Wi-Fi");
            host_fill(host_active, "Network name (SSID)", "Replacement network");
            host_fill(host_active, "Password", "replacement pass");
            host_click(host_active, "Join");
            host_run_task("wifi_join");
            assert(host_saves == 0);
            host_tick(1000);
            assert(host_saves == 1);
            assert(!strcmp(g_settings.wifi_ssid, "Replacement network"));
            assert(!strcmp(g_settings.wifi_pass, "replacement pass"));
            assert(!strcmp(host_join_ssid, "Replacement network"));
            assert(!strcmp(host_join_pass, "replacement pass"));
            assert(host_text(lv_layer_top(), "Wi-Fi saved.\nRestarting..."));
            host_run_task("wifi_restart");
            assert(host_restarts == 1 && host_last_delay == 3000);
            assert(host_ap_starts == 0);
        """)

    def test_wifi_worker_launch_failure_allows_retry(self):
        for failure in ("host_fail_job_alloc", "host_fail_task_create"):
            with self.subTest(failure=failure):
                self.run_flow(r"""
                    boot_home();
                    host_click(host_active, "Wi-Fi");
                    %s = true;
                    host_click(host_active, "Scan for networks");
                    assert(host_text(host_active, "Scan failed. Try again."));
                    host_click(host_active, "Scan again");
                    host_run_task("wifi_scan");
                    assert(host_text(host_active, "Scanned network"));
                    host_click(host_active, "Scanned network");
                    %s = true;
                    host_click(host_active, "Join");
                    assert(host_text(lv_layer_top(), "Couldn't start Wi-Fi connection. Try again."));
                    host_click(lv_layer_top(), "OK");
                    host_click(host_active, "Join");
                    host_run_task("wifi_join");
                    host_tick(1000);
                    assert(host_saves == 1 && !strcmp(host_join_ssid, "Scanned network"));
                """ % (failure, failure))

    def test_first_boot_wifi_has_no_home_escape_and_advances_on_save(self):
        self.run_flow(r"""
            ui_start();
            assert(host_text(host_active, "Wi-Fi Setup"));
            assert(!host_button(host_active, "Back"));
            host_fill(host_active, "Network name (SSID)", "First network");
            host_fill(host_active, "Password", "first pass");
            host_click(host_active, "Join");
            host_run_task("wifi_join");
            host_tick(1000);
            assert(host_text(host_active, "M17 Callsign"));
            assert(host_screen_count == 1 && host_saves == 1);
            host_run_task("wifi_restart");
            assert(host_restarts == 1 && host_last_delay == 3000);
            lv_obj_t *account = host_active;
            host_fill(account, "Callsign", "M17-M17");
            host_click(account, "Continue");
            assert(host_text(lv_layer_top(), "Reflectors won't accept that callsign. "
                             "Use your licensed callsign, e.g. N0CALL or N0CALL-7."));
            host_click(lv_layer_top(), "OK");
            assert(host_active == account && host_saves == 1 && !g_settings.callsign[0]);
            host_fill(account, "Callsign", "n0new-7");
            host_click(account, "Continue");
            host_tick(1000);
            assert(host_saves == 2 && !strcmp(g_settings.callsign, "N0NEW-7"));
            assert(host_active != account && host_text(host_active, "N0NEW-7"));
            assert(host_button(host_active, "Create Manual") && host_screen_count == 1);
        """)

    def test_link_opens_chat_with_live_controls_and_cleans_up_on_leave(self):
        self.run_flow(r"""
            lv_obj_t *home = boot_home();
            unsigned timers = host_timer_count();
            start_outgoing();
            assert(host_text(lv_layer_top(), "[ok]  Linked!\nM17-OUT C"));
            assert(host_active == home);
            host_tick(1000);
            assert(host_active != home);
            assert(host_text(host_active, "M17-OUT C"));
            assert(host_text(host_active, "Saved outgoing target"));
            assert(host_text(host_active, "Listening"));
            lv_obj_t *talk = host_button(host_active, "HOLD TO TALK");
            assert(talk);
            host_m17.receiving = true;
            strlcpy(host_m17.talker, "K2IN", sizeof(host_m17.talker));
            host_heard[0] = (m17_heard_t){.call = "K2IN", .duration_s = 3, .active = true};
            host_heard_count = 1;
            host_tick(100);
            assert(host_button(host_active, "BUSY") && host_text(host_active, "K2IN"));
            assert(host_text(host_active, "Heard\n[speaker] K2IN       now, 3s"));
            display_lock();
            lv_obj_send_event(talk, LV_EVENT_PRESSED, NULL);
            display_unlock();
            assert(!host_m17.ptt);
            host_m17.receiving = false;
            display_lock();
            lv_obj_send_event(talk, LV_EVENT_PRESSED, NULL);
            display_unlock();
            host_tick(100);
            assert(host_m17.ptt && host_button(host_active, "TRANSMITTING"));
            assert(host_text(host_active, "N0LOCAL"));
            display_lock();
            lv_obj_send_event(talk, LV_EVENT_RELEASED, NULL);
            display_unlock();
            assert(!host_m17.ptt);
            host_click(host_active, "Leave");
            host_tick(2000);
            assert(host_active == home && host_screen_count == 1);
            assert(host_timer_count() == timers && host_disconnects == 1);
        """)

    def test_console_link_waits_for_wifi_edit_then_opens_chat(self):
        self.run_flow(r"""
            boot_home();
            host_click(host_active, "Wi-Fi");
            lv_obj_t *setup = host_active;
            host_fill(setup, "Network name (SSID)", "Keep draft");
            host_m17.state = M17_CONNECTING;
            host_tick(1000);
            assert(host_active == setup);
            console_link("M17-CON", 'A');
            host_tick(1000);
            assert(host_active == setup);
            assert(!strcmp(host_field(setup, "Network name (SSID)")->text, "Keep draft"));
            host_click(setup, "Back");
            host_tick(1000);
            assert(host_text(host_active, "M17-CON A"));
        """)

    def test_console_link_preserves_account_and_server_edit_forms(self):
        for button, label in (("Account", "Callsign"), ("Create Manual", "Designator")):
            with self.subTest(form=button):
                self.run_flow(r"""
                    lv_obj_t *home = boot_home();
                    host_click(home, "%s");
                    lv_obj_t *field = host_field(lv_layer_top(), "%s");
                    display_lock();
                    lv_textarea_set_text(field, "EDIT-DRAFT");
                    display_unlock();
                    console_link("M17-CON", 'B');
                    host_tick(1000);
                    assert(host_active == home && field->alive);
                    assert(!strcmp(field->text, "EDIT-DRAFT"));
                    host_click(lv_layer_top(), "Cancel");
                    host_tick(1000);
                    assert(host_text(host_active, "M17-CON B"));
                """ % (button, label))

    def test_outgoing_success_and_observer_share_one_chat_and_no_stale_identity(self):
        self.run_flow(r"""
            lv_obj_t *home = boot_home();
            unsigned timers = host_timer_count(), screens = host_screens_created;
            start_outgoing();
            host_tick(2000);
            assert(host_text(host_active, "M17-OUT C"));
            assert(host_screens_created == screens + 1);
            lv_obj_t *chat = host_active;
            host_tick(2000);
            assert(host_active == chat && host_screens_created == screens + 1);
            host_click(chat, "Leave");
            host_tick(1000);
            assert(host_active == home && host_timer_count() == timers);
            console_link("M17-NXT", 'B');
            host_tick(1000);
            assert(host_text(host_active, "M17-NXT B"));
            assert(!host_text(host_active, "M17-OUT C"));
            assert(!host_text(host_active, "Saved outgoing target"));
            host_m17.state = M17_IDLE;
            strlcpy(host_m17.end_reason, "reflector shut down", sizeof(host_m17.end_reason));
            host_tick(100);
            assert(host_text(lv_layer_top(), "Unlinked from M17-NXT B\n(reflector shut down)"));
            host_click(lv_layer_top(), "OK");
            host_tick(2000);
            assert(host_active == home && host_screen_count == 1);
            assert(host_timer_count() == timers);
        """)

    def test_outgoing_success_modal_does_not_open_chat_after_disconnect(self):
        self.run_flow(r"""
            lv_obj_t *home = boot_home();
            unsigned timers = host_timer_count(), screens = host_screens_created;
            start_outgoing();
            host_m17.state = M17_IDLE;
            strlcpy(host_m17.end_reason, "reflector shut down", sizeof(host_m17.end_reason));
            host_tick(2000);
            assert(host_active == home);
            assert(host_screens_created == screens && host_timer_count() == timers);
            console_link("M17-NEW", 'D');
            host_tick(1000);
            assert(host_text(host_active, "M17-NEW D"));
        """)

    def test_refused_link_reports_and_allows_retry(self):
        self.run_flow(r"""
            lv_obj_t *home = boot_home();
            server_entry_t entry = {.call = "M17-OUT", .host = "ref.example.org", .port = 17000, .modules = "Z"};
            display_lock();
            ui_chat_connect(&entry);
            display_unlock();
            assert(host_text(lv_layer_top(), "Linking to\nM17-OUT Z..."));
            host_delay_hook = outgoing_refused;
            host_run_task("m17_link");
            assert(host_text(lv_layer_top(), "M17-OUT refused the link to module Z.\n\nThe module may not exist, "
                             "or your callsign isn't allowed."));
            host_click(lv_layer_top(), "OK");
            host_tick(1000);
            assert(host_active == home);
            host_m17.end_reason[0] = 0;
            start_outgoing();
            host_tick(2000);
            assert(host_text(host_active, "M17-OUT C"));
        """)

    def test_outgoing_worker_launch_failure_allows_later_links(self):
        for failure in ("host_fail_job_alloc", "host_fail_task_create"):
            with self.subTest(failure=failure):
                self.run_flow(r"""
                    lv_obj_t *home = boot_home();
                    server_entry_t entry = {.call = "M17-OUT", .host = "ref.example.org", .modules = "A"};
                    %s = true;
                    display_lock();
                    ui_chat_connect(&entry);
                    display_unlock();
                    assert(host_active == home);
                    assert(host_text(lv_layer_top(), "Couldn't start the link.\nTry again."));
                    host_click(lv_layer_top(), "OK");
                    console_link("M17-REC", 'A');
                    host_tick(1000);
                    assert(host_text(host_active, "M17-REC A"));
                    host_click(host_active, "Leave");
                    host_tick(1000);
                    assert(host_active == home);
                    start_outgoing();
                    host_tick(2000);
                    assert(host_text(host_active, "M17-OUT C"));
                """ % failure)


if __name__ == "__main__":
    unittest.main()
