/* Fuzzes what anyone in radio range can send a Meshtastic node: raw frames, frames encrypted with the channel key (so the protobuf decoders behind the
 * encryption are reached), sealed direct messages, share links and remote-admin requests. Built and run by run.sh (clang, libFuzzer, ASan and UBSan). */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "purr_mt.h"
#include "purr_mt_admin.h"
#include "purr_mt_node.h"
#include "purr_mt_pkc.h"

#define MY_NUM   0x11111111u
#define PEER_NUM 0x22222222u

static const uint8_t *s_d;
static size_t s_n;

static uint8_t take8(void)
{
    if (s_n == 0) {
        return 0;
    }
    s_n--;
    return *s_d++;
}

static uint32_t take32(void)
{
    uint32_t v = 0;
    for (int i = 0; i < 4; i++) {
        v = (v << 8) | take8();
    }
    return v;
}

static size_t take_bytes(uint8_t *out, size_t want)
{
    size_t k = want < s_n ? want : s_n;
    if (k > 0) {
        memcpy(out, s_d, k);
    }
    s_d += k;
    s_n -= k;
    return k;
}

static uint32_t s_rng;
static uint32_t rand_cb(void)
{
    s_rng = s_rng * 1664525u + 1013904223u;
    return s_rng >> 8;
}

/* a signature check that says what the input says, so the code behind it is reached */
static int s_verify_ok;
static int fk_verify(const uint8_t pub[64], const uint8_t hash[32], const uint8_t sig[64])
{
    (void)pub;
    (void)hash;
    (void)sig;
    return s_verify_ok;
}
static const purr_px_ecc_t s_ecc = {.verify = fk_verify};

static uint8_t s_peer_priv[32], s_peer_pub[32];

static size_t build_frame(uint8_t *f, int sealed, const uint8_t *plain, size_t n, purr_mt_t *m, uint32_t id, uint8_t to_me, uint8_t hop)
{
    purr_mt_hdr_t h;
    memset(&h, 0, sizeof(h));
    h.from = PEER_NUM;
    h.to = to_me ? MY_NUM : PURR_MT_BROADCAST;
    h.id = id;
    h.hop_limit = hop & 7;
    h.hop_start = (hop >> 3) & 7;
    h.want_ack = (hop >> 6) & 1;
    if (sealed) {
        h.to = MY_NUM;
        h.channel = 0;
        purr_mt_hdr_put(&h, f);
        int w = purr_mt_pkc_seal(s_peer_priv, m->cfg.pub, h.from, h.id, take32(), plain, n, f + PURR_MT_HDR_LEN);
        return w > 0 ? PURR_MT_HDR_LEN + (size_t)w : 0;
    }
    h.channel = m->cfg.channels[0].hash;
    purr_mt_hdr_put(&h, f);
    memcpy(f + PURR_MT_HDR_LEN, plain, n);
    purr_mt_crypt(m->cfg.channels[0].key, m->cfg.channels[0].keylen, h.from, h.id, f + PURR_MT_HDR_LEN, n);
    return PURR_MT_HDR_LEN + n;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    static purr_mt_t m;
    static purr_mta_node_t admin;
    s_d = data;
    s_n = size;
    s_rng = 7;

    purr_mt_cfg_t c;
    memset(&c, 0, sizeof(c));
    c.my_num = MY_NUM;
    strcpy(c.long_name, "fuzz");
    strcpy(c.short_name, "fz");
    c.hop_limit = 3;
    c.rebroadcast = 1;
    c.region = purr_mt_region_by_name("US");
    c.preset = purr_mt_preset_by_name("LongFast");
    c.rand32 = rand_cb;
    static uint8_t my_priv[32], my_pub[32];                  /* made once: X25519 is slow */
    static int keys;
    if (!keys) {
        uint8_t rr[32];
        memset(rr, 1, sizeof(rr));
        purr_mt_pkc_keypair(rr, my_priv, my_pub);
        memset(rr, 2, sizeof(rr));
        purr_mt_pkc_keypair(rr, s_peer_priv, s_peer_pub);
        keys = 1;
    }
    memcpy(c.priv, my_priv, 32);
    memcpy(c.pub, my_pub, 32);
    c.has_pkc = 1;
    c.pkc_send = 1;
    uint32_t now = 1000;
    purr_mt_node_init(&m, &c, now);
    static const uint8_t psk[1] = {1};
    purr_mt_channel_set(&m, 0, "LongFast", psk, 1, 1);
    purr_mta_node_init(&admin);
    uint8_t adm[64];
    memset(adm, 3, sizeof(adm));
    purr_mta_add_admin(&admin, adm);

    /* the peer announces itself with its public key, so sealed messages from it are opened */
    {
        purr_mt_user_t u;
        memset(&u, 0, sizeof(u));
        strcpy(u.long_name, "peer");
        strcpy(u.short_name, "pr");
        memcpy(u.public_key, s_peer_pub, 32);
        u.has_key = 1;
        uint8_t ub[200], pb[PURR_MT_MAX_PAYLOAD], f[255];
        int un = purr_mt_user_put(&u, ub, sizeof(ub));
        purr_mt_data_t d;
        memset(&d, 0, sizeof(d));
        d.portnum = PURR_MT_PORT_NODEINFO;
        d.payload = ub;
        d.payload_len = un > 0 ? (size_t)un : 0;
        int pn = purr_mt_data_put(&d, pb, sizeof(pb));
        if (pn > 0) {
            size_t fn = build_frame(f, 0, pb, (size_t)pn, &m, 1, 0, 3);
            purr_mt_node_rx(&m, now, f, fn, -60, 5);
        }
    }

    for (int step = 0; step < 64 && s_n > 0; step++) {
        uint8_t op = take8();
        now += take8() * 37u;
        uint8_t f[300], plain[PURR_MT_MAX_PAYLOAD + 40];
        switch (op & 7) {
        case 0: {                                                   /* anything at all off the air */
            size_t n = take_bytes(f, take8() + (op >> 6));
            purr_mt_node_rx(&m, now, f, n, (int8_t)take8(), (int8_t)take8());
            break;
        }
        case 1:
        case 2: {                                                   /* a payload from a node on the channel (1) or a sealed direct message (2) */
            uint32_t id = take32();
            uint8_t to_me = take8(), hop = take8();
            size_t n = take_bytes(plain, take8());
            if (n > PURR_MT_MAX_PAYLOAD - PURR_MT_PKC_OVERHEAD) {
                n = PURR_MT_MAX_PAYLOAD - PURR_MT_PKC_OVERHEAD;
            }
            size_t fn = build_frame(f, (op & 7) == 2, plain, n, &m, id, to_me & 1, hop);
            if (fn > 0) {
                purr_mt_node_rx(&m, now, f, fn, -70, 3);
            }
            break;
        }
        case 3: {                                                   /* a well formed Data message with any port and any payload */
            purr_mt_data_t d;
            memset(&d, 0, sizeof(d));
            static const uint32_t ports[] = {PURR_MT_PORT_TEXT, PURR_MT_PORT_POSITION, PURR_MT_PORT_NODEINFO, PURR_MT_PORT_ROUTING,
                                             PURR_MT_PORT_ADMIN, PURR_MT_PORT_TELEMETRY, PURR_MT_PORT_TRACEROUTE, 9999};
            d.portnum = ports[take8() & 7];
            d.want_response = take8() & 1;
            d.request_id = take32();
            d.reply_id = take32();
            d.emoji = take8();
            uint8_t pay[PURR_MT_MAX_PAYLOAD];
            d.payload_len = take_bytes(pay, take8() % 200);
            d.payload = pay;
            int pn = purr_mt_data_put(&d, plain, PURR_MT_MAX_PAYLOAD - 4);
            if (pn > 0) {
                size_t fn = build_frame(f, take8() & 1, plain, (size_t)pn, &m, take32(), take8() & 1, take8());
                if (fn > 0) {
                    purr_mt_node_rx(&m, now, f, fn, -80, -5);
                }
            }
            break;
        }
        case 4: {
            size_t len = 0;
            uint8_t out[256];
            for (int i = 0; i < 4 && purr_mt_node_tick(&m, now, out, sizeof(out), &len) > 0; i++) {
                now += 500;
            }
            purr_mt_event_t ev;
            while (purr_mt_node_event(&m, &ev)) {
            }
            break;
        }
        case 5: {                                                   /* what this node sends itself, so there is something waiting for an answer */
            char text[80];
            size_t n = take_bytes((uint8_t *)text, take8() % 60);
            text[n] = '\0';
            if (op & 0x80) {
                purr_mt_node_trace(&m, now, PEER_NUM, 0);
            } else {
                purr_mt_node_send_text(&m, now, (op & 0x40) ? PEER_NUM : PURR_MT_BROADCAST, 0, text);
            }
            break;
        }
        case 6: {                                                   /* a share link (from a QR code or a paste) */
            char url[400];
            size_t n = take_bytes((uint8_t *)url, take8() + (op >> 5) * 16);
            url[n] = '\0';
            purr_mt_url_t u;
            if (purr_mt_url_parse(url, &u) == 0) {
                char again[600];
                purr_mt_url_make(&u, again, sizeof(again));
            }
            break;
        }
        default: {                                                  /* a remote-admin request and an answer in pieces */
            uint8_t req[260];
            size_t want = take8() + (op >> 6) * 2;
            size_t n = take_bytes(req, want < sizeof(req) ? want : sizeof(req));
            char cmd[80];
            uint16_t seq = 0;
            s_verify_ok = op & 0x80 ? 1 : 0;
            purr_mta_check_request(&admin, &s_ecc, MY_NUM, req, n, cmd, sizeof(cmd), &seq);
            static purr_mta_answer_t a;
            if (op & 0x40) {
                purr_mta_answer_init(&a, (uint16_t)take32());
            }
            purr_mta_answer_push(&a, req, n);
            break;
        }
        }
    }
    return 0;
}
