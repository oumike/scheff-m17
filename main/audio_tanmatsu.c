#include "audio.h"

#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/stream_buffer.h"
#include "freertos/task.h"
#include "driver/i2s_std.h"
#include "esp_check.h"
#include "esp_log.h"
#include "sdkconfig.h"
#include "bsp/audio.h"
#include "board.h"
#if CONFIG_M17_USB_AUDIO
#include "usb_audio.h"
#endif

static const char *TAG = "audio";

#define PLAY_BUF_BYTES   (AUDIO_RATE * sizeof(int16_t))
#define PLAY_START_BYTES (3 * 4 * AUDIO_FRAME * sizeof(int16_t))

// The Tanmatsu has no microphone of its own. badge-bsp sets up the ES8156 DAC
// and a stereo I2S channel to it, which playback writes straight into; the
// DAC drives both the 3.5 mm jack and the speaker amplifier (which the
// coprocessor mutes while headphones are plugged in).
//
// With CONFIG_M17_USB_AUDIO a USB headset on the USB-A port brings a
// microphone, so the board can transmit, and takes over playback while it is
// plugged in. As in scheff-zello's Tanmatsu port.
static i2s_chan_handle_t s_tx;
static StreamBufferHandle_t s_play;
static audio_mic_cb_t s_mic_cb;
static volatile bool s_playing;
static volatile bool s_loopback;

static esp_err_t dac_open(void)
{
    // bsp_device_initialize() configured the ES8156 and a stereo 44.1 kHz
    // I2S channel; run it at our rate instead. The clock can only change
    // while the channel is stopped.
    ESP_RETURN_ON_ERROR(bsp_audio_get_i2s_handle(&s_tx), TAG, "i2s handle");
    ESP_RETURN_ON_FALSE(s_tx, ESP_ERR_INVALID_STATE, TAG, "no i2s channel");
    i2s_channel_disable(s_tx);
    esp_err_t err = bsp_audio_set_rate(AUDIO_RATE);
    ESP_RETURN_ON_ERROR(i2s_channel_enable(s_tx), TAG, "i2s enable");
    ESP_RETURN_ON_ERROR(err, TAG, "i2s rate");
    // Let the coprocessor mute the amplifier while headphones are plugged in.
    bsp_audio_set_amplifier_force(false);
    return ESP_OK;
}

static void play_task(void *arg)
{
    int16_t mono[AUDIO_FRAME];
    int16_t stereo[AUDIO_FRAME * 2];
    for (;;) {
        size_t got = 0;
        if (!s_playing && xStreamBufferBytesAvailable(s_play) >= PLAY_START_BYTES) s_playing = true;
        if (s_playing) {
            got = xStreamBufferReceive(s_play, mono, sizeof(mono), 0);
            if (got < sizeof(mono)) s_playing = false;
        }
        memset((uint8_t *)mono + got, 0, sizeof(mono) - got);
#if CONFIG_M17_USB_AUDIO
        if (usb_audio_speaker_ready()) {
            // The headset's buffer paces this loop.
            if (!usb_audio_write(mono)) vTaskDelay(pdMS_TO_TICKS(20));
            continue;
        }
#endif
        for (size_t i = 0; i < AUDIO_FRAME; i++) {
            stereo[i * 2] = mono[i];
            stereo[i * 2 + 1] = mono[i];
        }
        // Blocks for ~20 ms; the I2S clock paces this loop.
        size_t written;
        i2s_channel_write(s_tx, stereo, sizeof(stereo), &written, portMAX_DELAY);
    }
}

#if CONFIG_M17_USB_AUDIO
// Idles until a USB headset with a microphone is plugged in.
static void mic_task(void *arg)
{
    int16_t mono[AUDIO_FRAME];
    for (;;) {
        if (!usb_audio_mic_ready() || !usb_audio_read(mono)) {
            vTaskDelay(pdMS_TO_TICKS(20));
            continue;
        }
        if (s_loopback) {
            xStreamBufferSend(s_play, mono, sizeof(mono), 0);
        } else if (s_mic_cb) {
            s_mic_cb(mono, AUDIO_FRAME);
        }
    }
}
#endif

esp_err_t audio_init(audio_mic_cb_t mic_cb)
{
    s_mic_cb = mic_cb;
    s_play = xStreamBufferCreate(PLAY_BUF_BYTES, 1);
    ESP_RETURN_ON_FALSE(s_play, ESP_ERR_NO_MEM, TAG, "play buffer");

    ESP_RETURN_ON_ERROR(board_audio_power(true), TAG, "amplifier");
    ESP_RETURN_ON_ERROR(dac_open(), TAG, "DAC");

#if CONFIG_M17_USB_AUDIO
    // Optional: without a headset the board just plays through the DAC.
    esp_err_t err = usb_audio_init();
    if (err != ESP_OK) ESP_LOGW(TAG, "USB headset support unavailable: %s", esp_err_to_name(err));
    xTaskCreate(mic_task, "audio_mic", 4096, NULL, 19, NULL);
#endif

    xTaskCreate(play_task, "audio_play", 4096, NULL, 20, NULL);
    ESP_LOGI(TAG, "Tanmatsu audio running at %d Hz mono (no built-in mic)", AUDIO_RATE);
    return ESP_OK;
}

void audio_play_push(const int16_t *pcm, size_t samples)
{
    xStreamBufferSend(s_play, pcm, samples * sizeof(int16_t), 0);
}

void audio_play_flush(void)
{
    xStreamBufferReset(s_play);
}

bool audio_is_playing(void)
{
    return s_playing;
}

void audio_set_volume(int percent)
{
    // The ES8156's lower half is near silent: map 1..100 onto 50..100, as
    // wadamesh does, so every step of the slider is audible.
    bsp_audio_set_volume(percent <= 0 ? 0.0f : 50.0f + percent * 0.5f);
#if CONFIG_M17_USB_AUDIO
    usb_audio_set_volume(percent);
#endif
}

void audio_set_mic_gain(int db)
{
    // Only a USB headset's microphone, whose gain is its own.
    (void)db;
}

void audio_set_loopback(bool on)
{
    s_loopback = on;
    if (!on) audio_play_flush();
}

bool audio_loopback(void)
{
    return s_loopback;
}
