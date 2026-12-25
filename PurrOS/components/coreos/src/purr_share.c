/* purr_share.c - see purr_share.h. */
#include <string.h>

#include "purr_share.h"
#include "purr_abi.h"

static void put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

static uint32_t get32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

/* printable ASCII only: these strings are shown to a person */
static int plain(const uint8_t *p, int n)
{
    for (int i = 0; i < n; i++) {
        if (p[i] < 0x20 || p[i] > 0x7e) {
            return 0;
        }
    }
    return 1;
}

int purr_share_offer_put(const purr_share_offer_t *o, uint8_t *out, int cap)
{
    int nl = (int)strnlen(o->name, PURR_SHARE_NAME_MAX), vl = (int)strnlen(o->version, PURR_SHARE_VER_MAX);
    if (nl <= 0 || nl >= PURR_SHARE_NAME_MAX || vl >= PURR_SHARE_VER_MAX || cap < 8 + nl + vl) {
        return -1;
    }
    out[0] = PURR_SHARE_OFFER;
    out[1] = o->kind;
    put32(out + 2, o->size);
    out[6] = (uint8_t)nl;
    memcpy(out + 7, o->name, (size_t)nl);
    out[7 + nl] = (uint8_t)vl;
    memcpy(out + 8 + nl, o->version, (size_t)vl);
    return 8 + nl + vl;
}

int purr_share_offer_get(const uint8_t *msg, int len, purr_share_offer_t *o)
{
    if (len < 8 || msg[0] != PURR_SHARE_OFFER) {
        return -1;
    }
    int nl = msg[6];
    if (nl <= 0 || nl >= PURR_SHARE_NAME_MAX || len < 8 + nl) {
        return -1;
    }
    int vl = msg[7 + nl];
    if (vl >= PURR_SHARE_VER_MAX || len != 8 + nl + vl || !plain(msg + 7, nl) || !plain(msg + 8 + nl, vl)) {
        return -1;
    }
    memset(o, 0, sizeof(*o));
    o->kind = msg[1];
    o->size = get32(msg + 2);
    memcpy(o->name, msg + 7, (size_t)nl);
    memcpy(o->version, msg + 8 + nl, (size_t)vl);
    return 0;
}

int purr_share_kind_of(const uint8_t *package, uint32_t len)
{
    purr_image_header_t h;
    if (package == NULL || len < sizeof(h)) {
        return 0;
    }
    memcpy(&h, package, sizeof(h));
    if (h.magic != PURR_IMAGE_MAGIC) {
        return 0;
    }
    if (h.image_type == PURR_IMG_APP) {
        return PURR_SHARE_KIND_APP;
    }
    if (h.image_type != PURR_IMG_MODULE) {
        return 0;
    }
    int sub = PURR_FLAGS_SUBTYPE(h.flags);
    return sub == PURR_MOD_SHELL ? PURR_SHARE_KIND_THEME : sub == PURR_MOD_DRIVER ? PURR_SHARE_KIND_DRIVER : 0;
}

int purr_share_reply_put(uint8_t type, uint8_t code, const char *text, uint8_t *out, int cap)
{
    if (cap < 2 || (type != PURR_SHARE_ANSWER && type != PURR_SHARE_RESULT)) {
        return -1;
    }
    int n = text != NULL ? (int)strlen(text) : 0;
    if (n > cap - 2) {
        n = cap - 2;
    }
    out[0] = type;
    out[1] = code;
    if (n > 0) {
        memcpy(out + 2, text, (size_t)n);
    }
    return 2 + n;
}

int purr_share_data_put(uint32_t offset, const uint8_t *data, int n, uint8_t *out, int cap)
{
    if (n <= 0 || n > PURR_SHARE_CHUNK || cap < 5 + n) {
        return -1;
    }
    out[0] = PURR_SHARE_DATA;
    put32(out + 1, offset);
    memcpy(out + 5, data, (size_t)n);
    return 5 + n;
}

void purr_share_rx_reset(purr_share_rx_t *r)
{
    memset(r, 0, sizeof(*r));
}

static int same_peer(const purr_share_rx_t *r, const uint8_t peer[8])
{
    return memcmp(r->peer, peer, 8) == 0;
}

purr_share_event_t purr_share_rx_feed(purr_share_rx_t *r, const uint8_t peer[8], const uint8_t *msg, int len, uint32_t max_size, uint8_t *buf, uint32_t now_ms)
{
    if (len < 1) {
        return PURR_SHARE_EV_NONE;
    }
    if (msg[0] == PURR_SHARE_OFFER) {
        purr_share_offer_t o;
        if (purr_share_offer_get(msg, len, &o) != 0 || o.kind < PURR_SHARE_KIND_APP || o.kind > PURR_SHARE_KIND_DRIVER || o.size == 0) {
            return PURR_SHARE_EV_NONE;
        }
        if (r->state != PURR_SHARE_RX_IDLE && !(r->state == PURR_SHARE_RX_DATA && same_peer(r, peer))) {
            return PURR_SHARE_EV_BUSY;
        }
        if (o.size > max_size) {
            return PURR_SHARE_EV_TOO_BIG;
        }
        r->state = PURR_SHARE_RX_IDLE;                  /* the same device started over: what it was sending is dropped */
        r->offer = o;
        memcpy(r->peer, peer, 8);
        r->got = 0;
        return PURR_SHARE_EV_OFFER;                 /* still idle until the caller accepts it */
    }
    if (r->state == PURR_SHARE_RX_IDLE || !same_peer(r, peer)) {
        return PURR_SHARE_EV_NONE;
    }
    if (msg[0] == PURR_SHARE_CANCEL) {
        purr_share_rx_reset(r);
        return PURR_SHARE_EV_ENDED;
    }
    if (msg[0] != PURR_SHARE_DATA || r->state != PURR_SHARE_RX_DATA) {
        return PURR_SHARE_EV_NONE;
    }
    uint32_t n = len > 5 ? (uint32_t)(len - 5) : 0;
    if (n == 0 || n > PURR_SHARE_CHUNK || get32(msg + 1) != r->got || n > r->offer.size - r->got || buf == NULL) {
        purr_share_rx_reset(r);                     /* out of order or past the end: give it up */
        return PURR_SHARE_EV_ENDED;
    }
    memcpy(buf + r->got, msg + 5, n);
    r->got += n;
    r->last_ms = now_ms;
    if (r->got == r->offer.size) {
        r->state = PURR_SHARE_RX_COMPLETE;
        return PURR_SHARE_EV_COMPLETE;
    }
    return PURR_SHARE_EV_DATA;
}

void purr_share_rx_accept(purr_share_rx_t *r, uint32_t now_ms)
{
    r->state = PURR_SHARE_RX_DATA;
    r->got = 0;
    r->last_ms = now_ms;
}

int purr_share_rx_timed_out(const purr_share_rx_t *r, uint32_t now_ms)
{
    return r->state == PURR_SHARE_RX_DATA && (uint32_t)(now_ms - r->last_ms) >= PURR_SHARE_IDLE_MS;
}

/* ---------------------------------------------------------------- sending */

static void tx_done(purr_share_tx_t *t, uint8_t code, const uint8_t *text, int n)
{
    t->state = PURR_SHARE_TX_DONE;
    t->code = code;
    int k = 0;
    for (; k < n && k < (int)sizeof(t->text) - 1; k++) {
        t->text[k] = text[k] >= 0x20 && text[k] <= 0x7e ? (char)text[k] : '?';
    }
    t->text[k] = '\0';
}

int purr_share_tx_start(purr_share_tx_t *t, const uint8_t peer[8], const purr_share_offer_t *o, const uint8_t *data, uint32_t now_ms)
{
    uint8_t frame[64];
    memset(t, 0, sizeof(*t));
    if (data == NULL || o->size == 0 || purr_share_offer_put(o, frame, sizeof(frame)) < 0) {
        return -1;
    }
    memcpy(t->peer, peer, 8);
    t->offer = *o;
    t->data = data;
    t->last_ms = now_ms;
    t->state = PURR_SHARE_TX_OFFER;
    return 0;
}

static int tx_chunk(const purr_share_tx_t *t)
{
    uint32_t left = t->offer.size - t->sent;
    return left > PURR_SHARE_CHUNK ? PURR_SHARE_CHUNK : (int)left;
}

int purr_share_tx_next(const purr_share_tx_t *t, uint8_t *out, int cap)
{
    int n = 0;
    if (t->state == PURR_SHARE_TX_OFFER) {
        n = purr_share_offer_put(&t->offer, out, cap);
    } else if (t->state == PURR_SHARE_TX_DATA) {
        n = purr_share_data_put(t->sent, t->data + t->sent, tx_chunk(t), out, cap);
    }
    return n > 0 ? n : 0;
}

void purr_share_tx_sent(purr_share_tx_t *t, uint32_t now_ms)
{
    if (t->state == PURR_SHARE_TX_OFFER) {
        t->state = PURR_SHARE_TX_ASKED;
    } else if (t->state == PURR_SHARE_TX_DATA) {
        t->sent += (uint32_t)tx_chunk(t);
        if (t->sent >= t->offer.size) {
            t->state = PURR_SHARE_TX_SENT;
        }
    } else {
        return;
    }
    t->last_ms = now_ms;
}

int purr_share_tx_feed(purr_share_tx_t *t, const uint8_t peer[8], const uint8_t *msg, int len, uint32_t now_ms)
{
    if (t->state == PURR_SHARE_TX_IDLE || t->state == PURR_SHARE_TX_DONE || len < 1 || memcmp(peer, t->peer, 8) != 0) {
        return 0;
    }
    if (msg[0] == PURR_SHARE_CANCEL) {
        tx_done(t, PURR_SHARE_REFUSED, (const uint8_t *)"cancelled by the other device", 29);
        return 1;
    }
    if (len < 2 || (msg[0] != PURR_SHARE_ANSWER && msg[0] != PURR_SHARE_RESULT)) {
        return 0;
    }
    if (msg[0] == PURR_SHARE_ANSWER) {
        if (t->state != PURR_SHARE_TX_ASKED) {
            return 0;
        }
        if (msg[1] == PURR_SHARE_OK) {
            t->state = PURR_SHARE_TX_DATA;
            t->last_ms = now_ms;
            return 0;
        }
    } else if (t->state != PURR_SHARE_TX_DATA && t->state != PURR_SHARE_TX_SENT) {
        return 0;
    }
    /* a result before all of it went can only be a failure */
    uint8_t code = msg[0] == PURR_SHARE_RESULT && msg[1] == PURR_SHARE_OK && t->state != PURR_SHARE_TX_SENT ? PURR_SHARE_FAILED : msg[1];
    tx_done(t, code, msg + 2, len - 2);
    return 1;
}

int purr_share_tx_timed_out(const purr_share_tx_t *t, uint32_t now_ms)
{
    uint32_t quiet = (uint32_t)(now_ms - t->last_ms);
    switch (t->state) {
    case PURR_SHARE_TX_OFFER:
    case PURR_SHARE_TX_DATA:  return quiet >= PURR_SHARE_IDLE_MS;
    case PURR_SHARE_TX_ASKED: return quiet >= PURR_SHARE_ANSWER_MS;
    case PURR_SHARE_TX_SENT:  return quiet >= PURR_SHARE_RESULT_MS;
    default:                  return 0;
    }
}
