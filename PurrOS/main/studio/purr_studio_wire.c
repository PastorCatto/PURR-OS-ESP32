/* purr_studio_wire.c - see purr_studio_wire.h. */
#include "purr_studio_wire.h"

#include <stdio.h>
#include <string.h>

void purr_st_wipe(void *p, size_t n)
{
    volatile uint8_t *v = p;
    while (n--) {
        *v++ = 0;
    }
}

void purr_st_wire_init(purr_st_wire_t *w, const purr_st_io_t *io, uint8_t *in, size_t in_cap, int (*got)(void *, int, char *, size_t), void *got_ctx)
{
    memset(w, 0, sizeof(*w));
    w->io = *io;
    w->in = in;
    w->in_cap = in_cap;
    w->got = got;
    w->got_ctx = got_ctx;
}

void purr_st_wire_reset(purr_st_wire_t *w)
{
    w->rec_n = 0;
    w->in_n = 0;
    w->in_type = 0;
    w->seq = 0;
}

int purr_st_wire_send(purr_st_wire_t *w, int type, const char *json, size_t n)
{
    size_t at = 0;
    int r = 0;
    do {
        size_t part = n - at > PURR_ST_CHUNK ? PURR_ST_CHUNK : n - at;
        uint8_t *m = w->msg;
        m[0] = (uint8_t)type;
        m[1] = at + part < n ? 1 : 0;           /* MORE */
        m[2] = (uint8_t)w->seq;
        m[3] = (uint8_t)(w->seq >> 8);
        w->seq++;
        for (int i = 0; i < 4; i++) {
            m[4 + i] = (uint8_t)(part >> (8 * i));
        }
        if (part > 0) {
            memcpy(m + 8, json + at, part);
        }
        int len = w->io.seal(w->io.ctx, m, 8 + part, w->out + 2, sizeof(w->out) - 2);
        if (len <= 0 || (size_t)len > PURR_ST_MAX_RECORD) {
            r = -1;
            break;
        }
        w->out[0] = (uint8_t)len;
        w->out[1] = (uint8_t)(len >> 8);
        if (w->io.send(w->io.ctx, w->out, 2 + (size_t)len) != 0) {
            r = -1;
            break;
        }
        at += part;
    } while (at < n);
    purr_st_wipe(w->msg, sizeof(w->msg));       /* a request may carry a passphrase */
    return r;
}

/* One whole record has arrived in w->rec. */
static int record(purr_st_wire_t *w, size_t len)
{
    int n = w->io.open(w->io.ctx, w->rec + 2, len, w->plain, sizeof(w->plain));
    if (n < 8) {
        return -1;
    }
    const uint8_t *m = w->plain;
    int type = m[0], more = m[1] & 1;
    size_t size = (size_t)m[4] | ((size_t)m[5] << 8) | ((size_t)m[6] << 16) | ((size_t)m[7] << 24);
    if (size != (size_t)n - 8 || type < PURR_ST_HELLO || type > PURR_ST_PONG) {
        return -1;
    }
    if (w->in_type != 0 && (w->in_type != type || size == 0)) {
        return -1;                              /* a message broken into pieces wrongly */
    }
    if (size > w->in_cap || w->in_n > w->in_cap - 1 - size) {
        return -1;                              /* longer than what is taken */
    }
    if (size > 0) {
        memcpy(w->in + w->in_n, m + 8, size);
    }
    w->in_n += size;
    if (more) {
        w->in_type = type;
        return 0;
    }
    w->in[w->in_n] = '\0';
    size_t total = w->in_n;
    w->in_n = 0;
    w->in_type = 0;
    return w->got(w->got_ctx, type, (char *)w->in, total) < 0 ? -1 : 0;
}

int purr_st_wire_feed(purr_st_wire_t *w, const uint8_t *data, size_t n)
{
    while (n > 0) {
        size_t need = 2;
        if (w->rec_n >= 2) {
            size_t len = (size_t)w->rec[0] | ((size_t)w->rec[1] << 8);
            if (len == 0 || len > PURR_ST_MAX_RECORD) {
                return -1;
            }
            need = 2 + len;
        }
        size_t take = need - w->rec_n < n ? need - w->rec_n : n;
        memcpy(w->rec + w->rec_n, data, take);
        w->rec_n += take;
        data += take;
        n -= take;
        if (w->rec_n >= 2) {
            size_t len = (size_t)w->rec[0] | ((size_t)w->rec[1] << 8);
            if (len == 0 || len > PURR_ST_MAX_RECORD) {
                return -1;
            }
            if (w->rec_n == 2 + len) {
                w->rec_n = 0;
                if (record(w, len) != 0) {
                    return -1;
                }
            }
        }
    }
    return 0;
}

int purr_st_json_str(char *out, size_t cap, const char *s)
{
    size_t at = 0;
#define PUT(c) do { if (at + 1 >= cap) { return -1; } out[at++] = (char)(c); } while (0)
    PUT('"');
    for (const unsigned char *p = (const unsigned char *)s; *p != '\0'; p++) {
        if (*p == '"' || *p == '\\') {
            PUT('\\');
            PUT(*p);
        } else if (*p < 0x20) {
            char esc[8];
            snprintf(esc, sizeof(esc), "\\u%04x", *p);
            for (int i = 0; esc[i] != '\0'; i++) {
                PUT(esc[i]);
            }
        } else {
            PUT(*p);                            /* UTF-8 goes through as it is */
        }
    }
    PUT('"');
#undef PUT
    out[at] = '\0';
    return (int)at;
}
