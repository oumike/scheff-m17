#pragma once

#include <math.h>
#include <stddef.h>
#include <stdint.h>

// Extra gain for received audio, on top of the board's volume: some speakers
// are quiet at 100% even with the codec at full scale. Clips rather than wraps.
static inline void audio_boost_apply(int16_t *pcm, size_t samples, unsigned db)
{
    if (!db) return;
    float gain = powf(10.0f, db / 20.0f);
    for (size_t i = 0; i < samples; i++) {
        float x = pcm[i] * gain;
        pcm[i] = x > 32767.0f ? 32767 : x < -32768.0f ? -32768 : (int16_t)x;
    }
}
