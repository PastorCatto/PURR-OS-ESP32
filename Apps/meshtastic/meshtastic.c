/*
 * meshtastic.c - the Meshtastic messaging service (plan9.md, "Meshtastic service"). A background app (with screens of its own: nodes, channels, a join link, settings): it takes the radio lease, speaks the mesh with the
 * protocol core (Modules/meshtastic), and carries messages to and from the Messages app through the `messaging` catcall. No libc (Modules/proximity/px_libc.c has the few
 * functions the core needs).
 *
 * Threads in Messages: a channel is the peer "#LongFast" (everyone on it sees every message, so the text starts with who said it), a person is the peer "!0a1b2c3d" (a node
 * number). Sending to a person asks for an acknowledgement and tries again; the delivery state the person sees follows the mesh's.
 *
 * Settings live in this app's own folder (config.bin) and are drawn by Messages from the manifest's [[provides.messaging.setting]] list; they are applied at the next start of the
 * service (Messages restarts it when one changes).
 */
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "purr_app_abi.h"
#include "purr_catcalls.h"
#include "../../Modules/meshtastic/purr_mt_node.h"
#include "../../Modules/meshtastic/purr_mt_pkc.h"
#include "../../Modules/meshtastic/purr_mt_admin.h"
#include "../../Modules/proximity/uecc/uECC.h"

static const purr_cc_console_t *con;
static const purr_cc_sched_t *sc;
static const purr_cc_system_t *sys;
static const purr_cc_storage_t *stg;
static const purr_cc_messaging_t *msg;
static const purr_cc_radio_t *rad;
static const purr_cc_ui_t *ui;
static const purr_cc_app_t *app;
static const purr_cc_contacts_t *con_tab;
static const purr_cc_location_t *loc;             /* NULL on a system without it */

#define CONFIG_MAGIC 0x4D545332u        /* "MTS2": 2 = pass-on is off until the person turns it on (the town mesh is live) */
#define TICK_MS 20
#define RX_WAIT_MS 60
#define LEASE_RETRY_MS 5000u

typedef struct {
    uint32_t magic;
    char long_name[40];
    char short_name[5];
    char region[12];
    char preset[16];
    uint8_t hop_limit;
    uint8_t rebroadcast;
    int8_t tx_dbm;
    uint8_t pkc_send;                   /* send direct messages sealed with the public keys (experimental until checked against a real node) */
    uint8_t priv[32], pub[32];          /* this device's key pair for direct messages */
    struct {
        char name[12];
        uint8_t key[32];
        int8_t keylen;
        uint8_t role;
    } ch[PURR_MT_MAX_CHANNELS];
} config_t;

static config_t s_cfg;
static uint8_t s_tx_on;                                      /* 1 = send and receive (the default), 0 = listen only: nothing goes on the air. Kept in its own file */
static purr_mt_t s_node;
static int s_service = -1;
static int s_timer = -1;
static int s_leased;
static uint32_t s_n_rx, s_n_rx_err, s_n_tx;                 /* what the radio did: packets heard, receive errors, packets sent */
static int s_last_rssi;
static uint32_t s_admin_target;                             /* the node the Admin page talks to */
static void admin_send(void);
static int s_lease_rc;                              /* what the radio catcall answered at the last try (0 = got it) */
static uint32_t s_lease_try_ms;
static uint32_t s_lease_not_before;         /* after handing the radio back: not asked for again before this time */
static struct { uint32_t pkt, msg; } s_sent[8];
static int s_sent_next;

#define SHARE_POS_OFF     0
#define SHARE_POS_COARSE  1             /* rounded to about 700 m */
#define SHARE_POS_EXACT   2
#define POS_EVERY_MS      900000u       /* 15 minutes */
#define TELE_EVERY_MS     1800000u      /* 30 minutes */
#define SHARE_SOON_MS     20000u        /* after the start, or a change of mind */
#define HELD_TRIES        5

/* What this device tells the mesh about itself, and whether it reads its GPS to show distances. All off until the person turns it on; kept in its own
 * file, so a change in the other settings' layout never resets or grants them. */
static struct {
    uint8_t version;                    /* 1 */
    uint8_t distances;                  /* read the GPS to show how far away nodes are */
    uint8_t position;                   /* SHARE_POS_*: what goes out */
    uint8_t battery;                    /* battery, uptime and channel use go out */
} s_share;
static uint32_t s_pos_due, s_tele_due;
static purr_cc_fix_t s_fix;             /* the last position the receiver gave */
static uint32_t s_fix_ms, s_fix_asked;  /* 0: none yet */

static uint8_t s_held[255];             /* a frame the radio would not send because the air was busy */
static uint8_t s_held_len, s_held_tries;
static uint32_t s_held_due;

static uint16_t s_air_min[6];           /* ms of air heard or sent, in each 10 s of the last minute */
static uint32_t s_air_hour[6];          /* ms sent, in each 10 minutes of the last hour */
static uint32_t s_air_min_slot, s_air_hour_slot;

static purr_mt_route_t s_trace;         /* the last answered "which way to you" */
static uint32_t s_trace_node;
static uint8_t s_trace_new;

static void svc_online(int on)
{
    if (msg != NULL) {
        msg->service_online(on);
    }
}

static void say(const char *t)
{
    if (con != NULL) {
        con->print(t);
    }
}

static uint32_t now_ms(void) { return sc->uptime_ms(); }
static uint32_t rand_cb(void) { return rad->random32(); }

static const char HEX[] = "0123456789abcdef";

static void unread_add(uint32_t num, const char *text);
static void unread_clear(uint32_t num);

static void node_name(char *out, uint32_t num)           /* "!0a1b2c3d" */
{
    out[0] = '!';
    for (int i = 0; i < 8; i++) {
        out[1 + i] = HEX[(num >> (28 - 4 * i)) & 15];
    }
    out[9] = '\0';
}

static int parse_node(const char *s, uint32_t *num)
{
    if (s[0] != '!') {
        return -1;
    }
    uint32_t v = 0;
    for (int i = 1; i <= 8; i++) {
        char c = s[i];
        int d = c >= '0' && c <= '9' ? c - '0' : (c >= 'a' && c <= 'f' ? c - 'a' + 10 : (c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1));
        if (d < 0) {
            return -1;
        }
        v = (v << 4) | (uint32_t)d;
    }
    *num = v;
    return s[9] == '\0' ? 0 : -1;
}

static int streq(const char *a, const char *b)
{
    while (*a && *a == *b) {
        a++;
        b++;
    }
    return *a == *b;
}

static void copy(char *dst, size_t cap, const char *src)
{
    size_t i = 0;
    for (; src[i] != '\0' && i + 1 < cap; i++) {
        dst[i] = src[i];
    }
    dst[i] = '\0';
}


/* ---------------------------------------------------------------- the curve, for signing and checking administrator commands (micro-ecc, as in the proximity driver) */

static int ecc_rng(uint8_t *dest, unsigned size)
{
    for (unsigned i = 0; i < size; i += 4) {
        uint32_t r = rad->random32();
        for (unsigned k = 0; k < 4 && i + k < size; k++) {
            dest[i + k] = (uint8_t)(r >> (8 * k));
        }
    }
    return 1;
}

static void e_random(uint8_t *out, int n) { ecc_rng(out, (unsigned)n); }
static int e_keypair(uint8_t pub[64], uint8_t priv[32]) { return uECC_make_key(pub, priv, uECC_secp256r1()); }
static int e_shared(const uint8_t pub[64], const uint8_t priv[32], uint8_t out[32]) { return uECC_shared_secret(pub, priv, out, uECC_secp256r1()); }
static int e_sign(const uint8_t priv[32], const uint8_t hash[32], uint8_t sig[64]) { return uECC_sign(priv, hash, 32, sig, uECC_secp256r1()); }
static int e_verify(const uint8_t pub[64], const uint8_t hash[32], const uint8_t sig[64]) { return uECC_verify(pub, hash, 32, sig, uECC_secp256r1()); }
static const purr_px_ecc_t s_ecc = {.random = e_random, .keypair = e_keypair, .shared = e_shared, .sign = e_sign, .verify = e_verify};

/* ---------------------------------------------------------------- configuration */

static void defaults(void)
{
    memset(&s_cfg, 0, sizeof(s_cfg));
    s_cfg.magic = CONFIG_MAGIC;
    uint32_t id = rad->device_id();
    char hexid[5] = {HEX[(id >> 12) & 15], HEX[(id >> 8) & 15], HEX[(id >> 4) & 15], HEX[id & 15], 0};
    copy(s_cfg.long_name, sizeof(s_cfg.long_name), "PURR ");
    copy(s_cfg.long_name + 5, sizeof(s_cfg.long_name) - 5, hexid);
    copy(s_cfg.short_name, sizeof(s_cfg.short_name), hexid);
    copy(s_cfg.region, sizeof(s_cfg.region), "US");
    copy(s_cfg.preset, sizeof(s_cfg.preset), "LongFast");
    s_cfg.hop_limit = 3;
    s_cfg.rebroadcast = 0;                                              /* a new node listens first; passing other nodes' packets on is a Settings choice */
    s_cfg.tx_dbm = 22;
    uint8_t seed[32];
    for (int i = 0; i < 32; i += 4) {
        uint32_t r = rad->random32();
        seed[i] = (uint8_t)r;
        seed[i + 1] = (uint8_t)(r >> 8);
        seed[i + 2] = (uint8_t)(r >> 16);
        seed[i + 3] = (uint8_t)(r >> 24);
    }
    purr_mt_pkc_keypair(seed, s_cfg.priv, s_cfg.pub);
    copy(s_cfg.ch[0].name, sizeof(s_cfg.ch[0].name), "LongFast");
    s_cfg.ch[0].key[0] = 1;                                             /* the default key, index 1 ("AQ==") */
    s_cfg.ch[0].keylen = 1;
    s_cfg.ch[0].role = 1;
}

static void load_tx(void)
{
    uint8_t v = 0;
    s_tx_on = 1;                                                /* nothing chosen yet: send and receive */
    int h = stg->open("tx.bin", PURR_CC_O_READ);
    if (h >= 0) {
        s_tx_on = stg->read(h, &v, 1) == 1 && v == 1;
        stg->close(h);
    }
}
static void save_tx(void)
{
    if (stg == NULL) {
        return;
    }
    int h = stg->open("tx.bin", PURR_CC_O_WRITE | PURR_CC_O_CREATE | PURR_CC_O_TRUNC);
    if (h >= 0) {
        stg->write(h, &s_tx_on, 1);
        stg->close(h);
    }
}
static void load_config(void)
{
    defaults();
    if (stg == NULL) {
        return;
    }
    load_tx();
    int h = stg->open("config.bin", PURR_CC_O_READ);
    if (h < 0) {
        return;
    }
    config_t c;
    int n = stg->read(h, &c, sizeof(c));
    stg->close(h);
    if (n == (int)sizeof(c) && c.magic == CONFIG_MAGIC && purr_mt_region_by_name(c.region) != NULL && purr_mt_preset_by_name(c.preset) != NULL) {
        s_cfg = c;
    }
}

static void save_config(void)
{
    if (stg == NULL) {
        return;
    }
    int h = stg->open("config.bin", PURR_CC_O_WRITE | PURR_CC_O_CREATE | PURR_CC_O_TRUNC);
    if (h >= 0) {
        stg->write(h, &s_cfg, sizeof(s_cfg));
        stg->close(h);
    }
}

static purr_mt_nodeinfo_t s_nodes_keep[PURR_MT_MAX_NODES];
static int s_node_valid;

static void start_node(void)
{
    purr_mt_cfg_t c;
    memset(&c, 0, sizeof(c));
    c.my_num = rad->device_id();
    if (c.my_num < 4 || c.my_num == PURR_MT_BROADCAST) {
        c.my_num += 4;                                                  /* the low numbers and broadcast are reserved */
    }
    copy(c.long_name, sizeof(c.long_name), s_cfg.long_name);
    copy(c.short_name, sizeof(c.short_name), s_cfg.short_name);
    c.hop_limit = s_cfg.hop_limit;
    c.rebroadcast = s_cfg.rebroadcast;
    c.region = purr_mt_region_by_name(s_cfg.region);
    c.preset = purr_mt_preset_by_name(s_cfg.preset);
    c.rand32 = rand_cb;
    memcpy(c.priv, s_cfg.priv, 32);
    memcpy(c.pub, s_cfg.pub, 32);
    c.has_pkc = 1;
    c.pkc_send = s_cfg.pkc_send;
    if (s_node_valid) {
        memcpy(s_nodes_keep, s_node.nodes, sizeof(s_nodes_keep));        /* a setting changed: the nodes already heard stay in the list */
    }
    purr_mt_node_init(&s_node, &c, now_ms());
    if (s_node_valid) {
        memcpy(s_node.nodes, s_nodes_keep, sizeof(s_nodes_keep));
    }
    s_node_valid = 1;
    for (int i = 0; i < PURR_MT_MAX_CHANNELS; i++) {
        if (s_cfg.ch[i].role != 0) {
            purr_mt_channel_set(&s_node, i, s_cfg.ch[i].name, s_cfg.ch[i].key, s_cfg.ch[i].keylen, s_cfg.ch[i].role);
        }
    }
}

/* Joining a group from a share link (https://meshtastic.org/e/#...): its channels are added next to the ones we have (a channel with a name we already have takes the new key), and
 * the region and preset are taken if the link names them. Returns how many channels it added or changed, or -1 for a link that cannot be read. */
static int apply_url(const char *url)
{
    purr_mt_url_t u;
    if (purr_mt_url_parse(url, &u) != 0) {
        return -1;
    }
    int changed = 0;
    for (int i = 0; i < u.count; i++) {
        const char *name = u.ch[i].name[0] != '\0' ? u.ch[i].name : (u.preset[0] != '\0' ? u.preset : s_cfg.preset);
        int slot = -1;
        for (int k = 0; k < PURR_MT_MAX_CHANNELS; k++) {
            if (s_cfg.ch[k].role != 0 && streq(s_cfg.ch[k].name, name)) {
                slot = k;
                break;
            }
        }
        if (slot < 0) {
            for (int k = 0; k < PURR_MT_MAX_CHANNELS; k++) {
                if (s_cfg.ch[k].role == 0) {
                    slot = k;
                    break;
                }
            }
        }
        if (slot < 0) {
            continue;                                                   /* all eight are in use */
        }
        uint8_t keep_role = s_cfg.ch[slot].role == 1 ? 1 : 2;
        memset(&s_cfg.ch[slot], 0, sizeof(s_cfg.ch[slot]));
        copy(s_cfg.ch[slot].name, sizeof(s_cfg.ch[slot].name), name);
        memcpy(s_cfg.ch[slot].key, u.ch[i].psk, (size_t)u.ch[i].psk_len);
        s_cfg.ch[slot].keylen = (int8_t)u.ch[i].psk_len;
        s_cfg.ch[slot].role = keep_role;
        changed++;
    }
    if (u.region[0] != '\0') {
        copy(s_cfg.region, sizeof(s_cfg.region), u.region);
    }
    if (u.preset[0] != '\0' && purr_mt_preset_by_name(u.preset) != NULL) {
        copy(s_cfg.preset, sizeof(s_cfg.preset), u.preset);
    }
    return changed;
}

/* A link left in this app's folder (join.txt) is applied at the start and removed; our own channels are written to link.txt for sharing. Until the app has a screen of its own this is
 * how a group is joined and shared. */
static void join_and_share(void)
{
    if (stg == NULL) {
        return;
    }
    int h = stg->open("join.txt", PURR_CC_O_READ);
    if (h >= 0) {
        char url[400];
        int n = stg->read(h, url, sizeof(url) - 1);
        stg->close(h);
        if (n > 0) {
            url[n] = '\0';
            while (n > 0 && (url[n - 1] == '\n' || url[n - 1] == '\r' || url[n - 1] == ' ')) {
                url[--n] = '\0';
            }
            int c = apply_url(url);
            say(c >= 0 ? "meshtastic: joined from join.txt\n" : "meshtastic: join.txt is not a Meshtastic link\n");
            if (c >= 0) {
                save_config();
            }
        }
        stg->remove("join.txt");
    }
    purr_mt_url_t u;
    memset(&u, 0, sizeof(u));
    for (int i = 0; i < PURR_MT_MAX_CHANNELS; i++) {
        if (s_cfg.ch[i].role != 0 && u.count < 8) {
            copy(u.ch[u.count].name, sizeof(u.ch[0].name), s_cfg.ch[i].name);
            memcpy(u.ch[u.count].psk, s_cfg.ch[i].key, (size_t)s_cfg.ch[i].keylen);
            u.ch[u.count].psk_len = s_cfg.ch[i].keylen;
            u.count++;
        }
    }
    copy(u.region, sizeof(u.region), s_cfg.region);
    copy(u.preset, sizeof(u.preset), s_cfg.preset);
    char link[300];
    int ln = purr_mt_url_make(&u, link, sizeof(link));
    int w = ln > 0 ? stg->open("link.txt", PURR_CC_O_WRITE | PURR_CC_O_CREATE | PURR_CC_O_TRUNC) : -1;
    if (w >= 0) {
        stg->write(w, link, (size_t)ln);
        stg->close(w);
    }
}

/* the modem settings of the primary channel on the chosen region and preset */
static void radio_cfg(purr_cc_radio_cfg_t *r)
{
    const purr_mt_region_t *reg = s_node.cfg.region;
    const purr_mt_preset_t *pre = s_node.cfg.preset;
    const char *name = s_cfg.ch[0].name;
    for (int i = 0; i < PURR_MT_MAX_CHANNELS; i++) {
        if (s_cfg.ch[i].role == 1) {
            name = s_cfg.ch[i].name;
        }
    }
    int slot = purr_mt_slot(reg, pre, name, 0);
    memset(r, 0, sizeof(*r));
    r->freq_hz = purr_mt_freq_hz(reg, pre, slot);
    r->bw_hz = pre->bw_hz;
    r->sf = pre->sf;
    r->cr = pre->cr;
    r->tx_dbm = s_cfg.tx_dbm < reg->max_dbm ? s_cfg.tx_dbm : reg->max_dbm;
    r->crc_on = 1;
    r->preamble = pre->preamble;
    r->sync_word = PURR_MT_SX126X_SYNC;
}

static void try_lease(void)
{
    purr_cc_radio_cfg_t r;
    radio_cfg(&r);
    int rc = rad->lease(&r);
    s_lease_rc = rc;
    s_lease_try_ms = now_ms();
    if (rc == PURR_RADIO_OK) {
        s_leased = 1;
        svc_online(1);
        say("meshtastic: on the air\n");
    } else {
        s_leased = 0;
        svc_online(0);
    }
}

/* ---------------------------------------------------------------- Messages <-> the mesh */

/* ---------------------------------------------------------------- the air: how busy it is, and a frame that waits for it to be free */

static void air_roll(uint32_t t)
{
    uint32_t a = t / 10000u, b = t / 600000u;
    if (a - s_air_min_slot > 6u) {
        s_air_min_slot = a - 6u;
    }
    while (s_air_min_slot != a) {
        s_air_min[++s_air_min_slot % 6u] = 0;
    }
    if (b - s_air_hour_slot > 6u) {
        s_air_hour_slot = b - 6u;
    }
    while (s_air_hour_slot != b) {
        s_air_hour[++s_air_hour_slot % 6u] = 0;
    }
}

static void air_add(size_t len, int ours)
{
    if (s_node.cfg.preset == NULL) {
        return;
    }
    air_roll(now_ms());
    uint32_t ms = purr_mt_airtime_ms(s_node.cfg.preset, len);
    uint32_t v = s_air_min[s_air_min_slot % 6u] + ms;
    s_air_min[s_air_min_slot % 6u] = v > 0xFFFFu ? 0xFFFFu : (uint16_t)v;
    if (ours) {
        s_air_hour[s_air_hour_slot % 6u] += ms;
    }
}

/* The one way out. The radio listens first: when someone else keeps talking it sends nothing, and the frame is tried again a moment later. */
static void transmit(const uint8_t *frame, size_t len)
{
    int r = rad->send(frame, len, 4000);
    if (r == PURR_RADIO_AIR_BUSY && s_held_tries < HELD_TRIES) {
        if (frame != s_held) {
            memcpy(s_held, frame, len);
        }
        s_held_len = (uint8_t)len;
        s_held_tries++;
        s_held_due = now_ms() + 300u + rad->random32() % 700u;
        return;
    }
    s_held_len = 0;
    s_held_tries = 0;
    if (r == PURR_RADIO_OK) {
        s_n_tx++;
        air_add(len, 1);
    } else if (r == PURR_RADIO_LOST) {
        s_leased = 0;
        svc_online(0);
    }
}

/* ---------------------------------------------------------------- this device's position, and what it tells the mesh */

static void load_share(void)
{
    memset(&s_share, 0, sizeof(s_share));
    s_share.version = 1;
    int h = stg != NULL ? stg->open("share.bin", PURR_CC_O_READ) : -1;
    if (h < 0) {
        return;
    }
    uint8_t b[4] = {0, 0, 0, 0};
    if (stg->read(h, b, sizeof(b)) == (int)sizeof(b) && b[0] == 1 && b[2] <= SHARE_POS_EXACT) {
        s_share.distances = b[1] == 1;
        s_share.position = b[2];
        s_share.battery = b[3] == 1;
    }
    stg->close(h);
}

static void save_share(void)
{
    if (stg == NULL) {
        return;
    }
    int h = stg->open("share.bin", PURR_CC_O_WRITE | PURR_CC_O_CREATE | PURR_CC_O_TRUNC);
    if (h >= 0) {
        stg->write(h, &s_share, sizeof(s_share));
        stg->close(h);
    }
}

static int wants_gps(void) { return loc != NULL && (s_share.distances || s_share.position != SHARE_POS_OFF); }

/* The device's own position, when the person lets the app use it; the receiver is asked at most every 10 s. 1 with a fix from the last five minutes. */
static int own_fix(void)
{
    if (!wants_gps()) {
        return 0;
    }
    uint32_t t = now_ms();
    if (s_fix_asked == 0 || t - s_fix_asked >= 10000u) {
        s_fix_asked = t != 0 ? t : 1u;                        /* 0 means "never" */
        purr_cc_fix_t f;
        if (loc->get(&f) == PURR_LOC_FIX && f.age_ms < 120000u) {
            s_fix = f;
            s_fix_ms = t != 0 ? t : 1u;
        }
    }
    return s_fix_ms != 0 && t - s_fix_ms < 300000u;
}

/* Position and telemetry, when turned on: once soon, then every quarter and half hour. Nothing at all while listening only. */
static void share_tick(uint32_t t)
{
    if (!s_tx_on || !s_leased) {
        return;
    }
    uint8_t b[64];
    uint32_t unix_now = sys != NULL ? (uint32_t)sys->unix_time() : 0;
    if (s_share.position != SHARE_POS_OFF && (int32_t)(t - s_pos_due) >= 0) {
        s_pos_due = t + 60000u;                                         /* no fix yet: look again in a minute */
        if (own_fix()) {
            purr_mt_pos_t p;
            memset(&p, 0, sizeof(p));
            p.lat_e7 = s_fix.lat_e7;
            p.lon_e7 = s_fix.lon_e7;
            p.alt_m = s_fix.alt_m;
            p.has_alt = 1;
            p.time = unix_now;
            p.precision = s_share.position == SHARE_POS_COARSE ? 16 : 32;
            int n = purr_mt_pos_put(&p, b, sizeof(b));
            if (n > 0 && purr_mt_node_send_data(&s_node, t, PURR_MT_BROADCAST, -1, PURR_MT_PORT_POSITION, b, (size_t)n) == 0) {
                s_pos_due = t + POS_EVERY_MS;
            }
        }
    }
    if (s_share.battery && (int32_t)(t - s_tele_due) >= 0) {
        purr_mt_telemetry_t m;
        memset(&m, 0, sizeof(m));
        m.has_dev = 1;
        m.time = unix_now;
        int pct = sys != NULL ? sys->battery_percent() : -1;
        m.battery = pct < 0 ? 255 : (uint8_t)(pct > 100 ? 100 : pct);      /* 255: no gauge, left out */
        air_roll(t);
        uint32_t minute = 0, hour = 0;
        for (int i = 0; i < 6; i++) {
            minute += s_air_min[i];
            hour += s_air_hour[i];
        }
        m.chan_util_x10 = (uint16_t)(minute / 60u > 1000u ? 1000u : minute / 60u);
        m.air_util_x10 = (uint16_t)(hour / 3600u > 1000u ? 1000u : hour / 3600u);
        m.uptime_s = t / 1000u;
        int n = purr_mt_telemetry_put(&m, b, sizeof(b));
        s_tele_due = t + 60000u;
        if (n > 0 && purr_mt_node_send_data(&s_node, t, PURR_MT_BROADCAST, -1, PURR_MT_PORT_TELEMETRY, b, (size_t)n) == 0) {
            s_tele_due = t + TELE_EVERY_MS;
        }
    }
}

static int channel_by_name(const char *name)
{
    for (int i = 0; i < PURR_MT_MAX_CHANNELS; i++) {
        if (s_node.cfg.channels[i].role != 0 && streq(s_node.cfg.channels[i].name, name)) {
            return i;
        }
    }
    return -1;
}

static void send_outgoing(void)
{
    purr_cc_msg_t m;
    char peer[40];
    int guard = 4;
    while (msg != NULL && guard-- > 0 && msg->next_outgoing(&m, peer, sizeof(peer))) {
        uint32_t to = PURR_MT_BROADCAST;
        int ch = -1;
        int ok = 0;
        if (peer[0] == '#') {
            ch = channel_by_name(peer + 1);
            ok = ch >= 0;
        } else if (parse_node(peer, &to) == 0) {
            unread_clear(to);                                   /* writing back means it was read */
            ch = -1;                                                    /* a direct message goes out on the primary channel */
            ok = 1;
        }
        uint32_t id = ok && s_tx_on ? purr_mt_node_send_text(&s_node, now_ms(), to, ch, m.text) : 0;      /* listen only: it shows as not sent */
        if (id == 0) {
            msg->delivery(m.id, PURR_MSGCC_FAILED);
            continue;
        }
        s_sent[s_sent_next].pkt = id;
        s_sent[s_sent_next].msg = m.id;
        s_sent_next = (s_sent_next + 1) % 8;
        msg->delivery(m.id, PURR_MSGCC_SENT);
    }
}

static uint32_t msg_of(uint32_t pkt)
{
    for (int i = 0; i < 8; i++) {
        if (s_sent[i].pkt == pkt && pkt != 0) {
            return s_sent[i].msg;
        }
    }
    return 0;
}

static void who(char *out, size_t cap, uint32_t num)                    /* a short name for a node: what it calls itself, else its number */
{
    const purr_mt_nodeinfo_t *n = purr_mt_node_find(&s_node, num);
    if (n != NULL && n->short_name[0] != '\0') {
        copy(out, cap, n->short_name);
    } else {
        char id[10];
        node_name(id, num);
        copy(out, cap, id);
    }
}

/* The channels are chats from the moment the service runs (LongFast among them): Messages lists them without anyone starting one. */
static void publish_channels(void)
{
    if (msg == NULL) {
        return;
    }
    for (int i = 0; i < PURR_MT_MAX_CHANNELS; i++) {
        if (s_cfg.ch[i].role != 0) {
            char peer[16];
            peer[0] = '#';
            copy(peer + 1, sizeof(peer) - 1, s_cfg.ch[i].name);
            msg->thread_for("meshtastic", peer, s_cfg.ch[i].name);
        }
    }
}

static void cat(char *dst, size_t cap, const char *src);

/* What Messages calls a node: its name and the end of its number, "Base camp (c3d4)", so two of one name can be told apart. Fits the 24 bytes of a peer's name. */
static void peer_label(char *out, size_t cap, const purr_mt_nodeinfo_t *n, const char *addr)
{
    const char *name = n->long_name[0] != '\0' ? n->long_name : n->short_name;
    if (name[0] == '\0') {
        copy(out, cap, addr);
        return;
    }
    copy(out, cap - 7, name);
    cat(out, cap, " (");
    cat(out, cap, addr + 5);
    cat(out, cap, ")");
}

/* The channels, then the nodes heard: who a new chat can be started with (Messages: New message). */
static void publish_peers(void)
{
    if (msg == NULL || msg->version < 2 || msg->peers_clear == NULL) {
        return;
    }
    msg->peers_clear();
    for (int i = 0; i < PURR_MT_MAX_CHANNELS; i++) {
        if (s_cfg.ch[i].role != 0) {
            char peer[16];
            peer[0] = '#';
            copy(peer + 1, sizeof(peer) - 1, s_cfg.ch[i].name);
            msg->peers_set(peer, peer);
        }
    }
    int total = purr_mt_node_count(&s_node);
    for (int i = 0; i < total; i++) {
        const purr_mt_nodeinfo_t *n = purr_mt_node_at(&s_node, i);
        if (n == NULL || n->num == s_node.cfg.my_num) {
            continue;
        }
        char addr[12], label[24];
        node_name(addr, n->num);
        peer_label(label, sizeof(label), n, addr);
        msg->peers_set(addr, label);
    }
}

static void private_in(const purr_mt_event_t *e);

static void deliver_events(void)
{
    purr_mt_event_t e;
    while (purr_mt_node_event(&s_node, &e)) {
        if (e.kind == PURR_MT_EV_PRIVATE) {
            private_in(&e);
        } else if (e.kind == PURR_MT_EV_TRACE) {
            s_trace = s_node.trace;
            s_trace_node = e.from;
            s_trace_new = 1;                                            /* the screen is brought up to date by the loop */
        } else if (msg == NULL) {
            continue;                                                   /* no Messages on this device: texts and acknowledgements have nowhere to go */
        } else if (e.kind == PURR_MT_EV_TEXT) {
            char peer[40], pname[24], text[PURR_MSGCC_TEXT];
            if (e.to == PURR_MT_BROADCAST) {
                copy(peer, sizeof(peer), "#");
                copy(peer + 1, sizeof(peer) - 1, s_node.cfg.channels[e.channel].name);
                copy(pname, sizeof(pname), s_node.cfg.channels[e.channel].name);
                char w[24];
                who(w, sizeof(w), e.from);
                size_t k = 0;
                for (; w[k] != '\0' && k < 20; k++) {
                    text[k] = w[k];
                }
                text[k++] = ':';
                text[k++] = ' ';
                size_t j = 0;
                for (; e.text[j] != '\0' && k + 1 < sizeof(text); j++) {
                    text[k++] = e.text[j];
                }
                text[k] = '\0';
            } else {
                node_name(peer, e.from);
                const purr_mt_nodeinfo_t *n = purr_mt_node_find(&s_node, e.from);
                if (n != NULL) {
                    peer_label(pname, sizeof(pname), n, peer);
                } else {
                    copy(pname, sizeof(pname), peer);
                }
                copy(text, sizeof(text), e.text);
                unread_add(e.from, e.text);
            }
            msg->incoming(peer, pname, text, NULL);
        } else if (e.kind == PURR_MT_EV_DELIVERED) {
            uint32_t m = msg_of(e.id);
            if (m != 0) {
                msg->delivery(m, PURR_MSGCC_DELIVERED);
            }
        } else if (e.kind == PURR_MT_EV_FAILED) {
            uint32_t m = msg_of(e.id);
            if (m != 0) {
                msg->delivery(m, PURR_MSGCC_FAILED);
            }
        }
    }
}


/* ---------------------------------------------------------------- the app's own screens */

enum { P_HOME, P_NODES, P_CHANNELS, P_SHARE, P_JOIN, P_SETTINGS, P_NAME, P_NODE, P_ADMIN };
static uint32_t s_node_sel;                         /* the node on the node page */
static int s_page;
static int s_sel;                                   /* the channel on the share page */
static int s_h_btn[8];                              /* handles of this page's buttons, in order */
static int s_h_in;                                  /* the page's text field */
static int s_h_row[PURR_MT_MAX_NODES];
static uint32_t s_row_node[PURR_MT_MAX_NODES];
static int s_rows;
static int settings_row[10];

static void utoa_(char *dst, uint32_t v)
{
    char tmp[12];
    int n = 0;
    do {
        tmp[n++] = (char)('0' + v % 10);
        v /= 10;
    } while (v != 0 && n < 11);
    for (int i = 0; i < n; i++) {
        dst[i] = tmp[n - 1 - i];
    }
    dst[n] = '\0';
}

static void cat(char *dst, size_t cap, const char *src)
{
    size_t n = strlen(dst);
    copy(dst + n, cap - n, src);
}

static void cat_num(char *dst, size_t cap, uint32_t v)
{
    char t[12];
    utoa_(t, v);
    cat(dst, cap, t);
}

static void ago(char *dst, size_t cap, uint32_t ms)
{
    dst[0] = '\0';
    uint32_t s = ms / 1000u;
    if (s < 5) {
        cat(dst, cap, "now");
    } else if (s < 120) {
        cat_num(dst, cap, s);
        cat(dst, cap, " s ago");
    } else if (s < 7200) {
        cat_num(dst, cap, s / 60u);
        cat(dst, cap, " min ago");
    } else {
        cat_num(dst, cap, s / 3600u);
        cat(dst, cap, " h ago");
    }
}


static void restart_service(void)                                       /* after a setting changed: the node is built again and the radio asked for with the new modem settings */
{
    save_config();
    start_node();
    publish_channels();
    publish_peers();
    s_lease_not_before = 0;
    try_lease();
}

static void show_home(void);
static void show_nodes(void);
static void show_channels(void);
static void show_share(int ch);
static void show_join(void);
static void show_settings(void);
static void show_name(void);
static void show_node(uint32_t num);
static void show_admin(uint32_t num);

static void page_begin(int page, const char *title, int app_handles_back)
{
    s_page = page;
    ui->clear();
    ui->win_back(app_handles_back);
    ui->win_title(title);
    ui->win_action(PURR_UI_ACT_NONE);
    memset(s_h_btn, 0, sizeof(s_h_btn));
    s_h_in = 0;
    s_rows = 0;
}

static void short_age(char *dst, size_t cap, uint32_t ms)              /* "2 min", "1 h": the age at the end of a row */
{
    uint32_t s = ms / 1000u;
    dst[0] = '\0';
    if (s < 60u) {
        cat(dst, cap, "now");
    } else if (s < 3600u) {
        cat_num(dst, cap, s / 60u);
        cat(dst, cap, " min");
    } else if (s < 172800u) {
        cat_num(dst, cap, s / 3600u);
        cat(dst, cap, " h");
    } else {
        cat_num(dst, cap, s / 86400u);
        cat(dst, cap, " d");
    }
}

static void cat_snr(char *dst, size_t cap, int snr)                     /* "-3 dB" */
{
    if (snr < 0) {
        cat(dst, cap, "-");
        snr = -snr;
    }
    cat_num(dst, cap, (uint32_t)snr);
    cat(dst, cap, " dB");
}

static void cat_hops(char *dst, size_t cap, uint32_t hops)
{
    if (hops == 0) {
        cat(dst, cap, "direct");
        return;
    }
    cat_num(dst, cap, hops);
    cat(dst, cap, hops == 1 ? " hop" : " hops");
}

static const char *node_title(const purr_mt_nodeinfo_t *nd, const char *id)
{
    return nd->long_name[0] != '\0' ? nd->long_name : (nd->short_name[0] != '\0' ? nd->short_name : id);
}

/* The last direct message from a node that its page has not been opened since: shown under its name on the home page, the row tinted. */
#define UNREAD_MAX 6
static struct { uint32_t num; char text[48]; } s_unread[UNREAD_MAX];
static int s_unread_next, s_home_stale;

static const char *unread_of(uint32_t num)
{
    for (int i = 0; i < UNREAD_MAX; i++) {
        if (num != 0 && s_unread[i].num == num) {
            return s_unread[i].text;
        }
    }
    return NULL;
}

static void unread_clear(uint32_t num)
{
    for (int i = 0; i < UNREAD_MAX; i++) {
        if (s_unread[i].num == num) {
            s_unread[i].num = 0;
        }
    }
}

static void unread_add(uint32_t num, const char *text)
{
    unread_clear(num);
    int k = s_unread_next;
    s_unread_next = (s_unread_next + 1) % UNREAD_MAX;
    s_unread[k].num = num;
    copy(s_unread[k].text, sizeof(s_unread[k].text), text);
    s_home_stale = 1;
}

/* The nodes other than this one, newest heard first: their indexes in `order`. */
static int nodes_by_age(int *order)
{
    int n = 0, total = purr_mt_node_count(&s_node);
    for (int i = 0; i < total && n < PURR_MT_MAX_NODES; i++) {
        const purr_mt_nodeinfo_t *nd = purr_mt_node_at(&s_node, i);
        if (nd == NULL || nd->num == s_node.cfg.my_num) {
            continue;
        }
        int k = n++;
        while (k > 0 && purr_mt_node_at(&s_node, order[k - 1])->last_heard_ms < nd->last_heard_ms) {
            order[k] = order[k - 1];
            k--;
        }
        order[k] = i;
    }
    return n;
}

static void fmt_away(char *dst, size_t cap, int32_t lat_e7, int32_t lon_e7);

/* One node as a row: its initial, the name, where it is (or the message waiting), how long ago it was heard and how well. */
static void node_row(const purr_mt_nodeinfo_t *nd, uint32_t now, int fix, const char *message)
{
    char id[12], sub[64], when[12], tag[8];
    node_name(id, nd->num);
    if (message != NULL) {
        copy(sub, sizeof(sub), message);
    } else if (nd->long_name[0] == '\0' && nd->short_name[0] == '\0') {
        copy(sub, sizeof(sub), "heard, no name yet");
    } else if (!nd->has_pos) {
        copy(sub, sizeof(sub), "position not shared");
    } else {
        if (fix) {
            fmt_away(sub, sizeof(sub), nd->lat_e7, nd->lon_e7);
        } else {
            copy(sub, sizeof(sub), "position known");
        }
        cat(sub, sizeof(sub), ", ");
        if (nd->hops_away == 0 && nd->has_dev && nd->battery <= 100) {
            cat(sub, sizeof(sub), "battery ");
            cat_num(sub, sizeof(sub), nd->battery);
            cat(sub, sizeof(sub), "%");
        } else {
            cat_hops(sub, sizeof(sub), nd->hops_away);
        }
    }
    when[0] = tag[0] = '\0';
    if (nd->last_heard_ms != 0) {
        short_age(when, sizeof(when), now - nd->last_heard_ms);
        cat_snr(tag, sizeof(tag), nd->snr);
    }
    if (s_rows < PURR_MT_MAX_NODES) {
        s_h_row[s_rows] = ui->conv_row(node_title(nd, id), sub, when, tag, message != NULL ? PURR_UI_CONV_UNREAD : 0);
        s_row_node[s_rows++] = nd->num;
    }
}

#define HOME_ROWS 8

static void show_home(void)
{
    page_begin(P_HOME, "Meshtastic", 1);                              /* Back here steps to the start screen and leaves the service running */
    s_home_stale = 0;
    ui->label(s_cfg.long_name, PURR_UI_ROLE_TITLE);
    char line[96];
    if (s_leased) {
        purr_cc_radio_cfg_t r;
        radio_cfg(&r);
        copy(line, sizeof(line), "On air, ");
        cat(line, sizeof(line), s_cfg.region);
        cat(line, sizeof(line), " ");
        cat(line, sizeof(line), s_cfg.preset);
        cat(line, sizeof(line), " ");
        cat_num(line, sizeof(line), r.freq_hz / 1000000u);
        cat(line, sizeof(line), ".");
        char frac[12];
        utoa_(frac, (r.freq_hz / 1000u) % 1000u + 1000u);
        cat(line, sizeof(line), frac + 1);
        cat(line, sizeof(line), s_tx_on ? ", sending" : ", listening only");
        ui->label(line, PURR_UI_ROLE_DIM);
    } else {
        ui->label("Waiting for the radio", PURR_UI_ROLE_DIM);
        ui->label("Another app may have it, or the radio driver is not loaded.", PURR_UI_ROLE_DIM);
    }
    int g = ui->grid(4, 32);
    s_h_btn[0] = ui->grid_button(g, "Nodes");
    s_h_btn[1] = ui->grid_button(g, "Channels");
    s_h_btn[2] = ui->grid_button(g, "Join");
    s_h_btn[3] = ui->grid_button(g, "Settings");
    ui->label("Heard lately", PURR_UI_ROLE_ACCENT);
    int order[PURR_MT_MAX_NODES], n = nodes_by_age(order), fix = own_fix();
    uint32_t now = now_ms();
    if (n == 0) {
        ui->label("No other node heard yet.", PURR_UI_ROLE_DIM);
    }
    for (int i = 0; i < n && i < HOME_ROWS; i++) {
        const purr_mt_nodeinfo_t *nd = purr_mt_node_at(&s_node, order[i]);
        node_row(nd, now, fix, unread_of(nd->num));
    }
    s_h_btn[4] = ui->button("Stop Meshtastic");                      /* the only way to switch the service off */
}

/* How far and which way a position is from this device's: "350 m north", "1.2 km southwest". Flat-earth arithmetic, good enough on a mesh's distances. */
static void fmt_away(char *dst, size_t cap, int32_t lat_e7, int32_t lon_e7)
{
    int64_t dlon = (int64_t)lon_e7 - s_fix.lon_e7;
    if (dlon > 1800000000) {
        dlon -= 3600000000LL;
    } else if (dlon < -1800000000) {
        dlon += 3600000000LL;
    }
    float mid = ((float)lat_e7 + (float)s_fix.lat_e7) * 0.5f * 1e-7f * 0.01745329f;
    float m2 = mid * mid;
    float cos_mid = 1.0f - m2 / 2.0f * (1.0f - m2 / 12.0f * (1.0f - m2 / 30.0f * (1.0f - m2 / 56.0f)));
    float north = (float)(lat_e7 - s_fix.lat_e7) * 0.011132f, east = (float)dlon * 0.011132f * cos_mid;          /* metres */
    float kn = north / 1000.0f, ke = east / 1000.0f, sq = kn * kn + ke * ke, km = sq > 1.0f ? sq : 1.0f;
    for (int i = 0; i < 32; i++) {
        km = 0.5f * (km + sq / km);
    }
    uint32_t metres = (uint32_t)(km * 1000.0f + 0.5f);
    dst[0] = '\0';
    if (metres < 1000u) {
        cat_num(dst, cap, (metres + 5u) / 10u * 10u);
        cat(dst, cap, " m");
    } else if (metres < 10000u) {
        uint32_t tenths = (metres + 50u) / 100u;
        cat_num(dst, cap, tenths / 10u);
        cat(dst, cap, ".");
        cat_num(dst, cap, tenths % 10u);
        cat(dst, cap, " km");
    } else {
        cat_num(dst, cap, (metres + 500u) / 1000u);
        cat(dst, cap, " km");
    }
    float an = north < 0 ? -north : north, ae = east < 0 ? -east : east;
    cat(dst, cap, " ");
    if (an * 2.414f >= ae) {                                            /* within 22.5 degrees of an axis: that axis alone */
        cat(dst, cap, north >= 0 ? "north" : "south");
    }
    if (ae * 2.414f >= an) {
        cat(dst, cap, east >= 0 ? "east" : "west");
    }
}

/* "you > ab12 6 dB > cd34": who passed it on, and how well each of them (and the far end) heard it. */
static void fmt_route(char *dst, size_t cap, const char *from, const uint32_t *hops, int n, const int8_t *snr, int nsnr, const char *to)
{
    copy(dst, cap, from);
    for (int i = 0; i <= n; i++) {
        char name[24];
        if (i < n) {
            who(name, sizeof(name), hops[i]);
        } else {
            copy(name, sizeof(name), to);
        }
        cat(dst, cap, " > ");
        cat(dst, cap, name);
        if (i < nsnr && snr[i] != -128) {
            int db = snr[i] / 4;
            cat(dst, cap, db < 0 ? " -" : " ");
            cat_num(dst, cap, (uint32_t)(db < 0 ? -db : db));
            cat(dst, cap, " dB");
        }
    }
}

static void show_nodes(void)
{
    int order[PURR_MT_MAX_NODES], n = nodes_by_age(order), fix = own_fix();
    char title[24];
    copy(title, sizeof(title), "Nodes  ");
    cat_num(title, sizeof(title), (uint32_t)n);
    page_begin(P_NODES, title, 1);
    uint32_t now = now_ms();
    if (n == 0) {
        ui->label("No other node heard yet.", PURR_UI_ROLE_TITLE);
        ui->label("Nodes show up here as they announce themselves, a few minutes after the radio starts.", PURR_UI_ROLE_DIM);
    }
    for (int i = 0; i < n; i++) {
        node_row(purr_mt_node_at(&s_node, order[i]), now, fix, NULL);
    }
}

static void fmt_deg(char *dst, size_t cap, int32_t e7)                 /* degrees with five decimals, from tenths of millionths */
{
    dst[0] = '\0';
    int64_t v = e7;
    if (v < 0) {
        cat(dst, cap, "-");
        v = -v;
    }
    cat_num(dst, cap, (uint32_t)(v / 10000000));
    cat(dst, cap, ".");
    char f[12];
    utoa_(f, (uint32_t)((v % 10000000) / 100) + 100000u);
    cat(dst, cap, f + 1);
}

/* The model a node says it is (the protocol's HardwareModel numbers, mesh.proto): the common ones by name. */
static const char *hw_name(uint32_t m)
{
    switch (m) {
    case 1: return "T-LoRa V2";
    case 4: return "T-Beam";
    case 5: return "Heltec V2";
    case 7: return "T-Echo";
    case 9: return "RAK4631";
    case 12: return "T-Beam S3";
    case 16: return "T3-S3";
    case 25: return "Station G1";
    case 31: return "Station G2";
    case 43: return "Heltec V3";
    case 44: return "Heltec WSL V3";
    case 48: return "Wireless Tracker";
    case 49: return "Wireless Paper";
    case 50: return "T-Deck";
    case 51: return "T-Watch S3";
    case 110: return "Heltec V4";
    default: return NULL;
    }
}

static void cat_uptime(char *dst, size_t cap, uint32_t s)
{
    cat(dst, cap, "up ");
    if (s >= 172800u) {
        cat_num(dst, cap, s / 86400u);
        cat(dst, cap, " days");
    } else if (s >= 3600u) {
        cat_num(dst, cap, s / 3600u);
        cat(dst, cap, " h");
    } else {
        cat_num(dst, cap, s / 60u);
        cat(dst, cap, " min");
    }
}

static void show_node(uint32_t num)
{
    s_node_sel = num;
    unread_clear(num);
    const purr_mt_nodeinfo_t *nd = purr_mt_node_find(&s_node, num);
    char id[12], line[96];
    node_name(id, num);
    page_begin(P_NODE, nd != NULL ? node_title(nd, id) : id, 1);
    if (nd != NULL) {
        copy(line, sizeof(line), node_title(nd, id));
        if (nd->long_name[0] != '\0' && nd->short_name[0] != '\0') {
            cat(line, sizeof(line), "  (");
            cat(line, sizeof(line), nd->short_name);
            cat(line, sizeof(line), ")");
        }
        ui->label(line, PURR_UI_ROLE_TITLE);
        copy(line, sizeof(line), id);
        if (hw_name(nd->hw_model) != NULL) {
            cat(line, sizeof(line), ", ");
            cat(line, sizeof(line), hw_name(nd->hw_model));
        }
        cat(line, sizeof(line), nd->has_key ? ", key known" : ", no key yet");
        ui->label(line, PURR_UI_ROLE_DIM);
    } else {
        ui->label(id, PURR_UI_ROLE_TITLE);
    }
    int g = ui->grid(3, 36);
    s_h_btn[0] = ui->grid_button(g, "Message");
    s_h_btn[3] = ui->grid_button(g, "Trace");
    s_h_btn[5] = ui->grid_button(g, "Position");
    if (nd != NULL) {
        char a[24];
        copy(line, sizeof(line), "Heard ");
        if (nd->last_heard_ms != 0) {
            ago(a, sizeof(a), now_ms() - nd->last_heard_ms);
            cat(line, sizeof(line), a);
            cat(line, sizeof(line), ", SNR ");
            cat_snr(line, sizeof(line), nd->snr);
            cat(line, sizeof(line), ", ");
            cat_hops(line, sizeof(line), nd->hops_away);
        } else {
            cat(line, sizeof(line), "before this start");
        }
        ui->label(line, PURR_UI_ROLE_TEXT);
        if (nd->has_pos && own_fix()) {
            fmt_away(line, sizeof(line), nd->lat_e7, nd->lon_e7);
            cat(line, sizeof(line), " of you");
        } else if (nd->has_pos) {
            char la[20], lo[20];
            fmt_deg(la, sizeof(la), nd->lat_e7);
            fmt_deg(lo, sizeof(lo), nd->lon_e7);
            copy(line, sizeof(line), "At ");
            cat(line, sizeof(line), la);
            cat(line, sizeof(line), ", ");
            cat(line, sizeof(line), lo);
        } else {
            copy(line, sizeof(line), "Position not shared");
        }
        ui->label(line, PURR_UI_ROLE_TEXT);
        if (nd->has_dev) {
            line[0] = '\0';
            if (nd->battery <= 100) {
                cat(line, sizeof(line), "Battery ");
                cat_num(line, sizeof(line), nd->battery);
                cat(line, sizeof(line), "%, ");
            } else if (nd->battery == 101) {
                cat(line, sizeof(line), "On external power, ");
            }
            cat_uptime(line, sizeof(line), nd->uptime_s);
            ui->label(line, PURR_UI_ROLE_DIM);
        }
    }
    if (s_trace_node == num && num != 0) {
        char them[24], route[200];
        who(them, sizeof(them), num);
        fmt_route(route, sizeof(route), "you", s_trace.route, s_trace.n, s_trace.snr, s_trace.nsnr, them);
        ui->label("Route there:", PURR_UI_ROLE_DIM);
        ui->label(route, PURR_UI_ROLE_TEXT);
        fmt_route(route, sizeof(route), them, s_trace.back, s_trace.nback, s_trace.snr_back, s_trace.nsnr_back, "you");
        ui->label("And back:", PURR_UI_ROLE_DIM);
        ui->label(route, PURR_UI_ROLE_TEXT);
    }
    ui->spacer(30);                                                   /* what is used less sits below the first screenful */
    if (nd != NULL && nd->has_dev) {
        copy(line, sizeof(line), "Air busy ");
        cat_num(line, sizeof(line), nd->chan_util_x10 / 10u);
        cat(line, sizeof(line), "%");
        ui->label(line, PURR_UI_ROLE_DIM);
    }
    if (nd != NULL && nd->has_env) {
        int t10 = nd->temp_x10;
        copy(line, sizeof(line), t10 < 0 ? "-" : "");
        t10 = t10 < 0 ? -t10 : t10;
        cat_num(line, sizeof(line), (uint32_t)(t10 / 10));
        cat(line, sizeof(line), ".");
        cat_num(line, sizeof(line), (uint32_t)(t10 % 10));
        cat(line, sizeof(line), " °C, humidity ");
        cat_num(line, sizeof(line), nd->humidity);
        cat(line, sizeof(line), "%");
        ui->label(line, PURR_UI_ROLE_DIM);
    }
    int in = con_tab != NULL ? (int)con_tab->find("meshtastic", id) : 0;
    s_h_btn[1] = ui->button(in > 0 ? "In your contacts" : "Save to contacts");
    s_h_btn[2] = ui->button("Administer");
}

static void show_channels(void)
{
    page_begin(P_CHANNELS, "Channels", 1);
    for (int i = 0; i < PURR_MT_MAX_CHANNELS; i++) {
        if (s_cfg.ch[i].role == 0) {
            continue;
        }
        char sub[48];
        copy(sub, sizeof(sub), s_cfg.ch[i].role == 1 ? "primary" : "secondary");
        cat(sub, sizeof(sub), s_cfg.ch[i].keylen == 0 ? ", not encrypted" : ", encrypted");
        s_h_row[i] = ui->row(s_cfg.ch[i].name, sub);
    }
    s_rows = PURR_MT_MAX_CHANNELS;
    ui->spacer(6);
    s_h_btn[0] = ui->button("Join a group");
}

static void show_share(int ch)
{
    s_sel = ch;
    page_begin(P_SHARE, s_cfg.ch[ch].name, 1);
    purr_mt_url_t u;
    memset(&u, 0, sizeof(u));
    copy(u.ch[0].name, sizeof(u.ch[0].name), s_cfg.ch[ch].name);
    memcpy(u.ch[0].psk, s_cfg.ch[ch].key, (size_t)s_cfg.ch[ch].keylen);
    u.ch[0].psk_len = s_cfg.ch[ch].keylen;
    u.count = 1;
    copy(u.region, sizeof(u.region), s_cfg.region);
    copy(u.preset, sizeof(u.preset), s_cfg.preset);
    char link[300];
    ui->label(s_cfg.ch[ch].role == 1 ? "The primary channel." : "A secondary channel.", PURR_UI_ROLE_TITLE);
    if (purr_mt_url_make(&u, link, sizeof(link)) > 0) {
        ui->label("Anyone with this link can read and write on the channel. Send it only to people you want in it.", PURR_UI_ROLE_DIM);
        ui->label(link, PURR_UI_ROLE_TEXT);
    }
    ui->spacer(6);
    if (s_cfg.ch[ch].role != 1) {
        s_h_btn[0] = ui->button("Leave this channel");
    }
}

static void show_join(void)
{
    page_begin(P_JOIN, "Join a group", 1);
    ui->label("Paste a Meshtastic channel link (https://meshtastic.org/e/#...).", PURR_UI_ROLE_DIM);
    s_h_in = ui->input_line(300, "https://meshtastic.org/e/#");
    s_h_btn[0] = ui->button("Join");
    ui->focus(s_h_in);
}

static const char *yes_no(int v) { return v ? "on" : "off"; }

static void show_settings(void)
{
    page_begin(P_SETTINGS, "Settings", 1);
    char t[48], sub[48];
    settings_row[0] = ui->row("Your name", s_cfg.long_name);
    copy(t, sizeof(t), "Region: ");
    cat(t, sizeof(t), s_cfg.region);
    settings_row[1] = ui->row(t, "tap for the next one");
    copy(t, sizeof(t), "Modem preset: ");
    cat(t, sizeof(t), s_cfg.preset);
    settings_row[2] = ui->row(t, "tap for the next one");
    copy(t, sizeof(t), "Hop limit: ");
    cat_num(t, sizeof(t), s_cfg.hop_limit);
    settings_row[3] = ui->row(t, "how far your messages travel");
    copy(t, sizeof(t), "Pass other nodes' messages on: ");
    cat(t, sizeof(t), yes_no(s_cfg.rebroadcast));
    settings_row[4] = ui->row(t, "turning it off makes the mesh weaker");
    copy(t, sizeof(t), "Sealed direct messages: ");
    cat(t, sizeof(t), yes_no(s_cfg.pkc_send));
    settings_row[5] = ui->row(t, "experimental; needs the other node's key");
    copy(t, sizeof(t), "Listen only: ");
    cat(t, sizeof(t), yes_no(!s_tx_on));
    settings_row[6] = ui->row(t, s_tx_on ? "messages and your node's name go out" : "nothing is sent; tap to join the mesh");
    copy(t, sizeof(t), "Distances from me: ");
    cat(t, sizeof(t), yes_no(s_share.distances));
    settings_row[7] = ui->row(t, loc != NULL ? "uses the GPS; nothing about it is sent" : "this system cannot read the GPS");
    copy(t, sizeof(t), "Share position: ");
    cat(t, sizeof(t), s_share.position == SHARE_POS_OFF ? "off" : s_share.position == SHARE_POS_COARSE ? "about 700 m" : "exact");
    settings_row[8] = ui->row(t, "anyone on your first channel can read it");
    copy(t, sizeof(t), "Share battery: ");
    cat(t, sizeof(t), yes_no(s_share.battery));
    settings_row[9] = ui->row(t, "with uptime and how busy the air is");
    (void)sub;
}

/* A sharing setting changed: kept, and the GPS permission asked now, from the screen in front, not later in the background. */
static void share_changed(void)
{
    save_share();
    s_pos_due = s_tele_due = now_ms() + SHARE_SOON_MS;
    s_fix_asked = 0;
    s_fix_ms = 0;
    if (wants_gps()) {
        purr_cc_fix_t f;
        (void)loc->get(&f);
    }
    show_settings();
}

static void show_name(void)
{
    page_begin(P_NAME, "Your name", 1);
    ui->label("The name other nodes show for you.", PURR_UI_ROLE_DIM);
    s_h_in = ui->input_line(36, "name");
    ui->set_text(s_h_in, s_cfg.long_name);
    s_h_btn[0] = ui->button("Save");
}

static void click(int h)
{
    switch (s_page) {
    case P_HOME:
        if (h == s_h_btn[0]) show_nodes();
        else if (h == s_h_btn[1]) show_channels();
        else if (h == s_h_btn[2]) show_join();
        else if (h == s_h_btn[3]) show_settings();
        else if (h == s_h_btn[4] && app != NULL) app->close_self();      /* the only way to switch the service off */
        else {
            for (int i = 0; i < s_rows; i++) {
                if (h == s_h_row[i]) {
                    show_node(s_row_node[i]);
                    break;
                }
            }
        }
        break;
    case P_NODES:
        for (int i = 0; i < s_rows; i++) {
            if (h == s_h_row[i]) {
                show_node(s_row_node[i]);
                break;
            }
        }
        break;
    case P_NODE:
        if (h == s_h_btn[0]) {
            char peer[12];
            node_name(peer, s_node_sel);
            const purr_mt_nodeinfo_t *nd = purr_mt_node_find(&s_node, s_node_sel);
            char label[24];
            if (nd != NULL) {
                peer_label(label, sizeof(label), nd, peer);
            } else {
                copy(label, sizeof(label), peer);
            }
            int tid = msg == NULL ? 0 : msg->thread_for("meshtastic", peer, label);
            if (tid > 0) {
                msg->open_thread((uint32_t)tid);
            }
        } else if (h == s_h_btn[2]) {
            show_admin(s_node_sel);
        } else if (h == s_h_btn[5]) {
            if (!s_tx_on) {
                ui->status("Listen only is on: nothing can be sent", 1);
            } else if (purr_mt_node_ask_position(&s_node, now_ms(), s_node_sel, -1) != 0) {
                ui->status("Asked for its position", 0);
            } else {
                ui->status("Could not ask", 1);
            }
        } else if (h == s_h_btn[3]) {
            if (!s_tx_on) {
                ui->status("Listen only is on: nothing can be sent", 1);
            } else if (purr_mt_node_trace(&s_node, now_ms(), s_node_sel, -1) != 0) {
                ui->status("Asked for the route", 0);
            } else {
                ui->status("Could not ask", 1);
            }
        } else if (h == s_h_btn[1] && con_tab != NULL) {
            char peer[12];
            node_name(peer, s_node_sel);
            if (con_tab->find("meshtastic", peer) != 0) {
                ui->status("Already in your contacts", 0);
                break;
            }
            const purr_mt_nodeinfo_t *nd = purr_mt_node_find(&s_node, s_node_sel);
            int id = con_tab->add(nd != NULL && nd->long_name[0] != '\0' ? nd->long_name : peer);
            if (id > 0 && con_tab->set_addr((uint32_t)id, "meshtastic", peer) == 0) {
                ui->status("Saved to contacts", 0);
                show_node(s_node_sel);
            } else {
                ui->status("Could not save (allow contacts when asked)", 1);
            }
        }
        break;
    case P_CHANNELS:
        if (h == s_h_btn[0]) {
            show_join();
            break;
        }
        for (int i = 0; i < PURR_MT_MAX_CHANNELS; i++) {
            if (s_cfg.ch[i].role != 0 && h == s_h_row[i]) {
                show_share(i);
                break;
            }
        }
        break;
    case P_SHARE:
        if (h == s_h_btn[0] && s_cfg.ch[s_sel].role == 2) {                    /* leave: the channel is dropped, the primary stays */
            memset(&s_cfg.ch[s_sel], 0, sizeof(s_cfg.ch[s_sel]));
            restart_service();
            show_channels();
        }
        break;
    case P_JOIN:
        if (h == s_h_btn[0]) {
            char url[320];
            ui->get_text(s_h_in, url, sizeof(url));
            int c = apply_url(url);
            if (c >= 0) {
                restart_service();
                ui->status("Joined", 0);
                show_channels();
            } else {
                ui->status("That is not a Meshtastic link", 1);
            }
        }
        break;
    case P_SETTINGS:
        if (h == settings_row[0]) {
            show_name();
        } else if (h == settings_row[1]) {
            int n = purr_mt_region_count(), cur = 0;
            for (int i = 0; i < n; i++) {
                if (streq(purr_mt_region(i)->name, s_cfg.region)) {
                    cur = i;
                }
            }
            copy(s_cfg.region, sizeof(s_cfg.region), purr_mt_region((cur + 1) % n)->name);
            restart_service();
            show_settings();
        } else if (h == settings_row[2]) {
            int n = purr_mt_preset_count(), cur = 0;
            for (int i = 0; i < n; i++) {
                if (streq(purr_mt_preset(i)->name, s_cfg.preset)) {
                    cur = i;
                }
            }
            copy(s_cfg.preset, sizeof(s_cfg.preset), purr_mt_preset((cur + 1) % n)->name);
            restart_service();
            show_settings();
        } else if (h == settings_row[3]) {
            s_cfg.hop_limit = (uint8_t)(s_cfg.hop_limit >= 7 ? 1 : s_cfg.hop_limit + 1);
            restart_service();
            show_settings();
        } else if (h == settings_row[4]) {
            s_cfg.rebroadcast = (uint8_t)!s_cfg.rebroadcast;
            restart_service();
            show_settings();
        } else if (h == settings_row[5]) {
            s_cfg.pkc_send = (uint8_t)!s_cfg.pkc_send;
            restart_service();
            show_settings();
        } else if (h == settings_row[6]) {
            s_tx_on = (uint8_t)!s_tx_on;
            save_tx();
            show_settings();
        } else if (h == settings_row[7]) {
            s_share.distances = (uint8_t)!s_share.distances;
            share_changed();
        } else if (h == settings_row[8]) {
            s_share.position = (uint8_t)((s_share.position + 1u) % 3u);
            share_changed();
        } else if (h == settings_row[9]) {
            s_share.battery = (uint8_t)!s_share.battery;
            share_changed();
        }
        break;
    case P_ADMIN:
        if (h == s_h_btn[0]) {
            admin_send();
        }
        break;
    case P_NAME:
        if (h == s_h_btn[0]) {
            char nm[40];
            ui->get_text(s_h_in, nm, sizeof(nm));
            if (nm[0] != '\0') {
                copy(s_cfg.long_name, sizeof(s_cfg.long_name), nm);
                char sh[5];
                copy(sh, sizeof(sh), nm);
                copy(s_cfg.short_name, sizeof(s_cfg.short_name), sh);
                restart_service();
                show_settings();
            }
        }
        break;
    default:
        break;
    }
}

static void go_back(void)
{
    switch (s_page) {
    case P_NAME: show_settings(); break;
    case P_SHARE: show_channels(); break;
    case P_NODE: show_nodes(); break;
    case P_ADMIN: show_node(s_admin_target); break;
    case P_JOIN: show_channels(); break;
    case P_HOME:
        if (app != NULL && app->version >= 2 && app->go_home != NULL) {
            app->go_home();
        } else if (app != NULL) {
            app->close_self();
        }
        break;
    default: show_home(); break;
    }
}


/* ---------------------------------------------------------------- administering a node over the mesh (plan9.md, "The Heltec V3 as a PURR OS node") */

/* The node side: the keys of its administrators (and the last counter of each), a fixed set of commands, and the answer sent back in pieces. A request is believed only if it arrives on a
 * secondary channel (never on the public one), is signed by an enrolled key, carries a counter that only goes up, and names this node. */
static purr_mta_node_t s_adm;
static uint8_t s_aid_priv[32], s_aid_pub[64];                           /* this device's own administrator key: made when it is first needed */
static int s_aid_ok;
static uint32_t s_aid_counter;
static int s_h_ans;                                                     /* the label that shows the answer */
static purr_mta_answer_t s_rx_ans;
static int s_rx_waiting;
static uint32_t s_rx_since_ms;
static uint16_t s_tx_seq;

static struct {
    int active;
    uint16_t seq;
    uint32_t to;
    int channel, parts, next;
    uint32_t last_ms;
    size_t len;
    char text[PURR_MTA_RESP_PARTS * PURR_MTA_RESP_DATA + 1];
} s_ans;

static int hexval(char c) { return c >= '0' && c <= '9' ? c - '0' : (c >= 'a' && c <= 'f' ? c - 'a' + 10 : (c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1)); }

static void admin_save(void)
{
    if (stg == NULL) {
        return;
    }
    int h = stg->open("admin.bin", PURR_CC_O_WRITE | PURR_CC_O_CREATE | PURR_CC_O_TRUNC);
    if (h >= 0) {
        uint32_t magic = 0x4D544131u;                                   /* "MTA1" */
        stg->write(h, &magic, sizeof(magic));
        stg->write(h, &s_adm, sizeof(s_adm));
        stg->close(h);
    }
    if (s_aid_ok) {
        h = stg->open("adminid.bin", PURR_CC_O_WRITE | PURR_CC_O_CREATE | PURR_CC_O_TRUNC);
        if (h >= 0) {
            stg->write(h, &s_aid_counter, sizeof(s_aid_counter));
            stg->write(h, s_aid_priv, sizeof(s_aid_priv));
            stg->write(h, s_aid_pub, sizeof(s_aid_pub));
            stg->close(h);
        }
    }
}

/* This device's administrator key (made once, kept), so it can command nodes that were given its public key. */
static void admin_identity(void)
{
    if (s_aid_ok) {
        return;
    }
    if (stg != NULL) {
        int h = stg->open("adminid.bin", PURR_CC_O_READ);
        if (h >= 0) {
            uint32_t c = 0;
            if (stg->read(h, &c, sizeof(c)) == (int)sizeof(c) && stg->read(h, s_aid_priv, 32) == 32 && stg->read(h, s_aid_pub, 64) == 64) {
                s_aid_counter = c;
                s_aid_ok = 1;
            }
            stg->close(h);
        }
    }
    if (!s_aid_ok && s_ecc.keypair(s_aid_pub, s_aid_priv)) {
        s_aid_ok = 1;
        admin_save();
    }
}

static void admin_load(void)
{
    purr_mta_node_init(&s_adm);
    if (stg == NULL) {
        return;
    }
    int h = stg->open("admin.bin", PURR_CC_O_READ);
    if (h >= 0) {
        uint32_t magic = 0;
        purr_mta_node_t tmp;
        if (stg->read(h, &magic, sizeof(magic)) == (int)sizeof(magic) && magic == 0x4D544131u && stg->read(h, &tmp, sizeof(tmp)) == (int)sizeof(tmp)) {
            s_adm = tmp;
        }
        stg->close(h);
    }
    h = stg->open("admin.pub", PURR_CC_O_READ);                         /* a public key left in the folder (128 hex characters) is enrolled: how a node with no screen is given its administrator */
    if (h >= 0) {
        char hex[140];
        int n = stg->read(h, hex, sizeof(hex) - 1);
        stg->close(h);
        uint8_t pub[64];
        int ok = n >= 128;
        for (int i = 0; ok && i < 64; i++) {
            int a = hexval(hex[2 * i]), b = hexval(hex[2 * i + 1]);
            ok = a >= 0 && b >= 0;
            pub[i] = (uint8_t)((a << 4) | (b & 15));
        }
        if (ok && purr_mta_add_admin(&s_adm, pub) == 0) {
            admin_save();
            say("meshtastic: an administrator key was enrolled from admin.pub\n");
        }
    }
}

static void print_admin_key(void)                                       /* the public key, on the console, so it can be given to a node */
{
    char line[160];
    static const char hx[] = "0123456789abcdef";
    copy(line, sizeof(line), "meshtastic: this device's administrator key ");
    size_t n = strlen(line);
    for (int i = 0; i < 64 && n + 3 < sizeof(line); i++) {
        line[n++] = hx[s_aid_pub[i] >> 4];
        line[n++] = hx[s_aid_pub[i] & 15];
    }
    line[n++] = '\n';
    line[n] = '\0';
    say(line);
}

/* ---- the commands (a fixed set; nothing else can be run) */

static int cmd_status(void *ctx, int argc, char **argv, char *out, size_t cap)
{
    (void)ctx; (void)argc; (void)argv;
    copy(out, cap, "up ");
    cat_num(out, cap, sc->uptime_ms() / 1000u);
    cat(out, cap, " s, heard ");
    cat_num(out, cap, s_n_rx);
    cat(out, cap, ", sent ");
    cat_num(out, cap, s_n_tx);
    cat(out, cap, ", nodes ");
    cat_num(out, cap, (uint32_t)purr_mt_node_count(&s_node));
    cat(out, cap, s_leased ? ", radio held, " : ", radio NOT held, ");
    cat(out, cap, s_cfg.region);
    cat(out, cap, " ");
    cat(out, cap, s_cfg.preset);
    return 0;
}

static int cmd_nodes(void *ctx, int argc, char **argv, char *out, size_t cap)
{
    (void)ctx; (void)argc; (void)argv;
    out[0] = '\0';
    int total = purr_mt_node_count(&s_node);
    for (int i = 0; i < total && strlen(out) + 40 < cap && i < 25; i++) {
        const purr_mt_nodeinfo_t *n = purr_mt_node_at(&s_node, i);
        char id[12];
        node_name(id, n->num);
        if (out[0] != '\0') {
            cat(out, cap, "\n");
        }
        cat(out, cap, id);
        cat(out, cap, " ");
        cat(out, cap, n->short_name[0] != '\0' ? n->short_name : "-");
        cat(out, cap, n->hops_away == 0 ? " direct" : " relayed");
    }
    if (out[0] == '\0') {
        copy(out, cap, "none heard yet");
    }
    return 0;
}

static int cmd_channels(void *ctx, int argc, char **argv, char *out, size_t cap)
{
    (void)ctx; (void)argc; (void)argv;
    out[0] = '\0';
    for (int i = 0; i < PURR_MT_MAX_CHANNELS; i++) {
        if (s_cfg.ch[i].role != 0) {
            if (out[0] != '\0') {
                cat(out, cap, "\n");
            }
            cat(out, cap, s_cfg.ch[i].role == 1 ? "primary " : "secondary ");
            cat(out, cap, s_cfg.ch[i].name);                            /* names only: never a key */
        }
    }
    return 0;
}

static int cmd_radio(void *ctx, int argc, char **argv, char *out, size_t cap)
{
    (void)ctx;
    if (streq(argv[0], "get")) {
        purr_cc_radio_cfg_t r;
        radio_cfg(&r);
        copy(out, cap, s_cfg.region);
        cat(out, cap, " ");
        cat(out, cap, s_cfg.preset);
        cat(out, cap, ", ");
        cat_num(out, cap, r.freq_hz / 1000u);
        cat(out, cap, " kHz, hops ");
        cat_num(out, cap, s_cfg.hop_limit);
        cat(out, cap, s_cfg.rebroadcast ? ", passes messages on" : ", does not pass messages on");
        return 0;
    }
    if (argc == 2 && streq(argv[0], "region") && purr_mt_region_by_name(argv[1]) != NULL) {
        copy(s_cfg.region, sizeof(s_cfg.region), argv[1]);
        restart_service();
        copy(out, cap, "region ");
        cat(out, cap, argv[1]);
        return 0;
    }
    if (argc == 2 && streq(argv[0], "preset") && purr_mt_preset_by_name(argv[1]) != NULL) {
        copy(s_cfg.preset, sizeof(s_cfg.preset), argv[1]);
        restart_service();
        copy(out, cap, "preset ");
        cat(out, cap, argv[1]);
        return 0;
    }
    if (argc == 2 && streq(argv[0], "hops") && argv[1][0] >= '1' && argv[1][0] <= '7' && argv[1][1] == '\0') {
        s_cfg.hop_limit = (uint8_t)(argv[1][0] - '0');
        restart_service();
        copy(out, cap, "hops set");
        return 0;
    }
    if (argc == 2 && streq(argv[0], "relay") && (streq(argv[1], "on") || streq(argv[1], "off"))) {
        s_cfg.rebroadcast = streq(argv[1], "on");
        restart_service();
        copy(out, cap, s_cfg.rebroadcast ? "passing messages on" : "not passing messages on");
        return 0;
    }
    copy(out, cap, "radio get | region <name> | preset <name> | hops 1-7 | relay on|off");
    return -1;
}

static int cmd_admins(void *ctx, int argc, char **argv, char *out, size_t cap)
{
    (void)ctx; (void)argc; (void)argv;
    int n = 0;
    for (int i = 0; i < PURR_MTA_MAX_ADMINS; i++) {
        n += s_adm.admin[i].used;
    }
    copy(out, cap, "administrators: ");
    cat_num(out, cap, (uint32_t)n);
    return 0;
}

static const purr_mta_cmd_t k_cmds[] = {
    {"status", "how the node is doing", 0, 0, cmd_status},
    {"nodes", "the nodes it has heard", 0, 0, cmd_nodes},
    {"channels", "its channels (names only)", 0, 0, cmd_channels},
    {"radio", "radio get | region <n> | preset <n> | hops 1-7 | relay on|off", 1, 2, cmd_radio},
    {"admins", "how many administrators it has", 0, 0, cmd_admins},
};

static void private_in(const purr_mt_event_t *e)
{
    /* this device sent a command and is waiting for its answer */
    if (s_rx_waiting && e->from == s_admin_target) {
        int r = purr_mta_answer_push(&s_rx_ans, (const uint8_t *)e->text, e->len);
        if (r == 1) {
            s_rx_waiting = 0;
            if (ui != NULL && s_page == P_ADMIN && s_h_ans > 0) {
                ui->set_text(s_h_ans, s_rx_ans.text);
            }
        }
        return;
    }
    /* a command for this node: only on a secondary channel, never the public one */
    if (e->channel < 0 || e->channel >= PURR_MT_MAX_CHANNELS || s_cfg.ch[e->channel].role != 2 || e->to != s_node.cfg.my_num) {
        return;
    }
    char cmd[PURR_MTA_CMD_MAX + 1];
    uint16_t seq = 0;
    int r = purr_mta_check_request(&s_adm, &s_ecc, s_node.cfg.my_num, (const uint8_t *)e->text, e->len, cmd, sizeof(cmd), &seq);
    if (r < 0) {
        return;                                                         /* no answer to anything that does not check: nothing is learned from silence */
    }
    admin_save();                                                       /* the counter moved: kept, so a replay after a restart is still refused */
    s_ans.text[0] = '\0';
    purr_mta_dispatch(k_cmds, (int)(sizeof(k_cmds) / sizeof(k_cmds[0])), NULL, cmd, s_ans.text, sizeof(s_ans.text));
    s_ans.len = strlen(s_ans.text);
    s_ans.parts = purr_mta_answer_parts(s_ans.len);
    s_ans.seq = seq;
    s_ans.to = e->from;
    s_ans.channel = e->channel;
    s_ans.next = 0;
    s_ans.last_ms = 0;
    s_ans.active = 1;
}

static void admin_tick(uint32_t t)                                      /* one piece of the answer at a time: the radio is slow and the queue is short */
{
    if (!s_ans.active || t - s_ans.last_ms < 1800u) {
        return;
    }
    uint8_t piece[PURR_MTA_RESP_DATA + 8];
    int n = purr_mta_make_answer(s_ans.seq, s_ans.text, s_ans.len, s_ans.next, piece, sizeof(piece));
    if (n > 0) {
        purr_mt_node_send_data(&s_node, t, s_ans.to, s_ans.channel, PURR_MTA_PORT, piece, (size_t)n);
    }
    s_ans.last_ms = t;
    if (++s_ans.next >= s_ans.parts) {
        s_ans.active = 0;
    }
}

/* ---- the administrator side: the Admin page of a node */

static int first_secondary(void)
{
    for (int i = 0; i < PURR_MT_MAX_CHANNELS; i++) {
        if (s_cfg.ch[i].role == 2) {
            return i;
        }
    }
    return -1;
}

static void show_admin(uint32_t num)
{
    s_admin_target = num;
    page_begin(P_ADMIN, "Administer", 1);
    char id[12];
    node_name(id, num);
    ui->label(id, PURR_UI_ROLE_TITLE);
    ui->label(first_secondary() >= 0 ? "Sent on your private channel, signed with this device's key. Try: help" : "Join the private admin channel first (Channels > Join a group).", PURR_UI_ROLE_DIM);
    s_h_in = ui->input_line(PURR_MTA_CMD_MAX, "command");
    s_h_btn[0] = ui->button("Send");
    s_h_ans = ui->label("", PURR_UI_ROLE_TEXT);
    ui->focus(s_h_in);
}

static void admin_send(void)
{
    int ch = first_secondary();
    char cmd[PURR_MTA_CMD_MAX + 1];
    ui->get_text(s_h_in, cmd, sizeof(cmd));
    if (ch < 0 || cmd[0] == '\0') {
        ui->status(ch < 0 ? "No private channel yet" : "Type a command", 1);
        return;
    }
    admin_identity();
    uint32_t c = s_aid_counter + 1;
    int64_t unix_now = sys != NULL ? sys->unix_time() : 0;
    if (unix_now > 0 && (uint32_t)unix_now > c) {
        c = (uint32_t)unix_now;                                         /* the clock keeps the counter ahead even if this device forgot its own */
    }
    s_aid_counter = c;
    admin_save();
    uint8_t req[PURR_MTA_REQ_MAX];
    s_tx_seq++;
    int n = purr_mta_make_request(&s_ecc, s_aid_priv, s_admin_target, c, s_tx_seq, cmd, req, sizeof(req));
    if (n < 0 || purr_mt_node_send_data(&s_node, now_ms(), s_admin_target, ch, PURR_MTA_PORT, req, (size_t)n) != 0) {
        ui->status("Could not send", 1);
        return;
    }
    purr_mta_answer_init(&s_rx_ans, s_tx_seq);
    s_rx_waiting = 1;
    s_rx_since_ms = now_ms();
    ui->set_text(s_h_ans, "Waiting for the answer...");
}

/* ---------------------------------------------------------------- the node list survives a restart */

#define NODES_MAGIC 0x4E444231u                         /* "NDB1" */

static void save_nodes(void)
{
    if (stg == NULL) {
        return;
    }
    int h = stg->open("nodes.bin", PURR_CC_O_WRITE | PURR_CC_O_CREATE | PURR_CC_O_TRUNC);
    if (h < 0) {
        return;
    }
    uint32_t hdr[2] = {NODES_MAGIC, (uint32_t)sizeof(purr_mt_nodeinfo_t)};
    stg->write(h, hdr, sizeof(hdr));
    uint32_t now = now_ms();
    for (int i = 0; i < PURR_MT_MAX_NODES; i++) {
        purr_mt_nodeinfo_t n = s_node.nodes[i];
        if (n.num == 0) {
            continue;
        }
        n.last_heard_ms = now - n.last_heard_ms;         /* stored as how long ago: the clock starts again at the next start */
        stg->write(h, &n, sizeof(n));
    }
    stg->close(h);
}

static void load_nodes(void)
{
    if (stg == NULL) {
        return;
    }
    int h = stg->open("nodes.bin", PURR_CC_O_READ);
    if (h < 0) {
        return;
    }
    uint32_t hdr[2] = {0, 0};
    if (stg->read(h, hdr, sizeof(hdr)) == (int)sizeof(hdr) && hdr[0] == NODES_MAGIC &&
        (hdr[1] == sizeof(purr_mt_nodeinfo_t) || hdr[1] == offsetof(purr_mt_nodeinfo_t, hw_model))) {      /* or a list saved before the model was kept */
        uint32_t now = now_ms();
        int k = 0;
        purr_mt_nodeinfo_t n;
        memset(&n, 0, sizeof(n));
        while (k < PURR_MT_MAX_NODES && stg->read(h, &n, hdr[1]) == (int)hdr[1]) {
            if (n.num != 0 && n.num != s_node.cfg.my_num) {
                n.last_heard_ms = now >= n.last_heard_ms ? now - n.last_heard_ms : 1;
                s_node.nodes[k++] = n;
            }
        }
    }
    stg->close(h);
}

/* ---------------------------------------------------------------- the loop */

static void report(void)                                                /* one line on the console every 20 s: whether the radio hears anything at all */
{
    static uint32_t last;
    uint32_t t = now_ms();
    if (t - last < 20000u) {
        return;
    }
    last = t;
    char line[120];
    copy(line, sizeof(line), "meshtastic: heard ");
    cat_num(line, sizeof(line), s_n_rx);
    cat(line, sizeof(line), ", receive errors ");
    cat_num(line, sizeof(line), s_n_rx_err);
    cat(line, sizeof(line), ", sent ");
    cat_num(line, sizeof(line), s_n_tx);
    cat(line, sizeof(line), ", nodes ");
    cat_num(line, sizeof(line), (uint32_t)purr_mt_node_count(&s_node));
    cat(line, sizeof(line), s_leased ? ", radio held" : ", radio NOT held (lease answer ");
    if (!s_leased) {
        char rc[8];
        utoa_(rc, (uint32_t)(s_lease_rc < 0 ? -s_lease_rc : s_lease_rc));
        cat(line, sizeof(line), s_lease_rc < 0 ? "-" : "");
        cat(line, sizeof(line), rc);
        cat(line, sizeof(line), ")");
    }
    cat(line, sizeof(line), "\n");
    say(line);
}

static void pump(void)
{
    uint32_t t = now_ms();
    report();
    if (!s_leased) {
        if ((int32_t)(t - s_lease_not_before) >= 0 && t - s_lease_try_ms >= LEASE_RETRY_MS) {
            try_lease();
        }
        return;
    }
    send_outgoing();
    uint8_t buf[255];
    purr_cc_radio_rx_t info;
    int n = rad->receive(buf, sizeof(buf), &info, RX_WAIT_MS);
    if (n > 0) {
        s_n_rx++;
        s_last_rssi = info.rssi_dbm;
        air_add((size_t)n, 0);
        purr_mt_node_rx(&s_node, now_ms(), buf, (size_t)n, info.rssi_dbm, info.snr_db);
    } else if (n < 0 && n != PURR_RADIO_LOST) {
        s_n_rx_err++;
    } else if (n == PURR_RADIO_LOST) {
        s_leased = 0;
        svc_online(0);
        return;
    }
    share_tick(now_ms());
    if (!s_tx_on) {
        s_held_len = 0;                                                 /* listen only: nothing waits to go out */
        s_held_tries = 0;
    }
    if (s_held_len != 0) {
        if ((int32_t)(now_ms() - s_held_due) >= 0) {
            transmit(s_held, s_held_len);
        }
    } else {
        uint8_t out[255];
        size_t ol = 0;
        if (purr_mt_node_tick(&s_node, now_ms(), out, sizeof(out), &ol) && s_tx_on) {      /* listen only: the packet is dropped here, the one way out */
            transmit(out, ol);
        }
    }
    deliver_events();
    if (s_trace_new) {
        s_trace_new = 0;
        if (ui != NULL && s_page == P_NODE && s_node_sel == s_trace_node) {
            show_node(s_trace_node);
        } else if (ui != NULL) {
            ui->status("The route answer arrived: open the node", 0);
        }
    }
    admin_tick(t);
    if (s_rx_waiting && t - s_rx_since_ms > 90000u) {
        s_rx_waiting = 0;
        if (ui != NULL && s_page == P_ADMIN && s_h_ans > 0) {
            ui->set_text(s_h_ans, "No answer (try again)");
        }
    }
    static uint32_t last_count_ms, last_saved_ms;
    static int last_count = -1, saved_count = -1;
    static uint32_t last_peers_ms;
    static int peers_count = -1;
    if (t - last_peers_ms >= 15000u && purr_mt_node_count(&s_node) != peers_count) {      /* the people list follows the node list */
        last_peers_ms = t;
        peers_count = purr_mt_node_count(&s_node);
        publish_peers();
    }
    if (t - last_saved_ms >= 60000u) {                                  /* the node list is kept in a file, once a minute when it changed */
        last_saved_ms = t;
        int c = purr_mt_node_count(&s_node);
        if (c != saved_count) {
            saved_count = c;
            save_nodes();
        }
    }
    if (ui != NULL && (s_page == P_HOME || s_page == P_NODES) && t - last_count_ms >= 5000u) {      /* a screen that shows how many nodes are known keeps up with it */
        last_count_ms = t;
        int c = purr_mt_node_count(&s_node);
        if (c != last_count || (s_page == P_HOME && s_home_stale)) {
            last_count = c;
            if (s_page == P_HOME) {
                show_home();
            } else {
                show_nodes();
            }
        }
    }
}

/* One tick at a time. A repeating timer kept queueing ticks while a receive or a send was still waiting on the radio; the app's queue filled,
 * a full queue drops the button presses, and the app could not be left. */
static void tick_next(void)
{
    sc->timer_cancel(s_timer);                                          /* a fired one-shot still holds its place */
    s_timer = sc->timer_start(TICK_MS, 0);
}

static int on_create(const purr_app_env_t *env, const void *state, uint32_t len)
{
    (void)state;
    (void)len;
    if (env == NULL || env->catcall_get == NULL) {
        return -1;
    }
    con = (const purr_cc_console_t *)env->catcall_get("console", 1);
    sc = (const purr_cc_sched_t *)env->catcall_get("sched", 1);
    sys = (const purr_cc_system_t *)env->catcall_get("system", 2);
    stg = (const purr_cc_storage_t *)env->catcall_get("storage", 1);
    msg = (const purr_cc_messaging_t *)env->catcall_get("messaging", 1);
    rad = (const purr_cc_radio_t *)env->catcall_get("radio", 1);
    ui = (const purr_cc_ui_t *)env->catcall_get("ui", 5);              /* 5: grids and conversation rows */
    app = (const purr_cc_app_t *)env->catcall_get("app", 2);
    if (app == NULL) {
        app = (const purr_cc_app_t *)env->catcall_get("app", 1);       /* an older system: no way to step back without closing */
    }
    con_tab = (const purr_cc_contacts_t *)env->catcall_get("contacts", 1);
    loc = (const purr_cc_location_t *)env->catcall_get("location", 1);
    if (sc == NULL || rad == NULL) {
        say("meshtastic: needs the sched and radio catcalls\n");
        return -1;
    }
    if (rad->count() == 0) {
        say("meshtastic: this device has no LoRa radio\n");
        return -1;
    }
    uECC_set_rng(ecc_rng);
    s_lease_not_before = 0;
    s_leased = 0;
    load_config();
    load_share();
    s_held_len = 0;
    s_held_tries = 0;
    s_fix_asked = 0;
    s_fix_ms = 0;
    s_trace_node = 0;
    s_trace_new = 0;
    s_pos_due = s_tele_due = now_ms() + SHARE_SOON_MS;
    admin_load();
    join_and_share();
    save_config();                                                      /* the first start writes the defaults, so Messages' settings have a file to change */
    start_node();
    load_nodes();
    admin_identity();
    print_admin_key();
    s_service = msg != NULL ? msg->service_register("meshtastic", "Meshtastic", "MTS", PURR_MT_TEXT_MAX, PURR_MSGCC_IMG_NONE, 0, 1) : -1;
    if (msg == NULL) {
        say("meshtastic: no Messages on this device: running as a node\n");
    } else if (s_service < 0) {
        say("meshtastic: the messaging service was not accepted (permission?)\n");
    } else {
        publish_channels();
        publish_peers();
    }
    try_lease();
    tick_next();
    if (ui != NULL) {
        show_home();
    }
    return 0;
}

static void on_event(const purr_app_event_t *ev)
{
    if (ev->type == PURR_APPEV_TIMER && (int)ev->arg == s_timer) {
        pump();
        tick_next();
    } else if (ev->type == PURR_APPEV_UI && ev->name != NULL && ui != NULL) {
        if (streq(ev->name, "click")) {
            click((int)ev->arg);
        } else if (streq(ev->name, "back")) {
            go_back();
        }
    } else if (ev->type == PURR_APPEV_USER && ev->name != NULL && streq(ev->name, "radio.yield")) {
        rad->release();                                                 /* the user switched services: hand the radio back */
        s_leased = 0;
        svc_online(0);
        s_lease_not_before = now_ms() + 60000u;                         /* and do not grab it back at once */
    } else if (ev->type == PURR_APPEV_PERM) {
        s_fix_asked = 0;
        s_lease_try_ms = 0;                                             /* an answer to a prompt: try again now */
        s_lease_not_before = 0;
        if (msg != NULL && s_service < 0) {
            s_service = msg->service_register("meshtastic", "Meshtastic", "MTS", PURR_MT_TEXT_MAX, PURR_MSGCC_IMG_NONE, 0, 1);
        }
    }
}

static void on_resume(void)
{
    s_lease_try_ms = 0;                                                 /* in front again (a permission prompt can be answered now): try for the radio at once */
    s_lease_not_before = 0;
}

static void on_destroy(int reason)
{
    (void)reason;
    save_nodes();
    if (rad != NULL) {
        rad->release();
    }
    svc_online(0);
}

static const purr_app_table2_t s_table = {
    .base = {.abi_version = PURR_APP_ABI_VERSION_2, .on_create = on_create, .on_destroy = on_destroy},
    .on_resume = on_resume, .on_event = on_event,
    .memory_needed = 65536, .kind = 2 /* ui */, .flags = 0x05 /* background, persistent */,
};

__attribute__((used))
const purr_app_table_t *meshtastic_entry(void)
{
    return &s_table.base;
}
