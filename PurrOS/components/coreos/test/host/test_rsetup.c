/* The remote setup wizard (Modules/proximity/purr_rsetup.c) against a pretend node: the steps asked in order, only what the node says it needs, a mismatch of the passwords asked again,
 * a refusal or a silent node ending it, and backing out leaving what was already accepted. */
#include <stdio.h>
#include <string.h>

#include "testkit.h"
#include "purr_px_pair.h"
#include "purr_px_setup.h"
#include "purr_rsetup.h"

static struct { int has_account; char name[40], user[40], pass[80], ssid[40], wpass[80], app[40]; int done; } dev;
static purr_pxs_node_t node;
static uint8_t queue[8][40];
static int qlen[8], qn, qhead;
static uint32_t clock_ms;
static int silent;                         /* the node does not answer */
static int refuse_acct;

static int o_has(void *c) { (void)c; return dev.has_account; }
static int o_name(void *c, const char *n) { (void)c; snprintf(dev.name, sizeof(dev.name), "%s", n); return 0; }
static int o_acct(void *c, const char *u, const char *p) { (void)c; if (refuse_acct) return -1; snprintf(dev.user, sizeof(dev.user), "%s", u); snprintf(dev.pass, sizeof(dev.pass), "%s", p); dev.has_account = 1; return 0; }
static int o_wifi(void *c, const char *s, const char *p) { (void)c; snprintf(dev.ssid, sizeof(dev.ssid), "%s", s); snprintf(dev.wpass, sizeof(dev.wpass), "%s", p); return 0; }
static int o_inst(void *c, const char *a) { (void)c; snprintf(dev.app, sizeof(dev.app), "%s", a); return 0; }
static void o_done(void *c) { (void)c; dev.done++; }
static const purr_pxs_ops_t nops = {o_has, o_name, o_acct, o_wifi, o_inst, o_done};

static void push(const uint8_t *m, int n) { memcpy(queue[qn], m, (size_t)n); qlen[qn++] = n; }

static uint32_t l_now(void *c) { (void)c; return clock_ms; }
static void l_sleep(void *c, uint32_t ms) { (void)c; clock_ms += ms; }
static int l_send(void *c, const uint8_t id[8], uint8_t ch, const uint8_t *d, size_t n)
{
    (void)c; (void)id;
    CHECK_EQ(ch, PURR_PX_CH_SETUP);
    if (!silent) {
        uint8_t out[8];
        int al = purr_pxs_node_rx(&node, d, n, out, sizeof(out));
        if (al > 0) {
            push(out, al);
        }
    }
    return 0;
}
static int l_recv(void *c, const uint8_t id[8], uint8_t *ch, uint8_t *buf, size_t cap)
{
    (void)c; (void)id;
    if (qhead >= qn) {
        return 0;
    }
    int n = qlen[qhead];
    memcpy(buf, queue[qhead++], (size_t)(n < (int)cap ? n : (int)cap));
    *ch = PURR_PX_CH_SETUP;
    return n;
}
static const purr_rsetup_link_t link_ops = {l_now, l_sleep, l_send, l_recv};

/* the screen: scripted answers, in the order the wizard asks */
static const char *texts[8];
static int ntext, itext, back_out_at = -1;
static int meshtastic, finish;
static char log_status[8][80];
static int nstatus;
static char asked[8][48];
static bool u_text(void *c, const char *t, const char *p, char *out, int cap, bool secret)
{
    (void)c; (void)t; (void)secret;
    snprintf(asked[itext < 8 ? itext : 7], sizeof(asked[0]), "%s", p);
    if (itext == back_out_at || itext >= ntext) {
        itext++;
        return false;
    }
    snprintf(out, (size_t)cap, "%s", texts[itext++]);
    return true;
}
static int u_choice(void *c, const char *t, const char *p, const char *s, const char *y, const char *n)
{
    (void)c; (void)t; (void)s; (void)y; (void)n;
    return strstr(p, "Meshtastic") != NULL ? meshtastic : finish;
}
static void u_status(void *c, const char *t, const char *l1, const char *l2) { (void)c; (void)t; if (nstatus < 8) snprintf(log_status[nstatus++], sizeof(log_status[0]), "%s|%s", l1, l2); }
static bool u_wifi(void *c, char ssid[33], char pass[65]) { (void)c; snprintf(ssid, 33, "HomeNet"); snprintf(pass, 65, "hunter2"); return true; }
static const purr_rsetup_ui_t ui = {u_text, u_choice, u_status, u_wifi};

static void reset(void)
{
    memset(&dev, 0, sizeof(dev));
    memset(queue, 0, sizeof(queue));
    memset(asked, 0, sizeof(asked));
    qn = qhead = 0;
    clock_ms = 0;
    silent = refuse_acct = 0;
    ntext = itext = 0;
    back_out_at = -1;
    nstatus = 0;
    meshtastic = finish = 1;
    purr_pxs_node_init(&node, &nops, NULL);
    node.open = 1;
    uint8_t m[40];
    int n = purr_pxs_node_needs(&node, "HELTEC-3F2A", m, sizeof(m));
    push(m, n);
}

static const uint8_t ID[8] = {1, 2, 3, 4, 5, 6, 7, 8};
static const purr_rsetup_t R = {&link_ops, &ui, NULL, 0, 0, 0};

static void test_the_whole_road(void)
{
    reset();
    texts[0] = "Ridge relay"; texts[1] = "admin"; texts[2] = "pw12345"; texts[3] = "pw12345"; ntext = 4;
    CHECK_EQ(purr_rsetup_run(&R, ID, "HELTEC-3F2A"), PURR_RSETUP_DONE);
    CHECK(strcmp(dev.name, "Ridge relay") == 0 && strcmp(dev.user, "admin") == 0 && strcmp(dev.pass, "pw12345") == 0);
    CHECK(strcmp(dev.ssid, "HomeNet") == 0 && strcmp(dev.wpass, "hunter2") == 0 && strcmp(dev.app, "meshtastic") == 0);
    CHECK_EQ(dev.done, 1);
}

static void test_only_what_the_node_still_needs_is_asked(void)
{
    reset();
    node.got_name = 1;                                       /* the name is already set */
    qn = qhead = 0;
    uint8_t m[40];
    push(m, purr_pxs_node_needs(&node, "HELTEC-3F2A", m, sizeof(m)));
    texts[0] = "admin"; texts[1] = "pw12345"; texts[2] = "pw12345"; ntext = 3;
    meshtastic = 0;
    CHECK_EQ(purr_rsetup_run(&R, ID, "HELTEC-3F2A"), PURR_RSETUP_DONE);
    CHECK(strstr(asked[0], "User name") != NULL);            /* the first question is the account, not the name */
    CHECK(dev.name[0] == '\0' && dev.app[0] == '\0' && strcmp(dev.user, "admin") == 0);
}

static void test_passwords_that_differ_are_asked_again(void)
{
    reset();
    texts[0] = "Ridge"; texts[1] = "admin"; texts[2] = "one"; texts[3] = "two"; texts[4] = "admin"; texts[5] = "same"; texts[6] = "same"; ntext = 7;
    CHECK_EQ(purr_rsetup_run(&R, ID, "H"), PURR_RSETUP_DONE);
    CHECK(strcmp(dev.pass, "same") == 0);
    CHECK(nstatus >= 1 && strstr(log_status[0], "differ") != NULL);
}

static void test_backing_out_keeps_what_was_accepted_and_closes_nothing(void)
{
    reset();
    texts[0] = "Ridge relay"; ntext = 1;                    /* then the account question is backed out of */
    CHECK_EQ(purr_rsetup_run(&R, ID, "H"), PURR_RSETUP_ENDED);
    CHECK(strcmp(dev.name, "Ridge relay") == 0);
    CHECK(dev.user[0] == '\0' && dev.done == 0);
}

static void test_a_refusal_ends_it_and_says_so(void)
{
    reset();
    refuse_acct = 1;
    texts[0] = "Ridge"; texts[1] = "admin"; texts[2] = "pw"; texts[3] = "pw"; ntext = 4;
    CHECK_EQ(purr_rsetup_run(&R, ID, "H"), PURR_RSETUP_ENDED);
    CHECK(nstatus >= 1 && strstr(log_status[nstatus - 1], "could not do it") != NULL);
    CHECK_EQ(dev.done, 0);
}

static void test_a_silent_node_times_out(void)
{
    reset();
    silent = 1;
    texts[0] = "Ridge"; ntext = 1;
    CHECK_EQ(purr_rsetup_run(&R, ID, "H"), PURR_RSETUP_ENDED);
    CHECK(nstatus >= 1 && strstr(log_status[0], "No answer") != NULL);
    CHECK(clock_ms >= 8000);
}

static void test_not_yet_leaves_setup_open(void)
{
    reset();
    finish = 0;
    texts[0] = "Ridge"; texts[1] = "admin"; texts[2] = "pw"; texts[3] = "pw"; ntext = 4;
    CHECK_EQ(purr_rsetup_run(&R, ID, "H"), PURR_RSETUP_ENDED);
    CHECK(dev.done == 0 && strcmp(dev.user, "admin") == 0);
}

int main(void)
{
    test_the_whole_road();
    test_only_what_the_node_still_needs_is_asked();
    test_passwords_that_differ_are_asked_again();
    test_backing_out_keeps_what_was_accepted_and_closes_nothing();
    test_a_refusal_ends_it_and_says_so();
    test_a_silent_node_times_out();
    test_not_yet_leaves_setup_open();
    TK_DONE("rsetup");
}
