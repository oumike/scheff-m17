// Waveshare ESP32-S3-LR1121-OLED-1.54: one I2C bus for the OLED, codecs and
// fuel gauge, the NS4150B amplifier enable, the vibration motor and the
// buttons. The LR1121 radio is unused and held deselected.

#include "board.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "driver/ledc.h"
#include "esp_check.h"
#include "esp_log.h"
#include "esp_timer.h"

static const char *TAG = "board";

// BQ27220 fuel gauge: 16-bit little-endian registers.
#define BQ27220_ADDR                0x55
#define BQ27220_REG_AVERAGE_CURRENT 0x0c
#define BQ27220_REG_STATE_OF_CHARGE 0x2c

// Vibration: 20 kHz PWM (above hearing) on the motor's MOSFET.
#define VIB_TIMER    LEDC_TIMER_1
#define VIB_CHANNEL  LEDC_CHANNEL_1
#define VIB_MAX_DUTY ((1 << 10) - 1)

static i2c_master_bus_handle_t s_i2c;
static i2c_master_dev_handle_t s_bq27220;
static esp_timer_handle_t s_vib_timer;

static esp_err_t bq27220_read(uint8_t reg, uint16_t *value)
{
    if (!s_bq27220) return ESP_ERR_INVALID_STATE;
    uint8_t data[2];
    ESP_RETURN_ON_ERROR(i2c_master_transmit_receive(s_bq27220, &reg, 1, data, sizeof(data), 100),
                        TAG, "bq27220 read 0x%02x", reg);
    *value = data[0] | (data[1] << 8);
    return ESP_OK;
}

static void vib_duty(uint32_t duty)
{
    ledc_set_duty(LEDC_LOW_SPEED_MODE, VIB_CHANNEL, duty);
    ledc_update_duty(LEDC_LOW_SPEED_MODE, VIB_CHANNEL);
}

static void vib_stop(void *arg)
{
    vib_duty(0);
}

static esp_err_t vib_init(void)
{
    ledc_timer_config_t timer = {
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .duty_resolution = LEDC_TIMER_10_BIT,
        .timer_num = VIB_TIMER,
        .freq_hz = 20000,
        .clk_cfg = LEDC_AUTO_CLK,
    };
    ESP_RETURN_ON_ERROR(ledc_timer_config(&timer), TAG, "vibrate timer");
    ledc_channel_config_t chan = {
        .gpio_num = BOARD_VIBRATE,
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .channel = VIB_CHANNEL,
        .timer_sel = VIB_TIMER,
        .duty = 0,
    };
    ESP_RETURN_ON_ERROR(ledc_channel_config(&chan), TAG, "vibrate channel");
    const esp_timer_create_args_t args = {.callback = vib_stop, .name = "vibrate"};
    return esp_timer_create(&args, &s_vib_timer);
}

esp_err_t board_vibrate(uint32_t ms)
{
    if (ms == 0) return ESP_OK;
    if (!s_vib_timer) return ESP_ERR_INVALID_STATE;
    esp_timer_stop(s_vib_timer);  // a buzz already running starts over
    vib_duty(VIB_MAX_DUTY * 7 / 10);
    return esp_timer_start_once(s_vib_timer, (uint64_t)ms * 1000);
}

bool board_charging(void)
{
    uint16_t raw;
    if (bq27220_read(BQ27220_REG_AVERAGE_CURRENT, &raw) != ESP_OK) return false;
    return (int16_t)raw > 0;  // mA, positive while charging
}

static void output_level(int pin, int level)
{
    gpio_config_t io = {.pin_bit_mask = 1ULL << pin, .mode = GPIO_MODE_OUTPUT};
    gpio_config(&io);
    gpio_set_level(pin, level);
}

esp_err_t board_init(void)
{
    output_level(BOARD_RADIO_CS, 1);
    output_level(BOARD_PA_EN, 0);
    output_level(BOARD_VIBRATE, 0);

    // PTT is configured by ptt.c. PWR has an external pull-up.
    gpio_config_t buttons = {
        .pin_bit_mask = (1ULL << BOARD_STRAP_BUTTON) | (1ULL << BOARD_MENU_BUTTON),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
    };
    gpio_config(&buttons);
    gpio_config_t pwr = {.pin_bit_mask = 1ULL << BOARD_PWR_BUTTON, .mode = GPIO_MODE_INPUT};
    gpio_config(&pwr);

    i2c_master_bus_config_t i2c = {
        .i2c_port = 0,
        .sda_io_num = BOARD_I2C_SDA,
        .scl_io_num = BOARD_I2C_SCL,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    ESP_RETURN_ON_ERROR(i2c_new_master_bus(&i2c, &s_i2c), TAG, "i2c");
    // 100 kHz as Waveshare's factory firmware runs the gauge.
    i2c_device_config_t gauge = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = BQ27220_ADDR,
        .scl_speed_hz = 100000,
    };
    if (i2c_master_bus_add_device(s_i2c, &gauge, &s_bq27220) != ESP_OK) {
        s_bq27220 = NULL;
        ESP_LOGW(TAG, "bq27220 unavailable");
    }
    if (vib_init() != ESP_OK) {
        s_vib_timer = NULL;
        ESP_LOGW(TAG, "vibration motor unavailable");
    }

    ESP_LOGI(TAG, "Waveshare LR1121 OLED board ready");
    return ESP_OK;
}

esp_err_t board_audio_power(bool on)
{
    gpio_set_level(BOARD_PA_EN, on);
    if (on) vTaskDelay(pdMS_TO_TICKS(10));
    return ESP_OK;
}

esp_err_t board_c6_enable(bool on)
{
    return ESP_OK;  // no coprocessor
}

esp_err_t board_sd_power(bool on)
{
    return ESP_ERR_NOT_SUPPORTED;  // no microSD slot
}

esp_err_t board_usb_host_power(bool on)
{
    return ESP_ERR_NOT_SUPPORTED;
}

esp_err_t board_screen_reset_release(bool released)
{
    return ESP_OK;
}

esp_err_t board_touch_reset_release(bool released)
{
    return ESP_OK;
}

esp_err_t board_battery_percent(uint8_t *percent)
{
    if (!percent) return ESP_ERR_INVALID_ARG;
    uint16_t value;
    ESP_RETURN_ON_ERROR(bq27220_read(BQ27220_REG_STATE_OF_CHARGE, &value), TAG, "bq27220 state of charge");
    if (value > 100) return ESP_ERR_INVALID_RESPONSE;
    *percent = value;
    return ESP_OK;
}

i2c_master_bus_handle_t board_main_i2c_bus(void)
{
    return s_i2c;
}

i2c_master_bus_handle_t board_codec_i2c_bus(void)
{
    return s_i2c;
}
