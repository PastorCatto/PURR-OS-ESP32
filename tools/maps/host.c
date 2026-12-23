/*
 * host.c - the PC test of the Maps app (tools/maps/render.sh): the app's own code on a fake PURR with a simulated clock, a card folder and a pretend map
 * server folder. A script presses the game buttons and takes screenshots (PNG, twice the size). Built with the address and undefined-behaviour checkers, and
 * ends by feeding the tile reader and the renderer damaged tiles.
 *
 *   host SCENARIO CARD_DIR SERVER_DIR OUT_DIR        SCENARIO: city, wifi, nocard
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "map_draw.h"
#include "purr_app_abi.h"
#include "purr_catcalls.h"

#define W 320
#define H 240
#define URL "http://10.0.0.5:47802/"

const purr_app_table_t *maps_entry(void);

static uint16_t s_screen[W * H], *s_surface;
static uint32_t s_ms = 1000, s_buttons;
static const char *s_card, *s_server, *s_out, *s_scen;
static int s_failures;

#define CHECK(c, what) do { if (!(c)) { printf("FAIL: %s\n", what); s_failures++; } else { printf("ok: %s\n", what); } } while (0)

/* ---------------------------------------------------------------- screen */

static uint32_t crc(const uint8_t *p, size_t n, uint32_t c)
{
    for (size_t i = 0; i < n; i++) {
        c ^= p[i];
        for (int k = 0; k < 8; k++) {
            c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
        }
    }
    return c;
}

static void be32(FILE *f, uint32_t v)
{
    uint8_t b[4] = {(uint8_t)(v >> 24), (uint8_t)(v >> 16), (uint8_t)(v >> 8), (uint8_t)v};
    fwrite(b, 1, 4, f);
}

static void chunk(FILE *f, const char *type, const uint8_t *d, uint32_t n)
{
    be32(f, n);
    uint32_t c = crc((const uint8_t *)type, 4, 0xFFFFFFFFu);
    fwrite(type, 1, 4, f);
    if (n) {
        fwrite(d, 1, n, f);
        c = crc(d, n, c);
    }
    be32(f, c ^ 0xFFFFFFFFu);
}

static void shot(const char *name)
{
    int w = W * 2, h = H * 2;
    size_t raw = (size_t)h * (1 + (size_t)w * 3);
    uint8_t *img = malloc(raw), *z = malloc(raw + raw / 65535 * 5 + 16);
    size_t n = 0, o = 0;
    for (int y = 0; y < h; y++) {
        img[n++] = 0;
        for (int x = 0; x < w; x++) {
            uint16_t c = s_screen[(y / 2) * W + x / 2];
            img[n++] = (uint8_t)((c >> 11) * 255 / 31);
            img[n++] = (uint8_t)(((c >> 5) & 63) * 255 / 63);
            img[n++] = (uint8_t)((c & 31) * 255 / 31);
        }
    }
    z[o++] = 0x78;
    z[o++] = 0x01;
    for (size_t at = 0; at < raw;) {
        size_t len = raw - at > 65535 ? 65535 : raw - at;
        z[o++] = at + len == raw;
        z[o++] = (uint8_t)len;
        z[o++] = (uint8_t)(len >> 8);
        z[o++] = (uint8_t)~len;
        z[o++] = (uint8_t)(~len >> 8);
        memcpy(z + o, img + at, len);
        o += len;
        at += len;
    }
    uint32_t a = 1, b = 0;
    for (size_t i = 0; i < raw; i++) {
        a = (a + img[i]) % 65521;
        b = (b + a) % 65521;
    }
    uint32_t ad = b << 16 | a;
    z[o++] = (uint8_t)(ad >> 24);
    z[o++] = (uint8_t)(ad >> 16);
    z[o++] = (uint8_t)(ad >> 8);
    z[o++] = (uint8_t)ad;
    char path[600];
    snprintf(path, sizeof(path), "%s/%s.png", s_out, name);
    FILE *f = fopen(path, "wb");
    if (f) {
        fwrite("\x89PNG\r\n\x1a\n", 1, 8, f);
        uint8_t ihdr[13] = {0, 0, (uint8_t)(w >> 8), (uint8_t)w, 0, 0, (uint8_t)(h >> 8), (uint8_t)h, 8, 2, 0, 0, 0};
        chunk(f, "IHDR", ihdr, 13);
        chunk(f, "IDAT", z, (uint32_t)o);
        chunk(f, "IEND", NULL, 0);
        fclose(f);
    }
    free(img);
    free(z);
}

static int cc_lcd_write(int x, int y, int w, int h, const uint16_t *px) { (void)x; (void)y; (void)w; (void)h; (void)px; return 0; }
static uint32_t cc_buttons(void) { return s_buttons; }
static uint64_t cc_ticks(void) { return (uint64_t)s_ms * 1000; }
static void cc_quit(void) { printf("the app asked to close\n"); }
static uint16_t *cc_surface(int w, int h) { if (!s_surface) s_surface = calloc((size_t)w * (size_t)h, 2); return s_surface; }
static int s_presents;
static int cc_present(int x, int y, int w, int h) { (void)x; (void)y; (void)w; (void)h; memcpy(s_screen, s_surface, sizeof(s_screen)); s_presents++; return 0; }
static int cc_display(void) { return 0; }
static void *s_memory;
static void *cc_memory(uint32_t n) { if (!s_memory && n <= PURR_GAME_MEMORY_MAX) s_memory = calloc(1, n); return s_memory; }

static const purr_cc_game_t GAME = {.version = 3, .width = W, .height = H, .lcd_write = cc_lcd_write, .buttons = cc_buttons, .ticks_us = cc_ticks,
                                    .quit = cc_quit, .surface = cc_surface, .present = cc_present, .display = cc_display, .memory = cc_memory};

/* ---------------------------------------------------------------- timers, files, storage, network */

static int s_timer_id, s_timer_live;
static uint32_t s_timer_at;
static uint32_t cc_uptime(void) { return s_ms; }
static void cc_sleep(uint32_t ms) { s_ms += ms; }
static int cc_timer_start(uint32_t ms, int repeat) { (void)repeat; s_timer_live = 1; s_timer_at = s_ms + ms; return ++s_timer_id; }
static void cc_timer_cancel(int id) { (void)id; s_timer_live = 0; }
static const purr_cc_sched_t SCHED = {.version = 1, .uptime_ms = cc_uptime, .sleep_ms = cc_sleep, .timer_start = cc_timer_start, .timer_cancel = cc_timer_cancel};

static int card_path(const char *path, char *out, size_t cap)
{
    if (s_card == NULL || strncmp(path, "/sd/purr/maps/", 14) != 0) {
        return -1;
    }
    snprintf(out, cap, "%s/%s", s_card, path + 14);
    return 0;
}

static int cc_read(const char *path, uint32_t offset, void *buf, size_t len)
{
    char p[600];
    FILE *f = card_path(path, p, sizeof(p)) == 0 ? fopen(p, "rb") : NULL;
    if (!f) {
        return PURR_FILES_BAD;
    }
    fseek(f, (long)offset, SEEK_SET);
    int n = (int)fread(buf, 1, len, f);
    fclose(f);
    return n;
}

static int s_card_writes;
static int cc_write(const char *path, const void *data, uint32_t len)
{
    char p[600];
    FILE *f = card_path(path, p, sizeof(p)) == 0 ? fopen(p, "wb") : NULL;
    if (!f) {
        return PURR_FILES_BAD;
    }
    fwrite(data, 1, len, f);
    fclose(f);
    s_card_writes++;
    return PURR_FILES_OK;
}

static const purr_cc_files_t FILES = {.version = 2, .read = cc_read, .write = cc_write};

static struct { char name[32]; uint8_t data[256]; size_t len; int used; } s_store[4];
static struct { int file; size_t pos; int flags; } s_h[4];
static int st_find(const char *name)
{
    for (int i = 0; i < 4; i++) {
        if (s_store[i].used && strcmp(s_store[i].name, name) == 0) {
            return i;
        }
    }
    return -1;
}
static int st_open(const char *path, int flags)
{
    int f = st_find(path);
    if (f < 0) {
        if (!(flags & PURR_CC_O_CREATE)) {
            return -1;
        }
        for (f = 0; f < 3 && s_store[f].used; f++) { }
        s_store[f].used = 1;
        snprintf(s_store[f].name, sizeof(s_store[f].name), "%s", path);
        s_store[f].len = 0;
    }
    if (flags & PURR_CC_O_TRUNC) {
        s_store[f].len = 0;
    }
    s_h[0].file = f;
    s_h[0].pos = 0;
    return 0;
}
static int st_read(int h, void *buf, size_t len)
{
    size_t left = s_store[s_h[h].file].len - s_h[h].pos, n = len < left ? len : left;
    memcpy(buf, s_store[s_h[h].file].data + s_h[h].pos, n);
    s_h[h].pos += n;
    return (int)n;
}
static int st_write(int h, const void *buf, size_t len)
{
    if (s_h[h].pos + len > sizeof(s_store[0].data)) {
        return -1;
    }
    memcpy(s_store[s_h[h].file].data + s_h[h].pos, buf, len);
    s_h[h].pos += len;
    s_store[s_h[h].file].len = s_h[h].pos;
    return (int)len;
}
static int st_close(int h) { (void)h; return 0; }
static const purr_cc_storage_t STORE = {.version = 1, .open = st_open, .read = st_read, .write = st_write, .close = st_close};

static int s_perm, s_perm_asked, s_gets, s_net_busy, s_net_ok;
static uint32_t s_net_at;
static uint8_t s_body[PURR_NET_MAX];
static uint32_t s_body_len;
static int n_online(void) { return 1; }
static int n_get(const char *url)
{
    if (strncmp(url, URL, strlen(URL)) != 0) {
        printf("unexpected address %s\n", url);
        return PURR_NET_BAD;
    }
    if (!s_perm) {
        s_perm_asked = 1;
        return PURR_NET_ASK;
    }
    if (s_net_busy) {
        return PURR_NET_BUSY;
    }
    char p[600];
    snprintf(p, sizeof(p), "%s/%s", s_server, url + strlen(URL));
    FILE *f = fopen(p, "rb");
    s_net_ok = f != NULL;
    s_body_len = f ? (uint32_t)fread(s_body, 1, sizeof(s_body), f) : 0;
    if (f) {
        fclose(f);
    }
    s_net_busy = 1;
    s_net_at = s_ms + 300;
    s_gets++;
    return PURR_NET_OK;
}
static int n_status(uint32_t *len) { *len = s_body_len; return s_net_busy || !s_net_ok ? PURR_NET_BAD : PURR_NET_OK; }
static int n_read(void *buf, uint32_t cap) { if (cap < s_body_len) return PURR_NET_BAD; memcpy(buf, s_body, s_body_len); return (int)s_body_len; }
static int n_error(char *out, size_t cap) { snprintf(out, cap, "no"); return 2; }
static const purr_cc_net_t NET = {.version = 1, .online = n_online, .get = n_get, .status = n_status, .read = n_read, .error = n_error};

static int s_loc_rc = PURR_LOC_ASK, s_loc_calls;
static purr_cc_fix_t s_loc_fix = {.lat_e7 = 407060000, .lon_e7 = -740100000, .speed_mmps = 1400, .course_cdeg = 4500, .age_ms = 200};
static int l_get(purr_cc_fix_t *out) { s_loc_calls++; if (s_loc_rc == PURR_LOC_FIX) *out = s_loc_fix; return s_loc_rc; }
static const purr_cc_location_t LOC = {.version = 1, .get = l_get};
#define ME_PIXEL ((uint16_t)(((26 & 0xF8) << 8) | ((115 & 0xFC) << 3) | (232 >> 3)))
static int me_at_centre(void) { return s_screen[(H / 2) * W + W / 2] == ME_PIXEL; }
static int me_pixels(void) { int n = 0; for (int i = 0; i < W * H; i++) n += s_screen[i] == ME_PIXEL; return n; }

static const void *catcall(const char *name, uint32_t v)
{
    (void)v;
    return !strcmp(name, "game") ? (const void *)&GAME : !strcmp(name, "sched") ? (const void *)&SCHED : !strcmp(name, "files") ? (const void *)&FILES
         : !strcmp(name, "storage") ? (const void *)&STORE : !strcmp(name, "net") ? (const void *)&NET : !strcmp(name, "location") ? (const void *)&LOC : NULL;
}

/* ---------------------------------------------------------------- running */

static const purr_app_table2_t *s_app;
static int s_grant_after = -1;

static void event(int type, int arg, const char *name)
{
    purr_app_event_t e = {(uint32_t)type, arg, name, NULL};
    s_app->on_event(&e);
}

static void run(uint32_t ms)
{
    for (uint32_t end = s_ms + ms; s_ms < end; s_ms += 10) {
        if (s_perm_asked && !s_perm && s_grant_after >= 0 && s_grant_after-- == 0) {
            s_perm = 1;
            event(PURR_APPEV_PERM, 1, "network");
        }
        if (s_net_busy && s_ms >= s_net_at) {
            s_net_busy = 0;
            event(PURR_APPEV_UI, s_net_ok ? 0 : 1, "net");
        }
        if (s_timer_live && s_ms >= s_timer_at) {
            s_timer_live = 0;
            event(PURR_APPEV_TIMER, s_timer_id, NULL);
        }
    }
}

static void press(uint32_t button, uint32_t ms)
{
    s_buttons = button;
    run(ms);
    s_buttons = 0;
    run(120);
}

/* ---------------------------------------------------------------- damaged tiles */

static void fuzz(void)
{
    char path[600], text[64] = "";
    double lat = 0, lon = 0, x = 0, y = 0;
    snprintf(path, sizeof(path), "%s/start.txt", s_server);
    FILE *f = fopen(path, "rb");
    if (f) {
        if (fgets(text, sizeof(text), f) && sscanf(text, "%lf %lf", &lat, &lon) == 2) {
            md_world(lat, lon, &x, &y);
        }
        fclose(f);
    }
    snprintf(path, sizeof(path), "%s/z15-%d-%d.pmt", s_server, (int)x, (int)y);
    f = fopen(path, "rb");
    CHECK(f != NULL, "a tile to damage");
    if (!f) {
        return;
    }
    static uint8_t good[200000];
    uint32_t len = (uint32_t)fread(good, 1, sizeof(good), f);
    fclose(f);
    static uint16_t fb[W * H];
    static md_ref_t refs[4000];
    md_target_t t = {fb, W, H, refs, 4000};
    unsigned seed = 12345;
    int accepted = 0;
    for (int round = 0; round < 600; round++) {
        uint32_t cut = len;
        if (round % 5 == 0) {
            seed = seed * 1103515245u + 12345u;
            cut = seed % (len + 1);
        }
        uint8_t *d = malloc(cut ? cut : 1);                 /* exactly as long, so a read past the end is caught */
        memcpy(d, good, cut);
        for (int k = 0; k < round % 40 && cut > 20; k++) {
            seed = seed * 1103515245u + 12345u;
            uint32_t at = 16 + (seed >> 8) % (cut - 16);
            seed = seed * 1103515245u + 12345u;
            d[at] = (uint8_t)(seed >> 16);
        }
        int z;
        uint32_t tx, ty;
        if (md_tile_check(d, cut, &z, &tx, &ty) == 0) {
            md_tile_t tile = {d, cut, (uint32_t)x, (uint32_t)y, 15};
            md_view_t v = {x, y, (float)(round % 7), round % 3 ? 0.9f : 1.5708f, (float)(60 + round % 900)};
            md_render(&t, &v, &tile, 1);
            accepted++;
        }
        free(d);
    }
    printf("ok: %d damaged tiles drawn without a bad memory access, the rest refused\n", accepted);
}

int main(int argc, char **argv)
{
    if (argc != 5) {
        fprintf(stderr, "usage: host SCENARIO CARD_DIR SERVER_DIR OUT_DIR\n");
        return 2;
    }
    s_scen = argv[1];
    s_card = strcmp(argv[2], "-") ? argv[2] : NULL;
    s_server = argv[3];
    s_out = argv[4];
    printf("-- %s\n", s_scen);
    s_app = (const purr_app_table2_t *)maps_entry();
    purr_app_env_t env = {0};
    env.catcall_get = catcall;
    CHECK(s_app->base.on_create(&env, NULL, 0) == 0, "starts");
    s_app->on_resume();

    if (!strcmp(s_scen, "city")) {
        run(2500);
        shot("01-city");
        CHECK(s_presents > 0, "drew a picture");
        press(PURR_GBTN_Y, 50);
        press(PURR_GBTN_Y, 50);
        run(800);
        shot("02-closer");
        press(PURR_GBTN_R, 500);
        press(PURR_GBTN_UP, 250);
        run(800);
        shot("03-turned");
        press(PURR_GBTN_START, 50);
        run(800);
        shot("04-flat");
        press(PURR_GBTN_START, 50);
        press(PURR_GBTN_X, 50);
        press(PURR_GBTN_X, 50);
        press(PURR_GBTN_X, 50);
        press(PURR_GBTN_X, 50);
        press(PURR_GBTN_B, 50);
        run(1500);
        shot("05-further");
        press(PURR_GBTN_X, 50);
        press(PURR_GBTN_X, 50);
        run(1500);
        shot("06-overview");
        CHECK(s_gets == 0, "nothing fetched when the card has the map");
        s_app->on_pause();
        CHECK(st_find("view.bin") >= 0, "the view is kept");
    } else if (!strcmp(s_scen, "wifi")) {
        s_grant_after = 150;
        run(600);
        shot("07-asking");
        CHECK(s_perm_asked, "asked for the network first");
        CHECK(s_gets == 0, "nothing fetched before the answer");
        run(1200);
        shot("08-downloading");
        run(6000);
        shot("09-downloaded");
        CHECK(s_gets > 0, "fetched tiles");
        CHECK(s_card_writes > 0 && s_card_writes <= s_gets, "kept them on the card");
        press(PURR_GBTN_SELECT, 50);
        press(PURR_GBTN_RIGHT, 50);
        press(PURR_GBTN_UP, 50);
        run(200);
        shot("10-server");
        press(PURR_GBTN_SELECT, 50);
        int f = st_find("server.txt");
        CHECK(f >= 0 && s_store[f].len == strlen("http://10.1.0.5:47802") && memcmp(s_store[f].data, "http://10.1.0.5:47802", s_store[f].len) == 0,
              "the typed server address is kept");
    } else if (!strcmp(s_scen, "gps")) {
        run(2500);
        CHECK(s_loc_calls == 0 && me_pixels() == 0, "the GPS is not read until asked for");
        press(PURR_GBTN_A, 50);
        run(300);
        CHECK(s_loc_calls >= 1, "L asks for the position");
        shot("12-allow");
        s_loc_rc = PURR_LOC_FIX;
        event(PURR_APPEV_PERM, 1, "location");
        run(800);
        shot("13-found");
        CHECK(me_at_centre(), "the view is on this device");
        s_loc_fix.lat_e7 += 5400;                                       /* 60 m north */
        s_loc_fix.course_cdeg = 0;
        int before = s_loc_calls;
        run(4500);
        CHECK(s_loc_calls >= before + 1 && me_at_centre(), "followed");
        shot("14-followed");
        press(PURR_GBTN_UP, 250);
        run(2500);
        CHECK(!me_at_centre() && me_pixels() > 0, "moving the map stops following; the dot stays where it is");
        shot("15-panned");
        s_loc_rc = PURR_LOC_DENIED;
        press(PURR_GBTN_A, 50);
        run(300);
        before = s_loc_calls;
        run(8000);
        CHECK(s_loc_calls == before, "refused: not asked again");
        shot("16-refused");
    } else {
        run(3000);
        shot("11-nothing");
        CHECK(s_gets == 0 && !s_perm_asked, "no server set: nothing is asked or fetched");
        fuzz();
    }
    s_app->base.on_destroy(0);
    printf("%s\n", s_failures ? "FAILED" : "all checks ok");
    return s_failures != 0;
}
