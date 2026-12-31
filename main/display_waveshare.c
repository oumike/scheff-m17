// Waveshare ESP32-S3-LR1121-OLED-1.54: SSD1309 128x64 OLED on the shared I2C
// bus through Waveshare's panel driver, as its own examples for this board set
// it up. One bit per pixel: LVGL renders I1 into one full-screen buffer and
// esp_lvgl_port turns it into the panel's pages.

#include "display.h"

#include "esp_check.h"
#include "esp_lcd_io_i2c.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_log.h"
#include "esp_lvgl_port.h"
#include "esp_oled_ssd1309.h"
#include "board.h"

static const char *TAG = "display";

#define OLED_I2C_HZ        400000
#define BRIGHTNESS_DEFAULT 180

static esp_lcd_panel_io_handle_t s_io;
static esp_lcd_panel_handle_t s_panel;
static bool s_panel_on;
static bool s_backlight_off = true;  // dark until the UI has drawn (ui_oled.c)
static uint8_t s_brightness = BRIGHTNESS_DEFAULT;

// Contrast stands in for brightness; 0 turns the panel off.
static void panel_apply(uint8_t level)
{
    if (!s_io) return;
    if (level == 0) {
        if (s_panel_on) esp_lcd_panel_disp_on_off(s_panel, false);
        s_panel_on = false;
        return;
    }
    esp_lcd_panel_io_tx_param(s_io, 0x81, &level, 1);  // contrast
    if (!s_panel_on) esp_lcd_panel_disp_on_off(s_panel, true);
    s_panel_on = true;
}

static esp_err_t panel_init(void)
{
    esp_lcd_panel_io_i2c_config_t io_cfg = {
        .dev_addr = BOARD_OLED_ADDR,
        .scl_speed_hz = OLED_I2C_HZ,
        .control_phase_bytes = 1,
        .dc_bit_offset = 6,
        .lcd_cmd_bits = 8,
        .lcd_param_bits = 8,
    };
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_io_i2c(board_main_i2c_bus(), &io_cfg, &s_io), TAG, "panel io");

    esp_lcd_panel_ssd1309_config_t vendor = {.height = DISPLAY_V_RES};
    esp_lcd_panel_dev_config_t dev_cfg = {
        .reset_gpio_num = -1,  // pulled up in hardware
        .bits_per_pixel = 1,
        .vendor_config = &vendor,
    };
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_ssd1309(s_io, &dev_cfg, &s_panel), TAG, "ssd1309");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_init(s_panel), TAG, "init");
    return esp_lcd_panel_disp_on_off(s_panel, false);
}

esp_err_t display_init(void)
{
    ESP_RETURN_ON_ERROR(panel_init(), TAG, "panel");

    lvgl_port_cfg_t port_cfg = ESP_LVGL_PORT_INIT_CONFIG();
    ESP_RETURN_ON_ERROR(lvgl_port_init(&port_cfg), TAG, "lvgl port");

    const lvgl_port_display_cfg_t disp_cfg = {
        .io_handle = s_io,
        .panel_handle = s_panel,
        .buffer_size = DISPLAY_H_RES * DISPLAY_V_RES,
        .double_buffer = false,
        .hres = DISPLAY_H_RES,
        .vres = DISPLAY_V_RES,
        .monochrome = true,
        .color_format = LV_COLOR_FORMAT_I1,
        // esp_lvgl_port applies this mirror when it adds the display, replacing
        // the driver's init remap; both set turns the image right way up on
        // this board's mounting.
        .rotation = {.mirror_x = true, .mirror_y = true},
        .flags = {.buff_spiram = true},
    };
    lv_display_t *disp = lvgl_port_add_disp(&disp_cfg);
    ESP_RETURN_ON_FALSE(disp, ESP_FAIL, TAG, "lvgl display");

    ESP_LOGI(TAG, "%dx%d OLED ready", DISPLAY_H_RES, DISPLAY_V_RES);
    return ESP_OK;
}

void display_set_brightness(uint8_t level)
{
    s_brightness = level;
    if (!s_backlight_off) panel_apply(level);
}

void display_backlight(bool on)
{
    s_backlight_off = !on;
    panel_apply(on ? s_brightness : 0);
}

bool display_lock(void)
{
    return lvgl_port_lock(0);
}

void display_unlock(void)
{
    lvgl_port_unlock();
}
