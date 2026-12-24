/*
 * nodes.c - Nodes, a sideloaded UI app. No libc: only the catcalls it is handed.
 *
 * The devices on the proximity link: the paired ones and what is heard nearby; pairing (the system shows the six digits) and forgetting; setting up a new node (a device with no
 * account: its name, first account, Wi-Fi, Meshtastic, restart) with the messages of Modules/proximity/purr_px_setup.h; and a paired node's command line with the frames of
 * Modules/vdisplay/purr_rdterm.h. It needs the "link" permission, and "network" for devices reached over the network.
 *
 * Passwords: the app framework has no password field, so what is typed is replaced by stars as it arrives and kept here only until it is sent, then wiped.
 */
#include <stddef.h>
#include <stdint.h>

#include "purr_app_abi.h"
#include "purr_catcalls.h"

#define NO_OPT __attribute__((noinline, optimize("no-tree-loop-distribute-patterns")))

#define MAX_PEERS 12
#define TICK_MS   250
#define MSG_MAX   256
#define OUT_MAX   1600              /* of the node's output kept on screen */
#define PASS_MAX  64
#define LINE_MAX  200

/* the setup channel (purr_px_setup.h) */
#define PXS_NEEDS    0x01
#define PXS_SET_NAME 0x02
#define PXS_SET_ACCT 0x03
#define PXS_SET_WIFI 0x04
#define PXS_INSTALL  0x05
#define PXS_DONE     0x06
#define PXS_ACK      0x10
#define NEED_ACCOUNT 1u
#define NEED_WIFI    2u
#define NEED_NAME    4u
/* the terminal channel (purr_rdterm.h) */
#define RDT_LOGIN  1
#define RDT_RESULT 2
#define RDT_LINE   3
#define RDT_OUT    4
#define RDT_DONE   5
#define RDT_CLOSE  6

static const purr_cc_ui_t *ui;
static const purr_cc_app_t *app;
static const purr_cc_sched_t *sched;
static const purr_cc_link_t *lk;

enum { PG_WAIT, PG_HOME, PG_PEER, PG_SETUP, PG_TERM };
/* where the setup is */
enum { ST_CONNECT, ST_NEEDS, ST_NAME, ST_ACCOUNT, ST_WIFI, ST_MESH, ST_FINISH, ST_SENDING, ST_DONE };
/* where the terminal is: once signed in, a menu of tools, the command line, or one tool's answer */
enum { TS_CONNECT, TS_LOGIN, TS_SIGNING, TS_MENU, TS_SHELL, TS_TOOL };

static int s_page = PG_HOME;
static purr_cc_link_peer_t s_list[MAX_PEERS];
static int s_nlist;
static int s_row[MAX_PEERS];
static int h_window, h_note;
static uint32_t s_sig;
static int s_ticks;

static purr_cc_link_peer_t s_peer;
static int h_pair, h_setup, h_term, h_forget, h_next, h_skip, h_yes, h_no;
static int s_forget_armed;
static int s_pending;               /* what was tapped when a permission question came up: done once it is granted */
enum { PEND_NONE, PEND_WINDOW, PEND_PAIR, PEND_SETUP, PEND_TERM };

/* setup */
static int s_st, s_wait, s_after_send, s_sent_type;
static unsigned s_need;
static int h_in_name, h_in_user, h_in_p1, h_in_p2, h_in_ssid, h_in_wpass;

/* terminal */
static int s_ts;
static int h_out, h_line, h_run;
static char s_out[OUT_MAX + 1];
static int s_out_n;
static int s_busy;                  /* a line is running on the node */

/* The tools of a signed-in device (plan1.md "Pivot" item 2, as the Server Tools of the Mini): each one runs a few of the device's own commands. A device without a colour screen
 * has the kernel's `node` commands; one with a screen has the commands of its system modules. */
#define TOOL_MAX 5
typedef struct {
    const char *name, *sub;
    const char *cmd[4];             /* run one after the other; the unused ones are 0 */
} tool_t;
static const tool_t k_node_tools[] = {
    {"Status", "name, uptime, memory", {"node"}},
    {"Wi-Fi", "connection and saved networks", {"wifi status", "wifi list"}},
    {"Security", "what the device enforces", {"secure"}},
};
static const tool_t k_host_tools[] = {
    {"System", "version, uptime, memory", {"version", "info", "uptime", "mem"}},
    {"Memory and storage", "what is free", {"mem", "df"}},
    {"Apps", "what is installed", {"apps"}},
    {"Network", "addresses and saved Wi-Fi", {"net", "wifi list"}},
    {"Accounts", "who is signed in", {"whoami", "id"}},
};
static const tool_t *s_tool;        /* the one on screen */
static int s_step;                  /* which of its commands is next */
static int h_cli, h_logout, h_tool[TOOL_MAX];

/* a password being typed: the field shows stars, this has the letters */
typedef struct {
    int h;
    int len;
    char real[PASS_MAX + 1];
} secret_t;
static secret_t s_p1, s_p2, s_wp;

/* a message waiting for room on the link */
static uint8_t s_tx[MSG_MAX];
static int s_tx_n, s_tx_ch, s_tx_left;

/* ---------------------------------------------------------------- tiny string helpers */

NO_OPT static int slen(const char *s)
{
    int n = 0;
    while (s[n]) {
        n++;
    }
    return n;
}

NO_OPT static int same(const char *a, const char *b)
{
    while (*a && *a == *b) {
        a++;
        b++;
    }
    return *a == *b;
}

NO_OPT static void put(char *dst, const char *src, int cap)
{
    int i = 0;
    while (src[i] && i < cap - 1) {
        dst[i] = src[i];
        i++;
    }
    dst[i] = '\0';
}

NO_OPT static void append(char *dst, const char *src, int cap)
{
    int n = slen(dst);
    put(dst + n, src, cap - n);
}

NO_OPT static void wipe(void *p, int n)
{
    volatile uint8_t *b = p;
    for (int i = 0; i < n; i++) {
        b[i] = 0;
    }
}

NO_OPT static void copy(void *dst, const void *src, int n)
{
    uint8_t *d = dst;
    const uint8_t *s = src;
    for (int i = 0; i < n; i++) {
        d[i] = s[i];
    }
}

NO_OPT static int same_id(const uint8_t *a, const uint8_t *b)
{
    for (int i = 0; i < 8; i++) {
        if (a[i] != b[i]) {
            return 0;
        }
    }
    return 1;
}

/* only what the setup and the node's shell accept: printable ASCII */
NO_OPT static int printable(const char *s, int max, int allow_empty)
{
    int n = 0;
    for (; s[n]; n++) {
        if ((unsigned char)s[n] < 0x20 || (unsigned char)s[n] > 0x7E) {
            return 0;
        }
    }
    return n <= max && (n > 0 || allow_empty);
}

NO_OPT static void note(const char *t, int bad)
{
    if (h_note > 0) {
        ui->set_text(h_note, t);
    }
    if (bad && ui->status != NULL) {
        ui->status(t, 1);
    }
}

static const char *kind_name(int klass)
{
    switch (klass) {
    case 0: return "T-Deck";
    case 1: return "PURR device";
    case 2: return "PURR OS Mini";
    case 3: return "Heltec node";
    case 4: return "Virtual device";
    case 5: return "Computer";
    default: return "Device";
    }
}

NO_OPT static void describe(const purr_cc_link_peer_t *p, char *out, int cap)
{
    put(out, p->via ? kind_name(p->klass) : "Device", cap);
    if (p->roles & PURR_CC_LINK_ROLE_SETUP) {                   /* one line in a row: what matters most about a new device */
        append(out, p->paired ? ", paired, asks to be set up" : ", asks to be set up", cap);
        return;
    }
    append(out, p->paired ? ", paired" : ", not paired", cap);
    append(out, !p->online ? ", not heard now" : p->via == 2 ? ", on the network" : ", by radio", cap);
}

/* ---------------------------------------------------------------- the link */

/* A code from the link catcall that is not success: says so on a page of its own. 1 if it did. */
static void show_wait(const char *a, const char *b);
static int refused(int rc)
{
    if (rc == PURR_LINK_ASK) {
        show_wait("Waiting for permission...", "Answer the question on the screen.");
    } else if (rc == PURR_LINK_DENIED) {
        show_wait("Nodes may not use nearby devices.", "Allow it in Settings > Apps.");
    } else if (rc == PURR_LINK_NONE) {
        show_wait("This device has no nearby-device driver.", "Add it in Device Manager, under Drivers.");
    } else {
        return 0;
    }
    return 1;
}

/* Sends now, or keeps it and tries again on the next ticks (the queue to a slow device can be full). 0, or -1 when it cannot be sent. */
static int send(int ch, const uint8_t *d, int n)
{
    if (n <= 0 || n > MSG_MAX) {
        return -1;
    }
    int rc = lk->send(s_peer.id, ch, d, (size_t)n);
    if (rc == 0) {
        s_tx_n = 0;
        return 0;
    }
    if (rc != PURR_LINK_BAD) {
        return -1;
    }
    copy(s_tx, d, n);
    s_tx_n = n;
    s_tx_ch = ch;
    s_tx_left = 20;
    return 0;
}

static void send_again(void)
{
    if (s_tx_n == 0) {
        return;
    }
    if (lk->send(s_peer.id, s_tx_ch, s_tx, (size_t)s_tx_n) == 0 || --s_tx_left <= 0) {
        if (s_tx_left <= 0) {
            note("The device is not answering.", 1);
        }
        wipe(s_tx, sizeof(s_tx));
        s_tx_n = 0;
    }
}

/* The paired record of the device on screen, fresh. 1 if it has a secure session. */
static int session_up(void)
{
    static purr_cc_link_peer_t all[MAX_PEERS];
    int n = lk->paired(all, MAX_PEERS);
    for (int i = 0; i < n && i < MAX_PEERS; i++) {
        if (same_id(all[i].id, s_peer.id)) {
            return all[i].session;
        }
    }
    return 0;
}

/* ---------------------------------------------------------------- password fields */

NO_OPT static void secret_reset(secret_t *s, int h)
{
    wipe(s->real, sizeof(s->real));
    s->len = 0;
    s->h = h;
}

/* The field changed: take what was typed, put stars back. */
NO_OPT static void secret_changed(secret_t *s)
{
    static char t[PASS_MAX + 2];
    int n = ui->get_text(s->h, t, sizeof(t));
    if (n < 0) {
        return;
    }
    if (n > PASS_MAX) {
        n = PASS_MAX;
    }
    int stars = 1;
    for (int i = 0; i < n; i++) {
        stars &= t[i] == '*';
    }
    if (stars && n == s->len) {
        return;                                             /* our own stars coming back */
    }
    if (n < s->len) {
        wipe(s->real + n, s->len - n);                      /* taken off the end */
        s->len = n;
    }
    for (int i = 0; i < n; i++) {
        if (t[i] != '*') {                                  /* typed here */
            if (s->len < n) {
                for (int k = s->len; k > i; k--) {
                    s->real[k] = s->real[k - 1];
                }
                s->len++;
            }
            s->real[i] = t[i];
        }
    }
    while (s->len < n) {                                    /* stars typed by the person */
        s->real[s->len++] = '*';
    }
    s->real[s->len] = '\0';
    for (int i = 0; i < n; i++) {
        t[i] = '*';
    }
    t[n] = '\0';
    ui->set_text(s->h, t);
    wipe(t, sizeof(t));
}

/* ---------------------------------------------------------------- pages */

static void page(int which, const char *title)
{
    ui->clear();
    ui->win_title(title);
    s_page = which;
    h_note = h_pair = h_setup = h_term = h_forget = h_next = h_skip = h_yes = h_no = h_window = 0;
    h_in_name = h_in_user = h_in_p1 = h_in_p2 = h_in_ssid = h_in_wpass = 0;
    h_out = h_line = h_run = h_cli = h_logout = 0;
    for (int i = 0; i < TOOL_MAX; i++) {
        h_tool[i] = 0;
    }
    for (int i = 0; i < MAX_PEERS; i++) {
        s_row[i] = 0;
    }
    secret_reset(&s_p1, 0);
    secret_reset(&s_p2, 0);
    secret_reset(&s_wp, 0);
}

static void show_wait(const char *a, const char *b)
{
    page(PG_WAIT, "Nodes");
    ui->label(a, PURR_UI_ROLE_TEXT);
    ui->label(b, PURR_UI_ROLE_DIM);
}

/* paired first, then the others heard; returns what the list is made of, so it is only redrawn when that changes */
NO_OPT static uint32_t read_list(void)
{
    static purr_cc_link_peer_t got[MAX_PEERS];
    s_nlist = 0;
    for (int pass = 0; pass < 2; pass++) {
        int n = pass == 0 ? lk->paired(got, MAX_PEERS) : lk->nearby(got, MAX_PEERS);
        if (n < 0) {
            refused(n);
            return 0;
        }
        for (int i = 0; i < n && i < MAX_PEERS && s_nlist < MAX_PEERS; i++) {
            if (pass == 1 && got[i].paired) {
                continue;
            }
            copy(&s_list[s_nlist++], &got[i], (int)sizeof(got[i]));
        }
    }
    uint32_t h = 2166136261u;
    for (int i = 0; i < s_nlist; i++) {
        const purr_cc_link_peer_t *p = &s_list[i];
        for (int k = 0; k < 8; k++) {
            h = (h ^ p->id[k]) * 16777619u;
        }
        h = (h ^ (uint32_t)(p->paired | p->online << 1 | p->roles << 2 | p->via << 10)) * 16777619u;
        for (int k = 0; p->name[k]; k++) {
            h = (h ^ (uint8_t)p->name[k]) * 16777619u;
        }
    }
    return h | 1u;
}

static void show_home(void)
{
    uint32_t sig = read_list();
    if (sig == 0) {
        return;
    }
    s_sig = sig;
    page(PG_HOME, "Nodes");
    int paired = 0;
    for (int i = 0; i < s_nlist; i++) {
        paired += s_list[i].paired;
    }
    static char sub[80];
    for (int pass = 0; pass < 2; pass++) {
        ui->label(pass == 0 ? "PAIRED" : "NEARBY", PURR_UI_ROLE_ACCENT);
        int any = 0;
        for (int i = 0; i < s_nlist; i++) {
            if (s_list[i].paired != (pass == 0)) {
                continue;
            }
            describe(&s_list[i], sub, sizeof(sub));
            s_row[i] = ui->row(s_list[i].name[0] ? s_list[i].name : "(no name yet)", sub);
            any = 1;
        }
        if (!any) {
            ui->label(pass == 0 ? "No paired devices yet." : "No other device heard.", PURR_UI_ROLE_DIM);
        }
    }
    h_window = ui->row("Accept a pairing", "for two minutes, so another device can ask");
    h_note = ui->label("", PURR_UI_ROLE_DIM);
}

static void show_peer(void)
{
    page(PG_PEER, s_peer.name[0] ? s_peer.name : "Device");
    static char sub[80];
    describe(&s_peer, sub, sizeof(sub));
    ui->label(sub, PURR_UI_ROLE_DIM);
    h_note = ui->label("", PURR_UI_ROLE_DIM);       /* above the rows: below them it can be off the screen */
    if (!s_peer.paired) {
        h_pair = ui->row("Pair", "check the six digits match on both screens");
    } else {
        if (s_peer.roles & PURR_CC_LINK_ROLE_SETUP) {
            h_setup = ui->row("Set it up", "name, first account, Wi-Fi");
        }
        h_term = ui->row("Command line", "sign in as one of its administrators");
        h_forget = ui->row("Forget", "remove the pairing from this device");
    }
    s_forget_armed = 0;
}

/* ---------------------------------------------------------------- setting a node up */

static void setup_stage(int st);

static void setup_start(void)
{
    s_st = ST_CONNECT;
    s_need = NEED_ACCOUNT | NEED_WIFI | NEED_NAME;           /* assumed until the node says */
    s_wait = 40;                                             /* ten seconds to connect */
    page(PG_SETUP, "Set up");
    h_note = ui->label("Connecting...", PURR_UI_ROLE_TEXT);
    int rc = lk->connect(s_peer.id);
    if (rc == PURR_LINK_ASK) {
        s_pending = PEND_SETUP;
    }
    if (rc != 0 && !refused(rc)) {
        note("Could not connect.", 1);
    }
}

/* the next step the node needs, from `st` on */
static void setup_next(int st)
{
    if (st <= ST_NAME && (s_need & NEED_NAME)) {
        setup_stage(ST_NAME);
    } else if (st <= ST_ACCOUNT && (s_need & NEED_ACCOUNT)) {
        setup_stage(ST_ACCOUNT);
    } else if (st <= ST_WIFI && (s_need & NEED_WIFI)) {
        setup_stage(ST_WIFI);
    } else if (st <= ST_MESH) {
        setup_stage(ST_MESH);
    } else {
        setup_stage(ST_FINISH);
    }
}

static void setup_stage(int st)
{
    s_st = st;
    page(PG_SETUP, "Set up");
    switch (st) {
    case ST_NAME:
        ui->label("A name for this device", PURR_UI_ROLE_TEXT);
        h_in_name = ui->input_line(24, "name");
        ui->set_text(h_in_name, s_peer.name);
        ui->focus(h_in_name);
        h_next = ui->button("Next");
        break;
    case ST_ACCOUNT:
        ui->label("The first account (its administrator)", PURR_UI_ROLE_TEXT);
        h_in_user = ui->input_line(23, "user name");
        h_in_p1 = ui->input_line(PASS_MAX, "password");
        h_in_p2 = ui->input_line(PASS_MAX, "password again");
        secret_reset(&s_p1, h_in_p1);
        secret_reset(&s_p2, h_in_p2);
        ui->focus(h_in_user);
        h_next = ui->button("Create account");
        break;
    case ST_WIFI:
        ui->label("A Wi-Fi network for it (optional)", PURR_UI_ROLE_TEXT);
        h_in_ssid = ui->input_line(32, "network name");
        h_in_wpass = ui->input_line(PASS_MAX, "password");
        secret_reset(&s_wp, h_in_wpass);
        ui->focus(h_in_ssid);
        h_next = ui->button("Send the network");
        h_skip = ui->button("Skip");
        break;
    case ST_MESH:
        ui->label("Put Meshtastic on it?", PURR_UI_ROLE_TEXT);
        ui->label("It installs when it has the network.", PURR_UI_ROLE_DIM);
        h_yes = ui->button("Yes");
        h_no = ui->button("No");
        break;
    case ST_FINISH:
        ui->label("Finish and restart the device?", PURR_UI_ROLE_TEXT);
        ui->label("Setup closes afterwards.", PURR_UI_ROLE_DIM);
        h_yes = ui->button("Finish");
        h_no = ui->button("Not yet");
        break;
    default:
        break;
    }
    h_note = ui->label("", PURR_UI_ROLE_DIM);
}

/* [type][len][text]... into out; -1 if it does not fit or is not printable */
static int msg_put(uint8_t *out, int at, const char *s, int max, int allow_empty)
{
    if (at < 0 || !printable(s, max, allow_empty)) {
        return -1;
    }
    int n = slen(s);
    if (at + 1 + n > MSG_MAX) {
        return -1;
    }
    out[at] = (uint8_t)n;
    copy(out + at + 1, s, n);
    return at + 1 + n;
}

/* sends a setup message and waits for the node's answer, then goes to `after` */
static void setup_send(uint8_t *m, int n, int after, const char *what)
{
    if (n <= 0) {
        note("Only letters, numbers and symbols of a US keyboard.", 1);
        return;
    }
    if (send(PURR_CC_LINK_CH_SETUP, m, n) != 0) {
        note("Could not send.", 1);
        return;
    }
    s_sent_type = m[0];
    s_after_send = after;
    s_st = ST_SENDING;
    s_wait = 40;
    note(what, 0);
}

NO_OPT static void setup_click(int h)
{
    static uint8_t m[MSG_MAX];
    static char a[40];
    if (h != 0 && h == h_next && s_st == ST_NAME) {
        ui->get_text(h_in_name, a, 25);
        m[0] = PXS_SET_NAME;
        if (a[0] == '\0') {
            setup_next(ST_ACCOUNT);
        } else {
            setup_send(m, msg_put(m, 1, a, 24, 0), ST_ACCOUNT, "Naming it...");
        }
    } else if (h == h_next && s_st == ST_ACCOUNT) {
        ui->get_text(h_in_user, a, 24);
        if (a[0] == '\0' || s_p1.len == 0) {
            note("A user name and a password are needed.", 1);
            return;
        }
        if (s_p1.len != s_p2.len || !same(s_p1.real, s_p2.real)) {
            note("The passwords differ. Type them again.", 1);
            secret_reset(&s_p1, h_in_p1);
            secret_reset(&s_p2, h_in_p2);
            ui->set_text(h_in_p1, "");
            ui->set_text(h_in_p2, "");
            return;
        }
        m[0] = PXS_SET_ACCT;
        int n = msg_put(m, msg_put(m, 1, a, 23, 0), s_p1.real, PASS_MAX, 0);
        setup_send(m, n, ST_WIFI, "Creating the account...");
        wipe(m, sizeof(m));
        if (s_st == ST_SENDING) {
            secret_reset(&s_p1, 0);
            secret_reset(&s_p2, 0);
        }
    } else if (h == h_next && s_st == ST_WIFI) {
        ui->get_text(h_in_ssid, a, 33);
        m[0] = PXS_SET_WIFI;
        int n = msg_put(m, msg_put(m, 1, a, 32, 0), s_wp.real, PASS_MAX, 1);
        setup_send(m, n, ST_MESH, "Sending the network...");
        wipe(m, sizeof(m));
        if (s_st == ST_SENDING) {
            secret_reset(&s_wp, 0);
        }
    } else if (h == h_skip && s_st == ST_WIFI) {
        setup_next(ST_MESH);
    } else if (h == h_yes && s_st == ST_MESH) {
        m[0] = PXS_INSTALL;
        setup_send(m, msg_put(m, 1, "meshtastic", 24, 0), ST_FINISH, "Asking it to install Meshtastic...");
    } else if (h == h_no && s_st == ST_MESH) {
        setup_next(ST_FINISH);
    } else if (h == h_yes && s_st == ST_FINISH) {
        m[0] = PXS_DONE;
        setup_send(m, 1, ST_DONE, "Finishing...");
    } else if (h == h_no && s_st == ST_FINISH) {
        show_peer();
    }
}

NO_OPT static void setup_message(const uint8_t *m, int n)
{
    if (n >= 3 && m[0] == PXS_NEEDS && m[2] + 3 == n && s_st == ST_NEEDS) {
        s_need = m[1];
        setup_next(ST_NAME);
    } else if (n >= 3 && m[0] == PXS_ACK && s_st == ST_SENDING && m[1] == s_sent_type) {
        if (m[2] == 0) {
            if (s_after_send == ST_DONE) {
                s_st = ST_DONE;
                page(PG_SETUP, "Set up");
                ui->label("Done. The device is restarting.", PURR_UI_ROLE_TEXT);
            } else {
                setup_next(s_after_send);
            }
        } else {
            static const char *why[4] = {"", "The device refused.", "The device did not understand.", "The device could not do it."};
            note(why[m[2] > 0 && m[2] < 4 ? m[2] : 3], 1);
            s_st = s_sent_type == PXS_SET_NAME ? ST_NAME : s_sent_type == PXS_SET_ACCT ? ST_ACCOUNT : s_sent_type == PXS_SET_WIFI ? ST_WIFI : s_sent_type == PXS_INSTALL ? ST_MESH : ST_FINISH;
        }
    }
}

static void setup_tick(void)
{
    if (s_st == ST_CONNECT) {
        if (session_up()) {
            s_st = ST_NEEDS;
            s_wait = 16;
            note("Asking what it needs...", 0);
        } else if (--s_wait <= 0) {
            note("No answer. Is it still asking to be set up?", 1);
            s_wait = 0x7FFF;
        }
    } else if (s_st == ST_NEEDS && --s_wait <= 0) {
        setup_next(ST_NAME);                                 /* it said nothing: ask for everything */
    } else if (s_st == ST_SENDING && --s_wait <= 0) {
        note("No answer from the device.", 1);
        s_st = s_sent_type == PXS_SET_NAME ? ST_NAME : s_sent_type == PXS_SET_ACCT ? ST_ACCOUNT : s_sent_type == PXS_SET_WIFI ? ST_WIFI : s_sent_type == PXS_INSTALL ? ST_MESH : ST_FINISH;
    }
}

/* ---------------------------------------------------------------- a node's command line */

static void term_start(void)
{
    s_ts = TS_CONNECT;
    s_wait = 40;
    s_busy = 0;
    s_out_n = 0;
    s_out[0] = '\0';
    page(PG_TERM, "Command line");
    h_note = ui->label("Connecting...", PURR_UI_ROLE_TEXT);
    int rc = lk->connect(s_peer.id);
    if (rc == PURR_LINK_ASK) {
        s_pending = PEND_TERM;
    }
    if (rc != 0 && !refused(rc)) {
        note("Could not connect.", 1);
    }
}

static void term_close(void);

static void term_login_page(void)
{
    s_ts = TS_LOGIN;
    page(PG_TERM, "Command line");
    ui->label("Sign in on the device (an administrator)", PURR_UI_ROLE_TEXT);
    h_in_user = ui->input_line(23, "user name");
    h_in_p1 = ui->input_line(PASS_MAX, "password");
    secret_reset(&s_p1, h_in_p1);
    ui->focus(h_in_user);
    h_next = ui->button("Sign in");
    h_note = ui->label("", PURR_UI_ROLE_DIM);
}

static void term_shell_page(void)
{
    s_ts = TS_SHELL;
    page(PG_TERM, "Command line");
    h_out = ui->label(s_out, PURR_UI_ROLE_MONO);
    h_line = ui->input_line(LINE_MAX, "command");
    ui->focus(h_line);
    h_run = ui->button("Run");
    h_note = ui->label("", PURR_UI_ROLE_DIM);
}

/* more output: the oldest lines make room */
NO_OPT static void out_add(const char *t)
{
    int n = slen(t);
    if (n > OUT_MAX / 2) {
        t += n - OUT_MAX / 2;
        n = OUT_MAX / 2;
    }
    if (s_out_n + n > OUT_MAX) {
        int cut = s_out_n + n - OUT_MAX;
        while (cut < s_out_n && s_out[cut - 1] != '\n') {
            cut++;
        }
        for (int i = cut; i < s_out_n; i++) {
            s_out[i - cut] = s_out[i];
        }
        s_out_n -= cut;
    }
    for (int i = 0; i < n; i++) {
        char c = t[i];
        if (c == '\n' || (c >= 0x20 && c <= 0x7E)) {          /* nothing from the other end that could play tricks */
            s_out[s_out_n++] = c;
        } else if (c == '\t') {
            s_out[s_out_n++] = ' ';
        }
    }
    s_out[s_out_n] = '\0';
    if (h_out > 0) {
        ui->set_text(h_out, s_out);
    }
}

static const tool_t *tools(int *count)
{
    int headless = s_peer.klass == 1 || s_peer.klass == 3;          /* "PURR device" (the e-paper board) and the Heltec node */
    *count = headless ? (int)(sizeof(k_node_tools) / sizeof(k_node_tools[0])) : (int)(sizeof(k_host_tools) / sizeof(k_host_tools[0]));
    return headless ? k_node_tools : k_host_tools;
}

static void out_clear(void)
{
    s_out_n = 0;
    s_out[0] = '\0';
}

NO_OPT static void term_menu_page(void)
{
    s_ts = TS_MENU;
    s_tool = 0;
    page(PG_TERM, s_peer.name[0] ? s_peer.name : "Device");
    h_cli = ui->row("Command line", "type a command");
    int n = 0;
    const tool_t *t = tools(&n);
    for (int i = 0; i < n && i < TOOL_MAX; i++) {
        h_tool[i] = ui->row(t[i].name, t[i].sub);
    }
    h_logout = ui->row("Log out", "end the session on the device");
    h_note = ui->label("", PURR_UI_ROLE_DIM);
}

/* sends a line to the signed-in device and shows it above its answer */
NO_OPT static int run_line(const char *a)
{
    static uint8_t m[LINE_MAX + 2];
    int n = slen(a);
    if (n <= 0 || n > LINE_MAX) {
        return -1;
    }
    m[0] = RDT_LINE;
    copy(m + 1, a, n);
    if (send(PURR_CC_LINK_CH_TERMINAL, m, n + 1) != 0) {
        return -1;
    }
    out_add("> ");
    out_add(a);
    out_add("\n");
    s_busy = 1;
    s_wait = 4 * 35;                                                /* the node gives a command thirty seconds */
    note("Running...", 0);
    return 0;
}

static void tool_next(void)
{
    const char *c = s_tool != 0 && s_step < 4 ? s_tool->cmd[s_step] : 0;
    if (c == 0) {
        note("", 0);
        return;
    }
    s_step++;
    if (run_line(c) != 0) {
        note("Could not send.", 1);
    }
}

NO_OPT static void term_tool_page(const tool_t *t)
{
    s_ts = TS_TOOL;
    s_tool = t;
    s_step = 0;
    out_clear();
    page(PG_TERM, t->name);
    h_out = ui->label("", PURR_UI_ROLE_TEXT);        /* a few known lines: the narrower text face fits them (the terminal face is 16 pixels a letter) */
    h_note = ui->label("", PURR_UI_ROLE_DIM);
    tool_next();
}

NO_OPT static void menu_click(int h)
{
    if (h == h_logout) {
        term_close();
        show_peer();
        return;
    }
    int n = 0;
    const tool_t *t = tools(&n);
    int pick = -1;
    for (int i = 0; i < n && i < TOOL_MAX; i++) {
        if (h == h_tool[i]) {
            pick = i;
        }
    }
    if (h != h_cli && pick < 0) {
        return;
    }
    if (s_busy) {
        note("The last command is still running.", 0);              /* its answer must not be taken for the next one's */
        return;
    }
    if (h == h_cli) {
        out_clear();
        term_shell_page();
    } else {
        term_tool_page(&t[pick]);
    }
}

NO_OPT static void term_click(int h)
{
    static uint8_t m[MSG_MAX];
    static char a[LINE_MAX + 2];
    if (h != 0 && s_ts == TS_MENU) {
        menu_click(h);
        return;
    }
    if (h != 0 && h == h_next && s_ts == TS_LOGIN) {
        ui->get_text(h_in_user, a, 24);
        if (!printable(a, 23, 0) || s_p1.len == 0) {
            note("A user name and a password are needed.", 1);
            return;
        }
        int ul = slen(a);
        m[0] = RDT_LOGIN;
        m[1] = (uint8_t)ul;
        copy(m + 2, a, ul);
        m[2 + ul] = (uint8_t)s_p1.len;
        copy(m + 3 + ul, s_p1.real, s_p1.len);
        int n = 3 + ul + s_p1.len;
        int ok = send(PURR_CC_LINK_CH_TERMINAL, m, n) == 0;
        wipe(m, sizeof(m));
        if (ok) {
            secret_reset(&s_p1, 0);
            ui->set_text(h_in_p1, "");
            s_ts = TS_SIGNING;
            s_wait = 40;
            note("Signing in...", 0);
        }
    } else if (h != 0 && h == h_run && s_ts == TS_SHELL && !s_busy) {
        int n = ui->get_text(h_line, a, LINE_MAX + 1);
        if (n > 0 && printable(a, LINE_MAX, 0) && run_line(a) == 0) {
            ui->set_text(h_line, "");
        }
    }
}

NO_OPT static void term_message(const uint8_t *m, int n)
{
    static char text[MSG_MAX];
    if (n < 1) {
        return;
    }
    if (m[0] == RDT_RESULT && n >= 2) {
        int k = n - 2 < MSG_MAX - 1 ? n - 2 : MSG_MAX - 1;
        copy(text, m + 2, k);
        text[k] = '\0';
        if (m[1] != 0) {
            s_busy = 0;
            term_menu_page();
        } else {
            if (s_ts != TS_LOGIN) {
                term_login_page();
            }
            note(text, 1);
        }
    } else if (m[0] == RDT_OUT) {
        int k = n - 1 < MSG_MAX - 1 ? n - 1 : MSG_MAX - 1;
        copy(text, m + 1, k);
        text[k] = '\0';
        out_add(text);
    } else if (m[0] == RDT_DONE) {
        s_busy = 0;
        note("", 0);
        if (s_ts == TS_TOOL) {
            tool_next();
        }
    }
}

static void term_close(void)
{
    uint8_t m[1] = {RDT_CLOSE};
    send(PURR_CC_LINK_CH_TERMINAL, m, 1);
}

static void term_tick(void)
{
    if (s_ts == TS_CONNECT) {
        if (session_up()) {
            term_login_page();
        } else if (--s_wait <= 0) {
            note("No answer from the device.", 1);
            s_wait = 0x7FFF;
        }
    } else if (s_ts == TS_SIGNING && --s_wait <= 0) {
        term_login_page();
        note("No answer from the device.", 1);
    } else if (s_ts >= TS_MENU && s_busy && --s_wait <= 0) {
        s_busy = 0;
        note("The command did not finish.", 1);
    }
}

/* ---------------------------------------------------------------- events */

/* A pairing just finished, or the device now asks to be set up: its page follows, without a trip back to the list. */
NO_OPT static void peer_follow(void)
{
    if (read_list() == 0) {
        return;
    }
    for (int i = 0; i < s_nlist; i++) {
        int same = 1;
        for (int k = 0; k < 8; k++) {
            same &= s_list[i].id[k] == s_peer.id[k];
        }
        if (same && (s_list[i].paired != s_peer.paired || ((s_list[i].roles ^ s_peer.roles) & PURR_CC_LINK_ROLE_SETUP))) {
            int just = s_list[i].paired && !s_peer.paired;
            copy(&s_peer, &s_list[i], (int)sizeof(s_peer));
            show_peer();
            if (just) {
                note("Paired.", 0);
            }
            return;
        }
    }
}

static void on_tick(void)
{
    s_ticks++;
    send_again();
    if (s_page == PG_SETUP || s_page == PG_TERM) {
        static uint8_t buf[MSG_MAX];
        for (int i = 0; i < 8; i++) {
            int ch = 0;
            int n = lk->recv(s_peer.id, &ch, buf, sizeof(buf));
            if (n <= 0) {
                break;
            }
            if (s_page == PG_SETUP && ch == PURR_CC_LINK_CH_SETUP) {
                setup_message(buf, n);
            } else if (s_page == PG_TERM && ch == PURR_CC_LINK_CH_TERMINAL) {
                term_message(buf, n);
            }
        }
        wipe(buf, sizeof(buf));
        if (s_page == PG_SETUP) {
            setup_tick();
        } else if (s_page == PG_TERM) {
            term_tick();
        }
    } else if (s_page == PG_HOME && s_ticks % 8 == 0) {
        uint32_t sig = read_list();
        if (sig != 0 && sig != s_sig) {
            show_home();
        }
    } else if (s_page == PG_PEER && s_ticks % 4 == 0) {
        peer_follow();
    }
}

static void open_window(void)
{
    int rc = lk->option(PURR_CC_LINK_OPT_PAIR_WINDOW, 120);
    if (rc == PURR_LINK_ASK) {
        s_pending = PEND_WINDOW;
    }
    if (!refused(rc)) {
        note("Accepting a pairing for two minutes: ask from the other device.", 0);
    }
}

static void pair_peer(void)
{
    int rc = lk->pair(s_peer.id);
    if (rc == PURR_LINK_ASK) {
        s_pending = PEND_PAIR;
    }
    if (rc == 0) {
        note("Check the six digits on both screens.", 0);
    } else if (!refused(rc)) {
        note("Could not ask: the other device must accept a pairing now.", 1);
    }
}

/* the permission came through: carry on with what was tapped */
static void resume(void)
{
    int what = s_pending;
    s_pending = PEND_NONE;
    if (what == PEND_SETUP) {
        setup_start();
    } else if (what == PEND_TERM) {
        term_start();
    } else if (what == PEND_PAIR) {
        show_peer();
        pair_peer();
    } else {
        show_home();
        if (what == PEND_WINDOW) {
            open_window();
        }
    }
}

static void on_click(int h)
{
    if (s_page == PG_HOME) {
        if (h == h_window) {
            open_window();
            return;
        }
        for (int i = 0; i < s_nlist; i++) {
            if (s_row[i] != 0 && h == s_row[i]) {
                copy(&s_peer, &s_list[i], (int)sizeof(s_peer));
                show_peer();
                return;
            }
        }
    } else if (s_page == PG_PEER) {
        if (h == h_pair) {
            pair_peer();
        } else if (h == h_setup) {
            setup_start();
        } else if (h == h_term) {
            term_start();
        } else if (h == h_forget) {
            if (!s_forget_armed) {
                s_forget_armed = 1;
                note("Tap Forget again to remove it.", 0);
            } else {
                lk->forget(s_peer.id);
                show_home();
            }
        }
    } else if (s_page == PG_SETUP) {
        setup_click(h);
    } else if (s_page == PG_TERM) {
        term_click(h);
    }
}

static void go_back(void)
{
    if (s_page == PG_HOME || s_page == PG_WAIT) {
        app->close_self();
    } else if (s_page == PG_PEER) {
        show_home();
    } else if (s_page == PG_TERM && (s_ts == TS_SHELL || s_ts == TS_TOOL)) {
        term_menu_page();
    } else {
        if (s_page == PG_TERM && s_ts >= TS_SIGNING) {
            term_close();
        }
        show_peer();
    }
}

static void on_event(const purr_app_event_t *ev)
{
    if (ev->type == PURR_APPEV_TIMER) {
        on_tick();
        return;
    }
    if (ev->type == PURR_APPEV_PERM) {
        if (ev->arg == 1) {
            resume();
        } else {
            s_pending = PEND_NONE;
            show_wait("Permission was not given.", "Allow it in Settings > Apps.");
        }
        return;
    }
    if (ev->type != PURR_APPEV_UI || ev->name == NULL) {
        return;
    }
    if (same(ev->name, "click")) {
        on_click(ev->arg);
    } else if (same(ev->name, "changed")) {
        if (ev->arg == s_p1.h && s_p1.h > 0) {
            secret_changed(&s_p1);
        } else if (ev->arg == s_p2.h && s_p2.h > 0) {
            secret_changed(&s_p2);
        } else if (ev->arg == s_wp.h && s_wp.h > 0) {
            secret_changed(&s_wp);
        }
    } else if (same(ev->name, "back")) {
        go_back();
    }
}

/* The peer's page follows what happens to it (a pairing that finishes, a device that leaves). */
static void on_destroy(int reason)
{
    (void)reason;
    secret_reset(&s_p1, 0);
    secret_reset(&s_p2, 0);
    secret_reset(&s_wp, 0);
    wipe(s_tx, sizeof(s_tx));
}

static int on_create(const purr_app_env_t *env, const void *state, uint32_t len)
{
    (void)state;
    (void)len;
    if (env == NULL || env->catcall_get == NULL) {
        return -1;
    }
    ui = (const purr_cc_ui_t *)env->catcall_get("ui", 3);
    app = (const purr_cc_app_t *)env->catcall_get("app", 1);
    sched = (const purr_cc_sched_t *)env->catcall_get("sched", 1);
    lk = (const purr_cc_link_t *)env->catcall_get("link", 1);
    if (ui == NULL || app == NULL || sched == NULL) {
        return -1;
    }
    ui->win_back(1);
    if (lk == NULL) {
        show_wait("This system has no nearby devices.", "Update PURR OS.");
        return 0;
    }
    sched->timer_start(TICK_MS, 1);
    show_home();
    return 0;
}

static const purr_app_table2_t s_table = {
    .base = {.abi_version = PURR_APP_ABI_VERSION_2, .on_create = on_create, .on_destroy = on_destroy},
    .on_event = on_event,
    .memory_needed = 24576, .kind = 2, .flags = 0,
};

__attribute__((used))
const purr_app_table_t *nodes_entry(void)
{
    return &s_table.base;
}
