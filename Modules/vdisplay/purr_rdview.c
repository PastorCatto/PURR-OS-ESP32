/* purr_rdview.c - see purr_rdview.h. */
#include "purr_rdview.h"

#include <stdio.h>
#include <string.h>

#include "purr_px_pair.h"
#include "purr_rdterm.h"

/* ------------------------------------------------------------------ the host */

static int send_reply(purr_rdv_send_fn send, void *sctx, uint8_t seq, int rc, const uint8_t *data, size_t len)
{
    uint8_t f[4 + 2 + PURR_RDV_CHUNK];
    size_t off = 0;
    uint8_t index = 0;
    for (;;) {
        size_t room = PURR_RDV_CHUNK - (index == 0 ? 2u : 0u);
        size_t take = len - off < room ? len - off : room;
        int last = off + take >= len;
        size_t p = 0;
        f[p++] = PURR_RDV_REP;
        f[p++] = seq;
        f[p++] = index;
        f[p++] = (uint8_t)last;
        if (index == 0) {
            f[p++] = (uint8_t)(rc & 0xff);
            f[p++] = (uint8_t)((rc >> 8) & 0xff);
        }
        memcpy(f + p, data + off, take);
        if (send(sctx, f, (int)(p + take)) != 0) {
            return -1;
        }
        off += take;
        index++;
        if (last || index == 255) {
            return last ? 0 : -1;
        }
    }
}

/* The NUL-separated strings of a request: up to 4, each pointing inside the frame copy. Returns how many were found, -1 if the last one is not ended. */
static int split(char *s, size_t n, const char *out[4])
{
    int k = 0;
    size_t i = 0;
    while (i < n && k < 4) {
        out[k++] = s + i;
        while (i < n && s[i] != '\0') {
            i++;
        }
        if (i >= n) {
            return -1;
        }
        i++;
    }
    return k;
}

int purr_rdv_serve(const purr_rdv_host_t *h, void *hctx, const uint8_t *req, int n, purr_rdv_send_fn send, void *sctx)
{
    if (n < 3 || req[0] != PURR_RDV_REQ) {
        return -1;
    }
    uint8_t seq = req[1], op = req[2];
    char args[PURR_RDT_MAX_TEXT + 1];
    size_t an = (size_t)n - 3 < sizeof(args) - 1 ? (size_t)n - 3 : sizeof(args) - 1;
    memcpy(args, req + 3, an);
    args[an] = '\0';
    const char *s[4] = {"", "", "", ""};
    int k = (an > 0) ? split(args, an + 1, s) : 0;
    static char buf[PURR_RDV_MAX_REPLY];                 /* one reply at a time: the session is serial */
    int rc = -1;
    size_t len = 0;
    const uint8_t *data = (const uint8_t *)buf;
    if (op == PURR_RDV_OP_HELLO) {
        rc = 0;
    } else if (op == PURR_RDV_OP_APPS && h->apps != NULL) {
        rc = h->apps(hctx, buf, sizeof(buf));
        len = rc > 0 ? (size_t)rc : 0;
        if (rc > 0) rc = 0;
    } else if (op == PURR_RDV_OP_DESC && h->desc != NULL && k >= 2) {
        uint32_t dl = 0;
        const uint8_t *d = h->desc(hctx, s[0], s[1], &dl);
        if (d == NULL && strcmp(s[1], "default") != 0) {
            d = h->desc(hctx, s[0], "default", &dl);
        }
        if (d == NULL || dl > PURR_RDV_MAX_REPLY) {
            rc = -2;
        } else {
            data = d;
            len = dl;
            rc = 0;
        }
    } else if (op == PURR_RDV_OP_COUNT && h->count != NULL && k >= 3) {
        rc = h->count(hctx, s[0], s[1], s[2]);
    } else if (op == PURR_RDV_OP_ROW && h->row != NULL && k >= 4) {
        int idx = 0;
        for (const char *p = s[3]; *p >= '0' && *p <= '9' && idx < 100000; p++) {
            idx = idx * 10 + (*p - '0');
        }
        rc = h->row(hctx, s[0], s[1], s[2], idx, buf, 1024);
        if (rc >= 0) {
            len = strnlen(buf, 1024);
            rc = 0;
        }
    } else if (op == PURR_RDV_OP_OPEN && h->open != NULL && k >= 1) {
        rc = h->open(hctx, s[0]);
    } else if (op == PURR_RDV_OP_GEN && h->gen != NULL && k >= 1) {
        rc = h->gen(hctx, s[0]);
        if (rc >= 0) {
            rc &= 0x7fff;
        }
    } else if (op == PURR_RDV_OP_IMAGE && h->image != NULL && k >= 2) {
        static uint16_t px[PURR_RDV_MAX_PX];
        int w = 0, ht = 0;
        rc = h->image(hctx, s[0], s[1], px, PURR_RDV_MAX_PX, &w, &ht);
        if (rc == 0 && w > 0 && ht > 0 && (unsigned)w * (unsigned)ht <= PURR_RDV_MAX_PX) {
            buf[0] = (char)(w & 0xff);
            buf[1] = (char)(w >> 8);
            buf[2] = (char)(ht & 0xff);
            buf[3] = (char)(ht >> 8);
            for (int i = 0; i < w * ht; i++) {
                buf[4 + 2 * i] = (char)(px[i] & 0xff);
                buf[5 + 2 * i] = (char)(px[i] >> 8);
            }
            len = 4 + 2 * (size_t)(w * ht);
        } else if (rc == 0) {
            rc = -2;
        }
    } else if (op == PURR_RDV_OP_ACT && h->action != NULL && k >= 3) {
        rc = h->action(hctx, s[0], s[1], s[2], buf, 256);
        len = strnlen(buf, 256);
    }
    send_reply(send, sctx, seq, rc, data, len);
    return 0;
}

/* ------------------------------------------------------------------ the client */

static uint8_t s_seq;

static int call(purr_rdc_t *c, uint8_t op, const char *a, const char *b, const char *d, const char *e, uint8_t *out, size_t cap, size_t *outlen)
{
    uint8_t f[PURR_RDT_MAX_TEXT + 8];
    size_t p = 0;
    uint8_t seq = ++s_seq;
    f[p++] = PURR_RDV_REQ;
    f[p++] = seq;
    f[p++] = op;
    const char *parts[4] = {a, b, d, e};
    for (int i = 0; i < 4 && parts[i] != NULL; i++) {
        size_t l = strlen(parts[i]);
        if (p + l + 1 > PURR_RDT_MAX_TEXT) {
            return -1001;
        }
        memcpy(f + p, parts[i], l + 1);
        p += l + 1;
    }
    {                                                    /* what is left of an earlier answer is not this one */
        uint8_t ch, junk[PURR_RDT_MAX_TEXT + 8];
        for (int i = 0; i < 32 && c->link->recv(c->ctx, c->peer, &ch, junk, sizeof(junk)) > 0; i++) {
        }
    }
    if (c->link->send(c->ctx, c->peer, PURR_PX_CH_TERMINAL, f, p) != 0) {
        return -1001;
    }
    uint32_t wait = c->line_wait_ms != 0 ? c->line_wait_ms : 12000u;
    uint32_t t0 = c->link->now_ms(c->ctx);
    int rc = 0, got_first = 0;
    size_t have = 0;
    uint8_t next = 0;
    while (c->link->now_ms(c->ctx) - t0 < wait) {
        uint8_t ch, buf[PURR_RDT_MAX_TEXT + 8];
        int r = c->link->recv(c->ctx, c->peer, &ch, buf, sizeof(buf));
        if (r <= 0 || ch != PURR_PX_CH_TERMINAL) {
            c->link->sleep_ms(c->ctx, 20);
            continue;
        }
        if (buf[0] == PURR_RDT_CLOSE) {
            return -1002;
        }
        if (buf[0] != PURR_RDV_REP || r < 4 || buf[1] != seq) {
            continue;                                    /* an old or foreign frame */
        }
        uint8_t index = buf[2], last = buf[3];
        if (index != next) {
            return -1003;
        }
        int off = 4;
        if (index == 0) {
            if (r < 6) {
                return -1003;
            }
            rc = (int16_t)(buf[4] | (buf[5] << 8));
            got_first = 1;
            off = 6;
        }
        size_t dl = (size_t)(r - off);
        if (out != NULL && have + dl + 1 <= cap) {
            memcpy(out + have, buf + off, dl);
            have += dl;
            out[have] = '\0';
        } else if (dl > 0) {
            return -1003;                                /* does not fit */
        }
        next++;
        t0 = c->link->now_ms(c->ctx);                    /* a long reply keeps the wait alive */
        if (last) {
            if (outlen != NULL) {
                *outlen = have;
            }
            return got_first ? rc : -1003;
        }
    }
    return -1000;
}

int purr_rdv_apps(purr_rdc_t *c, char *out, size_t cap) { return call(c, PURR_RDV_OP_APPS, NULL, NULL, NULL, NULL, (uint8_t *)out, cap, NULL); }
int purr_rdv_hello(purr_rdc_t *c, const char *profile) { return call(c, PURR_RDV_OP_HELLO, profile, NULL, NULL, NULL, NULL, 0, NULL); }
int purr_rdv_desc(purr_rdc_t *c, const char *app, const char *profile, uint8_t *out, size_t cap, size_t *outlen)
{
    return call(c, PURR_RDV_OP_DESC, app, profile, NULL, NULL, out, cap, outlen);
}
int purr_rdv_count(purr_rdc_t *c, const char *app, const char *view, const char *args) { return call(c, PURR_RDV_OP_COUNT, app, view, args ? args : "", NULL, NULL, 0, NULL); }
int purr_rdv_row(purr_rdc_t *c, const char *app, const char *view, const char *args, int index, char *out, size_t cap)
{
    char num[12];
    snprintf(num, sizeof(num), "%d", index);
    int rc = call(c, PURR_RDV_OP_ROW, app, view, args ? args : "", num, (uint8_t *)out, cap, NULL);
    return rc;
}
int purr_rdv_action(purr_rdc_t *c, const char *app, const char *action, const char *args, char *out, size_t cap)
{
    return call(c, PURR_RDV_OP_ACT, app, action, args ? args : "", NULL, (uint8_t *)out, cap, NULL);
}

int purr_rdv_open(purr_rdc_t *c, const char *app) { return call(c, PURR_RDV_OP_OPEN, app, NULL, NULL, NULL, NULL, 0, NULL); }
int purr_rdv_gen(purr_rdc_t *c, const char *app) { return call(c, PURR_RDV_OP_GEN, app, NULL, NULL, NULL, NULL, 0, NULL); }
int purr_rdv_image(purr_rdc_t *c, const char *app, const char *id, uint16_t *px, uint32_t cap_px, int *w, int *h)
{
    static uint8_t raw[4 + 2 * PURR_RDV_MAX_PX + 1];
    size_t n = 0;
    int rc = call(c, PURR_RDV_OP_IMAGE, app, id, NULL, NULL, raw, sizeof(raw), &n);
    if (rc != 0) {
        return rc;
    }
    int iw = raw[0] | (raw[1] << 8), ih = raw[2] | (raw[3] << 8);
    if (n < 4 || iw <= 0 || ih <= 0 || n != 4 + 2 * (size_t)iw * (size_t)ih || (uint32_t)(iw * ih) > cap_px) {
        return -1003;
    }
    for (int i = 0; i < iw * ih; i++) {
        px[i] = (uint16_t)(raw[4 + 2 * i] | (raw[5 + 2 * i] << 8));
    }
    *w = iw;
    *h = ih;
    return 0;
}
