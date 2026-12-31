import unittest

from host_harness import COMMON, header, implementation, run_c


def program(body):
    return (COMMON + header("main/m17_proto.h") + implementation("main/m17_proto.c")
            + "\nint main(void) {\n" + body + "\nreturn 0;\n}\n")


class M17ProtoTests(unittest.TestCase):
    def test_base40_matches_reference_vectors_and_round_trips(self):
        run_c(program(r"""
            uint8_t b[6]; char out[M17_CALL_MAX + 1];
            const uint8_t n0call[6] = {0x00, 0x00, 0x4B, 0x13, 0xD1, 0x06};
            const uint8_t w2fbi[6] = {0x00, 0x00, 0x01, 0x61, 0xAE, 0x1F};
            assert(m17_encode_call("N0CALL", b) && !memcmp(b, n0call, 6));
            assert(m17_encode_call("W2FBI", b) && !memcmp(b, w2fbi, 6));
            const char *calls[] = {"N0CALL", "W2FBI", "M17-M17 C", "URF270  A", "AB1CD/P", "@ALL"};
            for (size_t i = 0; i < sizeof(calls) / sizeof(*calls); i++) {
                assert(m17_encode_call(calls[i], b));
                m17_decode_call(b, out);
                assert(!strcmp(out, calls[i]));
            }
            assert(!m17_encode_call("TOOLONGCALL", b));
            assert(!m17_encode_call("n0call", b));
        """))

    def test_call_validation_follows_mrefd_client_rule(self):
        run_c(program(r"""
            const char *good[] = {"N0CALL", "W2FBI", "VE3ABC", "G4KLX", "2E0ABC", "EA/G4KLX", "N0CALL-7", "N0CALL/P"};
            const char *bad[] = {"", "ABC", "12345", "N0", "M17-M17", "@ALL", "N0CALL!"};
            for (size_t i = 0; i < sizeof(good) / sizeof(*good); i++) assert(m17_call_valid(good[i]));
            for (size_t i = 0; i < sizeof(bad) / sizeof(*bad); i++) assert(!m17_call_valid(bad[i]));
        """))

    def test_control_packets(self):
        run_c(program(r"""
            uint8_t b[M17_CONN_LEN];
            assert(m17_build_conn(b, "N0CALL", 'C', false) == M17_CONN_LEN);
            assert(!memcmp(b, "CONN", 4) && b[10] == 'C');
            assert(m17_build_conn(b, "N0CALL", 'A', true) == M17_CONN_LEN && !memcmp(b, "LSTN", 4));
            assert(m17_build_pong(b, "N0CALL") == M17_PING_LEN && !memcmp(b, "PONG", 4));
            assert(m17_build_disc(b, "N0CALL") == M17_PING_LEN && !memcmp(b, "DISC", 4));
            assert(m17_parse((const uint8_t *)"ACKN", 4, NULL) == M17_PKT_ACKN);
            assert(m17_parse((const uint8_t *)"NACK", 4, NULL) == M17_PKT_NACK);
            assert(m17_parse((const uint8_t *)"DISC", 4, NULL) == M17_PKT_DISC);
            memcpy(b, "PING", 4);
            assert(m17_parse(b, M17_PING_LEN, NULL) == M17_PKT_PING);
            assert(m17_parse((const uint8_t *)"XXXX", 4, NULL) == M17_PKT_INVALID);
        """))

    def test_voice_frame_round_trips_and_rejects_bad_crc(self):
        run_c(program(r"""
            uint8_t dst[6], src[6], pkt[M17_FRAME_LEN], payload[M17_PAYLOAD_LEN];
            char d[M17_CALL_MAX + 1];
            m17_reflector_dst("M17-M17", 'C', d);
            assert(!strcmp(d, "M17-M17 C"));
            assert(m17_encode_call(d, dst) && m17_encode_call("N0CALL", src));
            for (int i = 0; i < M17_PAYLOAD_LEN; i++) payload[i] = i * 7;
            assert(m17_build_frame(pkt, 0xBEEF, dst, src, 5, true, payload) == M17_FRAME_LEN);
            m17_frame_t f;
            assert(m17_parse(pkt, sizeof(pkt), &f) == M17_PKT_VOICE);
            assert(f.stream_id == 0xBEEF && f.frame == 5 && f.last && f.codec == M17_CODEC_3200);
            assert(!strcmp(f.src, "N0CALL") && !strcmp(f.dst, "M17-M17 C"));
            assert(!memcmp(f.payload, payload, sizeof(payload)));
            assert(m17_parse(pkt, sizeof(pkt) - 1, &f) == M17_PKT_INVALID);
            pkt[40] ^= 1;
            assert(m17_parse(pkt, sizeof(pkt), &f) == M17_PKT_INVALID);
        """))

    def test_crc_reference_values(self):
        # Values from the M17 specification's CRC test vectors.
        run_c(program(r"""
            assert(m17_crc((const uint8_t *)"", 0) == 0xFFFF);
            assert(m17_crc((const uint8_t *)"A", 1) == 0x206E);
            assert(m17_crc((const uint8_t *)"123456789", 9) == 0x772B);
        """))

    def test_type_codec_handles_legacy_and_encrypted(self):
        run_c(program(r"""
            assert(m17_type_codec(M17_TYPE_VOICE_3200) == M17_CODEC_3200);
            assert(m17_type_codec(0x0007) == M17_CODEC_1600);
            assert(m17_type_codec(0x0005 | 0x0008) == M17_CODEC_NONE);
            assert(m17_type_codec(0x0001) == M17_CODEC_NONE);
        """))

    def test_audio_boost_scales_and_clips(self):
        run_c('#include <assert.h>\n#include <math.h>\n#include <stdint.h>\n#include <stddef.h>\n'
              + header("main/audio_boost.h") + r"""
int main(void) {
    int16_t pcm[] = {1000, -1000, 20000, -20000, 0, 32767, -32768};
    audio_boost_apply(pcm, 7, 0);
    assert(pcm[0] == 1000 && pcm[2] == 20000);
    audio_boost_apply(pcm, 7, 6);  // about 2x below the knee
    assert(pcm[0] > 1990 && pcm[0] < 2000 && pcm[1] < -1990 && pcm[1] > -2000);
    // Above it, loud samples are limited short of wrapping, and keep their order.
    assert(pcm[2] > 30000 && pcm[2] < pcm[5] && pcm[5] <= 32767);
    assert(pcm[3] < -30000 && pcm[3] > pcm[6] && pcm[6] >= -32767);
    assert(pcm[4] == 0);
    int16_t full[] = {32767, -32768};
    audio_boost_apply(full, 2, 24);
    assert(full[0] <= 32767 && full[0] > 32000 && full[1] >= -32767 && full[1] < -32000);
}
""", extra=["-lm"])


if __name__ == "__main__":
    unittest.main()
