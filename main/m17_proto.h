#pragma once

// M17 reflector protocol over UDP (mrefd, URF, VEX): packet layouts, base-40
// callsigns and the M17 CRC. No I/O, so it builds and tests on the host.
// See https://github.com/n7tae/mrefd/blob/master/Packet-Description.md

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define M17_DEFAULT_PORT 17000
#define M17_CALL_MAX     9   // base-40 characters in an encoded address

#define M17_CONN_LEN  11  // "CONN"/"LSTN" + callsign + module
#define M17_PING_LEN  10  // "PING"/"PONG"/"DISC" + callsign
#define M17_TAG_LEN   4   // bare "ACKN", "NACK", "DISC"
#define M17_FRAME_LEN 54

#define M17_LAST_FRAME   0x8000
#define M17_PAYLOAD_LEN  16  // two 8-byte Codec 2 3200 frames (40 ms)

// TYPE: stream, Codec 2 3200 voice, no encryption (the legacy layout mvoice
// and most clients send).
#define M17_TYPE_VOICE_3200 0x0005

typedef enum {
    M17_PKT_INVALID,
    M17_PKT_ACKN,
    M17_PKT_NACK,
    M17_PKT_PING,
    M17_PKT_DISC,
    M17_PKT_VOICE,
} m17_pkt_t;

typedef enum {
    M17_CODEC_NONE,  // not voice, or encrypted
    M17_CODEC_3200,
    M17_CODEC_1600,  // 8 bytes of voice then 8 bytes of data
} m17_codec_t;

typedef struct {
    uint16_t stream_id;
    char dst[M17_CALL_MAX + 1];
    char src[M17_CALL_MAX + 1];
    uint16_t type;
    uint16_t frame;  // without M17_LAST_FRAME
    bool last;
    m17_codec_t codec;
    uint8_t payload[M17_PAYLOAD_LEN];
} m17_frame_t;

// Encodes `call` (upper case, characters from the base-40 alphabet, at most
// 9) into 6 big-endian bytes. "@ALL" encodes the broadcast address. Returns
// false for an unencodable callsign.
bool m17_encode_call(const char *call, uint8_t out[6]);
// Decodes 6 bytes into `out`, trailing spaces trimmed. Broadcast is "@ALL";
// reserved values give "".
void m17_decode_call(const uint8_t in[6], char out[M17_CALL_MAX + 1]);

// CRC-16 with polynomial 0x5935 and initial value 0xFFFF.
uint16_t m17_crc(const uint8_t *data, size_t len);

// True for a callsign mrefd accepts as a client and as a stream source (its
// clientRegEx): optional prefix with "/", then digit? + 1-2 letters + 1-2
// digits + 1-4 letters, then an optional suffix after " ", "-", "/" or ".".
bool m17_call_valid(const char *call);

size_t m17_build_conn(uint8_t out[M17_CONN_LEN], const char *call, char module, bool listen_only);
size_t m17_build_pong(uint8_t out[M17_PING_LEN], const char *call);
size_t m17_build_disc(uint8_t out[M17_PING_LEN], const char *call);

// Builds a voice frame (fills in the CRC).
size_t m17_build_frame(uint8_t out[M17_FRAME_LEN], uint16_t stream_id, const uint8_t dst[6], const uint8_t src[6],
                       uint16_t frame, bool last, const uint8_t payload[M17_PAYLOAD_LEN]);

// Classifies a datagram from the reflector. Voice frames are parsed into
// `frame` (may be NULL) and rejected if their CRC or length is wrong.
m17_pkt_t m17_parse(const uint8_t *buf, size_t len, m17_frame_t *frame);

// The codec a TYPE field carries, for both the legacy layout (data type in
// bits 1-2, encryption in bits 3-4) and the v3 layout (payload type in the
// top nibble, encryption in bits 9-10 of the low byte pair).
m17_codec_t m17_type_codec(uint16_t type);

// Destination for a reflector module: the designator padded to 8 characters,
// then the module letter (e.g. "M17-M17 C", "URF270  A").
void m17_reflector_dst(const char *designator, char module, char out[M17_CALL_MAX + 1]);
