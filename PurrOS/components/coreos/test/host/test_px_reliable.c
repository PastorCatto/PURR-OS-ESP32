/* Two link managers (Modules/proximity/purr_px_link.c) joined by a fake radio that loses frames: what is sent over a secure session arrives once, in order, however many are lost;
 * a receiver that is busy is waited for; a silent one is given up on; and a sender with no room is told so. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "testkit.h"
#include "purr_px_link.h"
#include "uECC.h"

#define QN 512
typedef struct { uint8_t d[PURR_PX_MAX_FRAME]; int n; } fr_t;
static struct side {
    fr_t q[QN];
    int r, w;
    uint8_t blob[2048];
    int blob_len;
    uint8_t mac[6];
    char got_ssid[33], got_pass[65];
    int got_count;
} S[2];
static int cur;                                 /* which end is running */
static uint64_t t_us;
static int loss_pct, drop_all;
static purr_pxl_t L[2];
static uint8_t id[2][8];

static void rnd(uint8_t *o, int n) { for (int i = 0; i < n; i++) o[i] = (uint8_t)rand(); }
static int rng(uint8_t *o, unsigned n) { rnd(o, (int)n); return 1; }
static int e_keypair(uint8_t pub[64], uint8_t priv[32]) { return uECC_make_key(pub, priv, uECC_secp256r1()); }
static int e_shared(const uint8_t pub[64], const uint8_t priv[32], uint8_t out[32]) { return uECC_shared_secret(pub, priv, out, uECC_secp256r1()); }
static int e_sign(const uint8_t priv[32], const uint8_t hash[32], uint8_t sig[64]) { return uECC_sign(priv, hash, 32, sig, uECC_secp256r1()); }
static int e_verify(const uint8_t pub[64], const uint8_t hash[32], const uint8_t sig[64]) { return uECC_verify(pub, hash, 32, sig, uECC_secp256r1()); }
static const purr_px_ecc_t ecc = {.random = rnd, .keypair = e_keypair, .shared = e_shared, .sign = e_sign, .verify = e_verify};

static uint64_t now_us(void) { return t_us; }
static int radio_send(const uint8_t *mac, const uint8_t *d, size_t n)
{
    (void)mac;
    if (drop_all || rand() % 100 < loss_pct) return 0;
    struct side *to = &S[1 - cur];
    if (to->w - to->r >= QN) return -1;
    fr_t *f = &to->q[to->w++ % QN];
    memcpy(f->d, d, n);
    f->n = (int)n;
    return 0;
}
static int radio_recv(uint8_t mac[6], int8_t *rssi, uint8_t *buf, size_t cap)
{
    struct side *me = &S[cur];
    if (me->r == me->w) return 0;
    fr_t *f = &me->q[me->r++ % QN];
    if ((size_t)f->n > cap) return -1;
    memcpy(mac, S[1 - cur].mac, 6);
    *rssi = -40;
    memcpy(buf, f->d, (size_t)f->n);
    return f->n;
}
static int store_load(uint8_t *b, size_t cap) { if ((size_t)S[cur].blob_len > cap) return -1; memcpy(b, S[cur].blob, (size_t)S[cur].blob_len); return S[cur].blob_len; }
static int store_save(const uint8_t *d, size_t n) { memcpy(S[cur].blob, d, n); S[cur].blob_len = (int)n; return 0; }
static int net_get(const char *ssid, char pass[65]) { if (strcmp(ssid, "Home") != 0) return -1; strcpy(pass, "a long enough secret"); return 0; }
static int net_add(const char *ssid, const char *pass, const uint8_t peer[8])
{
    (void)peer;
    snprintf(S[cur].got_ssid, sizeof(S[cur].got_ssid), "%s", ssid);
    snprintf(S[cur].got_pass, sizeof(S[cur].got_pass), "%s", pass);
    S[cur].got_count++;
    return 0;
}
static purr_pxl_io_t io = {
    .ecc = &ecc, .now_us = now_us, .radio_send = radio_send, .radio_recv = radio_recv,
    .store_load = store_load, .store_save = store_save, .net_saved_get = net_get, .net_saved_add = net_add,
    .klass = PURR_PX_CLASS_TDECK, .caps = PURR_PX_CAP_SHARE, .name_prefix = "T",
};

#define O purr_pxl_ops
static void tick(int ms)
{
    t_us += (uint64_t)ms * 1000;
    for (cur = 0; cur < 2; cur++) O.tick(&L[cur], 0);
    cur = 0;
}
static int snd_from(int i, const void *d, size_t n) { cur = i; int r = O.send(&L[i], id[1 - i], PURR_PX_CH_TERMINAL, d, n); cur = 0; return r; }
static int rcv_at(int i, uint8_t *buf, size_t cap) { cur = i; uint8_t ch = 0; int r = O.recv(&L[i], id[1 - i], &ch, buf, cap); cur = 0; return r; }
static pxl_sess_t *sess_of(int i) { for (int k = 0; k < PURR_PXL_SESSIONS; k++) if (L[i].sess[k].used) return &L[i].sess[k]; return NULL; }
static int session_up(int i) { purr_link_peer_t p[4]; cur = i; int n = O.paired(&L[i], p, 4); cur = 0; return n == 1 && p[0].session; }

/* Sends `count` numbered messages from i, reading at the other end; returns how many arrived, or -1 if one came out of order or twice. */
static int stream(int i, int count, int both)
{
    uint8_t buf[300];
    int sent = 0, sent_back = 0, got = 0, got_back = 0;
    for (int round = 0; round < 4000 && (got < count || (both && got_back < count)); round++) {
        if (sent < count) {
            char m[32];
            int n = snprintf(m, sizeof(m), "message %d", sent);
            if (snd_from(i, m, (size_t)n) == 0) sent++;
        }
        if (both && sent_back < count) {
            char m[32];
            int n = snprintf(m, sizeof(m), "message %d", sent_back);
            if (snd_from(1 - i, m, (size_t)n) == 0) sent_back++;
        }
        tick(20);
        for (int side = 0; side < (both ? 2 : 1); side++) {
            int at = side == 0 ? 1 - i : i;
            int *g = side == 0 ? &got : &got_back;
            int n = rcv_at(at, buf, sizeof(buf) - 1);
            if (n > 0) {
                buf[n] = 0;
                int num = -1;
                if (sscanf((char *)buf, "message %d", &num) != 1 || num != *g) return -1;
                (*g)++;
            }
        }
    }
    return both ? (got < got_back ? got : got_back) : got;
}

int main(void)
{
    srand(7);
    uECC_set_rng(rng);
    for (int i = 0; i < 2; i++) {
        memset(S[i].mac, i + 1, 6);
        cur = i;
        CHECK(purr_pxl_init(&L[i], &io) == 0);
        char name[17];
        CHECK(O.self(&L[i], id[i], name) == 0);
    }
    /* pair them */
    for (cur = 0; cur < 2; cur++) O.option(&L[cur], PURR_LINK_OPT_PAIR_WINDOW, 60);
    for (int i = 0; i < 100; i++) tick(100);
    cur = 0;
    CHECK(O.pair(&L[0], id[1]) == 0);
    int answered[2] = {0, 0};
    for (int i = 0; i < 100; i++) {
        tick(20);
        for (int k = 0; k < 2; k++) {
            purr_link_prompt_t p;
            cur = k;
            if (!answered[k] && O.prompt(&L[k], &p) == 1 && p.code >= 0) {
                O.answer(&L[k], 1);
                answered[k] = 1;
            }
        }
        cur = 0;
    }
    purr_link_peer_t peers[4];
    cur = 0;
    CHECK(O.paired(&L[0], peers, 4) == 1);
    cur = 1;
    CHECK(O.paired(&L[1], peers, 4) == 1);
    cur = 0;
    CHECK(O.connect(&L[0], id[1]) == 0);
    for (int i = 0; i < 50 && !(session_up(0) && session_up(1)); i++) tick(20);
    CHECK(session_up(0) && session_up(1));
    for (int i = 0; i < 20; i++) tick(20);
    CHECK(sess_of(0) != NULL && sess_of(0)->peer_rel && sess_of(1) != NULL && sess_of(1)->peer_rel);       /* each knows the other can */

    /* 1. A third of all frames lost, one way. */
    loss_pct = 33;
    CHECK(stream(0, 40, 0) == 40);
    /* 2. Both ways at once. */
    CHECK(stream(1, 30, 1) == 30);
    loss_pct = 0;
    for (int i = 0; i < 100; i++) tick(20);
    CHECK(sess_of(0)->q_len == 0 && sess_of(1)->q_len == 0);

    /* 3. A receiver that does not read for two seconds is waited for. */
    {
        uint8_t buf[64];
        for (int i = 0; i < 5; i++) {
            char m[32];
            int n = snprintf(m, sizeof(m), "later %d", i);
            CHECK(snd_from(0, m, (size_t)n) == 0);
        }
        for (int i = 0; i < 100; i++) tick(20);
        int got = 0, order = 1;
        for (int i = 0; i < 200 && got < 5; i++) {
            int n = rcv_at(1, buf, sizeof(buf) - 1);
            if (n > 0) {
                buf[n] = 0;
                char want[32];
                snprintf(want, sizeof(want), "later %d", got);
                order = order && strcmp((char *)buf, want) == 0;
                got++;
            }
            tick(20);
        }
        CHECK(got == 5 && order);
    }

    /* 4. A full queue says so, and what it took still arrives. */
    {
        uint8_t big[200], buf[256];
        memset(big, 'q', sizeof(big));
        drop_all = 1;
        int took = 0;
        while (took < 40 && snd_from(0, big, sizeof(big)) == 0) took++;
        CHECK(took == PURR_PXL_OUTQ / (3 + (int)sizeof(big)));    /* each waits with three bytes of length and channel */
        drop_all = 0;
        int got = 0;
        for (int i = 0; i < 400 && got < took; i++) {
            tick(20);
            if (rcv_at(1, buf, sizeof(buf)) == (int)sizeof(big)) got++;
        }
        CHECK(got == took);
    }

    /* 5. Silence for longer than it will try: what was waiting is given up, and what comes after goes through. */
    {
        uint8_t buf[64];
        drop_all = 1;
        CHECK(snd_from(0, "lost 1", 6) == 0 && snd_from(0, "lost 2", 6) == 0);
        for (int i = 0; i < 150; i++) tick(100);
        CHECK(sess_of(0)->q_len == 0);
        drop_all = 0;
        CHECK(snd_from(0, "after", 5) == 0);
        int n = 0;
        for (int i = 0; i < 50 && n <= 0; i++) {
            tick(20);
            n = rcv_at(1, buf, sizeof(buf));
        }
        CHECK(n == 5 && memcmp(buf, "after", 5) == 0);
        for (int i = 0; i < 20; i++) tick(100);
        CHECK(rcv_at(1, buf, sizeof(buf)) == 0);
    }

    /* 6. Too big to keep: sent once when nothing waits, refused while something does. */
    {
        static uint8_t big[PURR_PXL_OUTQ + 200], buf[PURR_PX_MSG_MAX];
        memset(big, 'B', sizeof(big));
        CHECK(snd_from(0, big, sizeof(big)) == 0);
        int n = 0;
        for (int i = 0; i < 20 && n <= 0; i++) {
            tick(20);
            n = rcv_at(1, buf, sizeof(buf));
        }
        CHECK(n == (int)sizeof(big));
        drop_all = 1;
        CHECK(snd_from(0, "small", 5) == 0);
        CHECK(snd_from(0, big, sizeof(big)) < 0);
        drop_all = 0;
        for (int i = 0; i < 50; i++) tick(20);
        rcv_at(1, buf, sizeof(buf));
    }

    /* 7. A network handed over survives the loss too, and the password does not stay in the queue. */
    {
        loss_pct = 40;
        cur = 0;
        CHECK(O.share_wifi(&L[0], id[1], "Home") == 0);
        for (int i = 0; i < 400 && S[1].got_count == 0; i++) tick(20);
        CHECK(S[1].got_count == 1 && strcmp(S[1].got_ssid, "Home") == 0 && strcmp(S[1].got_pass, "a long enough secret") == 0);
        loss_pct = 0;
        for (int i = 0; i < 100; i++) tick(20);
        CHECK(S[1].got_count == 1);                                                      /* once, however often it was sent */
        pxl_sess_t *s = sess_of(0);
        int found = 0;
        for (size_t i = 0; i + 8 <= sizeof(s->q); i++) found |= memcmp(s->q + i, "a long e", 8) == 0;
        CHECK(!found);
    }

    TK_DONE("px_reliable");
}
