// Boards without a microSD slot (the Waveshare LR1121).
#include "sdcard.h"

esp_err_t sdcard_mount(void)
{
    return ESP_ERR_NOT_SUPPORTED;
}

bool sdcard_mounted(void)
{
    return false;
}
