#include "m17_client.h"

#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/stream_buffer.h"
#include "freertos/task.h"
#include "freertos/idf_additions.h"
#include "codec2_c.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "lwip/inet.h"
#include "lwip/netdb.h"
#include "lwip/sockets.h"
#include "audio.h"
#include "audio_boost.h"
#include "settings.h"
#include "mem_caps.h"

static const char *TAG = "m17";

#define CONN_INTERVAL_US  (1000 * 1000LL)
#define CONN_TRIES        5
#define LINK_TIMEOUT_US   (30 * 1000 * 1000LL)  // reflectors ping every 3 s
#define RX_HOLD_US        (300 * 1000LL)
// A stream that stops without its last frame is over after this long.
#define STREAM_TIMEOUT_US (1000 * 1000LL)
#define TX_SAMPLES        (2 * AUDIO_FRAME)     // one frame: 40 ms
// Codec 2 needs several KB of stack for its FFTs and analysis buffers.
#define CODEC_STACK       (24 * 1024)

static struct {
    SemaphoreHandle_t lock;
    int fd;
    struct sockaddr_in peer;

    volatile m17_state_t state;
    char reflector[16];
    char module;
    char call[M17_CALL_MAX + 1];
    uint8_t src_addr[6], dst_addr[6];
    char end_reason[48];
    int tries;
    int64_t next_conn_us, last_rx_us;
    uint32_t rx_frames, tx_frames;

    // Receive: the stream being played. Others are ignored until it ends.
    uint16_t rx_stream;
    bool rx_active;
    int64_t rx_last_us;
    char talker[M17_CALL_MAX + 1];
    m17_heard_t heard[M17_HEARD_MAX];
    int64_t heard_start_us[M17_HEARD_MAX], heard_last_us[M17_HEARD_MAX];
    size_t heard_count;
    codec2_c_t *dec3200, *dec1600;

    // Transmit: the mic task feeds tx_buf while PTT is held; tx_task encodes.
    volatile bool ptt;
    StreamBufferHandle_t tx_buf;
    codec2_c_t *enc;
} q;

/* ---- helpers (call with q.lock held unless noted) ---- */

static void send_peer(const void *buf, size_t len)
{
    if (sendto(q.fd, buf, len, 0, (struct sockaddr *)&q.peer, sizeof(q.peer)) < 0) {
        ESP_LOGW(TAG, "sendto failed: errno %d", errno);
    }
}

static void heard_end_locked(void)
{
    if (q.heard_count && q.heard[0].active) q.heard[0].active = false;
}

static void heard_start_locked(const char *call, int64_t now)
{
    size_t i = 0;
    while (i < q.heard_count && strcmp(q.heard[i].call, call)) i++;
    if (i == q.heard_count) {
        if (q.heard_count < M17_HEARD_MAX) q.heard_count++;
        i = q.heard_count - 1;
    }
    // Move it to the front.
    memmove(&q.heard[1], &q.heard[0], i * sizeof(q.heard[0]));
    memmove(&q.heard_start_us[1], &q.heard_start_us[0], i * sizeof(q.heard_start_us[0]));
    memmove(&q.heard_last_us[1], &q.heard_last_us[0], i * sizeof(q.heard_last_us[0]));
    memset(&q.heard[0], 0, sizeof(q.heard[0]));
    strlcpy(q.heard[0].call, call, sizeof(q.heard[0].call));
    q.heard[0].active = true;
    q.heard_start_us[0] = q.heard_last_us[0] = now;
}

static void rx_end_locked(void)
{
    if (!q.rx_active) return;
    q.rx_active = false;
    heard_end_locked();
}

static void set_idle(const char *why)
{
    if (q.state == M17_IDLE) return;
    printf("\n*** Unlinked from %s %c (%s)\n", q.reflector, q.module, why);
    strlcpy(q.end_reason, why, sizeof(q.end_reason));
    q.state = M17_IDLE;
    q.ptt = false;
    rx_end_locked();
    audio_play_flush();
}

/* ---- receiving ---- */

static void decode_and_play(const m17_frame_t *f)
{
    int16_t pcm[TX_SAMPLES];
    if (f->codec == M17_CODEC_3200) {
        codec2_c_decode(q.dec3200, pcm, f->payload);
        codec2_c_decode(q.dec3200, pcm + AUDIO_FRAME, f->payload + 8);
    } else if (f->codec == M17_CODEC_1600) {
        codec2_c_decode(q.dec1600, pcm, f->payload);
    } else {
        return;
    }
    unsigned boost = g_settings.boost;  // the console's 'set boost' takes any byte
    audio_boost_apply(pcm, TX_SAMPLES, boost > SETTINGS_BOOST_MAX ? SETTINGS_BOOST_MAX : boost);
    audio_play_push(pcm, TX_SAMPLES);
}

static void handle_voice(const m17_frame_t *f, int64_t now)
{
    xSemaphoreTake(q.lock, portMAX_DELAY);
    bool play = false;
    if (q.state == M17_CONNECTED) {
        if (q.rx_active && f->stream_id != q.rx_stream && now - q.rx_last_us < STREAM_TIMEOUT_US) {
            // Someone else's stream overlapping the current one.
        } else {
            if (!q.rx_active || f->stream_id != q.rx_stream) {
                rx_end_locked();
                q.rx_active = true;
                q.rx_stream = f->stream_id;
                strlcpy(q.talker, f->src[0] ? f->src : "?", sizeof(q.talker));
                heard_start_locked(q.talker, now);
                printf("\n*** %s talking\n", q.talker);
            }
            q.rx_last_us = now;
            q.heard_last_us[0] = now;
            q.rx_frames++;
            // Half duplex: don't play while we're transmitting.
            play = !q.ptt && f->codec != M17_CODEC_NONE;
            if (f->last) rx_end_locked();
        }
    }
    xSemaphoreGive(q.lock);
    // Decoding takes a few ms; keep it outside the lock.
    if (play) decode_and_play(f);
}

static void handle_packet(const uint8_t *buf, size_t len)
{
    static m17_frame_t frame;
    int64_t now = esp_timer_get_time();
    m17_pkt_t type = m17_parse(buf, len, &frame);
    if (type == M17_PKT_INVALID) return;

    if (type == M17_PKT_VOICE) {
        xSemaphoreTake(q.lock, portMAX_DELAY);
        q.last_rx_us = now;
        xSemaphoreGive(q.lock);
        handle_voice(&frame, now);
        return;
    }

    xSemaphoreTake(q.lock, portMAX_DELAY);
    q.last_rx_us = now;
    switch (type) {
    case M17_PKT_ACKN:
        if (q.state == M17_CONNECTING) {
            q.state = M17_CONNECTED;
            q.rx_frames = q.tx_frames = 0;
            printf("\n*** Linked to %s %c\n", q.reflector, q.module);
        }
        break;
    case M17_PKT_NACK:
        if (q.state == M17_CONNECTING) set_idle("refused by the reflector");
        break;
    case M17_PKT_PING:
        if (q.state == M17_CONNECTED) {
            uint8_t pong[M17_PING_LEN];
            send_peer(pong, m17_build_pong(pong, q.call));
        }
        break;
    case M17_PKT_DISC:
        set_idle("reflector closed the link");
        break;
    default:
        break;
    }
    xSemaphoreGive(q.lock);
}

static void timers(void)
{
    int64_t now = esp_timer_get_time();
    xSemaphoreTake(q.lock, portMAX_DELAY);
    if (q.state == M17_CONNECTING && now >= q.next_conn_us) {
        if (++q.tries > CONN_TRIES) {
            set_idle("no answer");
        } else {
            uint8_t conn[M17_CONN_LEN];
            send_peer(conn, m17_build_conn(conn, q.call, q.module, false));
            q.next_conn_us = now + CONN_INTERVAL_US;
        }
    }
    if (q.state == M17_CONNECTED && now - q.last_rx_us > LINK_TIMEOUT_US) set_idle("link timeout");
    if (q.rx_active && now - q.rx_last_us > STREAM_TIMEOUT_US) rx_end_locked();
    xSemaphoreGive(q.lock);
}

static void net_task(void *arg)
{
    static uint8_t buf[512];
    for (;;) {
        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET(q.fd, &rfds);
        struct timeval tv = {.tv_sec = 0, .tv_usec = 100000};
        if (select(q.fd + 1, &rfds, NULL, NULL, &tv) > 0) {
            struct sockaddr_in from;
            socklen_t fl = sizeof(from);
            int n = recvfrom(q.fd, buf, sizeof(buf), 0, (struct sockaddr *)&from, &fl);
            if (n > 0 && q.state != M17_IDLE && from.sin_addr.s_addr == q.peer.sin_addr.s_addr &&
                from.sin_port == q.peer.sin_port) {
                handle_packet(buf, n);
            }
        }
        timers();
    }
}

/* ---- transmitting ---- */

static uint16_t s_tx_stream, s_tx_fn;
static bool s_tx_active;

static void send_voice(const int16_t *pcm, bool last)
{
    uint8_t payload[M17_PAYLOAD_LEN], pkt[M17_FRAME_LEN];
    codec2_c_encode(q.enc, payload, pcm);
    codec2_c_encode(q.enc, payload + 8, pcm + AUDIO_FRAME);
    xSemaphoreTake(q.lock, portMAX_DELAY);
    if (q.state == M17_CONNECTED) {
        m17_build_frame(pkt, s_tx_stream, q.dst_addr, q.src_addr, s_tx_fn++, last, payload);
        send_peer(pkt, sizeof(pkt));
        q.tx_frames++;
    }
    xSemaphoreGive(q.lock);
}

static void tx_task(void *arg)
{
    static int16_t pcm[TX_SAMPLES];
    size_t fill = 0;  // bytes
    for (;;) {
        size_t got = xStreamBufferReceive(q.tx_buf, (uint8_t *)pcm + fill, sizeof(pcm) - fill, pdMS_TO_TICKS(60));
        fill += got;
        if (got && !s_tx_active) {
            s_tx_active = true;
            s_tx_stream = esp_random() & 0xffff;
            if (!s_tx_stream) s_tx_stream = 1;
            s_tx_fn = 0;
        }
        if (fill == sizeof(pcm)) {
            send_voice(pcm, false);
            fill = 0;
        }
        if (s_tx_active && !q.ptt && !xStreamBufferBytesAvailable(q.tx_buf)) {
            // End of the over: the rest padded with silence, marked last.
            memset((uint8_t *)pcm + fill, 0, sizeof(pcm) - fill);
            send_voice(pcm, true);
            fill = 0;
            s_tx_active = false;
        }
    }
}

/* ---- public API ---- */

esp_err_t m17_client_init(void)
{
    q.lock = xSemaphoreCreateMutex();
    q.tx_buf = xStreamBufferCreate(AUDIO_RATE * sizeof(int16_t) / 2, 1);  // 500 ms
    q.enc = codec2_c_create(true);
    q.dec3200 = codec2_c_create(true);
    q.dec1600 = codec2_c_create(false);
    if (!q.lock || !q.tx_buf || !q.enc || !q.dec3200 || !q.dec1600) return ESP_ERR_NO_MEM;

    // An ephemeral local port: the reflector replies to it, which is also
    // what gets the replies through a NAT.
    q.fd = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (q.fd < 0) return ESP_FAIL;
    struct sockaddr_in addr = {.sin_family = AF_INET, .sin_port = 0, .sin_addr.s_addr = htonl(INADDR_ANY)};
    if (bind(q.fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        close(q.fd);
        q.fd = -1;
        return ESP_FAIL;
    }
    // Codec 2 needs deep stacks; keep them in PSRAM so internal RAM is left for
    // Wi-Fi, TLS and SD DMA. Neither task touches flash.
    if (xTaskCreateWithCaps(net_task, "m17_net", CODEC_STACK, NULL, 18, NULL, MALLOC_CAP_LARGE) != pdPASS ||
        xTaskCreateWithCaps(tx_task, "m17_tx", CODEC_STACK, NULL, 17, NULL, MALLOC_CAP_LARGE) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

esp_err_t m17_client_connect(const char *designator, const char *host, uint16_t port, char module)
{
    if (module >= 'a' && module <= 'z') module -= 'a' - 'A';
    if (module < 'A' || module > 'Z' || !host || !host[0]) return ESP_ERR_INVALID_ARG;
    if (!m17_call_valid(g_settings.callsign)) {
        printf("Callsign '%s' would be rejected by reflectors; set a valid one first\n", g_settings.callsign);
        return ESP_ERR_INVALID_ARG;
    }
    if (q.state != M17_IDLE) return ESP_ERR_INVALID_STATE;

    struct addrinfo hints = {.ai_family = AF_INET, .ai_socktype = SOCK_DGRAM}, *res = NULL;
    if (getaddrinfo(host, NULL, &hints, &res) != 0 || !res) {
        printf("Couldn't resolve %s\n", host);
        return ESP_ERR_NOT_FOUND;
    }
    struct sockaddr_in peer = *(struct sockaddr_in *)res->ai_addr;
    freeaddrinfo(res);
    peer.sin_port = htons(port ? port : M17_DEFAULT_PORT);

    char dst[M17_CALL_MAX + 1];
    const char *name = designator && designator[0] ? designator : host;

    xSemaphoreTake(q.lock, portMAX_DELAY);
    if (q.state != M17_IDLE) {
        xSemaphoreGive(q.lock);
        return ESP_ERR_INVALID_STATE;
    }
    q.peer = peer;
    strlcpy(q.reflector, name, sizeof(q.reflector));
    q.module = module;
    strlcpy(q.call, g_settings.callsign, sizeof(q.call));
    m17_encode_call(q.call, q.src_addr);
    m17_reflector_dst(designator && designator[0] ? designator : "@ALL", module, dst);
    if (!designator || !designator[0] || !m17_encode_call(dst, q.dst_addr)) m17_encode_call("@ALL", q.dst_addr);
    q.end_reason[0] = 0;
    q.talker[0] = 0;
    q.heard_count = 0;
    q.rx_active = false;
    q.tries = 0;
    q.next_conn_us = 0;  // send CONN on the next timer tick
    q.last_rx_us = esp_timer_get_time();
    q.state = M17_CONNECTING;
    xSemaphoreGive(q.lock);

    printf("Linking %s module %c at %s:%u as %s...\n", name, module, inet_ntoa(peer.sin_addr),
           (unsigned)ntohs(peer.sin_port), g_settings.callsign);
    return ESP_OK;
}

void m17_client_disconnect(void)
{
    xSemaphoreTake(q.lock, portMAX_DELAY);
    if (q.state != M17_IDLE) {
        uint8_t disc[M17_PING_LEN];
        send_peer(disc, m17_build_disc(disc, q.call));
        set_idle("local");
    }
    xSemaphoreGive(q.lock);
}

void m17_client_set_ptt(bool on)
{
    if (on && q.state != M17_CONNECTED) return;
    if (on == q.ptt) return;
    q.ptt = on;
    if (on) audio_play_flush();
    printf("\n*** %s\n", on ? "TX" : "RX");
}

bool m17_client_ptt(void)
{
    return q.ptt;
}

void m17_client_get_status(m17_status_t *out)
{
    int64_t now = esp_timer_get_time();
    xSemaphoreTake(q.lock, portMAX_DELAY);
    out->state = q.state;
    strlcpy(out->reflector, q.reflector, sizeof(out->reflector));
    out->module = q.module;
    strlcpy(out->talker, q.talker, sizeof(out->talker));
    out->receiving = q.state == M17_CONNECTED && q.rx_active && now - q.rx_last_us < RX_HOLD_US;
    out->ptt = q.ptt;
    out->rx_frames = q.rx_frames;
    out->tx_frames = q.tx_frames;
    strlcpy(out->end_reason, q.end_reason, sizeof(out->end_reason));
    xSemaphoreGive(q.lock);
}

size_t m17_client_get_heard(m17_heard_t *out, size_t max)
{
    int64_t now = esp_timer_get_time();
    xSemaphoreTake(q.lock, portMAX_DELAY);
    size_t n = q.heard_count < max ? q.heard_count : max;
    for (size_t i = 0; i < n; i++) {
        out[i] = q.heard[i];
        out[i].seconds_ago = (uint32_t)((now - q.heard_last_us[i]) / 1000000);
        out[i].duration_s = (uint32_t)((q.heard_last_us[i] - q.heard_start_us[i] + 500000) / 1000000);
    }
    xSemaphoreGive(q.lock);
    return n;
}

void m17_client_mic_frame(const int16_t *pcm, size_t samples)
{
    if (!q.ptt || q.state != M17_CONNECTED || samples != AUDIO_FRAME) return;
    xStreamBufferSend(q.tx_buf, pcm, samples * sizeof(int16_t), 0);
}
