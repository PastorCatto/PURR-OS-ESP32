/* Fuzzes the proximity link driver (the module exactly as built for the device) with what another device can send it: any frame at all, and frames from a
 * paired device with a live session, including correctly sealed records with any plaintext (control messages, reliable delivery, app channels). The session is
 * made once and restored for every input, so each run is reproducible. Built and run by run.sh (clang, libFuzzer, ASan and UBSan). */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "uECC.h"
#include "../../Modules/drivers/proximity_module.c"

/* ---------------------------------------------------------------- a fake device */

#define QN 32
typedef struct { uint8_t d[PURR_PX_MAX_FRAME]; int n; uint8_t mac[6]; } qf_t;
static qf_t to_dev[QN];
static unsigned to_r, to_w;
static qf_t u_in[4];
static uint32_t u_ip[4];
static unsigned u_r, u_w;
static uint64_t t_us;
static uint8_t blob[4096];
static int blob_len;
static uint32_t s_rng = 1;

static int fb_rand(uint8_t *b, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        s_rng = s_rng * 1103515245u + 12345u;
        b[i] = (uint8_t)(s_rng >> 16);
    }
    return 0;
}
static uint64_t fb_now_us(void) { return t_us; }
static uint8_t sent_pair[PURR_PX_MAX_FRAME];            /* the last pairing or hello frame the device sent */
static int sent_pair_n;
static int fb_radio_send(const uint8_t *mac, const uint8_t *d, size_t n)
{
    (void)mac;
    purr_px_hdr_t h;
    if (n <= sizeof(sent_pair) && purr_px_hdr_get(d, (int)n, &h) > 0 && h.type == PURR_PX_T_PAIR) {
        memcpy(sent_pair, d, n);
        sent_pair_n = (int)n;
    }
    return 0;
}
static int fb_radio_recv(uint8_t mac[6], int8_t *rssi, uint8_t *buf, size_t cap)
{
    if (to_r == to_w) {
        return 0;
    }
    qf_t *q = &to_dev[to_r++ % QN];
    memcpy(mac, q->mac, 6);
    *rssi = -40;
    if ((size_t)q->n > cap) {
        return -1;
    }
    memcpy(buf, q->d, (size_t)q->n);
    return q->n;
}
static int fb_store_load(uint8_t *b, size_t cap) { if ((size_t)blob_len > cap) return -1; memcpy(b, blob, (size_t)blob_len); return blob_len; }
static int fb_store_save(const uint8_t *d, size_t n) { if (n > sizeof(blob)) return -1; memcpy(blob, d, n); blob_len = (int)n; return 0; }
static int fb_net_info(uint32_t *ip, char ssid[33], uint8_t *ch) { *ip = 0x0100000Au; strcpy(ssid, "HomeNet"); *ch = 1; return 0; }
static int fb_net_saved_get(const char *ssid, char pass[65]) { (void)ssid; strcpy(pass, "hunter2hunter2"); return 0; }
static int fb_net_saved_add(const char *ssid, const char *pass, const uint8_t peer[8]) { (void)peer; return (int)(strlen(ssid) + strlen(pass)) < 0; }
static int fb_udp_open(uint16_t port) { (void)port; return 1; }
static int fb_udp_send(int h, uint32_t ip, uint16_t port, const uint8_t *d, size_t n) { (void)h; (void)ip; (void)port; (void)d; (void)n; return 0; }
static int fb_udp_recv(int h, uint32_t *ip, uint16_t *port, uint8_t *buf, size_t cap)
{
    (void)h;
    if (u_r == u_w || (size_t)u_in[u_r % 4].n > cap) {
        return 0;
    }
    unsigned i = u_r++ % 4;
    memcpy(buf, u_in[i].d, (size_t)u_in[i].n);
    *ip = u_ip[i];
    *port = 47804;
    return u_in[i].n;
}
static void fb_udp_close(int h) { (void)h; }

static purr_driver_bus_table_t bus;
static int fz_rng(uint8_t *d, unsigned n) { fb_rand(d, n); return 1; }

/* ---------------------------------------------------------------- the other end */

static uint8_t p_pub[64], p_priv[32], p_id[8], q_pub[64], q_priv[32], q_id[8];
static const uint8_t p_mac[6] = {2, 4, 6, 8, 10, 12};
static purr_px_sess_t p_sess;
static void p_random(uint8_t *o, int n) { fb_rand(o, (size_t)n); }
static const purr_px_ecc_t p_ecc = {.random = p_random, .keypair = e_keypair, .shared = e_shared, .sign = e_sign, .verify = e_verify};

static void feed(const uint8_t id[8], uint8_t type, uint8_t flags, const uint8_t *payload, int n)
{
    if (to_w - to_r >= QN) {
        return;
    }
    qf_t *q = &to_dev[to_w++ % QN];
    purr_px_hdr_t h = {.type = type, .flags = flags};
    memcpy(h.id, id, 8);
    int hl = purr_px_hdr_put(&h, q->d, PURR_PX_MAX_FRAME);
    if (hl < 0 || n < 0 || hl + n > PURR_PX_MAX_FRAME) {
        q->n = 0;
        return;
    }
    memcpy(q->d + hl, payload, (size_t)n);
    q->n = hl + n;
    memcpy(q->mac, p_mac, 6);
}

static void p_secure(uint8_t ch, uint8_t flags, const uint8_t *d, int n)
{
    static uint8_t rec[PURR_PX_MSG_MAX];
    static uint16_t mid = 100;
    int rl = purr_px_sess_seal(&p_sess, ch, flags, d, n, rec, sizeof(rec));
    if (rl <= 0) {
        return;
    }
    int pieces = purr_px_frag_count(rl);
    mid++;
    for (int i = 0; i < pieces; i++) {
        uint8_t pc[PURR_PX_MAX_PAYLOAD];
        int pl = purr_px_frag_put(mid, rec, rl, i, pc, sizeof(pc));
        feed(p_id, PURR_PX_T_SECURE, 0, pc, pl);
    }
}

/* ---------------------------------------------------------------- the start state */

static void *s_h;
static purr_pxl_t s_start;
static purr_px_sess_t s_p_start;
static uint32_t s_rng_start;
static uint64_t s_t_start;

static void tick(void)
{
    ((const purr_link_ops_t *)s_driver.ops)->tick(s_h, 0);
}

int LLVMFuzzerInitialize(int *argc, char ***argv)
{
    (void)argc;
    (void)argv;
    memset(&bus, 0, sizeof(bus));
    bus.abi_version = PURR_DRIVER_BUS_ABI_VERSION;
    bus.now_us = fb_now_us;
    bus.rand_bytes = fb_rand;
    bus.radio_send = fb_radio_send;
    bus.radio_recv = fb_radio_recv;
    bus.store_load = fb_store_load;
    bus.store_save = fb_store_save;
    bus.net_info = fb_net_info;
    bus.net_saved_get = fb_net_saved_get;
    bus.net_saved_add = fb_net_saved_add;
    bus.udp_open = fb_udp_open;
    bus.udp_send = fb_udp_send;
    bus.udp_recv = fb_udp_recv;
    bus.udp_close = fb_udp_close;
    uECC_set_rng(fz_rng);
    proximity_entry(&bus);
    memset(&s_link, 0, sizeof(s_link));
    if (s_driver.probe(NULL, NULL, &s_h) != 0) {
        abort();
    }
    if (e_keypair(p_pub, p_priv) != 1 || e_keypair(q_pub, q_priv) != 1) {
        abort();
    }
    purr_px_id_from_pub(p_pub, p_id);
    purr_px_id_from_pub(q_pub, q_id);
    if (purr_px_store_add_peer(&s_link.store, p_pub, "Peer", 0) < 0) {
        abort();
    }
    t_us = 5000000;
    tick();

    /* a live session with the paired device */
    purr_px_store_t ps;
    purr_px_store_init(&ps);
    purr_px_store_add_peer(&ps, s_link.pub, "Device", 0);
    purr_px_sess_init(&p_sess, &p_ecc, p_pub, p_priv);
    uint8_t h1[PURR_PX_SESS_HELLO1 + 1];
    h1[0] = HELLO1_TAG;
    if (purr_px_sess_client_start(&p_sess, s_link.id, h1 + 1, PURR_PX_SESS_HELLO1) <= 0) {
        abort();
    }
    sent_pair_n = 0;
    feed(p_id, PURR_PX_T_PAIR, 0, h1, sizeof(h1));
    tick();
    purr_px_hdr_t h;
    int hl = purr_px_hdr_get(sent_pair, sent_pair_n, &h);
    if (hl <= 0 || sent_pair_n - hl != PURR_PX_SESS_HELLO2 + 1 || sent_pair[hl] != HELLO2_TAG ||
        purr_px_sess_client_finish(&p_sess, &ps, sent_pair + hl + 1, PURR_PX_SESS_HELLO2) != 0) {
        abort();
    }
    p_secure(PURR_PX_CH_TERMINAL, 0, (const uint8_t *)"hi", 2);
    tick();
    uint8_t ch;
    static uint8_t got[64];
    if (((const purr_link_ops_t *)s_driver.ops)->recv(s_h, p_id, &ch, got, sizeof(got)) != 2) {
        abort();
    }
    s_start = s_link;
    s_p_start = p_sess;
    s_rng_start = s_rng;
    s_t_start = t_us;
    return 0;
}

/* ---------------------------------------------------------------- one input */

static const uint8_t *s_d;
static size_t s_n;
static uint8_t take8(void) { if (!s_n) return 0; s_n--; return *s_d++; }
static int take_bytes(uint8_t *out, int want)
{
    int k = (size_t)want < s_n ? want : (int)s_n;
    if (k > 0) {
        memcpy(out, s_d, (size_t)k);
    }
    s_d += k;
    s_n -= (size_t)k;
    return k;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    s_link = s_start;
    p_sess = s_p_start;
    s_rng = s_rng_start;
    t_us = s_t_start;
    to_r = to_w = u_r = u_w = 0;
    s_d = data;
    s_n = size;
    const purr_link_ops_t *ops = s_driver.ops;
    static uint8_t buf[PURR_PX_MSG_MAX];

    for (int step = 0; step < 48 && s_n > 0; step++) {
        uint8_t op = take8();
        switch (op % 12) {
        case 0: {                                           /* anything at all, on the radio */
            if (to_w - to_r < QN) {
                qf_t *q = &to_dev[to_w++ % QN];
                q->n = take_bytes(q->d, take8() % PURR_PX_MAX_FRAME);
                memcpy(q->mac, p_mac, 6);
            }
            break;
        }
        case 1: {                                           /* anything at all, on the network */
            unsigned i = u_w++ % 4;
            u_in[i].n = take_bytes(u_in[i].d, take8() % PURR_PX_MAX_FRAME);
            u_ip[i] = 0x0200000Au + (take8() & 3);
            break;
        }
        case 2: {                                           /* a frame from the paired device's id (or the other one's) with any payload */
            uint8_t type = take8(), flags = take8();
            int n = take_bytes(buf, take8() % (PURR_PX_MAX_FRAME - 16));
            feed((op & 0x80) ? q_id : p_id, type, flags, buf, n);
            break;
        }
        case 3:
        case 4: {                                           /* a sealed record from the paired device: any channel, flags and plaintext */
            uint8_t ch = take8() % 8, flags = take8();
            int want = take8();
            if (op & 0x80) {
                want = want * 17 % PURR_PX_MSG_MAX;         /* long ones: fragmentation and reassembly */
            }
            int n = take_bytes(buf, want);
            if (op & 0x40) {
                memset(buf + n, 0x5A, (size_t)(want - n));
                n = want;
            }
            p_secure(ch, flags, buf, n);
            break;
        }
        case 5: {                                           /* what an app or the system takes from it */
            uint8_t ch;
            ops->recv(s_h, p_id, &ch, buf, (op & 0x80) ? sizeof(buf) : take8());
            break;
        }
        case 6: {                                           /* and sends to it */
            int n = take_bytes(buf, take8() * ((op & 0x80) ? 17 : 1) % PURR_PX_MSG_MAX);
            ops->send(s_h, p_id, take8() % 8, buf, (size_t)n);
            break;
        }
        case 7:
            t_us += (uint64_t)(take8() + 1) * ((op & 0x80) ? 1000000u : 10000u);
            break;
        case 8: {                                           /* what the system asks for */
            purr_link_peer_t pr[8];
            purr_link_prompt_t prompt;
            char line[64], ssids[4][33];
            ops->paired(s_h, pr, 8);
            ops->nearby(s_h, pr, 8);
            ops->prompt(s_h, &prompt);
            ops->notice(s_h, line);
            ops->nets(s_h, ssids, 4);
            if (op & 0x80) {
                ops->answer(s_h, take8() & 1);
            }
            break;
        }
        case 9:
            ops->option(s_h, PURR_LINK_OPT_PAIR_WINDOW, take8() % 60);
            break;
        case 10: {                                          /* another device asks to pair */
            purr_px_pair_t pp;
            purr_px_pair_init(&pp, &p_ecc, q_pub, q_priv, "Other");
            uint8_t req[PURR_PX_PAIR_MAX_MSG];
            int rn = purr_px_pair_start(&pp, (uint32_t)(t_us / 1000), req, sizeof(req));
            int cut = take8();
            if (rn > 0) {
                if (cut & 1) {
                    req[cut % rn] ^= (uint8_t)take8();
                }
                feed(q_id, PURR_PX_T_PAIR, 0, req, (cut & 2) ? cut % (rn + 1) : rn);
            }
            break;
        }
        default:
            tick();
            break;
        }
    }
    for (int i = 0; i < 4; i++) {
        tick();
        t_us += 250000;
    }
    return 0;
}
