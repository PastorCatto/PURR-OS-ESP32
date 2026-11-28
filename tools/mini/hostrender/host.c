// Host renderer for the Mini's screens: the real mini_gfx.c / mini_fonts.c / mini_ui.c with the panel and the touch replaced by a frame buffer and a script of taps.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#include "mini_ui.h"
#include "mini_lcd.h"
#include "mini_touch.h"
#include "mini_gfx.h"
#include "mini_apps.h"
#include "purr_rdview.h"
#include "purr_px_pair.h"
#include "purr_rdterm.h"
int purr_demo_node_view(const uint8_t *frame, int n, int (*send)(void *sctx, const uint8_t *f, int len), void *sctx);   /* the pretend node of the VM (PurrOS/main/purr_demo_node.c) */
#define W 320
#define H 240
static uint16_t fb[W * H];
static int64_t clk;
int64_t esp_timer_get_time(void) { return clk += 2000; }
void vTaskDelay(int t) { (void)t; }
void mini_lcd_fill(int x, int y, int w, int h, uint16_t c) { for (int j = 0; j < h; j++) for (int i = 0; i < w; i++) if (x + i >= 0 && x + i < W && y + j >= 0 && y + j < H) fb[(y + j) * W + x + i] = c; }
void mini_lcd_write(int x, int y, int w, int h, const uint16_t *px) { for (int j = 0; j < h; j++) for (int i = 0; i < w; i++) if (x + i >= 0 && x + i < W && y + j >= 0 && y + j < H) fb[(y + j) * W + x + i] = px[j * w + i]; }
void mini_lcd_write_le(int x, int y, int w, int h, const uint8_t *le) { (void)x; (void)y; (void)w; (void)h; (void)le; }
void mini_lcd_backlight(int on) { (void)on; }
static void dump(const char *name)
{
    char path[200]; snprintf(path, sizeof(path), "%s.ppm", name);
    FILE *f = fopen(path, "wb"); fprintf(f, "P6\n%d %d\n255\n", W, H);
    for (int i = 0; i < W * H; i++) { uint16_t c = fb[i]; unsigned char rgb[3] = {((c >> 11) & 31) * 255 / 31, ((c >> 5) & 63) * 255 / 63, (c & 31) * 255 / 31}; fwrite(rgb, 1, 3, f); }
    fclose(f);
}
// the script: each entry is a tap; before it is delivered the screen as it stands is saved under its name
typedef struct { int x, y; const char *shot; } tap_t;
static tap_t *script; static int nscript, at, phase;
static const char *prefix = "out";
void mini_touch_read(mini_touch_t *t)
{
    if (at >= nscript) { t->down = false; exit(0); }
    if (phase == 0) { char n[256]; if (script[at].shot) { snprintf(n, sizeof(n), "%s-%s", prefix, script[at].shot); dump(n); } phase = 1; t->down = true; t->x = script[at].x; t->y = script[at].y; return; }
    phase = 0; at++; t->down = false;
}
esp_err_t mini_touch_init(void) { return 0; }
void mini_touch_read_raw(bool *d, int *x, int *y) { *d = false; *x = *y = 0; }
bool mini_touch_cal_load(void) { return true; }

// the pretend node also serves the device's own pages (purr_node_views.c): the host renderer has none
const purr_rdv_host_t *purr_node_views_host(void) { static purr_rdv_host_t h; return &h; }
// a pretend server for the apps scene: the kernel's pretend node answers the view requests, through a queue
static uint8_t rq[16][PURR_RDT_MAX_TEXT + 8]; static int rl[16], rn, rh;
static int rpush(void *c, const uint8_t *f, int n) { (void)c; memcpy(rq[rn], f, n); rl[rn++] = n; return 0; }
static uint32_t f_now(void *c) { (void)c; return (uint32_t)(clk / 1000); }
static void f_sleep(void *c, uint32_t ms) { (void)c; (void)ms; clk += 1000; }
static int f_send(void *c, const uint8_t id[8], uint8_t ch, const uint8_t *d, size_t n) { (void)c; (void)id; (void)ch; rn = rh = 0; purr_demo_node_view(d, (int)n, rpush, NULL); return 0; }
static int f_recv(void *c, const uint8_t id[8], uint8_t *ch, uint8_t *b, size_t cap) { (void)c; (void)id; if (rh >= rn) return 0; int n = rl[rh]; memcpy(b, rq[rh++], n < (int)cap ? n : (int)cap); *ch = PURR_PX_CH_TERMINAL; return n; }
static const purr_rdc_link_t fake_link = {f_now, f_sleep, f_send, f_recv};
void mini_link_rdc_init(mini_shell_io_t *io, purr_rdc_t *c) { (void)io; memset(c, 0, sizeof(*c)); c->link = &fake_link; }
static int lock_demo_check(const char *pw) { return pw[0] == 'm' && pw[1] == '\0'; }
int main(int argc, char **argv)
{
    const char *what = argc > 1 ? argv[1] : "home";
    if (argc > 2) prefix = argv[2];
    mini_home_t info = {NULL, "PURR-3F2A", "Home", true};
    if (strcmp(what, "home") == 0) {
        static tap_t s[] = {{60, 22 + 27 * 1 + 10, "home"}, {60, 22 + 27 * 4 + 10, "home-sel2"}, {250, 100, "home-sel5"}};
        script = s; nscript = 3; mini_ui_home(&info); dump("out-end");
    } else if (strcmp(what, "nohost") == 0) {
        mini_home_t n = {"Reconnecting to PURR-3F2A...", NULL, NULL, false};
        static tap_t s[] = {{250, 100, "nohost"}};
        script = s; nscript = 1; mini_ui_home(&n);
    } else if (strcmp(what, "settings") == 0) {
        static tap_t s[] = {{10, 230, "settings"}};
        script = s; nscript = 1; mini_ui_settings(true);
    } else if (strcmp(what, "apps") == 0) {
        static tap_t s[] = {{60, 22 + 27 * 0 + 10, "apps-list"}, {60, 22 + 27 * 1 + 10, "app-home"}, {10, 5, "app-detail"}, {10, 5, "app-home2"}, {10, 5, "apps-list2"}};
        script = s; nscript = 5;
        mini_shell_io_t io = {0}; io.sock = -1;
        mini_apps_run(&io);
    } else if (strcmp(what, "accent") == 0) {
        static tap_t s[] = {{12 + 76 * 2 + 10, 22 + 14 + 10, "accent-pick"}, {12 + 76 * 1 + 10, 22 + 14 + 64 + 10, "accent-pick2"}, {10, 230, "accent-end"}};
        script = s; nscript = 3; uint32_t rgb; mini_ui_accent(&rgb);
    } else if (strcmp(what, "soft") == 0) {
        static const char *hist[2] = {"node", "radio status"};
        static tap_t s[] = {{10, 225, "soft-up"}, {10, 225, "soft-up2"}, {10, 100, "soft-end"}};
        script = s; nscript = 3; char line[64]; mini_ui_text_soft("Terminal", "command (help lists them)", line, sizeof(line), hist, 2);
    } else if (strcmp(what, "lock") == 0) {
        static tap_t s[] = {{100, 100, "lock-screen"}, {208, 171, "lock-typing"}, {300, 200, "lock-done"}};
        script = s; nscript = 3; mini_ui_lock(lock_demo_check);
    } else if (strcmp(what, "code") == 0) {
        static tap_t s[] = {{10, 5, "pair"}};
        script = s; nscript = 1; mini_ui_code("PURR-3F2A", 482916, 0);
    }
    return 0;
}
int mini_wifi_scan(mini_ap_t *a, int n) { (void)a; (void)n; return 0; }
void mini_touch_cal_set(const mini_cal_t *c) { (void)c; }
