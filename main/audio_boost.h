#pragma once

#include <math.h>
#include <stddef.h>
#include <stdint.h>

// Extra gain for received audio, on top of the board's volume: some speakers
// are quiet at 100% even with the codec at full scale. Up to AUDIO_BOOST_KNEE
// of full scale it is plain gain; louder peaks are rounded off towards full
// scale (a soft limiter) instead of clipping flat, which sounds much harsher.
#define AUDIO_BOOST_KNEE 0.6f

static inline void audio_boost_apply(int16_t *pcm, size_t samples, unsigned db)
{
    if (!db) return;
    const float gain = powf(10.0f, db / 20.0f) / 32768.0f, k = AUDIO_BOOST_KNEE;
    for (size_t i = 0; i < samples; i++) {
        float x = pcm[i] * gain, a = fabsf(x);
        if (a > k) a = k + (1.0f - k) * tanhf((a - k) / (1.0f - k));
        float y = copysignf(a, x) * 32767.0f;
        pcm[i] = (int16_t)lrintf(y);
    }
}
