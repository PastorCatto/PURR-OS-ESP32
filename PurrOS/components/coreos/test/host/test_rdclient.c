/* The remote shell client (Modules/vdisplay/purr_rdclient.c) against a pretend node: a login that is accepted and one that is refused, a command whose output comes in pieces,
 * a node that stops answering, a node that closes the session, and old frames that must not be taken for the answer. */
#include <stdio.h>
#include <string.h>

#include "testkit.h"
#include "purr_px_pair.h"
#include "purr_rdclient.h"
#include "purr_rdterm.h"

static uint8_t q[16][PURR_RDT_MAX_TEXT + 8];
static int ql[16], qn, qh;
static uint32_t clock_ms;
static int silent, close_on_line, signed_in;
static char last_line[PURR_RDT_MAX_TEXT + 8];

static void push(const uint8_t *m, int n) { memcpy(q[qn], m, (size_t)n); ql[qn++] = n; }
static uint32_t l_now(void *c) { (void)c; return clock_ms; }
static void l_sleep(void *c, uint32_t ms) { (void)c; clock_ms += ms; }
static int l_send(void *c, const uint8_t id[8], uint8_t ch, const uint8_t *d, size_t n)
{
    (void)c; (void)id;
    CHECK_EQ(ch, PURR_PX_CH_TERMINAL);
    if (silent) {
        return 0;
    }
    uint8_t f[PURR_RDT_MAX_TEXT + 8];
    char user[40], pass[80], text[PURR_RDT_MAX_TEXT + 1];
    if (purr_rdt_login_get(d, (int)n, user, sizeof(user), pass, sizeof(pass)) == 0) {
        signed_in = strcmp(user, "admin") == 0 && strcmp(pass, "pw") == 0;
        push(f, purr_rdt_result_put(signed_in, signed_in ? "welcome" : "wrong name or password", f, sizeof(f)));
    } else if (purr_rdt_text_get(PURR_RDT_LINE, d, (int)n, text, sizeof(text)) == 0) {
        snprintf(last_line, sizeof(last_line), "%s", text);
        if (close_on_line) {
            f[0] = PURR_RDT_CLOSE;
            push(f, 1);
        } else {
            push(f, purr_rdt_text_put(PURR_RDT_OUT, "line one\n", f, sizeof(f)));
            push(f, purr_rdt_text_put(PURR_RDT_OUT, "line two\n", f, sizeof(f)));
            push(f, purr_rdt_done_put(7, f, sizeof(f)));
        }
    }
    return 0;
}
static int l_recv(void *c, const uint8_t id[8], uint8_t *ch, uint8_t *b, size_t cap)
{
    (void)c; (void)id;
    if (qh >= qn) {
        return 0;
    }
    int n = ql[qh];
    memcpy(b, q[qh++], (size_t)(n < (int)cap ? n : (int)cap));
    *ch = PURR_PX_CH_TERMINAL;
    return n;
}
static const purr_rdc_link_t L = {l_now, l_sleep, l_send, l_recv};

static char got[200];
static void on_out(void *o, const char *t) { (void)o; strncat(got, t, sizeof(got) - strlen(got) - 1); strncat(got, "|", sizeof(got) - strlen(got) - 1); }   /* a frame is a line: the node flushes at each newline, which the receiving side drops with every other control byte */

static void reset(void) { qn = qh = 0; clock_ms = 0; silent = close_on_line = signed_in = 0; got[0] = '\0'; last_line[0] = '\0'; }

int main(void)
{
    purr_rdc_t c = {&L, NULL, {1, 2, 3, 4, 5, 6, 7, 8}, 0, 0};
    char msg[80];

    reset();
    CHECK_EQ(purr_rdc_login(&c, "admin", "pw", msg, sizeof(msg)), 0);
    CHECK(strcmp(msg, "welcome") == 0);
    CHECK_EQ(purr_rdc_run(&c, "status", on_out, NULL), 7);                        /* the node's return code */
    CHECK(strcmp(got, "line one|line two|") == 0 && strcmp(last_line, "status") == 0);

    reset();
    CHECK_EQ(purr_rdc_login(&c, "admin", "nope", msg, sizeof(msg)), 1);           /* refused, with the node's words */
    CHECK(strcmp(msg, "wrong name or password") == 0);

    reset();                                                                       /* an old frame in the queue is not this login's answer */
    uint8_t f[PURR_RDT_MAX_TEXT + 8];
    push(f, purr_rdt_result_put(0, "old", f, sizeof(f)));
    CHECK_EQ(purr_rdc_login(&c, "admin", "pw", msg, sizeof(msg)), 0);
    CHECK(strcmp(msg, "welcome") == 0);

    reset();
    silent = 1;
    CHECK_EQ(purr_rdc_login(&c, "admin", "pw", msg, sizeof(msg)), -1);            /* no answer */
    CHECK(clock_ms >= 20000);
    clock_ms = 0;
    CHECK_EQ(purr_rdc_run(&c, "status", on_out, NULL), -1000);
    CHECK(clock_ms >= 12000);

    reset();
    close_on_line = 1;
    CHECK_EQ(purr_rdc_run(&c, "status", on_out, NULL), -1002);                    /* the node closed the session */

    reset();
    char longline[PURR_RDT_MAX_TEXT + 40];
    memset(longline, 'a', sizeof(longline) - 1);
    longline[sizeof(longline) - 1] = '\0';
    CHECK_EQ(purr_rdc_run(&c, longline, on_out, NULL), -1001);                    /* a line that does not fit a frame is refused, not cut */
    TK_DONE("rdclient");
}
