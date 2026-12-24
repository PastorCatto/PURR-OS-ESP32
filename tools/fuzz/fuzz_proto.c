/* Fuzzes the message decoders that read what another device sends: sharing, node setup (both ends), the screen protocol and its decompressors, the remote
 * terminal and the server-app protocol (both ends). The first byte picks which. Built and run by run.sh (clang, libFuzzer, ASan and UBSan). */
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "purr_px_setup.h"
#include "purr_rdclient.h"
#include "purr_rdisp.h"
#include "purr_rdterm.h"
#include "purr_rdview.h"
#include "purr_rsetup.h"
#include "purr_share.h"

static const uint8_t *s_d;
static size_t s_n;

static uint8_t take8(void)
{
    if (!s_n) {
        return 0;
    }
    s_n--;
    return *s_d++;
}

/* the next message: a length byte (twice as long if `big`), then that much of the input, in a block of exactly that size so a read past it is caught */
static uint8_t *take_msg(int *len, int big)
{
    int want = take8();
    if (big) {
        want = want * 9;
    }
    if ((size_t)want > s_n) {
        want = (int)s_n;
    }
    uint8_t *m = malloc(want > 0 ? (size_t)want : 1);
    if (want > 0) {
        memcpy(m, s_d, (size_t)want);
    }
    s_d += want;
    s_n -= (size_t)want;
    *len = want;
    return m;
}

/* ---------------------------------------------------------------- sharing */

static void share(void)
{
    static const uint8_t peers[2][8] = {{1, 2, 3, 4, 5, 6, 7, 8}, {9, 9, 9, 9, 9, 9, 9, 9}};
    purr_share_rx_t r;
    purr_share_rx_reset(&r);
    uint8_t *buf = NULL;
    uint32_t now = 0;
    purr_share_offer_t o = {.kind = PURR_SHARE_KIND_APP, .size = 1u + take8() * 9u};
    memcpy(o.name, "app", 4);
    uint8_t *pkg = malloc(o.size), *frame = malloc(PURR_SHARE_FRAME_MAX);      /* exact sizes: the sanitizer sees a read or write past either */
    memset(pkg, 7, o.size);
    purr_share_tx_t t;
    purr_share_tx_start(&t, peers[0], &o, pkg, now);
    while (s_n > 0) {
        uint8_t op = take8();
        if (op & 4) {                                        /* the sending side: frames out, anything back */
            if (op & 8) {
                int k = purr_share_tx_next(&t, frame, PURR_SHARE_FRAME_MAX);
                if (k > 0 && (op & 16)) {
                    purr_share_tx_sent(&t, now);
                }
            } else {
                int len;
                uint8_t *m = take_msg(&len, op & 2);
                purr_share_tx_feed(&t, peers[op & 1], m, len, now);
                free(m);
            }
            now += take8() * 500u;
            purr_share_tx_timed_out(&t, now);
            if (t.sent > o.size) {
                abort();
            }
            continue;
        }
        int len;
        uint8_t *m = take_msg(&len, op & 2);
        const uint8_t *who = peers[op & 1];
        purr_share_event_t ev = purr_share_rx_feed(&r, who, m, len, 4096, buf, now);
        free(m);
        if (ev == PURR_SHARE_EV_OFFER) {
            free(buf);
            buf = malloc(r.offer.size ? r.offer.size : 1);
            purr_share_rx_accept(&r, now);
        }
        now += take8() * 500u;
        if (purr_share_rx_timed_out(&r, now)) {
            purr_share_rx_reset(&r);
        }
    }
    free(buf);
    free(pkg);
    free(frame);
}

/* ---------------------------------------------------------------- setup: the node */

static int s_has_account;
static int op_has(void *c) { (void)c; return s_has_account; }
static int op_name(void *c, const char *n) { (void)c; return strlen(n) > PURR_PXS_MAX_NAME; }
static int op_acct(void *c, const char *u, const char *p) { (void)c; return (int)(strlen(u) + strlen(p)) < 0; }
static int op_wifi(void *c, const char *s, const char *p) { (void)c; return (int)(strlen(s) + strlen(p)) < 0; }
static int op_install(void *c, const char *n) { (void)c; return (int)strlen(n) < 0; }
static void op_done(void *c) { (void)c; }
static const purr_pxs_ops_t k_ops = {op_has, op_name, op_acct, op_wifi, op_install, op_done};

static void node_setup(void)
{
    purr_pxs_node_t n;
    purr_pxs_node_init(&n, &k_ops, NULL);
    s_has_account = take8() & 1;
    n.open = take8() & 1;
    while (s_n > 0) {
        int len;
        uint8_t *m = take_msg(&len, 0);
        uint8_t out[PURR_PXS_MAX_MSG + 8];
        purr_pxs_node_rx(&n, m, (size_t)len, out, (take8() & 1) ? sizeof(out) : 2);
        unsigned flags;
        char name[PURR_PXS_MAX_NAME + 1];
        purr_pxs_parse_needs(m, (size_t)len, &flags, name);
        purr_pxs_node_needs(&n, "node", out, sizeof(out));
        free(m);
    }
}

/* ---------------------------------------------------------------- setup: the other end */

static uint32_t s_clock;
static uint32_t c_now(void *c) { (void)c; return s_clock += 50; }
static void c_sleep(void *c, uint32_t ms) { (void)c; s_clock += ms; }
static int c_send(void *c, const uint8_t id[8], uint8_t ch, const uint8_t *d, size_t n) { (void)c; (void)id; (void)ch; (void)d; (void)n; return take8() == 0xFF ? -1 : 0; }
static int c_recv(void *c, const uint8_t id[8], uint8_t *ch, uint8_t *buf, size_t cap)
{
    (void)c;
    (void)id;
    if (!s_n) {
        return 0;
    }
    *ch = (take8() & 3) == 0 ? 2 : 3;
    int len;
    uint8_t *m = take_msg(&len, 0);
    if ((size_t)len > cap) {
        len = (int)cap;
    }
    memcpy(buf, m, (size_t)len);
    free(m);
    return len;
}
static bool u_text(void *c, const char *t, const char *p, char *out, int cap, bool secret)
{
    (void)c;
    (void)secret;
    if (strlen(t) + strlen(p) == 0 || take8() < 40) {
        return false;
    }
    int len;
    uint8_t *m = take_msg(&len, 0);
    if (len > cap - 1) {
        len = cap - 1;
    }
    memcpy(out, m, (size_t)len);
    out[len] = '\0';
    free(m);
    return true;
}
static int u_choice(void *c, const char *t, const char *p, const char *s, const char *y, const char *n)
{
    (void)c;
    return (int)(strlen(t) + strlen(p) + strlen(y) + strlen(n) + (s ? strlen(s) : 0) > 0) & take8();
}
static void u_status(void *c, const char *t, const char *a, const char *b) { (void)c; (void)t; (void)a; (void)b; }
static bool u_wifi(void *c, char ssid[33], char pass[65])
{
    (void)c;
    strcpy(ssid, "net");
    strcpy(pass, "password1");
    return take8() & 1;
}

static void client_setup(void)
{
    static const purr_rsetup_link_t link = {c_now, c_sleep, c_send, c_recv};
    static const purr_rsetup_ui_t ui = {u_text, u_choice, u_status, u_wifi};
    purr_rsetup_t r = {.link = &link, .ui = &ui, .ack_wait_ms = 200, .needs_wait_ms = 200, .pause_ms = 1};
    static const uint8_t id[8] = {1};
    purr_rsetup_run(&r, id, "node");
}

/* ---------------------------------------------------------------- the screen */

static void screen(void)
{
    while (s_n > 0) {
        uint8_t op = take8();
        int len;
        uint8_t *m = take_msg(&len, op & 0x80);
        switch (op & 7) {
        case 0: {
            purr_rd_hdr_t h;
            purr_rd_hdr_get(m, len, &h);
            break;
        }
        case 1: {
            purr_rd_hello_t h;
            purr_rd_hello_get(m, len, &h);
            purr_rd_welcome_t w;
            purr_rd_welcome_get(m, len, &w);
            break;
        }
        case 2: {
            purr_rd_rect_msg_t r;
            purr_rd_fill_t f;
            purr_rd_copy_t c;
            purr_rd_input_t in;
            purr_rd_rect_get(m, len, &r);
            purr_rd_fill_get(m, len, &f);
            purr_rd_copy_get(m, len, &c);
            purr_rd_input_get(m, len, &in);
            break;
        }
        default: {                                              /* a compressed rectangle, unpacked into a block of exactly its size */
            int fmt = take8() & 1, w = take8() % 64 + 1, h = take8() % 32 + 1;
            int raw = purr_rd_raw_bytes(fmt, w, h);
            if (raw > 0 && raw <= 65536) {
                uint8_t *dst = malloc((size_t)raw);
                purr_rd_decode((op >> 3) % 3, m, len, dst, raw);
                free(dst);
            }
            break;
        }
        }
        free(m);
    }
}

/* ---------------------------------------------------------------- the terminal */

static void terminal(void)
{
    static purr_rdt_screen_t scr;
    purr_rdt_screen_init(&scr);
    while (s_n > 0) {
        uint8_t op = take8();
        int len;
        uint8_t *m = take_msg(&len, 0);
        int cap = 1 + (take8() % 80);
        char *a = malloc((size_t)cap), *b = malloc((size_t)cap);
        int v = 0;
        switch (op & 7) {
        case 0: purr_rdt_login_get(m, len, a, cap, b, cap); break;
        case 1: purr_rdt_text_get(PURR_RDT_LINE, m, len, a, cap); break;
        case 2: purr_rdt_text_get(PURR_RDT_OUT, m, len, a, cap); break;
        case 3: purr_rdt_result_get(m, len, &v, a, cap); break;
        case 4: purr_rdt_done_get(m, len, &v); break;
        default: {
            char *t = malloc((size_t)len + 1);
            memcpy(t, m, (size_t)len);
            t[len] = '\0';
            purr_rdt_screen_write(&scr, t);
            free(t);
            break;
        }
        }
        free(a);
        free(b);
        free(m);
    }
}

/* ---------------------------------------------------------------- server apps: the node's side */

static int h_apps(void *c, char *out, size_t cap) { (void)c; int n = 9 < cap ? 9 : (int)cap; memcpy(out, "one\ntwo\n", (size_t)n > 8 ? 8 : (size_t)n); return n > 8 ? 8 : n; }
static const uint8_t *h_desc(void *c, const char *app, const char *profile, uint32_t *len) { (void)c; static const uint8_t d[64] = {1}; *len = sizeof(d); return strlen(app) + strlen(profile) > 3 ? d : NULL; }
static int h_count(void *c, const char *app, const char *view, const char *args) { (void)c; return (int)(strlen(app) + strlen(view) + strlen(args)); }
static int h_row(void *c, const char *app, const char *view, const char *args, int index, char *out, size_t cap) { (void)c; (void)index; size_t n = strlen(app) + strlen(view) + strlen(args); if (n >= cap) return -1; memset(out, 'r', n); return (int)n; }
static int h_action(void *c, const char *app, const char *action, const char *args, char *out, size_t cap) { (void)c; if (cap) out[0] = 0; return (int)(strlen(app) + strlen(action) + strlen(args)) & 1; }
static int h_open(void *c, const char *app) { (void)c; return strlen(app) == 0; }
static int h_gen(void *c, const char *app) { (void)c; return (int)strlen(app); }
static int h_image(void *c, const char *app, const char *id, uint16_t *px, uint32_t cap_px, int *w, int *h) { (void)c; (void)app; (void)id; *w = 8; *h = 8; if (cap_px < 64) return -1; memset(px, 0, 128); return 0; }
static const purr_rdv_host_t k_host = {h_apps, h_desc, h_count, h_row, h_action, h_open, h_gen, h_image};
static int h_send(void *c, const uint8_t *f, int n) { (void)c; (void)f; return n < 0; }

static void views_node(void)
{
    while (s_n > 0) {
        int len;
        uint8_t *m = take_msg(&len, take8() & 1);
        purr_rdv_serve(&k_host, NULL, m, len, h_send, NULL);
        free(m);
    }
}

/* ---------------------------------------------------------------- server apps and the terminal: the client's side */

static const purr_rdc_link_t k_rdc = {c_now, c_sleep, c_send, c_recv};
static void out_cb(void *c, const char *text) { (void)c; if (strlen(text) > 100000) abort(); }

static void views_client(void)
{
    purr_rdc_t c = {.link = &k_rdc, .login_wait_ms = 200, .line_wait_ms = 200};
    while (s_n > 0) {
        uint8_t op = take8();
        char a[96];
        uint8_t blob[512];
        size_t blen = 0;
        uint16_t px[256];
        int w = 0, h = 0;
        switch (op % 10) {
        case 0: purr_rdc_login(&c, "u", "p", a, sizeof(a)); break;
        case 1: purr_rdc_run(&c, "ls", out_cb, NULL); break;
        case 2: purr_rdv_apps(&c, a, sizeof(a)); break;
        case 3: purr_rdv_hello(&c, "ipod"); break;
        case 4: purr_rdv_desc(&c, "app", "ipod", blob, sizeof(blob), &blen); break;
        case 5: purr_rdv_count(&c, "app", "v", ""); break;
        case 6: purr_rdv_row(&c, "app", "v", "", 0, a, sizeof(a)); break;
        case 7: purr_rdv_action(&c, "app", "do", "", a, sizeof(a)); break;
        case 8: purr_rdv_open(&c, "app"); purr_rdv_gen(&c, "app"); break;
        default: purr_rdv_image(&c, "app", "i", px, 256, &w, &h); break;
        }
    }
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    s_d = data;
    s_n = size;
    s_clock = 0;
    switch (take8() % 7) {
    case 0: share(); break;
    case 1: node_setup(); break;
    case 2: client_setup(); break;
    case 3: screen(); break;
    case 4: terminal(); break;
    case 5: views_node(); break;
    default: views_client(); break;
    }
    return 0;
}
