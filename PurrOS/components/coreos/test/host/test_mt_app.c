/* The Meshtastic service app (Apps/meshtastic/meshtastic.c) run as built, against fake catcalls: a scripted radio and a fake Messages. A second node (the protocol core, as the
 * test's "other device") talks to it over the fake air. */
#include <stdio.h>
#include <string.h>

#include "testkit.h"
#include "purr_app_abi.h"
#include "purr_catcalls.h"
#include "../../../../../Apps/meshtastic/meshtastic.c"

/* ---------------------------------------------------------------- fakes */

static uint32_t clock_ms = 5000;
static char console_log[2048];
/* the app's folder: a few named files; anything else (join.txt, link.txt) reads as missing and writes go nowhere */
#define NFILES 7
static const char *file_name[NFILES] = {"config.bin", "nodes.bin", "admin.bin", "adminid.bin", "admin.pub", "tx.bin", "share.bin"};
static uint8_t file_data[NFILES][sizeof(config_t) + 64 + PURR_MT_MAX_NODES * (sizeof(purr_mt_nodeinfo_t) + 8)];
static int file_len[NFILES], file_pos[NFILES];
static int file_open;

static int which_file(const char *p) { for (int i = 0; i < NFILES; i++) if (strcmp(p, file_name[i]) == 0) return i; return -1; }

static void f_print(const char *s) { strncat(console_log, s, sizeof(console_log) - strlen(console_log) - 1); }
static uint32_t f_uptime(void) { return clock_ms; }
static void f_sleep(uint32_t ms) { clock_ms += ms; }
static int timer_id = 7;
static int timer_repeats, timer_live;          /* timers asked for as repeating; one-shots started and not cancelled */
static int f_timer_start(uint32_t ms, int repeat) { (void)ms; timer_repeats += repeat != 0; timer_live++; return timer_id; }
static void f_timer_cancel(int id) { if (id == timer_id && timer_live > 0) timer_live--; }

static int f_open(const char *p, int flags)
{
    int w = which_file(p);
    if (w < 0) {
        return (flags & PURR_CC_O_WRITE) ? 99 : -1;
    }
    file_pos[w] = 0;
    if (flags & PURR_CC_O_TRUNC) {
        file_len[w] = 0;
    }
    if (!(flags & PURR_CC_O_WRITE) && file_len[w] == 0) {
        return -1;
    }
    file_open = 1;
    return 3 + w * 10;
}
static int f_read(int h, void *b, size_t n)
{
    int w = (h - 3) / 10;
    size_t k = (size_t)(file_len[w] - file_pos[w]) < n ? (size_t)(file_len[w] - file_pos[w]) : n;
    memcpy(b, file_data[w] + file_pos[w], k);
    file_pos[w] += (int)k;
    return (int)k;
}
static int f_write(int h, const void *b, size_t n)
{
    if (h == 99) {
        return (int)n;
    }
    int w = (h - 3) / 10;
    memcpy(file_data[w] + file_len[w], b, n);
    file_len[w] += (int)n;
    return (int)n;
}
static int f_close(int h) { (void)h; file_open = 0; return 0; }
static int f_remove(const char *p) { (void)p; return 0; }

/* the radio */
static int radio_present = 1, lease_rc, lease_calls, release_calls;
static purr_cc_radio_cfg_t last_cfg;
static uint8_t air_sent[16][255];
static int air_sent_len[16], air_sent_n;
static uint8_t air_in[16][255];
static int air_in_len[16], air_in_r, air_in_w;

static int r_count(void) { return radio_present; }
static int r_lease(const purr_cc_radio_cfg_t *c) { lease_calls++; if (lease_rc == 0) last_cfg = *c; return lease_rc; }
static void r_release(void) { release_calls++; }
static int air_busy;                                        /* the next this many sends find the channel taken */
static int r_send(const uint8_t *d, size_t n, uint32_t t) { (void)t; if (air_busy > 0) { air_busy--; return PURR_RADIO_AIR_BUSY; } if (air_sent_n < 16) { memcpy(air_sent[air_sent_n], d, n); air_sent_len[air_sent_n++] = (int)n; } return 0; }
static int r_receive(uint8_t *b, size_t cap, purr_cc_radio_rx_t *info, uint32_t t)
{
    (void)t;
    (void)cap;
    if (air_in_r == air_in_w) {
        return 0;
    }
    int n = air_in_len[air_in_r % 16];
    memcpy(b, air_in[air_in_r % 16], (size_t)n);
    air_in_r++;
    info->rssi_dbm = -90;
    info->snr_db = 6;
    return n;
}
static int r_holder(char *a, size_t c) { (void)a; (void)c; return 0; }
static uint32_t r_id(void) { return 0xA1B2C3D4; }
static uint32_t rnd_state = 12345;
static uint32_t r_rand(void) { rnd_state = rnd_state * 1664525u + 1013904223u; return rnd_state >> 8; }

/* messaging */
static int service_calls, online_state = -1;
static char in_peer[8][40], in_name[8][24], in_text[8][PURR_MSGCC_TEXT];
static int in_n;
static struct { uint32_t id; char peer[40]; char text[241]; } outq[8];
static int out_r, out_w;
static uint32_t deliv_id[16];
static int deliv_state[16], deliv_n;

static int m_register(const char *k, const char *n, const char *t, int tm, int im, uint32_t imm, int r)
{
    (void)n; (void)t; (void)tm; (void)im; (void)imm; (void)r;
    service_calls++;
    return strcmp(k, "meshtastic") == 0 ? 1 : -1;
}
static void m_online(int o) { online_state = o; }
static int m_next(purr_cc_msg_t *out, char *peer, size_t cap)
{
    if (out_r == out_w) {
        return 0;
    }
    memset(out, 0, sizeof(*out));
    out->id = outq[out_r].id;
    strcpy(out->text, outq[out_r].text);
    snprintf(peer, cap, "%s", outq[out_r].peer);
    out_r++;
    return 1;
}
static int m_delivery(uint32_t id, int st) { if (deliv_n < 16) { deliv_id[deliv_n] = id; deliv_state[deliv_n++] = st; } return 0; }
static int m_incoming(const char *peer, const char *name, const char *text, const char *attach)
{
    (void)attach;
    if (in_n < 8) {
        snprintf(in_peer[in_n], sizeof(in_peer[0]), "%s", peer);
        snprintf(in_name[in_n], sizeof(in_name[0]), "%s", name ? name : "");
        snprintf(in_text[in_n], sizeof(in_text[0]), "%s", text);
        in_n++;
    }
    return 0;
}


/* the ui and app catcalls: every widget gets the next number; the test reads what was made and presses what it wants */
static int ui_next = 100, ui_rows_made, ui_buttons_made, ui_clears, closed;
static char ui_title[40], ui_input[400];
static int ui_last_row, ui_last_btn;
static int ui_label_n;
static char ui_labels[16][120];
static void u_clear(void) { ui_clears++; ui_rows_made = ui_buttons_made = ui_label_n = 0; }
static void u_title(const char *s) { snprintf(ui_title, sizeof(ui_title), "%s", s); }
static void u_action(int a) { (void)a; }
static void u_back(int a) { (void)a; }
static int u_label(const char *s, int r) { (void)r; if (ui_label_n < 16) snprintf(ui_labels[ui_label_n++], 120, "%s", s); return ++ui_next; }
static int u_button(const char *s) { (void)s; ui_buttons_made++; return ui_last_btn = ++ui_next; }
static int u_row(const char *a, const char *b) { (void)a; (void)b; ui_rows_made++; return ui_last_row = ++ui_next; }
static int u_spacer(int h) { (void)h; return ++ui_next; }
static int u_input(int m, const char *p) { (void)m; (void)p; return ++ui_next; }
static void u_set_text(int h, const char *s) { (void)h; snprintf(ui_input, sizeof(ui_input), "%s", s); }
static int u_get_text(int h, char *b, size_t cap) { (void)h; snprintf(b, cap, "%s", ui_input); return (int)strlen(b); }
static void u_focus(int h) { (void)h; }
static char ui_said[80];
static void u_status(const char *m, int bad) { (void)bad; snprintf(ui_said, sizeof(ui_said), "%s", m); }
static int u_grid(int cols, int row_h) { (void)cols; (void)row_h; return ++ui_next; }
static int u_grid_button(int g, const char *s) { (void)g; return u_button(s); }
static int ui_flagged;                                        /* rows drawn as unread, and what the last of them said */
static char ui_flag_sub[80], ui_row_tag[12];
static int u_conv_row(const char *name, const char *sub, const char *when, const char *tag, int flags)
{
    (void)name; (void)when;
    snprintf(ui_row_tag, sizeof(ui_row_tag), "%s", tag != NULL ? tag : "");
    if (flags & PURR_UI_CONV_UNREAD) { ui_flagged++; snprintf(ui_flag_sub, sizeof(ui_flag_sub), "%s", sub); }
    ui_rows_made++;
    return ui_last_row = ++ui_next;
}
static purr_cc_ui_t s_ui = {.version = 5};
static void a_close(void) { closed++; }
static int went_home;
static void a_home(void) { went_home++; }
static purr_cc_app_t s_app = {.version = 1};
static purr_cc_contacts_t s_con_tab = {.version = 1};
static uint32_t contact_found;
static int contacts_added, addr_set;
static uint32_t c_find(const char *s, const char *a) { (void)s; (void)a; return contact_found; }
static int c_add(const char *n) { (void)n; contacts_added++; return 7; }
static int c_set_addr(uint32_t id, const char *s, const char *a) { (void)id; (void)s; (void)a; addr_set++; contact_found = 7; return 0; }
static int thread_for_calls, open_thread_calls;
static int m_thread_for(const char *svc, const char *peer, const char *name) { (void)svc; (void)peer; (void)name; thread_for_calls++; return 42; }
static int m_open_thread(uint32_t id) { (void)id; open_thread_calls++; return 0; }

static const purr_cc_console_t s_con = {.version = 1, .print = f_print};
static const purr_cc_sched_t s_sch = {.version = 1, .uptime_ms = f_uptime, .sleep_ms = f_sleep, .timer_start = f_timer_start, .timer_cancel = f_timer_cancel};
static const purr_cc_storage_t s_stg = {.version = 1, .open = f_open, .read = f_read, .write = f_write, .close = f_close, .remove = f_remove};
static purr_cc_messaging_t s_msg = {.version = 1};
static purr_cc_radio_t s_rad = {.version = 1};

/* the GPS and the battery */
static int loc_rc = PURR_LOC_FIX, loc_calls;
static purr_cc_fix_t loc_fix = {.lat_e7 = 492500000, .lon_e7 = -1231000000, .alt_m = 70, .hdop_x10 = 12, .age_ms = 500};
static int f_loc_get(purr_cc_fix_t *out) { loc_calls++; if (loc_rc == PURR_LOC_FIX) *out = loc_fix; return loc_rc; }
static const purr_cc_location_t s_loc = {.version = 1, .get = f_loc_get};
static int f_battery(void) { return 87; }
static int64_t f_unix(void) { return 1800000000; }
static const purr_cc_system_t s_sys = {.version = 2, .battery_percent = f_battery, .unix_time = f_unix};

static int headless;
static const void *catcall_get(const char *name, uint32_t v)
{
    if (headless && (strcmp(name, "messaging") == 0 || strcmp(name, "ui") == 0 || strcmp(name, "contacts") == 0 || strcmp(name, "app") == 0)) {
        return NULL;                                                    /* a node with no screen and no Messages */
    }
    (void)v;
    if (strcmp(name, "console") == 0) return &s_con;
    if (strcmp(name, "sched") == 0) return &s_sch;
    if (strcmp(name, "storage") == 0) return &s_stg;
    if (strcmp(name, "messaging") == 0) return &s_msg;
    if (strcmp(name, "radio") == 0) return &s_rad;
    if (strcmp(name, "ui") == 0) return &s_ui;
    if (strcmp(name, "app") == 0) return &s_app;
    if (strcmp(name, "contacts") == 0) return &s_con_tab;
    if (strcmp(name, "location") == 0) return &s_loc;
    if (strcmp(name, "system") == 0) return &s_sys;
    return NULL;
}

/* ---------------------------------------------------------------- the other device */

static purr_mt_t other;
static uint32_t other_rng = 777;
static uint32_t other_rand(void) { other_rng = other_rng * 22695477u + 1; return other_rng >> 8; }

static void other_init(void)
{
    purr_mt_cfg_t c;
    memset(&c, 0, sizeof(c));
    c.my_num = 0x0000BEEF;
    strcpy(c.long_name, "Other Device");
    strcpy(c.short_name, "OTHR");
    c.hop_limit = 3;
    c.rebroadcast = 1;
    c.region = purr_mt_region_by_name("US");
    c.preset = purr_mt_preset_by_name("LongFast");
    c.rand32 = other_rand;
    purr_mt_node_init(&other, &c, clock_ms);
    uint8_t k = 1;
    purr_mt_channel_set(&other, 0, "LongFast", &k, 1, 1);
}

static void other_sends(uint32_t to, const char *text)
{
    purr_mt_node_send_text(&other, clock_ms, to, 0, text);
    for (int i = 0; i < 400; i++) {                                     /* run its clock until the frame is due */
        uint8_t f[255];
        size_t n;
        clock_ms += 10;
        if (purr_mt_node_tick(&other, clock_ms, f, sizeof(f), &n)) {
            memcpy(air_in[air_in_w % 16], f, n);
            air_in_len[air_in_w++ % 16] = (int)n;
            return;
        }
    }
}

static purr_app_event_t timer_ev(void)
{
    purr_app_event_t e;
    memset(&e, 0, sizeof(e));
    e.type = PURR_APPEV_TIMER;
    e.arg = (uint32_t)timer_id;
    return e;
}

static void ticks(int n)
{
    for (int i = 0; i < n; i++) {
        clock_ms += 20;
        purr_app_event_t e = timer_ev();
        on_event(&e);
    }
}

/* what the app has put on the air, handed to the other device, which acts on it */
static void air_to_other(void)
{
    for (int i = 0; i < air_sent_n; i++) {
        purr_mt_node_rx(&other, clock_ms, air_sent[i], (size_t)air_sent_len[i], -80, 5);
    }
    air_sent_n = 0;
}

int main(void)
{
    s_msg.service_register = m_register;
    s_msg.service_online = m_online;
    s_msg.next_outgoing = m_next;
    s_msg.delivery = m_delivery;
    s_msg.incoming = m_incoming;
    s_rad.count = r_count;
    s_rad.lease = r_lease;
    s_rad.release = r_release;
    s_rad.send = r_send;
    s_rad.receive = r_receive;
    s_rad.holder = r_holder;
    s_rad.device_id = r_id;
    s_rad.random32 = r_rand;
    s_ui.win_title = u_title; s_ui.win_action = u_action; s_ui.win_back = u_back; s_ui.clear = u_clear; s_ui.label = u_label; s_ui.button = u_button;
    s_ui.grid = u_grid; s_ui.grid_button = u_grid_button; s_ui.conv_row = u_conv_row;
    s_ui.row = u_row; s_ui.spacer = u_spacer; s_ui.input_line = u_input; s_ui.set_text = u_set_text; s_ui.get_text = u_get_text; s_ui.focus = u_focus; s_ui.status = u_status;
    s_app.close_self = a_close;
    s_app.go_home = a_home;
    s_app.version = 2;
    s_con_tab.find = c_find;
    s_con_tab.add = c_add;
    s_con_tab.set_addr = c_set_addr;
    s_msg.thread_for = m_thread_for;
    s_msg.open_thread = m_open_thread;
    purr_app_env_t env;
    memset(&env, 0, sizeof(env));
    env.catcall_get = catcall_get;

    /* no radio: the service says so and does not start */
    radio_present = 0;
    CHECK_EQ(on_create(&env, NULL, 0), -1);
    CHECK(strstr(console_log, "no LoRa radio") != NULL);
    radio_present = 1;

    /* a first start: it registers, writes its defaults and takes the radio on US LongFast (906.875 MHz, SF11, 250 kHz, sync 0x24B4) */
    CHECK_EQ(on_create(&env, NULL, 0), 0);
    CHECK_EQ(service_calls, 1);
    CHECK(file_len[0] == (int)sizeof(config_t));
    CHECK_EQ(lease_calls, 1);
    CHECK(last_cfg.freq_hz == 906875000u && last_cfg.bw_hz == 250000 && last_cfg.sf == 11 && last_cfg.cr == 5 && last_cfg.sync_word == 0x24B4 && last_cfg.crc_on == 1 && last_cfg.preamble == 16);
    CHECK(last_cfg.tx_dbm == 22);
    CHECK_EQ(online_state, 1);
    CHECK_EQ(s_node.cfg.my_num, 0xA1B2C3D4u);
    CHECK(strcmp(s_cfg.long_name, "PURR c3d4") == 0 && strcmp(s_cfg.short_name, "c3d4") == 0);

    other_init();

    /* a text on the public channel arrives: Messages gets it on the channel's thread, with who said it */
    other_sends(PURR_MT_BROADCAST, "hello from afar");
    ticks(4);
    CHECK_EQ(in_n, 1);
    CHECK(strcmp(in_peer[0], "#LongFast") == 0 && strcmp(in_name[0], "LongFast") == 0);
    CHECK(strncmp(in_text[0], "!0000beef: hello from afar", 26) == 0);          /* the sender is not known by name yet: its number */

    /* a new node sends and receives; with Listen only chosen (kept in tx.bin) a text typed now fails and nothing goes on the air */
    CHECK_EQ(s_tx_on, 1);
    s_tx_on = 0;
    save_tx();
    CHECK(file_len[5] == 1 && file_data[5][0] == 0);
    load_tx();
    CHECK_EQ(s_tx_on, 0);                   /* the choice stays */
    file_data[5][0] = 7;
    load_tx();
    CHECK_EQ(s_tx_on, 0);                   /* a file that does not say "send" keeps the radio quiet */
    file_len[5] = 0;
    load_tx();
    CHECK_EQ(s_tx_on, 1);                   /* no file: the default */
    s_tx_on = 0;
    air_sent_n = 0;
    out_w = 1;
    outq[0].id = 500;
    strcpy(outq[0].peer, "#LongFast");
    strcpy(outq[0].text, "held back");
    ticks(2000);                                                                /* past the first announcement */
    CHECK_EQ(air_sent_n, 0);
    CHECK_EQ(deliv_n, 1);
    CHECK(deliv_id[0] == 500 && deliv_state[0] == PURR_MSGCC_FAILED);
    CHECK_EQ(timer_repeats, 0);             /* one tick at a time: a repeating timer's ticks crowd the button presses out of the app's queue */
    CHECK_EQ(timer_live, 1);
    s_tx_on = 1;                                                                /* and back to sending */
    save_tx();
    CHECK(file_len[5] == 1 && file_data[5][0] == 1);
    deliv_n = 0;
    out_r = 0;

    /* a text typed in Messages for the channel goes out and the other device reads it */
    out_w = 1;
    outq[0].id = 501;
    strcpy(outq[0].peer, "#LongFast");
    strcpy(outq[0].text, "hi everyone");
    ticks(60);
    CHECK(air_sent_n >= 1);
    CHECK_EQ(deliv_n, 1);
    CHECK(deliv_id[0] == 501 && deliv_state[0] == PURR_MSGCC_SENT);
    purr_mt_event_t ev;
    air_to_other();
    int got = 0;
    while (purr_mt_node_event(&other, &ev)) {
        if (ev.kind == PURR_MT_EV_TEXT && strcmp(ev.text, "hi everyone") == 0 && ev.from == s_node.cfg.my_num && ev.to == PURR_MT_BROADCAST) {
            got = 1;
        }
    }
    CHECK(got);

    /* a direct message in: its own thread, named by the sender's node info; the app acknowledges it */
    in_n = 0;
    air_sent_n = 0;
    other_sends(s_node.cfg.my_num, "psst");
    ticks(100);
    CHECK_EQ(in_n, 1);
    CHECK(strcmp(in_peer[0], "!0000beef") == 0 && strcmp(in_text[0], "psst") == 0);
    CHECK(air_sent_n >= 1);                                                     /* the acknowledgement */
    air_to_other();

    /* a direct message out: delivered once the other device acknowledges it (it does, by itself, when it hears it) */
    deliv_n = 0;
    out_r = 0;
    out_w = 1;
    outq[0].id = 502;
    strcpy(outq[0].peer, "!0000beef");
    strcpy(outq[0].text, "got a minute?");
    air_sent_n = 0;
    ticks(80);
    CHECK(air_sent_n >= 1);
    air_to_other();
    for (int round = 0; round < 40; round++) {                                  /* the other device's acknowledgement goes back over the air */
        uint8_t f[255];
        size_t n;
        clock_ms += 20;
        if (purr_mt_node_tick(&other, clock_ms, f, sizeof(f), &n)) {
            memcpy(air_in[air_in_w % 16], f, n);
            air_in_len[air_in_w % 16] = (int)n;
            air_in_w++;
        }
        ticks(1);
    }
    int delivered = 0;
    for (int i = 0; i < deliv_n; i++) {
        delivered |= deliv_id[i] == 502 && deliv_state[i] == PURR_MSGCC_DELIVERED;
    }
    CHECK(delivered);

    /* a message for a channel or person that does not exist fails at once and says so */
    deliv_n = 0;
    out_r = 0;
    out_w = 1;
    outq[0].id = 503;
    strcpy(outq[0].peer, "#Nope");
    strcpy(outq[0].text, "x");
    ticks(2);
    CHECK(deliv_n == 1 && deliv_id[0] == 503 && deliv_state[0] == PURR_MSGCC_FAILED);

    /* the user switches services: the radio is handed back and the service says it is offline */
    purr_app_event_t y;
    memset(&y, 0, sizeof(y));
    y.type = PURR_APPEV_USER;
    y.name = "radio.yield";
    on_event(&y);
    CHECK_EQ(release_calls, 1);
    CHECK_EQ(online_state, 0);
    int leases = lease_calls;
    ticks(100);                                                                 /* not grabbed back at once */
    CHECK_EQ(lease_calls, leases);

    /* joining a private group from a share link: the channel is added next to LongFast, and a text on it is read */
    on_destroy(0);
    {
        purr_mt_url_t u;
        memset(&u, 0, sizeof(u));
        strcpy(u.ch[0].name, "Cats");
        for (int i = 0; i < 16; i++) u.ch[0].psk[i] = (uint8_t)(0x40 + i);
        u.ch[0].psk_len = 16;
        u.count = 1;
        char link[300];
        CHECK(purr_mt_url_make(&u, link, sizeof(link)) > 0);
        CHECK_EQ(apply_url(link), 1);
        CHECK_EQ(apply_url("not a link"), -1);
        CHECK(s_cfg.ch[0].role == 1 && strcmp(s_cfg.ch[0].name, "LongFast") == 0);   /* the primary is untouched */
        CHECK(s_cfg.ch[1].role == 2 && strcmp(s_cfg.ch[1].name, "Cats") == 0 && s_cfg.ch[1].keylen == 16);
        save_config();
        lease_rc = 0;
        CHECK_EQ(on_create(&env, NULL, 0), 0);
        CHECK(channel_by_name("Cats") == 1);
        purr_mt_channel_set(&other, 1, "Cats", u.ch[0].psk, 16, 2);
        in_n = 0;
        purr_mt_node_send_text(&other, clock_ms, PURR_MT_BROADCAST, 1, "private hello");
        for (int i = 0; i < 400; i++) {
            uint8_t f[255];
            size_t fl;
            clock_ms += 10;
            if (purr_mt_node_tick(&other, clock_ms, f, sizeof(f), &fl)) {
                memcpy(air_in[air_in_w % 16], f, fl);
                air_in_len[air_in_w % 16] = (int)fl;
                air_in_w++;
                break;
            }
        }
        ticks(6);
        CHECK(in_n == 1 && strcmp(in_peer[0], "#Cats") == 0 && strstr(in_text[0], "private hello") != NULL);
    }

    /* the app's own screens: home, nodes, a node's thread, settings (the region changes the radio), joining from a link, back */
    CHECK_EQ(on_create(&env, NULL, 0), 0);
    CHECK(strcmp(ui_title, "Meshtastic") == 0 && ui_buttons_made == 5);
    purr_mt_node_announce(&other, clock_ms);                            /* the other device says who it is, so there is a node to list */
    for (int i = 0; i < 400; i++) {
        uint8_t f[255];
        size_t fl;
        clock_ms += 10;
        if (purr_mt_node_tick(&other, clock_ms, f, sizeof(f), &fl)) {
            memcpy(air_in[air_in_w % 16], f, fl);
            air_in_len[air_in_w % 16] = (int)fl;
            air_in_w++;
            break;
        }
    }
    ticks(6);
    CHECK(purr_mt_node_find(&s_node, 0xBEEF) != NULL && strcmp(purr_mt_node_find(&s_node, 0xBEEF)->long_name, "Other Device") == 0);
    show_home();
    int b_nodes = s_h_btn[0];
    purr_app_event_t c;
    memset(&c, 0, sizeof(c));
    c.type = PURR_APPEV_UI;
    c.name = "click";
    c.arg = b_nodes;
    on_event(&c);
    CHECK(strncmp(ui_title, "Nodes  ", 7) == 0 && ui_rows_made >= 1);
    CHECK(strcmp(ui_row_tag, "6 dB") == 0);                             /* how well it was heard */
    purr_app_event_t bk;
    memset(&bk, 0, sizeof(bk));
    bk.type = PURR_APPEV_UI;
    bk.name = "back";
    c.arg = s_h_row[0];
    on_event(&c);                                                       /* a node: its page */
    int tf0 = thread_for_calls;                                         /* the channel chats were made when the service started */
    CHECK(tf0 >= 1);
    CHECK(strcmp(ui_title, "Other Device") == 0);
    CHECK_EQ(purr_mt_node_find(&s_node, 0xBEEF)->hw_model, 255);        /* the model it announced is kept */
    c.arg = s_h_btn[0];
    on_event(&c);                                                       /* Message: its thread opens in Messages */
    CHECK(thread_for_calls == tf0 + 1 && open_thread_calls == 1);
    c.arg = s_h_btn[1];
    on_event(&c);                                                       /* Save to contacts */
    CHECK(contacts_added == 1 && addr_set == 1);
    c.arg = s_h_btn[1];
    on_event(&c);                                                       /* already there: nothing added twice */
    CHECK(contacts_added == 1);
    on_event(&bk);
    CHECK(strncmp(ui_title, "Nodes  ", 7) == 0);
    on_event(&bk);
    CHECK(strcmp(ui_title, "Meshtastic") == 0);
    c.arg = s_h_btn[1];
    on_event(&c);
    CHECK(strcmp(ui_title, "Channels") == 0 && ui_rows_made >= 1);
    c.arg = s_h_row[0];
    on_event(&c);                                                       /* a channel: its share link */
    CHECK(strcmp(ui_title, "LongFast") == 0);
    int has_link = 0;
    for (int i = 0; i < ui_label_n; i++) has_link |= strncmp(ui_labels[i], "https://meshtastic.org/e/#", 26) == 0;
    CHECK(has_link);
    on_event(&bk);
    on_event(&bk);
    c.arg = s_h_btn[3];
    on_event(&c);
    CHECK(strcmp(ui_title, "Settings") == 0);
    uint32_t f0 = last_cfg.freq_hz;
    c.arg = settings_row[1];                                            /* region: the next one on the list */
    on_event(&c);
    CHECK(strcmp(s_cfg.region, "US") != 0 && last_cfg.freq_hz != f0);   /* and the radio was asked for again with the new frequency */
    for (int i = 0; i < purr_mt_region_count() - 1; i++) { c.arg = settings_row[1]; on_event(&c); }
    CHECK(strcmp(s_cfg.region, "US") == 0 && last_cfg.freq_hz == f0);   /* round the list and back */
    c.arg = settings_row[3];
    uint8_t hl = s_cfg.hop_limit;
    on_event(&c);
    CHECK(s_cfg.hop_limit == hl + 1 && s_node.cfg.hop_limit == hl + 1);
    c.arg = settings_row[5];
    on_event(&c);
    CHECK(s_cfg.pkc_send == 1);
    on_event(&bk);
    c.arg = s_h_btn[2];
    on_event(&c);
    CHECK(strcmp(ui_title, "Join a group") == 0);
    {
        purr_mt_url_t u;
        memset(&u, 0, sizeof(u));
        strcpy(u.ch[0].name, "Birds");
        memset(u.ch[0].psk, 0x33, 16);
        u.ch[0].psk_len = 16;
        u.count = 1;
        purr_mt_url_make(&u, ui_input, sizeof(ui_input));
        c.arg = s_h_btn[0];
        on_event(&c);
        CHECK(strcmp(ui_title, "Channels") == 0 && channel_by_name("Birds") >= 0);
        strcpy(ui_input, "garbage");
        c.arg = s_h_btn[1];
        on_event(&bk);
        c.arg = s_h_btn[2];
    }
    CHECK(closed == 0 && went_home == 0);
    on_event(&bk);                                                      /* Back from the first page steps to the start screen and leaves the service running */
    CHECK(closed == 0 && went_home == 1);
    c.arg = s_h_btn[4];
    on_event(&c);                                                       /* "Stop Meshtastic" is how it is switched off */
    CHECK(closed == 1);

    /* the node list is kept in a file and comes back after a restart, with how long ago each was heard */
    CHECK(file_len[1] > 8);
    int known = purr_mt_node_count(&s_node);
    on_destroy(0);
    CHECK(file_len[1] > 8);
    lease_rc = 0;
    CHECK_EQ(on_create(&env, NULL, 0), 0);
    CHECK_EQ(purr_mt_node_count(&s_node), known);
    CHECK(purr_mt_node_find(&s_node, 0xBEEF) != NULL && purr_mt_node_find(&s_node, 0xBEEF)->long_name[0] != '\0');

    /* administering the node over the mesh (the Heltec case): the node has no screen and no Messages; an administrator's key is enrolled from a file; signed commands on a private channel are
     * answered, anything else is met with silence */
    {
        on_destroy(0);
        uint8_t apub[64], apriv[32];
        CHECK(s_ecc.keypair(apub, apriv) == 1);
        static const char hx[] = "0123456789abcdef";
        for (int i = 0; i < 64; i++) {
            file_data[4][2 * i] = (uint8_t)hx[apub[i] >> 4];
            file_data[4][2 * i + 1] = (uint8_t)hx[apub[i] & 15];
        }
        file_len[4] = 128;
        file_len[2] = 0;                                                /* no administrators saved yet */
        const purr_cc_ui_t *ui_keep = ui;
        (void)ui_keep;
        s_msg.version = 1;
        console_log[0] = '\0';
        CHECK_EQ(on_create(&env, NULL, 0), 0);
        CHECK(strstr(console_log, "enrolled from admin.pub") != NULL);
        CHECK(strstr(console_log, "this device's administrator key") != NULL);
        static const uint8_t admin_psk[16] = {0xA1, 9, 8, 7, 6, 5, 4, 3, 2, 1, 1, 2, 3, 4, 5, 6};
        purr_mt_channel_set(&s_node, 1, "admin", admin_psk, 16, 2);
        strcpy(s_cfg.ch[1].name, "admin");
        memcpy(s_cfg.ch[1].key, s_node.cfg.channels[1].key, 16);
        s_cfg.ch[1].keylen = 16;
        s_cfg.ch[1].role = 2;
        purr_mt_channel_set(&other, 1, "admin", admin_psk, 16, 2);
        const uint32_t me = s_node.cfg.my_num;

        /* a signed command: the node answers with its status, in the pieces it was built for */
        uint8_t req[PURR_MTA_REQ_MAX];
        int rl = purr_mta_make_request(&s_ecc, apriv, me, 10, 1, "status", req, sizeof(req));
        CHECK(rl > 0);
        air_sent_n = 0;
        purr_mt_node_send_data(&other, clock_ms, me, 1, 256, req, (size_t)rl);
        for (int i = 0; i < 400; i++) {
            uint8_t f[255];
            size_t fl;
            clock_ms += 10;
            if (purr_mt_node_tick(&other, clock_ms, f, sizeof(f), &fl)) {
                memcpy(air_in[air_in_w % 16], f, fl);
                air_in_len[air_in_w % 16] = (int)fl;
                air_in_w++;
                break;
            }
        }
        ticks(300);
        CHECK(air_sent_n >= 1);
        air_to_other();
        purr_mta_answer_t ans;
        purr_mta_answer_init(&ans, 1);
        int got_answer = 0;
        while (purr_mt_node_event(&other, &ev)) {
            if (ev.kind == PURR_MT_EV_PRIVATE && purr_mta_answer_push(&ans, (const uint8_t *)ev.text, ev.len) == 1) {
                got_answer = 1;
            }
        }
        CHECK(got_answer && strncmp(ans.text, "up ", 3) == 0 && strstr(ans.text, "radio held") != NULL);

        /* the same request again (a replay), a request signed by another key, and one on the public channel: no answer to any */
        uint8_t xpub[64], xpriv[32];
        CHECK(s_ecc.keypair(xpub, xpriv) == 1);
        int rl2 = purr_mta_make_request(&s_ecc, xpriv, me, 11, 2, "status", req, sizeof(req));
        for (int round = 0; round < 3; round++) {
            uint8_t again[PURR_MTA_REQ_MAX];
            int al;
            int ch = 1;
            if (round == 0) {
                al = purr_mta_make_request(&s_ecc, apriv, me, 10, 3, "status", again, sizeof(again));      /* counter 10 was used */
            } else if (round == 1) {
                memcpy(again, req, (size_t)rl2);                                                           /* an unknown key */
                al = rl2;
            } else {
                al = purr_mta_make_request(&s_ecc, apriv, me, 12, 4, "status", again, sizeof(again));      /* a good one, but on the public channel */
                ch = 0;
            }
            air_sent_n = 0;
            purr_mt_node_send_data(&other, clock_ms, me, ch, 256, again, (size_t)al);
            for (int i = 0; i < 400; i++) {
                uint8_t f[255];
                size_t fl;
                clock_ms += 10;
                if (purr_mt_node_tick(&other, clock_ms, f, sizeof(f), &fl)) {
                    memcpy(air_in[air_in_w % 16], f, fl);
                    air_in_len[air_in_w % 16] = (int)fl;
                    air_in_w++;
                    break;
                }
            }
            ticks(120);
            CHECK_EQ(air_sent_n, 0);
        }

        /* only the safe commands run: a change is applied, an unknown one is refused */
        const char *cmds[] = {"radio hops 5", "reboot"};
        for (int k = 0; k < 2; k++) {
            rl = purr_mta_make_request(&s_ecc, apriv, me, 20 + (uint32_t)k, (uint16_t)(10 + k), cmds[k], req, sizeof(req));
            air_sent_n = 0;
            purr_mt_node_send_data(&other, clock_ms, me, 1, 256, req, (size_t)rl);
            for (int i = 0; i < 400; i++) {
                uint8_t f[255];
                size_t fl;
                clock_ms += 10;
                if (purr_mt_node_tick(&other, clock_ms, f, sizeof(f), &fl)) {
                    memcpy(air_in[air_in_w % 16], f, fl);
                    air_in_len[air_in_w % 16] = (int)fl;
                    air_in_w++;
                    break;
                }
            }
            ticks(300);
            air_to_other();
            purr_mta_answer_init(&ans, (uint16_t)(10 + k));
            got_answer = 0;
            while (purr_mt_node_event(&other, &ev)) {
                if (ev.kind == PURR_MT_EV_PRIVATE && purr_mta_answer_push(&ans, (const uint8_t *)ev.text, ev.len) == 1) {
                    got_answer = 1;
                }
            }
            CHECK(got_answer);
            if (k == 0) {
                CHECK(strcmp(ans.text, "hops set") == 0 && s_cfg.hop_limit == 5);
            } else {
                CHECK(strstr(ans.text, "unknown command") != NULL);
            }
        }
        CHECK(file_len[2] > 8);                                         /* the counters were saved: a restart does not reopen a replay */
    }

    /* a node with no Messages, no screen and no app catcall (the Heltec): it still starts, takes the radio and runs, and drops what has nowhere to go */
    on_destroy(0);
    headless = 1;
    console_log[0] = '\0';
    CHECK_EQ(on_create(&env, NULL, 0), 0);
    CHECK(strstr(console_log, "running as a node") != NULL);
    other_sends(PURR_MT_BROADCAST, "nobody to show this to");
    ticks(100);
    out_r = 0;
    out_w = 0;
    CHECK(s_leased == 1);
    headless = 0;

    /* a busy radio at the start is retried */
    on_destroy(0);
    lease_rc = PURR_RADIO_BUSY;
    leases = lease_calls = 0;
    CHECK_EQ(on_create(&env, NULL, 0), 0);
    CHECK_EQ(online_state, 0);
    lease_rc = 0;
    ticks(300);                                                                 /* more than five seconds of ticks */
    CHECK(lease_calls >= 2);
    CHECK_EQ(online_state, 1);

    /* ---- the busy channel, sharing and the route ---- */
    on_destroy(0);
    file_len[5] = 0;
    file_len[6] = 0;
    CHECK_EQ(on_create(&env, NULL, 0), 0);
    s_tx_on = 1;
    CHECK(s_share.position == SHARE_POS_OFF && s_share.battery == 0 && s_share.distances == 0);      /* all off until asked for */
    air_to_other();
    ticks(3000);
    air_to_other();
    purr_mt_event_t ev2;
    while (purr_mt_node_event(&other, &ev2)) {}
    CHECK_EQ(loc_calls, 0);                                             /* and the GPS was never read */
    const purr_mt_nodeinfo_t *me2 = purr_mt_node_find(&other, 0xA1B2C3D4u);
    CHECK(me2 != NULL && !me2->has_pos && !me2->has_dev);

    /* someone else talking: the frame waits and goes out after all */
    air_sent_n = 0;
    air_busy = 3;
    purr_mt_node_send_data(&s_node, clock_ms, PURR_MT_BROADCAST, -1, PURR_MT_PORT_TEXT, (const uint8_t *)"waits", 5);
    uint32_t sent0 = s_n_tx;
    ticks(400);
    CHECK_EQ(air_busy, 0);
    CHECK(air_sent_n >= 1 && s_n_tx > sent0);
    CHECK_EQ(s_held_len, 0);
    air_busy = 100;                                                     /* never free: given up after a few tries, not kept for ever */
    purr_mt_node_send_data(&s_node, clock_ms, PURR_MT_BROADCAST, -1, PURR_MT_PORT_TEXT, (const uint8_t *)"never", 5);
    ticks(600);
    CHECK_EQ(air_busy, 100 - 1 - HELD_TRIES);
    CHECK_EQ(s_held_len, 0);
    air_busy = 0;

    /* turned on: an approximate position and the battery reach the other device; the permission is asked from the screen */
    air_sent_n = 0;
    show_settings();
    purr_app_event_t c2;
    memset(&c2, 0, sizeof(c2));
    c2.type = PURR_APPEV_UI;
    c2.name = "click";
    c2.arg = settings_row[8];
    loc_rc = PURR_LOC_ASK;
    on_event(&c2);
    CHECK(s_share.position == SHARE_POS_COARSE && loc_calls == 1);
    CHECK(file_len[6] == 4 && file_data[6][2] == SHARE_POS_COARSE);
    loc_rc = PURR_LOC_FIX;
    c2.arg = settings_row[9];
    on_event(&c2);
    CHECK(s_share.battery == 1);
    purr_app_event_t perm;
    memset(&perm, 0, sizeof(perm));
    perm.type = PURR_APPEV_PERM;
    on_event(&perm);
    ticks(SHARE_SOON_MS / 20 + 600);
    air_to_other();
    while (purr_mt_node_event(&other, &ev2)) {}
    me2 = purr_mt_node_find(&other, 0xA1B2C3D4u);
    CHECK(me2 != NULL && me2->has_pos && me2->has_dev);
    CHECK(me2->lat_e7 != loc_fix.lat_e7);                               /* rounded, not the exact place */
    CHECK(me2->lat_e7 > loc_fix.lat_e7 - 200000 && me2->lat_e7 < loc_fix.lat_e7 + 200000);
    CHECK_EQ(me2->battery, 87);

    /* listen only holds back a position too */
    s_tx_on = 0;
    air_sent_n = 0;
    s_pos_due = s_tele_due = clock_ms;
    ticks(600);
    CHECK_EQ(air_sent_n, 0);
    s_tx_on = 1;

    /* the other node's place is shown as a distance and a direction */
    purr_mt_pos_t op;
    memset(&op, 0, sizeof(op));
    op.lat_e7 = loc_fix.lat_e7 + 89831;                                 /* one kilometre north */
    op.lon_e7 = loc_fix.lon_e7;
    uint8_t ob[64];
    int ol2 = purr_mt_pos_put(&op, ob, sizeof(ob));
    purr_mt_node_send_data(&other, clock_ms, PURR_MT_BROADCAST, 0, PURR_MT_PORT_POSITION, ob, (size_t)ol2);
    for (int i = 0; i < 400; i++) {
        uint8_t f[255];
        size_t fl;
        clock_ms += 10;
        if (purr_mt_node_tick(&other, clock_ms, f, sizeof(f), &fl)) {
            memcpy(air_in[air_in_w % 16], f, fl);
            air_in_len[air_in_w % 16] = (int)fl;
            air_in_w++;
        }
        ticks(1);
    }
    show_node(0x0000BEEF);
    int away = 0;
    for (int i = 0; i < ui_label_n; i++) away |= strcmp(ui_labels[i], "1.0 km north of you") == 0;
    CHECK(away);
    char fa[32];
    fmt_away(fa, sizeof(fa), loc_fix.lat_e7 - 45000, loc_fix.lon_e7 - 68800);       /* about half a kilometre south and west */
    CHECK(strcmp(fa, "710 m southwest") == 0);

    /* asking the way there, and the answer on the node's page */
    air_sent_n = 0;
    c2.arg = s_h_btn[3];
    on_event(&c2);
    ticks(120);
    air_to_other();
    for (int i = 0; i < 400; i++) {
        uint8_t f[255];
        size_t fl;
        clock_ms += 10;
        if (purr_mt_node_tick(&other, clock_ms, f, sizeof(f), &fl)) {
            memcpy(air_in[air_in_w % 16], f, fl);
            air_in_len[air_in_w % 16] = (int)fl;
            air_in_w++;
        }
        ticks(1);
    }
    int there = 0;
    for (int i = 0; i < ui_label_n; i++) there |= strncmp(ui_labels[i], "you > OTHR", 10) == 0;
    CHECK(there);

    /* without the GPS asked for, nothing is read */
    s_share.distances = 0;
    s_share.position = SHARE_POS_OFF;
    loc_calls = 0;
    show_node(0x0000BEEF);
    CHECK_EQ(loc_calls, 0);

    /* a direct message shows under its sender on the home page until that node's page is opened */
    other_sends(s_node.cfg.my_num, "on my way");
    ticks(100);
    air_sent_n = 0;
    ui_flagged = 0;
    show_home();
    CHECK(ui_flagged == 1 && strcmp(ui_flag_sub, "on my way") == 0);
    show_node(0x0000BEEF);
    ui_flagged = 0;
    show_home();
    CHECK_EQ(ui_flagged, 0);

    /* asking a node where it is */
    s_tx_on = 1;
    show_node(0x0000BEEF);
    air_sent_n = 0;
    ui_said[0] = '\0';
    purr_app_event_t p;
    memset(&p, 0, sizeof(p));
    p.type = PURR_APPEV_UI;
    p.name = "click";
    p.arg = s_h_btn[5];
    on_event(&p);
    CHECK(strcmp(ui_said, "Asked for its position") == 0);
    ticks(120);
    CHECK(air_sent_n >= 1);
    air_to_other();

    /* a node list saved before the model was kept is still read */
    {
        purr_mt_nodeinfo_t old;
        memset(&old, 0, sizeof(old));
        old.num = 0x12345678;
        strcpy(old.long_name, "Old Node");
        old.last_heard_ms = 5;
        uint32_t hdr[2] = {NODES_MAGIC, (uint32_t)offsetof(purr_mt_nodeinfo_t, hw_model)};
        memcpy(file_data[1], hdr, sizeof(hdr));
        memcpy(file_data[1] + sizeof(hdr), &old, hdr[1]);
        file_len[1] = (int)(sizeof(hdr) + hdr[1]);
        memset(s_node.nodes, 0, sizeof(s_node.nodes));
        load_nodes();
        const purr_mt_nodeinfo_t *n = purr_mt_node_find(&s_node, 0x12345678);
        CHECK(n != NULL && strcmp(n->long_name, "Old Node") == 0 && n->hw_model == 0);
    }

    TK_DONE("test_mt_app");
}
