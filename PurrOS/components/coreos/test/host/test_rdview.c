/* The views across the link (Modules/vdisplay/purr_rdview.c): a client asks a pretend host for its apps, a description (longer than one frame), a view's row count and rows,
 * and runs an action; a request that is not one, an unknown app, a reply that does not fit, a silent host and a host that closes the session. */
#include <stdio.h>
#include <string.h>

#include "testkit.h"
#include "purr_px_pair.h"
#include "purr_rdview.h"
#include "purr_rdterm.h"

static uint8_t q[64][PURR_RDT_MAX_TEXT + 8];
static int ql[64], qn, qh;
static uint32_t clock_ms;
static int silent, close_it;
static char last_action[80], last_profile[24];
static uint8_t blob[1500];

static int h_apps(void *c, char *o, size_t cap) { (void)c; snprintf(o, cap, "messages\ncontacts"); return (int)strlen(o); }
static const uint8_t *h_desc(void *c, const char *app, const char *prof, uint32_t *len)
{
    (void)c;
    if (strcmp(app, "messages") != 0 || strcmp(prof, "default") != 0) return NULL;      /* only the default exists: the host falls back to it */
    *len = sizeof(blob);
    return blob;
}
static int h_count(void *c, const char *app, const char *view, const char *args) { (void)c; return strcmp(app, "messages") == 0 && strcmp(view, "threads") == 0 && strcmp(args, "") == 0 ? 3 : -2; }
static int h_row(void *c, const char *app, const char *view, const char *args, int i, char *o, size_t cap)
{
    (void)c; (void)app; (void)view;
    snprintf(o, cap, "title=Row %d\nsub=%s", i, args);
    return (int)strlen(o);
}
static int h_action(void *c, const char *app, const char *act, const char *args, char *o, size_t cap)
{
    (void)c;
    snprintf(last_action, sizeof(last_action), "%s/%s/%s", app, act, args);
    snprintf(o, cap, "sent");
    return 0;
}
static int s_gen, s_opened;
static int h_open(void *c, const char *app) { (void)c; if (strcmp(app, "messages") == 0) { s_opened = 1; return 0; } return strcmp(app, "plain") == 0 ? -3 : -2; }
static int h_gen(void *c, const char *app) { (void)c; return strcmp(app, "messages") == 0 ? s_gen : -1; }
static int h_image(void *c, const char *app, const char *id, uint16_t *px, uint32_t cap, int *w, int *h)
{
    (void)c; (void)app;
    if (strcmp(id, "avatar") != 0 || cap < 32 * 32) return -1;
    *w = 32; *h = 32;
    for (int i = 0; i < 1024; i++) px[i] = (uint16_t)(i * 31 + 7);
    return 0;
}
static const purr_rdv_host_t HOST = {h_apps, h_desc, h_count, h_row, h_action, h_open, h_gen, h_image};

static int to_client(void *s, const uint8_t *f, int n) { (void)s; memcpy(q[qn], f, (size_t)n); ql[qn++] = n; return 0; }
static uint32_t l_now(void *c) { (void)c; return clock_ms; }
static void l_sleep(void *c, uint32_t ms) { (void)c; clock_ms += ms; }
static int l_send(void *c, const uint8_t id[8], uint8_t ch, const uint8_t *d, size_t n)
{
    (void)c; (void)id;
    CHECK_EQ(ch, PURR_PX_CH_TERMINAL);
    if (silent) return 0;
    if (close_it) { uint8_t cl = PURR_RDT_CLOSE; to_client(NULL, &cl, 1); return 0; }
    if (n > 3 && d[2] == PURR_RDV_OP_HELLO) snprintf(last_profile, sizeof(last_profile), "%s", (const char *)d + 3);
    purr_rdv_serve(&HOST, NULL, d, (int)n, to_client, NULL);
    return 0;
}
static int l_recv(void *c, const uint8_t id[8], uint8_t *ch, uint8_t *b, size_t cap)
{
    (void)c; (void)id;
    if (qh >= qn) return 0;
    int n = ql[qh];
    memcpy(b, q[qh++], (size_t)(n < (int)cap ? n : (int)cap));
    *ch = PURR_PX_CH_TERMINAL;
    return n;
}
static const purr_rdc_link_t L = {l_now, l_sleep, l_send, l_recv};
static void reset(void) { qn = qh = 0; clock_ms = 0; silent = close_it = 0; last_action[0] = 0; }

int main(void)
{
    purr_rdc_t c = {&L, NULL, {1, 2, 3, 4, 5, 6, 7, 8}, 0, 0};
    for (size_t i = 0; i < sizeof(blob); i++) blob[i] = (uint8_t)(i * 7 + 1);          /* binary, with zero bytes in it */
    blob[10] = 0;
    char out[300];
    uint8_t big[2048];
    size_t n = 0;

    reset();
    CHECK_EQ(purr_rdv_hello(&c, "ipod-mini"), 0);
    CHECK(strcmp(last_profile, "ipod-mini") == 0);
    CHECK_EQ(purr_rdv_apps(&c, out, sizeof(out)), 0);
    CHECK(strcmp(out, "messages\ncontacts") == 0);

    reset();
    CHECK_EQ(purr_rdv_desc(&c, "messages", "ipod-mini", big, sizeof(big), &n), 0);     /* asked for a profile it has not: the default came */
    CHECK_EQ(n, sizeof(blob));
    CHECK(memcmp(big, blob, sizeof(blob)) == 0);                                        /* eight frames, in order, byte for byte */
    reset();
    CHECK(purr_rdv_desc(&c, "messages", "ipod-mini", big, 100, &n) == -1003);          /* does not fit the caller's buffer */
    reset();
    CHECK(purr_rdv_desc(&c, "nope", "default", big, sizeof(big), &n) == -2);

    reset();
    CHECK_EQ(purr_rdv_count(&c, "messages", "threads", ""), 3);
    CHECK_EQ(purr_rdv_count(&c, "messages", "threads", NULL), 3);
    CHECK_EQ(purr_rdv_count(&c, "messages", "other", ""), -2);
    CHECK_EQ(purr_rdv_row(&c, "messages", "threads", "thread=7", 2, out, sizeof(out)), 0);
    CHECK(strcmp(out, "title=Row 2\nsub=thread=7") == 0);

    CHECK_EQ(purr_rdv_action(&c, "messages", "send", "to=a&text=hi", out, sizeof(out)), 0);
    CHECK(strcmp(out, "sent") == 0 && strcmp(last_action, "messages/send/to=a&text=hi") == 0);

    reset();                                                                            /* an old reply in the queue is not this call's answer */
    uint8_t f[8] = {PURR_RDV_REP, 99, 0, 1, 5, 0, 'x', 0};
    to_client(NULL, f, 7);
    CHECK_EQ(purr_rdv_count(&c, "messages", "threads", ""), 3);

    reset(); silent = 1;
    CHECK_EQ(purr_rdv_count(&c, "messages", "threads", ""), -1000);
    reset(); close_it = 1;
    CHECK_EQ(purr_rdv_count(&c, "messages", "threads", ""), -1002);

    reset();                                                                            /* open: the host starts an app, or says it does not serve views */
    CHECK_EQ(purr_rdv_open(&c, "messages"), 0);
    CHECK_EQ(s_opened, 1);
    CHECK_EQ(purr_rdv_open(&c, "plain"), -3);
    CHECK_EQ(purr_rdv_open(&c, "nope"), -2);

    reset(); s_gen = 5;                                                                 /* the change counter: it moves, the client sees it move */
    CHECK_EQ(purr_rdv_gen(&c, "messages"), 5);
    s_gen = 40000;
    CHECK_EQ(purr_rdv_gen(&c, "messages"), 40000 & 0x7fff);
    CHECK_EQ(purr_rdv_gen(&c, "nope"), -1);

    reset();                                                                            /* a picture: 2052 bytes over eleven frames, pixel for pixel */
    uint16_t px[1024];
    int w = 0, ht = 0;
    CHECK_EQ(purr_rdv_image(&c, "messages", "avatar", px, 1024, &w, &ht), 0);
    CHECK(w == 32 && ht == 32);
    int same = 1;
    for (int i = 0; i < 1024; i++) if (px[i] != (uint16_t)(i * 31 + 7)) same = 0;
    CHECK(same);
    CHECK_EQ(purr_rdv_image(&c, "messages", "missing", px, 1024, &w, &ht), -1);
    CHECK_EQ(purr_rdv_image(&c, "messages", "avatar", px, 100, &w, &ht), -1003);       /* does not fit the caller's buffer */

    uint8_t junk[3] = {PURR_RDT_LINE, 0, 0};                                            /* not a request */
    CHECK_EQ(purr_rdv_serve(&HOST, NULL, junk, 3, to_client, NULL), -1);
    TK_DONE("test_rdview");
}
