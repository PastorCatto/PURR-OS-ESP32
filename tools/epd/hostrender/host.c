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
static void status(epd_home_status_t *s)
{
    s->battery_pct = 78; s->battery_mv = 4120; s->free_kb = 212; s->psram_kb = 7000; s->uptime_s = 3725;
    snprintf(s->wifi, sizeof(s->wifi), "192.168.1.23"); snprintf(s->version, sizeof(s->version), "1.2.0");
}
static int get_mode(void) { return mode; }
static void set_mode(int m) { mode = m; }
static void clean(void) { cleans++; }
static int forced(void) { return 0; }
static int asked = 0;
static int first_run(void) { return !asked; }
static void first_done(void) { asked = 1; }
static const epd_home_ops_t ops = {status, get_mode, set_mode, clean, forced, first_run, first_done};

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
        {EPD_EV_NEXT, "02-home-next"}, {EPD_EV_SELECT, "03-display"}, {EPD_EV_NEXT, "04-display-next"}, {EPD_EV_SELECT, "05-display-gray-chosen"},
        {EPD_EV_BACK, "06-home-again"}, {EPD_EV_PREV, NULL}, {EPD_EV_SELECT, "07-status"}, {EPD_EV_BACK, NULL}, {EPD_EV_NEXT, NULL}, {EPD_EV_NEXT, NULL}, {EPD_EV_SELECT, "08-about"},
    };
    for (unsigned i = 0; i < sizeof(script) / sizeof(script[0]); i++) {
        if (epd_home_event(script[i].ev)) epd_home_draw();
        if (script[i].shot) dump(prefix, script[i].shot);
    }
    printf("mode %d, cleans %d\n", mode, cleans);
    return mode == 1 ? 0 : 1;      // the script chose Grayscale on the display page
}
