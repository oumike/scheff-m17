#pragma once

// C interface to the Codec 2 port in src/ (3200 and 1600 bit/s modes, 8 kHz).
// 3200: 160 samples (20 ms) <-> 8 bytes. 1600: 320 samples (40 ms) <-> 8 bytes.
// Encoding and decoding use several KB of stack; call from a task with 16 KB+.

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct codec2_c codec2_c_t;

codec2_c_t *codec2_c_create(bool is_3200);
void codec2_c_destroy(codec2_c_t *c);
int codec2_c_samples_per_frame(codec2_c_t *c);
void codec2_c_encode(codec2_c_t *c, uint8_t bits[8], const int16_t *pcm);
void codec2_c_decode(codec2_c_t *c, int16_t *pcm, const uint8_t bits[8]);

#ifdef __cplusplus
}
#endif
