#include "m17_proto.h"

#include <string.h>

static const char ALPHABET[] = " ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-/.";

#define BASE40_MAX   262144000000000ULL  // 40^9
#define ADDR_BROADCAST 0xFFFFFFFFFFFFULL

bool m17_encode_call(const char *call, uint8_t out[6])
{
    uint64_t addr = 0;
    size_t len = strlen(call);
    if (!strcmp(call, "@ALL")) {
        addr = ADDR_BROADCAST;
    } else {
        if (len > M17_CALL_MAX) return false;
        // The first character is the least significant digit.
        for (size_t i = len; i-- > 0;) {
            const char *p = call[i] ? strchr(ALPHABET, call[i]) : NULL;
            if (!p) return false;
            addr = addr * 40 + (uint64_t)(p - ALPHABET);
        }
    }
    for (int i = 5; i >= 0; i--) {
        out[i] = addr & 0xff;
        addr >>= 8;
    }
    return true;
}

void m17_decode_call(const uint8_t in[6], char out[M17_CALL_MAX + 1])
{
    uint64_t addr = 0;
    for (int i = 0; i < 6; i++) addr = addr << 8 | in[i];
    out[0] = 0;
    if (addr == ADDR_BROADCAST) {
        strcpy(out, "@ALL");
        return;
    }
    if (addr >= BASE40_MAX) return;
    size_t n = 0;
    while (addr && n < M17_CALL_MAX) {
        out[n++] = ALPHABET[addr % 40];
        addr /= 40;
    }
    while (n && out[n - 1] == ' ') n--;
    out[n] = 0;
}

uint16_t m17_crc(const uint8_t *data, size_t len)
{
    uint16_t crc = 0xFFFF;
    for (size_t i = 0; i < len; i++) {
        crc ^= (uint16_t)data[i] << 8;
        for (int b = 0; b < 8; b++) crc = crc & 0x8000 ? (uint16_t)(crc << 1) ^ 0x5935 : (uint16_t)(crc << 1);
    }
    return crc;
}

static bool is_upper(char c) { return c >= 'A' && c <= 'Z'; }
static bool is_digit(char c) { return c >= '0' && c <= '9'; }

// Matches [0-9]?[A-Z]{1,2}[0-9]{min_d,max_d} at `p`, then calls `rest`;
// tries every split so the regex's backtracking is reproduced exactly.
static bool match_base(const char *p, int min_d, int max_d, bool (*rest)(const char *))
{
    for (int lead = 0; lead <= 1; lead++) {
        if (lead && !is_digit(p[0])) break;
        const char *q = p + lead;
        for (int letters = 1; letters <= 2; letters++) {
            int ok = 1;
            for (int i = 0; i < letters; i++) ok &= is_upper(q[i]);
            if (!ok) break;
            const char *r = q + letters;
            for (int digits = 0; digits <= max_d; digits++) {
                if (digits && !is_digit(r[digits - 1])) break;
                if (digits >= min_d && rest(r + digits)) return true;
            }
        }
    }
    return false;
}

static bool is_suffix_char(char c)
{
    // [A-Z0-9 -/\.]: inside the bracket, " -/" is the range space..slash.
    return is_upper(c) || is_digit(c) || (c >= ' ' && c <= '/') || c == '.';
}

static bool match_tail(const char *p)
{
    // [A-Z]{1,4}([ -/\.][A-Z0-9 -/\.]*)?$
    for (int letters = 1; letters <= 4; letters++) {
        if (!is_upper(p[letters - 1])) return false;
        const char *s = p + letters;
        if (!*s) return true;
        if ((*s >= ' ' && *s <= '/') || *s == '.') {
            const char *t = s + 1;
            while (*t && is_suffix_char(*t)) t++;
            if (!*t) return true;
        }
    }
    return false;
}

static bool match_main(const char *p)
{
    return match_base(p, 1, 2, match_tail);
}

static bool match_prefix(const char *p)
{
    return *p == '/' && match_main(p + 1);
}

bool m17_call_valid(const char *call)
{
    if (!call || !*call || strlen(call) > M17_CALL_MAX) return false;
    for (const char *c = call; *c; c++) {
        if (!strchr(ALPHABET, *c)) return false;
    }
    return match_main(call) || match_base(call, 0, 2, match_prefix);
}

static size_t build_tagged(uint8_t *out, const char *tag, const char *call)
{
    memcpy(out, tag, 4);
    if (!m17_encode_call(call, out + 4)) memset(out + 4, 0, 6);
    return 10;
}

size_t m17_build_conn(uint8_t out[M17_CONN_LEN], const char *call, char module, bool listen_only)
{
    build_tagged(out, listen_only ? "LSTN" : "CONN", call);
    out[10] = (uint8_t)module;
    return M17_CONN_LEN;
}

size_t m17_build_pong(uint8_t out[M17_PING_LEN], const char *call)
{
    return build_tagged(out, "PONG", call);
}

size_t m17_build_disc(uint8_t out[M17_PING_LEN], const char *call)
{
    return build_tagged(out, "DISC", call);
}

size_t m17_build_frame(uint8_t out[M17_FRAME_LEN], uint16_t stream_id, const uint8_t dst[6], const uint8_t src[6],
                       uint16_t frame, bool last, const uint8_t payload[M17_PAYLOAD_LEN])
{
    memcpy(out, "M17 ", 4);
    out[4] = stream_id >> 8;
    out[5] = stream_id;
    memcpy(out + 6, dst, 6);
    memcpy(out + 12, src, 6);
    out[18] = M17_TYPE_VOICE_3200 >> 8;
    out[19] = M17_TYPE_VOICE_3200 & 0xff;
    memset(out + 20, 0, 14);  // META
    frame &= 0x7fff;
    if (last) frame |= M17_LAST_FRAME;
    out[34] = frame >> 8;
    out[35] = frame;
    memcpy(out + 36, payload, M17_PAYLOAD_LEN);
    uint16_t crc = m17_crc(out, 52);
    out[52] = crc >> 8;
    out[53] = crc;
    return M17_FRAME_LEN;
}

m17_codec_t m17_type_codec(uint16_t type)
{
    if (type & 0xf000) {
        if ((type >> 9) & 0x7) return M17_CODEC_NONE;
        switch (type >> 12) {
        case 2: return M17_CODEC_3200;
        case 3: return M17_CODEC_1600;
        default: return M17_CODEC_NONE;
        }
    }
    if (!(type & 1) || ((type >> 3) & 0x3)) return M17_CODEC_NONE;
    switch ((type >> 1) & 0x3) {
    case 2: return M17_CODEC_3200;
    case 3: return M17_CODEC_1600;
    default: return M17_CODEC_NONE;
    }
}

m17_pkt_t m17_parse(const uint8_t *buf, size_t len, m17_frame_t *frame)
{
    if (len < 4) return M17_PKT_INVALID;
    if (!memcmp(buf, "ACKN", 4)) return M17_PKT_ACKN;
    if (!memcmp(buf, "NACK", 4)) return M17_PKT_NACK;
    if (!memcmp(buf, "PING", 4)) return len >= M17_PING_LEN ? M17_PKT_PING : M17_PKT_INVALID;
    if (!memcmp(buf, "DISC", 4)) return M17_PKT_DISC;
    if (memcmp(buf, "M17 ", 4) || len != M17_FRAME_LEN) return M17_PKT_INVALID;
    if (m17_crc(buf, 52) != ((uint16_t)buf[52] << 8 | buf[53])) return M17_PKT_INVALID;
    if (frame) {
        frame->stream_id = (uint16_t)buf[4] << 8 | buf[5];
        m17_decode_call(buf + 6, frame->dst);
        m17_decode_call(buf + 12, frame->src);
        frame->type = (uint16_t)buf[18] << 8 | buf[19];
        uint16_t fn = (uint16_t)buf[34] << 8 | buf[35];
        frame->last = fn & M17_LAST_FRAME;
        frame->frame = fn & 0x7fff;
        frame->codec = m17_type_codec(frame->type);
        memcpy(frame->payload, buf + 36, M17_PAYLOAD_LEN);
    }
    return M17_PKT_VOICE;
}

void m17_reflector_dst(const char *designator, char module, char out[M17_CALL_MAX + 1])
{
    size_t n = strlen(designator);
    if (n > 8) n = 8;
    memcpy(out, designator, n);
    while (n < 8) out[n++] = ' ';
    out[8] = module;
    out[9] = 0;
}
