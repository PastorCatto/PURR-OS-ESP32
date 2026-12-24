// Host renderer for the Waveshare e-paper home (PurrOS/main/purr_epd_home.c): the real home code and the Mini's drawing code (mini_gfx.c, mini_fonts.c) onto a four-shade
// screen (purr_epd_quant.c), driven by a script of button events. Each "shot" saves the screen twice: in four shades (what the grayscale mode shows) and as the black and white
// bitmap of the standard mode. Build and run: see README.md.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "purr_epd_home.h"
#include "purr_epd_quant.h"
#include "mini_gfx.h"

static uint8_t packed[PURR_EPD_PACKED_BYTES];

// what the Mini's drawing code puts on "the panel"
void mini_lcd_fill(int x, int y, int w, int h, uint16_t c) { purr_epd_pack_fill(packed, x, y, w, h, purr_epd_level(c)); }
void mini_lcd_write(int x, int y, int w, int h, const uint16_t *px) { purr_epd_pack_blit(packed, x, y, w, h, px); }

static int mode = 0;
static int cleans = 0;
static int joined = 1, linked = 1, signed_in = 1;
static void status(epd_home_status_t *s)
{
    s->battery_pct = 78; s->battery_mv = 4120; s->free_kb = 212; s->psram_kb = 7000; s->uptime_s = 3725;
    snprintf(s->wifi, sizeof(s->wifi), "192.168.1.23"); snprintf(s->ssid, sizeof(s->ssid), "%s", joined ? "Home network" : ""); s->link = linked; s->signed_in = signed_in; snprintf(s->version, sizeof(s->version), "1.3");
    snprintf(s->name, sizeof(s->name), "%s", linked ? "PURR-9ba4" : "");
}
static int get_mode(void) { return mode; }
static void set_mode(int m) { mode = m; }
static void clean(void) { cleans++; }
static int forced(void) { return 0; }
static int asked = 0;
static int first_run(void) { return !asked; }
static void first_done(void) { asked = 1; }
static int answered = -1, busy = 0;
static int answer(int yes) { if (busy) return 0; answered = yes; return 1; }
static int readable = 1;                       // the device says no while the digits cannot have been read (just asked, or the panel is dead)
static int may_approve(void) { return readable; }
static int window_s = 0;                       // seconds left in the pairing window
static int pair_window(int seconds) { if (seconds != -1000) window_s = seconds; return window_s; }
static const epd_home_ops_t ops = {status, get_mode, set_mode, clean, forced, first_run, first_done, answer, may_approve, pair_window};

static void dump(const char *prefix, const char *name)
{
    static uint8_t mono[PURR_EPD_MONO_BYTES];
    purr_epd_to_mono(packed, mono, 0);
    char path[256];
    snprintf(path, sizeof(path), "%s-%s-gray.pgm", prefix, name);
    FILE *f = fopen(path, "wb"); fprintf(f, "P5\n200 200\n255\n");
    for (int y = 0; y < 200; y++) for (int x = 0; x < 200; x++) fputc(purr_epd_pack_get(packed, x, y) * 85, f);
    fclose(f);
    snprintf(path, sizeof(path), "%s-%s-mono.pgm", prefix, name);
    f = fopen(path, "wb"); fprintf(f, "P5\n200 200\n255\n");
    for (int y = 0; y < 200; y++) for (int x = 0; x < 200; x++) fputc((mono[y * 25 + x / 8] >> (7 - (x & 7))) & 1 ? 255 : 0, f);
    fclose(f);
}

int main(int argc, char **argv)
{
    const char *prefix = argc > 1 ? argv[1] : "out";
    memset(packed, 0xFF, sizeof(packed));
    epd_home_start(&ops);
    dump(prefix, "00-welcome");                 // the first start: the Display question
    if (epd_home_event(EPD_EV_BACK)) { return 3; }      // a hold does not skip it
    epd_home_event(EPD_EV_NEXT); epd_home_event(EPD_EV_NEXT);   // Standard (safest)
    epd_home_draw(); dump(prefix, "00-welcome-standard");
    epd_home_event(EPD_EV_SELECT);
    if (mode != 2 || !asked) { return 4; }
    mode = 0;
    epd_home_draw();
    dump(prefix, "01-home");
    // the script: events, and a shot name where a picture is wanted
    struct { int ev; const char *shot; } script[] = {
        {EPD_EV_NEXT, "02-home-next"}, {EPD_EV_SELECT, "03-wifi"}, {EPD_EV_BACK, NULL}, {EPD_EV_NEXT, NULL}, {EPD_EV_NEXT, NULL}, {EPD_EV_SELECT, "04-display"},
        {EPD_EV_NEXT, "05-display-next"}, {EPD_EV_SELECT, "06-display-gray-chosen"}, {EPD_EV_BACK, "07-home-again"}, {EPD_EV_PREV, NULL}, {EPD_EV_PREV, NULL},
        {EPD_EV_PREV, NULL}, {EPD_EV_SELECT, "08-status"}, {EPD_EV_BACK, NULL},
        {EPD_EV_NEXT, NULL}, {EPD_EV_NEXT, NULL}, {EPD_EV_NEXT, NULL}, {EPD_EV_NEXT, NULL}, {EPD_EV_SELECT, "09-about"}, {EPD_EV_BACK, NULL},
    };
    for (unsigned i = 0; i < sizeof(script) / sizeof(script[0]); i++) {
        if (epd_home_event(script[i].ev)) epd_home_draw();
        if (script[i].shot) dump(prefix, script[i].shot);
    }
    // the Wi-Fi page with no network, with and without pairing running
    joined = 0;
    epd_home_start(&ops);
    epd_home_event(EPD_EV_NEXT); epd_home_event(EPD_EV_SELECT);
    epd_home_draw(); dump(prefix, "14-wifi-none");
    linked = 0;
    epd_home_draw(); dump(prefix, "15-wifi-no-pairing");
    linked = 1; joined = 1;
    epd_home_start(&ops);
    // a pairing question over the home: BOOT tap says yes once; a long BOOT press is not an answer; either PWR press says no
    if (!epd_home_ask("PURR-12e4", 830054)) return 5;
    epd_home_draw(); dump(prefix, "10-pair");
    if (epd_home_live()) return 6;                                  // nothing redraws over the question
    if (epd_home_event(EPD_EV_PREV) || answered != -1) return 7;
    busy = 1;                                                       // an answer the link does not take leaves the question up
    if (epd_home_event(EPD_EV_SELECT) || answered != -1) return 14;
    busy = 0;
    if (!epd_home_event(EPD_EV_SELECT) || answered != 1) return 8;
    epd_home_draw(); dump(prefix, "11-pair-yes");
    answered = -1;
    if (epd_home_event(EPD_EV_SELECT) || answered != -1) return 9;   // answered once
    if (epd_home_ask("PURR-12e4", 830054)) return 10;               // the same question again changes nothing
    if (!epd_home_ask(0, -1)) return 11;
    epd_home_draw(); dump(prefix, "12-pair-gone");
    if (!epd_home_ask("PURR-8a01", 4207)) return 12;                 // a code with a leading zero keeps its six digits
    if (!epd_home_event(EPD_EV_BACK) || answered != 0) return 13;
    epd_home_draw(); dump(prefix, "13-pair-no");
    epd_home_ask(0, -1);
    // the Pair page: BOOT opens the window for a new device and closes it again; leaving the page closes it too
    epd_home_start(&ops);
    epd_home_event(EPD_EV_NEXT); epd_home_event(EPD_EV_NEXT); epd_home_event(EPD_EV_SELECT);
    epd_home_draw(); dump(prefix, "16-pair-page");
    if (window_s != 0 || !epd_home_live()) return 15;
    if (!epd_home_event(EPD_EV_SELECT) || window_s != EPD_PAIR_WINDOW_S) return 16;
    epd_home_draw(); dump(prefix, "17-pair-open");
    if (!epd_home_event(EPD_EV_SELECT) || window_s != 0) return 17;
    epd_home_event(EPD_EV_SELECT);
    if (!epd_home_event(EPD_EV_BACK) || window_s != 0) return 18;
    // a question whose digits could not have been read yet: "yes" is not taken, "no" is; answering closes the window
    epd_home_event(EPD_EV_SELECT); epd_home_event(EPD_EV_SELECT);      // back into the page (the Pair row is still chosen) and open
    if (window_s != EPD_PAIR_WINDOW_S) return 19;
    answered = -1; readable = 0;
    if (!epd_home_ask("PURR-12e4", 830054)) return 20;
    if (epd_home_event(EPD_EV_SELECT) || answered != -1 || window_s != EPD_PAIR_WINDOW_S) return 21;
    readable = 1;
    if (!epd_home_event(EPD_EV_SELECT) || answered != 1 || window_s != 0) return 22;
    epd_home_ask(0, -1);
    answered = -1; readable = 0;
    if (!epd_home_ask("PURR-12e4", 830054)) return 23;
    if (!epd_home_event(EPD_EV_NEXT) || answered != 0) return 24;
    epd_home_ask(0, -1);
    epd_home_event(EPD_EV_SELECT);                             // open again: a "no" keeps the window for the device that was meant
    window_s = EPD_PAIR_WINDOW_S;
    answered = -1;
    if (!epd_home_ask("PURR-55aa", 1) || !epd_home_event(EPD_EV_BACK) || answered != 0 || window_s != EPD_PAIR_WINDOW_S) return 26;
    epd_home_ask(0, -1);
    readable = 1;
    // without pairing, or with no network, the page says so
    linked = 0;
    epd_home_draw(); dump(prefix, "18-pair-no-pairing");
    if (!epd_home_event(EPD_EV_SELECT) || window_s != 0) return 25;    // any BOOT tap goes back
    linked = 1; joined = 0;
    epd_home_start(&ops);
    epd_home_event(EPD_EV_NEXT); epd_home_event(EPD_EV_NEXT); epd_home_event(EPD_EV_SELECT);
    epd_home_draw(); dump(prefix, "19-pair-no-wifi");
    joined = 1;
    // nobody signed in (a fresh board): the home says where to sign in, and the Pair page opens nothing
    signed_in = 0;
    window_s = 0;
    epd_home_start(&ops);
    epd_home_draw(); dump(prefix, "20-home-signed-out");
    epd_home_event(EPD_EV_NEXT); epd_home_event(EPD_EV_NEXT); epd_home_event(EPD_EV_SELECT);
    epd_home_draw(); dump(prefix, "21-pair-signed-out");
    if (!epd_home_event(EPD_EV_SELECT) || window_s != 0) return 27;    // a BOOT tap goes back, nothing opens
    signed_in = 1;
    printf("mode %d, cleans %d\n", mode, cleans);
    return mode == 1 ? 0 : 1;      // the script chose Grayscale on the display page
}
