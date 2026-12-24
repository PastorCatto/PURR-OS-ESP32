/*
 * maps.c - Maps: a tilted low-poly 3D street map (map_draw.c) on the full-screen game surface. Tiles come from the SD card (/sd/purr/maps/, the app's own
 * folder) or, when they are not there, from a map server over Wi-Fi (tools/maps/maps.py serve), and are kept on the card when there is one. The network is
 * only used after the OS's "network" prompt, and only to GET tile files from the server the user set.
 */
#include <stddef.h>
#include <stdint.h>

#include "map_draw.h"
#include "purr_app_abi.h"
#include "purr_catcalls.h"

#define SLOTS_MAX    16
#define SLOT_BYTES   (160u * 1024u)
#define MAX_REFS     4000
#define MISSING_MAX  48
#define TICK_MS      40
#define DIR          "/sd/purr/maps/"

void *memcpy(void *d, const void *s, size_t n)
{
    uint8_t *a = d;
    const uint8_t *b = s;
    while (n--) {
        *a++ = *b++;
    }
    return d;
}

void *memset(void *d, int v, size_t n)
{
    uint8_t *a = d;
    while (n--) {
        *a++ = (uint8_t)v;
    }
    return d;
}

static const purr_cc_game_t *gm;
static const purr_cc_sched_t *sc;
static const purr_cc_files_t *fl;
static const purr_cc_storage_t *st;
static const purr_cc_net_t *net;
static const purr_cc_location_t *loc;              /* NULL on a system without it */

static const float ZOOMS[] = {100, 150, 220, 330, 500, 750, 1100, 1700, 2500, 4000, 6500};    /* camera distance, metres */
#define NZOOM ((int)(sizeof(ZOOMS) / sizeof(ZOOMS[0])))
#define Z15_UP_TO 750.0f

typedef struct {
    uint32_t x, y, len, stamp;
    uint8_t z, state;                   /* 0 empty, 1 ready, 2 being downloaded */
} slot_t;

/* A tile that was not found: not looked for on the card again before card_until, not downloaded before net_until. */
typedef struct { uint32_t x, y, card_until, net_until; uint8_t z, used; } miss_t;

static struct {
    double cx, cy;
    float heading;
    int zoom, flat;                     /* flat: straight down instead of tilted */
} s_view;

static slot_t s_slot[SLOTS_MAX];
static miss_t s_miss[MISSING_MAX];
static uint8_t *s_arena;
static int s_nslots;
static md_ref_t *s_refs;
static uint16_t *s_fb;
static int s_w, s_h, s_front, s_timer = -1, s_dirty;
static uint32_t s_prev, s_repeat_at, s_stamp, s_msg_until, s_help_until;
static char s_msg[41];
static char s_server[64];
static int s_editing, s_field, s_oct[4] = {192, 168, 1, 2}, s_port = 47802;
static uint32_t s_held_since;
static int s_net_wait_perm, s_net_denied, s_download = -1;      /* the slot a download is filling */
static int s_loading, s_present_later;
static uint32_t s_none_since, s_start_hash;
/* Where this device is, once L was pressed and the person allowed it: nothing asks the GPS before. */
static struct {
    double x, y;                        /* zoom-15 tile units */
    float course;                       /* radians from north, -10 for none */
    uint8_t wanted, known, follow;
    uint32_t next_ms;
} s_me = {.course = -10};

/* ---------------------------------------------------------------- small text helpers */

static char *put_str(char *p, char *end, const char *s)
{
    while (*s != '\0' && p < end - 1) {
        *p++ = *s++;
    }
    *p = '\0';
    return p;
}

static char *put_uint(char *p, char *end, uint32_t v)
{
    char d[11];
    int n = 0;
    do {
        d[n++] = (char)('0' + v % 10);
        v /= 10;
    } while (v != 0);
    while (n > 0 && p < end - 1) {
        *p++ = d[--n];
    }
    *p = '\0';
    return p;
}

static size_t length(const char *s)
{
    size_t n = 0;
    while (s[n] != '\0') {
        n++;
    }
    return n;
}

static void say(const char *text, uint32_t ms)
{
    put_str(s_msg, s_msg + sizeof(s_msg), text);
    s_msg_until = sc->uptime_ms() + ms;
    s_dirty = 1;
}

/* A decimal number such as -123.45; returns where it ended, or NULL. */
static const char *number(const char *s, double *out)
{
    while (*s == ' ' || *s == '\t' || *s == '\n' || *s == '\r' || *s == ',') {
        s++;
    }
    int neg = *s == '-';
    s += neg || *s == '+';
    if (*s < '0' || *s > '9') {
        return NULL;
    }
    double v = 0, place = 1;
    while (*s >= '0' && *s <= '9') {
        v = v * 10 + (*s++ - '0');
    }
    if (*s == '.') {
        for (s++; *s >= '0' && *s <= '9'; s++) {
            place /= 10;
            v += (*s - '0') * place;
        }
    }
    *out = neg ? -v : v;
    return s;
}

/* "a.b.c.d:port" after an optional "http://". */
static int parse_server(const char *s)
{
    if (s[0] == 'h' && s[1] == 't' && s[2] == 't' && s[3] == 'p' && s[4] == ':') {
        s += 7;
    }
    int v[5] = {0, 0, 0, 0, 47802};
    for (int i = 0; i < 5; i++) {
        if (*s < '0' || *s > '9') {
            if (i == 4) {
                break;
            }
            return 0;
        }
        int n = 0;
        while (*s >= '0' && *s <= '9' && n < 100000) {
            n = n * 10 + (*s++ - '0');
        }
        if (n > (i < 4 ? 255 : 65535)) {
            return 0;
        }
        v[i] = n;
        if (i == 4) {
            break;
        }
        if (*s != (i < 3 ? '.' : ':')) {
            if (i == 3) {
                break;
            }
            return 0;
        }
        s++;
    }
    for (int i = 0; i < 4; i++) {
        s_oct[i] = v[i];
    }
    s_port = v[4];
    return 1;
}

static void server_text(char *out, size_t cap)
{
    char *p = out, *end = out + cap;
    p = put_str(p, end, "http://");
    for (int i = 0; i < 4; i++) {
        p = put_uint(p, end, (uint32_t)s_oct[i]);
        p = put_str(p, end, i < 3 ? "." : ":");
    }
    put_uint(p, end, (uint32_t)s_port);
}

/* ---------------------------------------------------------------- files */

static int read_private(const char *name, void *buf, size_t cap)
{
    if (st == NULL) {
        return -1;
    }
    int h = st->open(name, PURR_CC_O_READ);
    if (h < 0) {
        return -1;
    }
    int n = st->read(h, buf, cap);
    st->close(h);
    return n;
}

static void write_private(const char *name, const void *buf, size_t len)
{
    if (st == NULL) {
        return;
    }
    int h = st->open(name, PURR_CC_O_WRITE | PURR_CC_O_CREATE | PURR_CC_O_TRUNC);
    if (h >= 0) {
        st->write(h, buf, len);
        st->close(h);
    }
}

static int read_text(const char *path, char *buf, size_t cap)
{
    int n = fl->read(path, 0, buf, cap - 1);
    if (n < 0) {
        return 0;
    }
    buf[n] = '\0';
    return n;
}

typedef struct { uint32_t magic, start_hash; double cx, cy; float heading; int zoom, flat; } saved_t;
#define SAVED_MAGIC 0x3150414du        /* "MAP1" */

static void load_settings(void)
{
    char text[96];
    double lat = 40.7074, lon = -74.0113;                  /* lower Manhattan, until a map says where to start */
    int n = read_text(DIR "start.txt", text, sizeof(text));
    if (n > 0) {
        double a, b;
        const char *p = number(text, &a);
        if (p != NULL && number(p, &b) != NULL && a > -85 && a < 85 && b >= -180 && b < 180) {
            lat = a;
            lon = b;
        }
        s_start_hash = 2166136261u;
        for (int i = 0; i < n; i++) {
            s_start_hash = (s_start_hash ^ (uint8_t)text[i]) * 16777619u;
        }
    }
    saved_t v;
    int have = read_private("view.bin", &v, sizeof(v)) == (int)sizeof(v) && v.magic == SAVED_MAGIC && v.zoom >= 0 && v.zoom < NZOOM &&
               v.cx >= 0 && v.cx < 32768 && v.cy >= 0 && v.cy < 32768 && v.heading > -10 && v.heading < 10;
    s_view.zoom = 4;
    if (have) {
        s_view.heading = v.heading;
        s_view.zoom = v.zoom;
        s_view.flat = v.flat != 0;
    }
    if (have && (s_start_hash == 0 || v.start_hash == s_start_hash)) {
        s_view.cx = v.cx;
        s_view.cy = v.cy;
    } else {
        md_world(lat, lon, &s_view.cx, &s_view.cy);        /* a new map on the card: go to where it is */
    }
    n = read_private("server.txt", text, sizeof(text) - 1);
    if (n <= 0) {
        n = read_text(DIR "server.txt", text, sizeof(text));
    }
    if (n > 0) {
        text[n] = '\0';
        if (parse_server(text)) {
            server_text(s_server, sizeof(s_server));
        }
    }
}

static void save_view(void)
{
    saved_t v;
    memset(&v, 0, sizeof(v));
    v.magic = SAVED_MAGIC;
    v.start_hash = s_start_hash;
    v.cx = s_view.cx;
    v.cy = s_view.cy;
    v.heading = s_view.heading;
    v.zoom = s_view.zoom;
    v.flat = s_view.flat;
    write_private("view.bin", &v, sizeof(v));
}

/* ---------------------------------------------------------------- tiles */

static void tile_name(char *out, size_t cap, int z, uint32_t x, uint32_t y)
{
    char *p = out, *end = out + cap;
    p = put_str(p, end, "z");
    p = put_uint(p, end, (uint32_t)z);
    p = put_str(p, end, "-");
    p = put_uint(p, end, x);
    p = put_str(p, end, "-");
    p = put_uint(p, end, y);
    put_str(p, end, ".pmt");
}

static uint8_t *slot_data(int i) { return s_arena + (size_t)i * SLOT_BYTES; }

static int find_slot(int z, uint32_t x, uint32_t y)
{
    for (int i = 0; i < s_nslots; i++) {
        if (s_slot[i].state != 0 && s_slot[i].z == z && s_slot[i].x == x && s_slot[i].y == y) {
            return i;
        }
    }
    return -1;
}

static miss_t *find_missing(int z, uint32_t x, uint32_t y)
{
    for (int i = 0; i < MISSING_MAX; i++) {
        if (s_miss[i].used && s_miss[i].z == z && s_miss[i].x == x && s_miss[i].y == y) {
            return &s_miss[i];
        }
    }
    return NULL;
}

static miss_t *missing(int z, uint32_t x, uint32_t y)         /* its entry, taking the oldest one when new */
{
    static int next;
    miss_t *m = find_missing(z, x, y);
    if (m == NULL) {
        m = &s_miss[next];
        next = (next + 1) % MISSING_MAX;
        uint32_t now = sc->uptime_ms();
        miss_t fresh = {x, y, now, now, (uint8_t)z, 1};
        *m = fresh;
    }
    return m;
}

static int due(uint32_t when, uint32_t now) { return (int32_t)(now - when) >= 0; }

/* The tiles the view needs, nearest the centre first. */
static int needed(uint32_t *xs, uint32_t *ys, int *zoom, int cap)
{
    float D = ZOOMS[s_view.zoom], mpu = md_metres_per_unit(s_view.cy);
    int z = D <= Z15_UP_TO ? 15 : 12;
    double span = z == 15 ? 1.0 : 8.0;
    float ch = md_cos(s_view.heading), sh = md_sin(s_view.heading);
    float xl = 1e9f, xh = -1e9f, yl = 1e9f, yh = -1e9f;                     /* the ground in view, metres east and north of the centre */
    for (int i = 0; i < 4; i++) {
        float xr = (i & 1) ? 0.95f * D : -0.95f * D, yr = (i & 2) ? 0.9f * D : -0.45f * D;
        float e = xr * ch + yr * sh, n = -xr * sh + yr * ch;
        xl = e < xl ? e : xl;
        xh = e > xh ? e : xh;
        yl = n < yl ? n : yl;
        yh = n > yh ? n : yh;
    }
    int max = (z == 15 ? 32768 : 4096) - 1;
    int x0 = (int)((s_view.cx + xl / mpu) / span), x1 = (int)((s_view.cx + xh / mpu) / span);
    int y0 = (int)((s_view.cy - yh / mpu) / span), y1 = (int)((s_view.cy - yl / mpu) / span);
    float best[SLOTS_MAX];
    int n = 0;
    for (int y = y0 < 0 ? 0 : y0; y <= y1 && y <= max; y++) {
        for (int x = x0 < 0 ? 0 : x0; x <= x1 && x <= max; x++) {
            float dx = (float)(((double)x + 0.5) * span - s_view.cx), dy = (float)(((double)y + 0.5) * span - s_view.cy), d = dx * dx + dy * dy;
            int k = n < cap ? n++ : cap;
            while (k > 0 && best[k - 1] > d) {
                if (k < cap) {
                    best[k] = best[k - 1];
                    xs[k] = xs[k - 1];
                    ys[k] = ys[k - 1];
                }
                k--;
            }
            if (k < cap) {
                best[k] = d;
                xs[k] = (uint32_t)x;
                ys[k] = (uint32_t)y;
            }
        }
    }
    *zoom = z;
    return n;
}

static int tile_fits(const uint8_t *d, int len, int z, uint32_t x, uint32_t y)
{
    int tz;
    uint32_t tx, ty;
    return len > 0 && (uint32_t)len < SLOT_BYTES && md_tile_check(d, (uint32_t)len, &tz, &tx, &ty) == 0 && tz == z && tx == x && ty == y;
}

/* A slot nothing in view uses, the longest unused first; -1 when all are needed. */
static int free_slot(const uint32_t *xs, const uint32_t *ys, int z, int n)
{
    int k = -1;
    for (int i = 0; i < s_nslots; i++) {
        if (s_slot[i].state == 2) {
            continue;
        }
        if (s_slot[i].state == 0) {
            return i;
        }
        int wanted = 0;
        for (int j = 0; j < n; j++) {
            wanted |= s_slot[i].z == z && s_slot[i].x == xs[j] && s_slot[i].y == ys[j];
        }
        if (!wanted && (k < 0 || s_slot[i].stamp < s_slot[k].stamp)) {
            k = i;
        }
    }
    return k;
}

static void start_download(int slot, int z, uint32_t x, uint32_t y)
{
    char url[128], name[40];
    tile_name(name, sizeof(name), z, x, y);
    char *p = put_str(url, url + sizeof(url), s_server);
    p = put_str(p, url + sizeof(url), "/");
    put_str(p, url + sizeof(url), name);
    int r = net->get(url);
    if (r == PURR_NET_OK) {
        slot_t s = {x, y, 0, s_stamp, (uint8_t)z, 2};
        s_slot[slot] = s;
        s_download = slot;
    } else if (r == PURR_NET_ASK) {
        s_net_wait_perm = 1;
        s_dirty = 1;
    } else if (r == PURR_NET_DENIED) {
        s_net_denied = 1;
        say("Network not allowed (L asks again)", 4000);
    } else if (r != PURR_NET_BUSY) {
        missing(z, x, y)->net_until = sc->uptime_ms() + 30000;
    }
}

/* Reads one tile from the card or asks the server for one; 1 when the picture changed. */
static int load_one(void)
{
    uint32_t xs[SLOTS_MAX], ys[SLOTS_MAX];
    int z, n = needed(xs, ys, &z, s_nslots);
    uint32_t now = sc->uptime_ms();
    int have = 0;
    s_loading = s_download >= 0;
    for (int i = 0; i < n; i++) {
        int k = find_slot(z, xs[i], ys[i]);
        if (k >= 0) {
            s_slot[k].stamp = s_stamp;
            have += s_slot[k].state == 1;
        }
    }
    if (have > 0) {
        s_none_since = now;
    }
    for (int i = 0; i < n; i++) {
        if (find_slot(z, xs[i], ys[i]) >= 0) {
            continue;
        }
        miss_t *m = find_missing(z, xs[i], ys[i]);
        int card = m == NULL || due(m->card_until, now);
        int online = net != NULL && s_server[0] != '\0' && !s_net_denied && !s_net_wait_perm && s_download < 0 && (m == NULL || due(m->net_until, now));
        if (!card && !online) {
            continue;
        }
        int k = free_slot(xs, ys, z, n);
        if (k < 0) {
            return 0;
        }
        if (card) {                                         /* one card read a tick keeps the keys lively */
            char path[64], name[40];
            tile_name(name, sizeof(name), z, xs[i], ys[i]);
            put_str(put_str(path, path + sizeof(path), DIR), path + sizeof(path), name);
            s_slot[k].state = 0;
            int got = fl->read(path, 0, slot_data(k), SLOT_BYTES);
            if (tile_fits(slot_data(k), got, z, xs[i], ys[i])) {
                slot_t s = {xs[i], ys[i], (uint32_t)got, s_stamp, (uint8_t)z, 1};
                s_slot[k] = s;
                return 1;
            }
            missing(z, xs[i], ys[i])->card_until = now + 15000;    /* a card may be put in later */
            return 0;
        }
        if (net->online()) {
            start_download(k, z, xs[i], ys[i]);
            s_loading = s_download >= 0;
        }
        return 0;
    }
    return 0;
}

static void download_done(int failed)
{
    if (s_download < 0) {
        return;
    }
    slot_t *s = &s_slot[s_download];
    uint8_t *buf = slot_data(s_download);
    s_download = -1;
    s->state = 0;
    uint32_t len = 0;
    int got = -1;
    if (!failed && net->status(&len) == PURR_NET_OK && len < SLOT_BYTES) {
        got = net->read(buf, SLOT_BYTES);
    }
    if (tile_fits(buf, got, s->z, s->x, s->y)) {
        s->state = 1;
        s->len = (uint32_t)got;
        s_none_since = sc->uptime_ms();
        if (fl->version >= 2) {
            char path[64], name[40];
            tile_name(name, sizeof(name), s->z, s->x, s->y);
            put_str(put_str(path, path + sizeof(path), DIR), path + sizeof(path), name);
            fl->write(path, buf, (uint32_t)got);               /* kept on the card when there is one */
        }
    } else {
        missing(s->z, s->x, s->y)->net_until = sc->uptime_ms() + 60000;
        say(failed ? "The map server did not answer" : "The server sent no map tile", 3000);
    }
    s_dirty = 1;
}

/* ---------------------------------------------------------------- drawing */

static const md_target_t *target(void)
{
    static md_target_t t;
    t.fb = s_fb;
    t.w = s_w;
    t.h = s_h;
    t.refs = s_refs;
    t.max_refs = MAX_REFS;
    return &t;
}

#define INK   0x2104
#define PAPER 0xFFFF
#define PINK  0xD90C

static void centred(int y, const char *s, uint16_t color, uint16_t halo)
{
    md_text(target(), (s_w - (int)length(s) * 8) / 2, y, s, color, halo);
}

static void compass(void)
{
    int cx = s_w - 18, cy = 18;
    float sh = md_sin(s_view.heading), ch = md_cos(s_view.heading);
    md_fill_rect(target(), cx - 12, cy - 12, 25, 25, PAPER);
    for (int i = 0; i <= 10; i++) {                                     /* a needle pointing north, and its N */
        int x = cx + (int)(-sh * (float)i), y = cy + (int)(-ch * (float)i);
        md_fill_rect(target(), x - 1, y - 1, 2, 2, PINK);
        x = cx + (int)(sh * (float)i);
        y = cy + (int)(ch * (float)i);
        md_fill_rect(target(), x, y, 1, 1, INK);
    }
    md_text(target(), cx - 4 + (int)(-sh * 6), cy - 4 + (int)(-ch * 6), "N", INK, PAPER);
}

static void scale_bar(void)
{
    float D = ZOOMS[s_view.zoom], mpp = D / ((float)s_w * 0.866f);
    static const int STEPS[] = {10, 20, 50, 100, 200, 500, 1000, 2000, 5000};
    int m = STEPS[0];
    for (int i = 0; i < (int)(sizeof(STEPS) / sizeof(STEPS[0])); i++) {
        if ((float)STEPS[i] <= mpp * 70) {
            m = STEPS[i];
        }
    }
    int px = (int)((float)m / mpp);
    char text[16], *p;
    p = put_uint(text, text + sizeof(text), (uint32_t)(m >= 1000 ? m / 1000 : m));
    put_str(p, text + sizeof(text), m >= 1000 ? " km" : " m");
    md_fill_rect(target(), 6, s_h - 8, px, 2, INK);
    md_fill_rect(target(), 6, s_h - 12, 2, 6, INK);
    md_fill_rect(target(), 6 + px - 2, s_h - 12, 2, 6, INK);
    md_text(target(), 6, s_h - 22, text, INK, PAPER);
}

static void editor(void)
{
    md_fill_rect(target(), 0, 0, s_w, s_h, PAPER);
    centred(24, "Map server", INK, 0);
    centred(48, "Run on your PC:", INK, 0);
    centred(60, "tools/maps/maps.py serve", INK, 0);
    char field[5][8];
    int total = 0, w[5];
    for (int i = 0; i < 5; i++) {
        put_uint(field[i], field[i] + sizeof(field[i]), (uint32_t)(i < 4 ? s_oct[i] : s_port));
        w[i] = (int)length(field[i]) * 8;
        total += w[i] + 8;
    }
    int x = (s_w - total) / 2;
    for (int i = 0; i < 5; i++) {
        if (i == s_field) {
            md_fill_rect(target(), x - 3, 96, w[i] + 6, 16, PINK);
        }
        md_text(target(), x, 100, field[i], i == s_field ? PAPER : INK, 0);
        x += w[i];
        md_text(target(), x, 100, i < 3 ? "." : i == 3 ? ":" : "", INK, 0);
        x += 8;
    }
    centred(136, "S F choose   E D change", INK, 0);
    centred(152, "Enter save   Backspace cancel", INK, 0);
}

/* ---------------------------------------------------------------- this device */

#define LOC_EVERY_MS 2000u

/* Reads the GPS. With report, says why there is no position. */
static void locate(uint32_t now, int report)
{
    if (loc == NULL || !s_me.wanted) {
        return;
    }
    s_me.next_ms = now + LOC_EVERY_MS;
    purr_cc_fix_t f;
    int r = loc->get(&f);
    if (r != PURR_LOC_FIX || f.age_ms > 60000u) {
        const char *why = r == PURR_LOC_ASK ? "Allow location to find you" : r == PURR_LOC_DENIED ? "Location is not allowed" :
                          r == PURR_LOC_NO_RECEIVER ? "No GPS receiver" : "Waiting for the GPS...";
        if (report) {
            say(why, 2500);
        }
        if (r == PURR_LOC_DENIED || r == PURR_LOC_NO_RECEIVER) {
            s_me.wanted = 0;
        }
        return;
    }
    if (report) {
        s_msg_until = 0;                                                /* "allow location" has had its answer */
    }
    double x, y;
    md_world((double)f.lat_e7 / 1e7, (double)f.lon_e7 / 1e7, &x, &y);
    x = x < 0 ? 0 : x > 32767.9 ? 32767.9 : x;
    y = y < 0 ? 0 : y > 32767.9 ? 32767.9 : y;
    float course = f.speed_mmps > 800u ? (float)f.course_cdeg * 0.000174533f : -10.0f;     /* standing still, a course means nothing */
    float mpu = md_metres_per_unit(y);
    float dx = (float)(x - s_me.x) * mpu, dy = (float)(y - s_me.y) * mpu;
    if (!s_me.known || dx * dx + dy * dy > 4.0f || (course > -6.3f) != (s_me.course > -6.3f) ||
        (course > -6.3f && (course - s_me.course > 0.2f || s_me.course - course > 0.2f))) {
        s_me.x = x;
        s_me.y = y;
        s_me.course = course;
        s_dirty = 1;
    }
    s_me.known = 1;
    if (s_me.follow && (s_view.cx != s_me.x || s_view.cy != s_me.y)) {
        s_view.cx = s_me.x;
        s_view.cy = s_me.y;
        s_dirty = 1;
    }
}

static void draw(void)
{
    if (s_fb == NULL) {
        return;
    }
    if (s_editing) {
        editor();
        s_present_later = gm->present(0, 0, s_w, s_h) < 0;
        return;
    }
    md_tile_t tiles[SLOTS_MAX];
    uint32_t xs[SLOTS_MAX], ys[SLOTS_MAX];
    int z, n = needed(xs, ys, &z, s_nslots), nt = 0;
    for (int i = 0; i < n; i++) {
        int k = find_slot(z, xs[i], ys[i]);
        if (k >= 0 && s_slot[k].state == 1) {
            md_tile_t t = {slot_data(k), s_slot[k].len, s_slot[k].x, s_slot[k].y, s_slot[k].z};
            tiles[nt++] = t;
        }
    }
    md_view_t v = {s_view.cx, s_view.cy, s_view.heading, s_view.flat ? 1.5708f : 0.9f, ZOOMS[s_view.zoom]};
    md_render(target(), &v, tiles, nt);
    if (!s_me.follow) {
        md_fill_rect(target(), s_w / 2 - 4, s_h / 2, 9, 1, PINK);        /* the centre of the view */
        md_fill_rect(target(), s_w / 2, s_h / 2 - 4, 1, 9, PINK);
    }
    if (s_me.known) {
        md_marker(target(), &v, s_me.x, s_me.y, s_me.course);
    }
    compass();
    scale_bar();
    md_text(target(), s_w - 17 * 8 - 2, s_h - 10, "(c) OpenStreetMap", INK, PAPER);
    uint32_t now = sc->uptime_ms();
    if (nt == 0 && !s_loading && !s_net_wait_perm && now - s_none_since > 1500) {
        md_fill_rect(target(), 0, 60, s_w, 64, PAPER);
        centred(68, "No map here yet.", INK, 0);
        centred(84, "Copy a map to the SD card in", INK, 0);
        centred(96, "/sd/purr/maps, or press Enter", INK, 0);
        centred(108, "to set a map server.", INK, 0);
    }
    if ((int32_t)(s_msg_until - now) > 0) {
        md_text(target(), 4, 4, s_msg, INK, PAPER);
    } else if (s_loading) {
        md_text(target(), 4, 4, "Downloading...", INK, PAPER);
    } else if (s_net_wait_perm) {
        md_text(target(), 4, 4, "Allow the network to download", INK, PAPER);
    }
    if ((int32_t)(s_help_until - now) > 0) {
        md_fill_rect(target(), 0, s_h - 50, s_w, 24, PAPER);
        centred(s_h - 47, "ESDF move  P/O zoom  Shift turn", INK, 0);
        centred(s_h - 36, "Space 3D  L find me  Enter server", INK, 0);
    }
    s_present_later = gm->present(0, 0, s_w, s_h) < 0;      /* a prompt may have the screen: show it when it is back */
}

/* ---------------------------------------------------------------- input */

static void zoom_by(int d)
{
    int z = s_view.zoom + d;
    if (z >= 0 && z < NZOOM) {
        s_view.zoom = z;
        s_dirty = 1;
    }
}

static void edit_input(uint32_t btn, uint32_t pressed, uint32_t now)
{
    if (pressed & PURR_GBTN_B) {
        s_editing = 0;
    } else if (pressed & PURR_GBTN_SELECT) {
        s_editing = 0;
        server_text(s_server, sizeof(s_server));
        write_private("server.txt", s_server, length(s_server));
        memset(s_miss, 0, sizeof(s_miss));
        s_net_denied = 0;
        s_net_wait_perm = 0;
        say("Map server saved", 2000);
    } else if (pressed & PURR_GBTN_LEFT) {
        s_field = s_field > 0 ? s_field - 1 : 4;
    } else if (pressed & PURR_GBTN_RIGHT) {
        s_field = s_field < 4 ? s_field + 1 : 0;
    } else if (btn & (PURR_GBTN_UP | PURR_GBTN_DOWN)) {
        if (pressed & (PURR_GBTN_UP | PURR_GBTN_DOWN)) {
            s_held_since = now;
            s_repeat_at = now + 350;
        } else if ((int32_t)(now - s_repeat_at) < 0) {
            return;
        } else {
            s_repeat_at = now + 80;
        }
        int step = now - s_held_since > 1500 ? 10 : 1;
        int d = (btn & PURR_GBTN_UP) ? step : -step;
        if (s_field < 4) {
            s_oct[s_field] = (s_oct[s_field] + d + 256) % 256;
        } else {
            s_port = s_port + d < 1 ? 65535 : s_port + d > 65535 ? 1 : s_port + d;
        }
    } else {
        return;
    }
    s_dirty = 1;
}

static void view_input(uint32_t btn, uint32_t pressed, uint32_t now)
{
    if (pressed != 0) {
        s_help_until = 0;
    }
    float east = 0, north = 0, ahead = 0, side = 0;
    ahead += (btn & PURR_GBTN_UP) ? 1 : 0;
    ahead -= (btn & PURR_GBTN_DOWN) ? 1 : 0;
    side += (btn & PURR_GBTN_RIGHT) ? 1 : 0;
    side -= (btn & PURR_GBTN_LEFT) ? 1 : 0;
    if (ahead != 0 || side != 0) {
        s_me.follow = 0;                                                 /* moving the map stops following */
        float step = ZOOMS[s_view.zoom] * 0.07f, ch = md_cos(s_view.heading), sh = md_sin(s_view.heading);
        east = (sh * ahead + ch * side) * step;
        north = (ch * ahead - sh * side) * step;
        float mpu = md_metres_per_unit(s_view.cy);
        double x = s_view.cx + east / mpu, y = s_view.cy - north / mpu;
        s_view.cx = x < 0 ? 0 : x > 32767.9 ? 32767.9 : x;
        s_view.cy = y < 0 ? 0 : y > 32767.9 ? 32767.9 : y;
        s_dirty = 1;
    }
    if (btn & (PURR_GBTN_L | PURR_GBTN_R)) {
        s_view.heading += (btn & PURR_GBTN_R) ? 0.08f : -0.08f;
        if (s_view.heading > 3.14159f) {
            s_view.heading -= 6.28319f;
        } else if (s_view.heading < -3.14159f) {
            s_view.heading += 6.28319f;
        }
        s_dirty = 1;
    }
    if (btn & (PURR_GBTN_X | PURR_GBTN_Y)) {
        if ((pressed & (PURR_GBTN_X | PURR_GBTN_Y)) || (int32_t)(now - s_repeat_at) >= 0) {
            zoom_by((btn & PURR_GBTN_Y) ? -1 : 1);
            s_repeat_at = now + 400;
        }
    }
    if (pressed & PURR_GBTN_START) {
        s_view.flat = !s_view.flat;
        s_dirty = 1;
    }
    if (pressed & PURR_GBTN_B) {
        s_view.heading = 0;
        s_dirty = 1;
    }
    if (pressed & PURR_GBTN_A) {                                        /* find me; missing map is looked for again too */
        memset(s_miss, 0, sizeof(s_miss));
        s_net_denied = 0;
        s_net_wait_perm = 0;
        if (loc != NULL) {
            s_me.wanted = 1;
            s_me.follow = 1;
            locate(now, 1);
        } else {
            say(s_server[0] == '\0' ? "No map server set (Enter)" : "Looking for missing map...", 2000);
        }
    }
    if (pressed & PURR_GBTN_OPTION) {
        s_help_until = now + 5000;
        s_dirty = 1;
    }
    if (pressed & PURR_GBTN_SELECT) {
        s_editing = 1;
        s_field = 0;
        s_dirty = 1;
    }
}

/* ---------------------------------------------------------------- the app */

static void step(void)
{
    uint32_t now = sc->uptime_ms(), btn = gm->buttons() & ~PURR_GBTN_MENU, pressed = btn & ~s_prev;
    s_prev = btn;
    s_stamp++;
    if (s_editing) {
        edit_input(btn, pressed, now);
    } else {
        view_input(btn, pressed, now);
        if (s_me.wanted && (int32_t)(now - s_me.next_ms) >= 0) {
            locate(now, 0);
        }
        if (load_one()) {
            s_dirty = 1;
        }
    }
    static int was_loading, was_msg, was_empty;
    int msg = (int32_t)(s_msg_until - now) > 0 || (int32_t)(s_help_until - now) > 0;
    int empty = now - s_none_since > 1500;
    if (s_loading != was_loading || msg != was_msg || empty != was_empty) {
        was_loading = s_loading;
        was_msg = msg;
        was_empty = empty;
        s_dirty = 1;
    }
    if (s_dirty) {
        s_dirty = 0;
        draw();
    } else if (s_present_later) {
        s_present_later = gm->present(0, 0, s_w, s_h) < 0;
    }
}

static void stop_timer(void)
{
    if (s_timer >= 0) {
        sc->timer_cancel(s_timer);
        s_timer = -1;
    }
}

static void arm(void)
{
    if (s_front && s_timer < 0) {
        s_timer = sc->timer_start(TICK_MS, 0);
    }
}

static int on_create(const purr_app_env_t *env, const void *state, uint32_t len)
{
    (void)state;
    (void)len;
    if (env == NULL || env->catcall_get == NULL) {
        return -1;
    }
    gm = (const purr_cc_game_t *)env->catcall_get("game", 3);
    sc = (const purr_cc_sched_t *)env->catcall_get("sched", 1);
    fl = (const purr_cc_files_t *)env->catcall_get("files", 1);
    st = (const purr_cc_storage_t *)env->catcall_get("storage", 1);
    net = (const purr_cc_net_t *)env->catcall_get("net", 1);
    loc = (const purr_cc_location_t *)env->catcall_get("location", 1);
    return gm != NULL && sc != NULL && fl != NULL ? 0 : -1;
}

static void on_resume(void)
{
    s_front = 1;
    s_w = gm->width;
    s_h = gm->height;
    s_fb = gm->surface(s_w, s_h);
    if (s_fb == NULL) {
        gm->quit();
        return;
    }
    if (s_arena == NULL) {
        for (int n = SLOTS_MAX; n >= 4 && s_arena == NULL; n -= 4) {
            s_nslots = n;
            s_arena = gm->memory((uint32_t)n * SLOT_BYTES + MAX_REFS * sizeof(md_ref_t));
        }
        if (s_arena == NULL) {
            gm->quit();
            return;
        }
        s_refs = (md_ref_t *)(s_arena + (size_t)s_nslots * SLOT_BYTES);
        load_settings();
        s_help_until = sc->uptime_ms() + 6000;
        s_none_since = sc->uptime_ms();
    }
    s_prev = gm->buttons();
    s_dirty = 1;
    arm();
}

static void on_pause(void)
{
    s_front = 0;
    stop_timer();
    if (s_arena != NULL) {
        save_view();
    }
}

static void on_event(const purr_app_event_t *ev)
{
    if (ev->type == PURR_APPEV_TIMER) {
        stop_timer();                             /* a fired one-shot still holds one of the app's few timers */
        if (s_front && s_fb != NULL && s_arena != NULL) {
            step();
            arm();
        }
        return;
    }
    if (ev->type == PURR_APPEV_PERM && ev->name != NULL && ev->name[0] == 'l' && ev->name[1] == 'o' && ev->name[2] == 'c') {
        s_me.wanted = ev->arg != 0;
        s_me.follow = s_me.wanted;
        if (s_arena != NULL) {
            locate(sc->uptime_ms(), 1);
            s_dirty = 1;
        }
        return;
    }
    if (ev->type == PURR_APPEV_PERM && ev->name != NULL && s_net_wait_perm) {
        const char *a = ev->name, *b = "network";
        while (*a != '\0' && *a == *b) {
            a++;
            b++;
        }
        if (*a == *b) {
            s_net_wait_perm = 0;
            s_net_denied = ev->arg == 0;
            s_dirty = 1;
        }
        return;
    }
    if (ev->type == PURR_APPEV_UI && ev->name != NULL && ev->name[0] == 'n' && ev->name[1] == 'e' && ev->name[2] == 't' && ev->name[3] == '\0' &&
        net != NULL && s_arena != NULL) {
        download_done(ev->arg != 0);
    }
}

static void on_destroy(int reason)
{
    (void)reason;
    stop_timer();
}

static const purr_app_table2_t s_table = {
    .base = {.abi_version = PURR_APP_ABI_VERSION_2, .on_create = on_create, .on_destroy = on_destroy},
    .on_resume = on_resume, .on_pause = on_pause, .on_event = on_event,
    .memory_needed = 8192, .kind = 3, .flags = 0,
};

__attribute__((used))
const purr_app_table_t *maps_entry(void)
{
    return &s_table.base;
}
