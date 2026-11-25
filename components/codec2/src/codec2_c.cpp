#include "codec2_c.h"

#include <new>
#include "codec2.h"

struct codec2_c {
    CCodec2 codec;
    explicit codec2_c(bool is_3200) : codec(is_3200) {}
};

codec2_c_t *codec2_c_create(bool is_3200)
{
    return new (std::nothrow) codec2_c(is_3200);
}

void codec2_c_destroy(codec2_c_t *c)
{
    delete c;
}

int codec2_c_samples_per_frame(codec2_c_t *c)
{
    return c->codec.codec2_samples_per_frame();
}

void codec2_c_encode(codec2_c_t *c, uint8_t bits[8], const int16_t *pcm)
{
    c->codec.codec2_encode(bits, pcm);
}

void codec2_c_decode(codec2_c_t *c, int16_t *pcm, const uint8_t bits[8])
{
    c->codec.codec2_decode(pcm, bits);
}
