import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

from host_harness import COMMON, ROOT, defines, function, header, run_c, source


class ProtocolTests(unittest.TestCase):
    def test_tab5_gt911_keeps_held_touch_until_release_or_timeout(self):
        path = "main/display_tab5.c"
        code = COMMON + "\n#define CONFIG_EL_BOARD_TAB5 1\n" + header("main/display.h")
        code += defines(path, "GT911_", "ST_REG_", "ST_ADV_", "ST_MAX_", "ST_REPORT_", "TOUCH_")
        code += r"""
typedef void lv_indev_t;
typedef struct { struct { int32_t x, y; } point; int state; } lv_indev_data_t;
enum { LV_INDEV_STATE_RELEASED, LV_INDEV_STATE_PRESSED };
static bool s_touch_gt911 = true;
static void *s_touch;
static uint8_t status = 0x81;
static bool read_error;
static int64_t now = 1000000;
static int64_t esp_timer_get_time(void) { return now; }
static esp_err_t touch_read(uint16_t reg, void *out, size_t n) {
    if (read_error) return ESP_FAIL;
    assert(reg == GT911_REG_STATUS && n == 6);
    const uint8_t report[6] = {status, 0, 100, 0, 200, 0};
    memcpy(out, report, n);
    return ESP_OK;
}
static esp_err_t i2c_master_transmit(void *dev, const void *data, size_t n, int timeout) {
    return ESP_OK;
}
"""
        code += function(path, "static bool touch_poll(")
        code += function(path, "static void touch_read_cb(")
        code += r"""
int main(void) {
    lv_indev_data_t data;
    touch_read_cb(NULL, &data);
    assert(data.state == LV_INDEV_STATE_PRESSED && data.point.x == 100 && data.point.y == 200);
    now += TOUCH_POLL_US;
    status = 0;
    touch_read_cb(NULL, &data);
    assert(data.state == LV_INDEV_STATE_PRESSED);
    now += TOUCH_POLL_US;
    status = 0x80;
    touch_read_cb(NULL, &data);
    assert(data.state == LV_INDEV_STATE_RELEASED);
    now += TOUCH_POLL_US;
    status = 0x81;
    touch_read_cb(NULL, &data);
    assert(data.state == LV_INDEV_STATE_PRESSED);
    read_error = true;
    now += TOUCH_POLL_US;
    touch_read_cb(NULL, &data);
    assert(data.state == LV_INDEV_STATE_PRESSED);
    now += TOUCH_RELEASE_US;
    touch_read_cb(NULL, &data);
    assert(data.state == LV_INDEV_STATE_RELEASED);
}
"""
        run_c(code)

    def test_wifi_preserves_maximum_length_credentials(self):
        code = COMMON + r"""
enum { WIFI_AUTH_OPEN, WIFI_AUTH_WPA2_PSK, WIFI_IF_STA };
typedef struct {
    struct {
        uint8_t ssid[32], password[64];
        struct { int authmode; } threshold;
        struct { bool capable; } pmf_cfg;
    } sta;
} wifi_config_t;
static bool s_want_connect;
static wifi_config_t captured;
static int esp_wifi_disconnect(void) { return ESP_OK; }
static int esp_wifi_set_config(int mode, wifi_config_t *cfg) { captured = *cfg; return ESP_OK; }
static int esp_wifi_connect(void) { return ESP_OK; }
"""
        code += function("main/net_wifi.c", "esp_err_t net_wifi_connect(")
        code += r"""
int main(void) {
    const char *ssid = "12345678901234567890123456789012";
    const char *psk = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
    assert(net_wifi_connect(ssid, psk) == ESP_OK);
    assert(!memcmp(captured.sta.ssid, ssid, 32));
    assert(!memcmp(captured.sta.password, psk, 64));
    assert(net_wifi_connect("open-network", NULL) == ESP_OK);
    assert(!strcmp((char *)captured.sta.ssid, "open-network"));
    assert(captured.sta.password[0] == 0 && captured.sta.threshold.authmode == WIFI_AUTH_OPEN);
    assert(net_wifi_connect("123456789012345678901234567890123", psk) == ESP_ERR_INVALID_ARG);
    assert(net_wifi_connect(ssid, "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef0")
           == ESP_ERR_INVALID_ARG);
}
"""
        run_c(code)

    def upload_program(self):
        code = COMMON + defines("main/web_config.c", "IMPORT_") + r"""
typedef struct { int content_len; } httpd_req_t;
#define HTTPD_SOCK_ERR_TIMEOUT -11
static jmp_buf stopped;
static int64_t now;
static unsigned receives;
static bool drip;
static bool imported;
static const char *payload;
static const char *response;
static int64_t esp_timer_get_time(void) { return now; }
static esp_err_t send_error(httpd_req_t *r, const char *status, const char *msg) {
    response = status;
    return ESP_OK;
}
static esp_err_t httpd_resp_send_500(httpd_req_t *r) { return ESP_FAIL; }
static esp_err_t import_backup(httpd_req_t *r, char *xml, const char *where) {
    imported = true;
    return ESP_OK;
}
static int httpd_req_recv(httpd_req_t *r, char *out, size_t n) {
    now += 5000000;
    if (++receives == 100) longjmp(stopped, 1);
    if (payload) { memcpy(out, payload, n); return n; }
    if (!drip) return HTTPD_SOCK_ERR_TIMEOUT;
    *out = ' ';
    return 1;
}
"""
        return code + function("main/web_config.c", "static esp_err_t h_import_upload(")

    def test_upload_socket_timeout_finishes_request(self):
        run_c(self.upload_program() + r"""
int main(void) {
    httpd_req_t req = {.content_len = 128};
    if (!setjmp(stopped)) {
        assert(h_import_upload(&req) == ESP_FAIL);
        assert(response && !strncmp(response, "408", 3));
        return 0;
    }
    assert(!"upload never returned after repeated socket timeouts");
}
""")

    def test_slow_upload_has_an_overall_deadline(self):
        run_c(self.upload_program() + r"""
int main(void) {
    drip = true;
    httpd_req_t req = {.content_len = 128};
    if (!setjmp(stopped)) {
        assert(h_import_upload(&req) == ESP_FAIL);
        assert(response && !strncmp(response, "408", 3));
        assert(now < 120000000);
        return 0;
    }
    assert(!"slow upload still monopolizes the HTTP task after 8 minutes");
}
""")

    def test_flash_finds_image_with_either_optional_directory_missing(self):
        for core in (".platformio-p4", ".platformio"):
            with self.subTest(core=core), tempfile.TemporaryDirectory() as temporary:
                root = Path(temporary)
                hosted = root / core / "packages/framework-arduinoespressif32-libs/hosted"
                hosted.mkdir(parents=True)
                (hosted / "esp32c6-v2.12.3.bin").write_bytes(b"fixture, not firmware")
                tools = root / "tools"
                tools.mkdir()
                stub = tools / "esptool.py"
                stub.write_text("#!/bin/sh\nprintf 'FAKE_FLASHER_SELECTED\\n'\n")
                stub.chmod(0o755)
                result = subprocess.run(
                    ["bash", str(ROOT / "scripts/flash-c6.sh"), "NO-DEVICE"],
                    env=dict(os.environ, HOME=str(root), PATH=str(tools) + os.pathsep + os.environ["PATH"]),
                    capture_output=True, text=True, timeout=15,
                )
                self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                self.assertIn("FAKE_FLASHER_SELECTED", result.stdout)

    def test_upload_rejects_embedded_nul_instead_of_importing_prefix(self):
        run_c(self.upload_program() + r"""
int main(void) {
    const char data[] = "<server call='NEW-R'/>\0ignored suffix";
    payload = data;
    httpd_req_t req = {.content_len = sizeof(data) - 1};
    assert(h_import_upload(&req) == ESP_OK);
    assert(response && !strncmp(response, "400", 3) && !imported);
}
""")

    def test_complete_upload_reaches_import(self):
        run_c(self.upload_program() + r"""
int main(void) {
    payload = "<server call='NEW-R'/>";
    httpd_req_t req = {.content_len = strlen(payload)};
    assert(h_import_upload(&req) == ESP_OK && imported && !response);
}
""")


if __name__ == "__main__":
    unittest.main()
