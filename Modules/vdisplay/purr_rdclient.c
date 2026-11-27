/* purr_rdclient.c - see purr_rdclient.h. */
#include "purr_rdclient.h"

#include <string.h>

#include "purr_px_pair.h"
#include "purr_rdterm.h"

#define LOGIN_WAIT(c) ((c)->login_wait_ms != 0 ? (c)->login_wait_ms : 20000u)
#define LINE_WAIT(c)  ((c)->line_wait_ms != 0 ? (c)->line_wait_ms : 12000u)

static void drain(purr_rdc_t *c)                         /* what is left of an earlier answer must not be taken for this one */
{
    uint8_t ch, buf[PURR_RDT_MAX_TEXT + 8];
    for (int i = 0; i < 32 && c->link->recv(c->ctx, c->peer, &ch, buf, sizeof(buf)) > 0; i++) {
    }
}

int purr_rdc_login(purr_rdc_t *c, const char *user, const char *pass, char *msg, size_t cap)
{
    uint8_t f[PURR_RDT_MAX_TEXT + 8];
    int n = purr_rdt_login_put(user, pass, f, (int)sizeof(f));
    if (msg != NULL && cap > 0) {
        msg[0] = '\0';
    }
    if (n < 0) {
        return -1;
    }
    drain(c);
    if (c->link->send(c->ctx, c->peer, PURR_PX_CH_TERMINAL, f, (size_t)n) != 0) {
        memset(f, 0, sizeof(f));
        return -1;
    }
    memset(f, 0, sizeof(f));                             /* it held the password */
    uint32_t t0 = c->link->now_ms(c->ctx);
    while (c->link->now_ms(c->ctx) - t0 < LOGIN_WAIT(c)) {
        uint8_t ch, buf[PURR_RDT_MAX_TEXT + 8];
        int r = c->link->recv(c->ctx, c->peer, &ch, buf, sizeof(buf));
        int ok;
        char text[PURR_RDT_MAX_TEXT + 1];
        if (r > 0 && ch == PURR_PX_CH_TERMINAL && purr_rdt_result_get(buf, r, &ok, text, sizeof(text)) == 0) {
            if (msg != NULL && cap > 0) {
                strncpy(msg, text, cap - 1);
                msg[cap - 1] = '\0';
            }
            return ok ? 0 : 1;
        }
        c->link->sleep_ms(c->ctx, 50);
    }
    return -1;
}

int purr_rdc_run(purr_rdc_t *c, const char *line, purr_rdc_out_fn out, void *octx)
{
    uint8_t f[PURR_RDT_MAX_TEXT + 8];
    int n = purr_rdt_text_put(PURR_RDT_LINE, line, f, (int)sizeof(f));
    if (n < 0) {
        return -1001;
    }
    drain(c);
    if (c->link->send(c->ctx, c->peer, PURR_PX_CH_TERMINAL, f, (size_t)n) != 0) {
        return -1001;
    }
    uint32_t t0 = c->link->now_ms(c->ctx);
    while (c->link->now_ms(c->ctx) - t0 < LINE_WAIT(c)) {
        uint8_t ch, buf[PURR_RDT_MAX_TEXT + 8];
        int r = c->link->recv(c->ctx, c->peer, &ch, buf, sizeof(buf));
        if (r > 0 && ch == PURR_PX_CH_TERMINAL) {
            char text[PURR_RDT_MAX_TEXT + 1];
            int rc;
            if (purr_rdt_text_get(PURR_RDT_OUT, buf, r, text, sizeof(text)) == 0) {
                if (out != NULL) {
                    out(octx, text);
                }
                t0 = c->link->now_ms(c->ctx);            /* output keeps the wait alive */
                continue;
            }
            if (purr_rdt_done_get(buf, r, &rc) == 0) {
                return rc;
            }
            if (r >= 1 && buf[0] == PURR_RDT_CLOSE) {
                return -1002;
            }
        } else {
            c->link->sleep_ms(c->ctx, 30);
        }
    }
    return -1000;
}

void purr_rdc_close(purr_rdc_t *c)
{
    uint8_t cl = PURR_RDT_CLOSE;
    c->link->send(c->ctx, c->peer, PURR_PX_CH_TERMINAL, &cl, 1);
}
