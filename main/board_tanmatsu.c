#include "board.h"

#include "esp_check.h"
#include "esp_log.h"
#include "bsp/audio.h"
#include "bsp/device.h"
#include "bsp/i2c.h"
#include "bsp/power.h"

// Nicolai Electronics Tanmatsu, after scheff-zello's Tanmatsu port. badge-bsp
// owns nearly all of the hardware; these mostly forward to it.

static const char *TAG = "board";

esp_err_t board_init(void)
{
    // The I2C bus, the coprocessor (keyboard, backlight, power, radio power,
    // amplifier), the display, input, the RTC, the ES8156 DAC and its I2S
    // channel, in the order the BSP needs them.
    const bsp_configuration_t cfg = {
        .display = {
            .requested_color_format = BSP_DISPLAY_COLOR_FORMAT_16_565RGB,
            .num_fbs = 1,
        },
    };
    ESP_RETURN_ON_ERROR(bsp_device_initialize(&cfg), TAG, "bsp");
    if (bsp_device_get_initialized_without_coprocessor()) {
        ESP_LOGE(TAG, "coprocessor not answering: no keyboard, backlight or radio power");
    }
    ESP_LOGI(TAG, "Tanmatsu ready");
    return ESP_OK;
}

esp_err_t board_audio_power(bool on)
{
    return bsp_audio_set_amplifier(on);
}

// The C6's power is switched by the coprocessor (net_wifi.c power cycles it
// directly).
esp_err_t board_c6_enable(bool on)
{
    return bsp_power_set_radio_state(on ? BSP_POWER_RADIO_STATE_APPLICATION : BSP_POWER_RADIO_STATE_OFF);
}

// The SD card has no switched supply beyond the P4's LDO, which sdcard.c
// drives itself.
esp_err_t board_sd_power(bool on)
{
    return ESP_OK;
}

// 5 V for the USB-A port comes from the PMIC's boost, through the coprocessor.
esp_err_t board_usb_host_power(bool on)
{
    return bsp_power_set_usb_host_boost_enabled(on);
}

esp_err_t board_battery_percent(uint8_t *percent)
{
    if (!percent) return ESP_ERR_INVALID_ARG;
    bsp_power_battery_information_t info;
    ESP_RETURN_ON_ERROR(bsp_power_get_battery_information(&info), TAG, "battery");
    if (!info.battery_available) return ESP_ERR_NOT_FOUND;
    double p = info.remaining_percentage;
    *percent = p < 0 ? 0 : p > 100 ? 100 : (uint8_t)(p + 0.5);
    return ESP_OK;
}

i2c_master_bus_handle_t board_main_i2c_bus(void)
{
    i2c_master_bus_handle_t bus = NULL;
    bsp_i2c_primary_bus_get_handle(&bus);
    return bus;
}

i2c_master_bus_handle_t board_codec_i2c_bus(void)
{
    return board_main_i2c_bus();
}
