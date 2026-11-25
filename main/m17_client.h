#pragma once

// M17 reflector client: links one module of an M17 reflector (mrefd, URF or
// VEX) over UDP, plays received Codec 2 voice and transmits the microphone
// while PTT is held. Half duplex, one link at a time.

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"
#include "m17_proto.h"

typedef enum {
    M17_IDLE,
    M17_CONNECTING,
    M17_CONNECTED,
} m17_state_t;

typedef struct {
    m17_state_t state;
    char reflector[16];              // designator, e.g. "M17-M17"
    char module;                     // 'A'..'Z'
    char talker[M17_CALL_MAX + 1];   // current (or last) talker
    bool receiving;
    bool ptt;
    uint32_t rx_frames, tx_frames;
    char end_reason[48];
} m17_status_t;

#define M17_HEARD_MAX 8

typedef struct {
    char call[M17_CALL_MAX + 1];
    uint32_t seconds_ago;
    uint32_t duration_s;
    bool active;
} m17_heard_t;

esp_err_t m17_client_init(void);

// Starts linking `module` of a reflector at `host` (DNS name or IPv4) and
// `port` (0 for the default). Resolving the host blocks, so call it from a
// worker task or the console. ESP_ERR_INVALID_STATE if already linked,
// ESP_ERR_NOT_FOUND if the host doesn't resolve, ESP_ERR_INVALID_ARG for a
// bad module or a callsign reflectors would reject.
esp_err_t m17_client_connect(const char *designator, const char *host, uint16_t port, char module);
void m17_client_disconnect(void);

void m17_client_set_ptt(bool on);
bool m17_client_ptt(void);

void m17_client_get_status(m17_status_t *out);
// Most recent first; returns the number copied.
size_t m17_client_get_heard(m17_heard_t *out, size_t max);

// Microphone frames (AUDIO_FRAME samples at 8 kHz), from the audio task.
void m17_client_mic_frame(const int16_t *pcm, size_t samples);
