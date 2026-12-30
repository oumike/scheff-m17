#include "ptt.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "board.h"
#include "m17_client.h"
#if CONFIG_M17_BOARD_WAVESHARE_LR1121
#include "ui.h"
#endif

#ifdef BOARD_BOOT_BUTTON

// Hold-to-talk on the BOOT/user button, debounced by requiring a stable level for
// three consecutive 10 ms samples.
static void ptt_task(void *arg)
{
    bool pressed = false;
    int stable = 0;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(10));
        bool now = gpio_get_level(BOARD_BOOT_BUTTON) == 0;
#if CONFIG_M17_BOARD_WAVESHARE_LR1121
        // A dedicated talk button: it wakes the OLED and talks at once.
        static bool s_raw_down;
        if (now && !s_raw_down) ui_oled_wake();
        s_raw_down = now;
#endif
        if (now == pressed) {
            stable = 0;
            continue;
        }
        if (++stable < 3) continue;
        stable = 0;
        pressed = now;
        m17_client_set_ptt(pressed);
    }
}

void ptt_button_start(void)
{
    gpio_config_t io = {
        .pin_bit_mask = 1ULL << BOARD_BOOT_BUTTON,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
    };
    gpio_config(&io);
    xTaskCreate(ptt_task, "ptt", 2048, NULL, 10, NULL);
}

#else

// No button on this board (the Tab5): talking is on the screen.
void ptt_button_start(void)
{
}

#endif
