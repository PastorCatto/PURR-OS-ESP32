/* mini_ui.c - see mini_ui.h. The Click Wheel look at the CYD's size: a silver bar, white rows with a hair line, the chosen row in the accent, silver keys. */
#include "mini_ui.h"

#include <stdio.h>
#include <string.h>

#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "mini_board.h"
#include "mini_gfx.h"
#include "mini_lcd.h"
#include "mini_logo.h"
#include "mini_touch.h"

#define BAR_H 22
#define ROW_H 26

static void bar(const char *title)
{
    mini_fill_gradient(0, 0, MINI_W, BAR_H - 2, MINI_SILVER0, MINI_SILVER1);
    mini_fill(0, BAR_H - 2, MINI_W, 1, MINI_EDGE);
    mini_fill(0, BAR_H - 1, MINI_W, 1, MINI_HAIR);
    mini_draw_text_in(0, 2, MINI_W, 1, &mini_font_row, title, MINI_INK, mini_mix(MINI_SILVER0, MINI_SILVER1, 100));
}

void mini_ui_status(const char *title, const char *line1, const char *line2)
{
    mini_fill(0, 0, MINI_W, MINI_H, MINI_WHITE);
    bar(title);
    if (line1 != NULL) {
        mini_draw_text_in(10, 90, MINI_W - 20, 1, &mini_font_title, line1, MINI_INK, MINI_WHITE);
    }
    if (line2 != NULL) {
        mini_draw_text_in(10, 124, MINI_W - 20, 1, &mini_font_row, line2, MINI_DIM, MINI_WHITE);
    }
}

static int (*s_irq)(void);

void mini_ui_set_interrupt(int (*fn)(void)) { s_irq = fn; }

bool mini_ui_tap(int *x, int *y, int timeout_ms)
{
    int64_t t0 = esp_timer_get_time();
    mini_touch_t t;
    int lx = 0, ly = 0, seen = 0;
    for (;;) {
        mini_touch_read(&t);
        if (t.down) {
            seen = 1;
            lx = t.x;
            ly = t.y;
        } else if (seen) {
            *x = lx;
            *y = ly;
            vTaskDelay(pdMS_TO_TICKS(30));                       /* a settle after the lift */
            return true;
        }
        if (timeout_ms > 0 && (esp_timer_get_time() - t0) / 1000 > timeout_ms) {
            return false;
        }
        vTaskDelay(pdMS_TO_TICKS(15));
    }
}

/* A tap, with the interrupt asked in between: true with x = y = -1 when the interrupt took over the screen (the caller draws its screen again). */
static bool tap_irq(int *x, int *y, int timeout_ms)
{
    int64_t t0 = esp_timer_get_time();
    for (;;) {
        if (mini_ui_tap(x, y, 200)) {
            return true;
        }
        if (s_irq != NULL && s_irq()) {
            *x = *y = -1;
            return true;
        }
        if (timeout_ms > 0 && (esp_timer_get_time() - t0) / 1000 >= timeout_ms) {
            return false;
        }
    }
}

/* ---------------------------------------------------------------- the Wi-Fi list */

#define LIST_ROWS 7
#define BTN_Y (MINI_H - 28)

static void button(int x, int w, const char *label)
{
    mini_fill_gradient(x + 2, BTN_Y + 2, w - 4, 24, MINI_KEY0, MINI_KEY1);
    mini_frame(x + 2, BTN_Y + 2, w - 4, 24, MINI_EDGE);
    mini_draw_text_in(x + 3, BTN_Y + 5, w - 6, 1, &mini_font_row, label, MINI_INK, mini_mix(MINI_KEY0, MINI_KEY1, 128));
}

static void draw_list(const mini_ap_t *aps, int n, int first, int chosen)
{
    for (int r = 0; r < LIST_ROWS; r++) {
        int i = first + r, y = BAR_H + r * ROW_H;
        if (i >= n) {
            mini_fill(0, y, MINI_W, ROW_H, MINI_WHITE);
            continue;
        }
        int sel = i == chosen;
        if (sel) {
            mini_fill_gradient(0, y, MINI_W, ROW_H - 1, MINI_ACCENT_LIGHT, MINI_ACCENT_DARK);
        } else {
            mini_fill(0, y, MINI_W, ROW_H - 1, MINI_WHITE);
        }
        mini_fill(0, y + ROW_H - 1, MINI_W, 1, sel ? MINI_ACCENT_DARK : MINI_HAIR);
        uint16_t bg = sel ? mini_mix(MINI_ACCENT_LIGHT, MINI_ACCENT_DARK, 128) : MINI_WHITE;
        char name[40];
        snprintf(name, sizeof(name), "%.30s", aps[i].ssid);
        mini_draw_text_in(10, y + 5, MINI_W - 80, 0, &mini_font_row, name, sel ? MINI_WHITE : MINI_INK, bg);
        char info[16];
        snprintf(info, sizeof(info), "%s%d", aps[i].secure ? "locked  " : "", aps[i].rssi);
        mini_draw_text_in(MINI_W - 72, y + 7, 64, 2, &mini_font_small, info, sel ? MINI_WHITE : MINI_DIM, bg);
    }
}

bool mini_ui_pick_network(mini_ap_t *out)
{
    static mini_ap_t aps[24];
    for (;;) {
        mini_ui_status("Wi-Fi", "Looking for networks", "a few seconds");
        int n = mini_wifi_scan(aps, 24);
        int first = 0;
        mini_fill(0, 0, MINI_W, MINI_H, MINI_WHITE);
        bar(n > 0 ? "Choose a network" : "No networks found");
        draw_list(aps, n, first, -1);
        int bw = MINI_W / 3;
        button(0, bw, "Rescan");
        button(bw, bw, "Up");
        button(2 * bw, bw, "Down");
        for (;;) {
            int x, y;
            mini_ui_tap(&x, &y, 0);
            if (y < BAR_H) {
                return false;                                    /* the bar is Back */
            }
            if (y >= BTN_Y) {
                if (x < bw) {
                    break;                                       /* rescan */
                }
                if (x < 2 * bw && first > 0) {
                    first = first >= LIST_ROWS ? first - LIST_ROWS : 0;
                } else if (x >= 2 * bw && first + LIST_ROWS < n) {
                    first += LIST_ROWS;
                }
                draw_list(aps, n, first, -1);
            } else if (y >= BAR_H) {
                int i = first + (y - BAR_H) / ROW_H;
                if (i < n && (y - BAR_H) / ROW_H < LIST_ROWS) {
                    draw_list(aps, n, first, i);
                    vTaskDelay(pdMS_TO_TICKS(150));
                    *out = aps[i];
                    return true;
                }
            }
        }
    }
}

/* ---------------------------------------------------------------- the keyboard */

typedef struct { const char *label; int cols; char kind; } key_t_;           /* kind: 0 a character, 's' shift, 'd' delete, 'm' symbols, 'o' OK, ' ' space, 'b' back */

static const char *k_lower[4] = {"1234567890", "qwertyuiop", "asdfghjkl-", "zxcvbnm._@"};
static const char *k_upper[4] = {"1234567890", "QWERTYUIOP", "ASDFGHJKL_", "ZXCVBNM.,@"};
static const char *k_symbol[4] = {"1234567890", "!#$%&*()/:", ";=+?[]{}\\'", "~^<>|\"`,. "};

#define KEY_W 32
#define KEY_H 29
#define KB_Y 70
#define FIELD_Y 28

static void draw_key(int x, int y, int w, const char *label, int pressed)
{
    uint16_t a = pressed ? MINI_ACCENT_LIGHT : MINI_KEY0, b = pressed ? MINI_ACCENT_DARK : MINI_KEY1;
    mini_fill_gradient(x + 1, y + 1, w - 2, KEY_H - 2, a, b);
    mini_frame(x, y, w, KEY_H, pressed ? MINI_ACCENT_DARK : MINI_EDGE);
    mini_draw_text_in(x + 1, y + 6, w - 2, 1, &mini_font_row, label, pressed ? MINI_WHITE : MINI_INK, mini_mix(a, b, 128));
}

static void draw_keyboard(int mode)
{
    const char **rows = mode == 1 ? k_upper : (mode == 2 ? k_symbol : k_lower);
    for (int r = 0; r < 4; r++) {
        for (int c = 0; c < 10; c++) {
            char s[2] = {rows[r][c], 0};
            draw_key(c * KEY_W, KB_Y + r * KEY_H, KEY_W, s, 0);
        }
    }
    int y = KB_Y + 4 * KEY_H;
    draw_key(0, y, 64, mode == 1 ? "abc" : "ABC", 0);
    draw_key(64, y, 64, mode == 2 ? "abc" : "?123", 0);
    draw_key(128, y, 96, "space", 0);
    draw_key(224, y, 48, "del", 0);
    draw_key(272, y, 48, "OK", 0);
}

static void draw_field(const char *prompt, const char *pass, int show)
{
    mini_fill(0, BAR_H, MINI_W, 46, MINI_WHITE);
    char s[48];
    snprintf(s, sizeof(s), "%.46s", prompt);
    mini_draw_text_in(10, BAR_H + 2, MINI_W - 20, 0, &mini_font_small, s, MINI_DIM, MINI_WHITE);
    mini_frame(8, FIELD_Y + 12, MINI_W - 16, 28, MINI_EDGE);
    char shown[72];
    int n = (int)strlen(pass);
    if (show) {
        snprintf(shown, sizeof(shown), "%.60s", pass);
    } else {
        if (n > 40) {
            n = 40;
        }
        memset(shown, '*', (size_t)n);
        shown[n] = '\0';
    }
    mini_draw_text_in(12, FIELD_Y + 17, MINI_W - 24, 0, &mini_font_row, shown, MINI_INK, MINI_WHITE);
}

/* The keyboard, for any text: `title` in the bar, `prompt` over the box, the result in pass (cap bytes). secret = shown as stars until the right end of the box is tapped. false if the person goes back. */
/* The soft-key row under the keyboard (the Terminal's): Up and Down walk the lines typed before, the others type a character a shell needs often. */
#define SOFT_Y (KB_Y + 5 * KEY_H + 1)
static const char k_soft[8][3] = {"Up", "Dn", "/", "-", ".", "|", "~", ">"};

static void draw_soft(void)
{
    for (int i = 0; i < 8; i++) {
        mini_fill_gradient(i * 40 + 1, SOFT_Y + 1, 38, 22, MINI_KEY0, MINI_KEY1);
        mini_frame(i * 40, SOFT_Y, 40, 24, MINI_EDGE);
        mini_draw_text_in(i * 40 + 1, SOFT_Y + 4, 38, 1, &mini_font_row, k_soft[i], MINI_INK, mini_mix(MINI_KEY0, MINI_KEY1, 128));
    }
}

static bool text_impl(const char *title, const char *prompt, char *pass, int cap, bool secret, const char *const *hist, int nhist)
{
    int mode = 0, show = secret ? 0 : 1, hpos = nhist;                     /* hpos: where in the history Up and Down are (nhist: past the newest, an empty line) */
    pass[0] = '\0';
    mini_fill(0, 0, MINI_W, MINI_H, MINI_WHITE);
    bar(title);
    draw_field(prompt, pass, show);
    draw_keyboard(mode);
    if (hist != NULL) {
        draw_soft();
    }
    for (;;) {
        int x, y;
        mini_ui_tap(&x, &y, 0);
        int n = (int)strlen(pass);
        if (y < BAR_H) {
            return false;                                        /* the bar is Back */
        }
        if (hist != NULL && y >= SOFT_Y) {
            int k = x / 40;
            if (k == 0 && hpos > 0) {
                hpos--;
                snprintf(pass, (size_t)cap, "%s", hist[hpos]);
            } else if (k == 1 && hpos < nhist) {
                hpos++;
                snprintf(pass, (size_t)cap, "%s", hpos < nhist ? hist[hpos] : "");
            } else if (k >= 2 && k < 8 && n < cap - 1) {
                pass[n] = k_soft[k][0];
                pass[n + 1] = '\0';
            }
            draw_field(prompt, pass, show);
            continue;
        }
        if (y >= FIELD_Y + 10 && y < FIELD_Y + 42 && x > MINI_W - 60) {
            show = !show;                                        /* the right end of the box shows or hides the typing */
            draw_field(prompt, pass, show);
            continue;
        }
        if (y < KB_Y) {
            continue;
        }
        int row = (y - KB_Y) / KEY_H;
        if (row < 4) {
            int col = x / KEY_W;
            const char **rows = mode == 1 ? k_upper : (mode == 2 ? k_symbol : k_lower);
            if (col < 10 && n < cap - 1) {
                pass[n] = rows[row][col];
                pass[n + 1] = '\0';
                if (mode == 1) {
                    mode = 0;                                    /* one capital, then back to lower case */
                    draw_keyboard(mode);
                }
            }
        } else if (row == 4) {
            if (x < 64) {
                mode = mode == 1 ? 0 : 1;
                draw_keyboard(mode);
            } else if (x < 128) {
                mode = mode == 2 ? 0 : 2;
                draw_keyboard(mode);
            } else if (x < 224) {
                if (n < cap - 1) {
                    pass[n] = ' ';
                    pass[n + 1] = '\0';
                }
            } else if (x < 272) {
                if (n > 0) {
                    pass[n - 1] = '\0';
                }
            } else {
                return true;
            }
        }
        draw_field(prompt, pass, show);
    }
}

bool mini_ui_text(const char *title, const char *prompt, char *pass, int cap, bool secret) { return text_impl(title, prompt, pass, cap, secret, NULL, 0); }

bool mini_ui_text_soft(const char *title, const char *prompt, char *pass, int cap, const char *const *hist, int nhist)
{
    return text_impl(title, prompt, pass, cap, false, hist, nhist);
}

bool mini_ui_password(const char *ssid, char *pass, int cap)
{
    char prompt[48];
    snprintf(prompt, sizeof(prompt), "Password for %.26s", ssid);
    return mini_ui_text("Wi-Fi password", prompt, pass, cap, true);
}

/* ---------------------------------------------------------------- touch calibration */

static void cross(int x, int y, uint16_t c)
{
    mini_fill(x - 12, y - 1, 25, 3, c);
    mini_fill(x - 1, y - 12, 3, 25, c);
}

static void raw_tap(int *rx, int *ry)
{
    bool d, seen = false;
    int x, y, lx = 0, ly = 0;
    for (;;) {
        mini_touch_read_raw(&d, &x, &y);
        if (d) {
            seen = true;
            lx = x;
            ly = y;
        } else if (seen) {
            *rx = lx;
            *ry = ly;
            vTaskDelay(pdMS_TO_TICKS(200));
            return;
        }
        vTaskDelay(pdMS_TO_TICKS(15));
    }
}

static int iabs(int v) { return v < 0 ? -v : v; }

void mini_ui_calibrate(void)
{
    static const int px[4] = {MINI_CAL_INSET, MINI_W - MINI_CAL_INSET, MINI_CAL_INSET, MINI_W - MINI_CAL_INSET};
    static const int py[4] = {MINI_CAL_INSET, MINI_CAL_INSET, MINI_H - MINI_CAL_INSET, MINI_H - MINI_CAL_INSET};
    for (;;) {
        int rx[4], ry[4];
        for (int i = 0; i < 4; i++) {
            mini_fill(0, 0, MINI_W, MINI_H, MINI_WHITE);
            mini_draw_text_in(10, 90, MINI_W - 20, 1, &mini_font_title, "Touch calibration", MINI_INK, MINI_WHITE);
            char m[40];
            snprintf(m, sizeof(m), "Tap the cross  (%d of 4)", i + 1);
            mini_draw_text_in(10, 124, MINI_W - 20, 1, &mini_font_row, m, MINI_DIM, MINI_WHITE);
            cross(px[i], py[i], MINI_ACCENT);
            raw_tap(&rx[i], &ry[i]);
        }
        /* the screen x runs from the first corner to the second: whichever panel axis moves most that way is the screen's x */
        int swap = iabs(ry[1] - ry[0]) > iabs(rx[1] - rx[0]);
        int ax[4], ay[4];
        for (int i = 0; i < 4; i++) {
            ax[i] = swap ? ry[i] : rx[i];
            ay[i] = swap ? rx[i] : ry[i];
        }
        mini_cal_t c = {.valid = 1, .swap = swap, .ax0 = (ax[0] + ax[2]) / 2, .ax1 = (ax[1] + ax[3]) / 2, .ay0 = (ay[0] + ay[1]) / 2, .ay1 = (ay[2] + ay[3]) / 2};
        if (iabs(c.ax1 - c.ax0) < 100 || iabs(c.ay1 - c.ay0) < 80) {
            mini_ui_status("Touch calibration", "That did not look right", "tap the crosses again");
            vTaskDelay(pdMS_TO_TICKS(1500));
            continue;
        }
        mini_touch_cal_set(&c);
        mini_ui_status("Touch calibration", "Done", "tap anywhere to go on");
        int x, y;
        mini_ui_tap(&x, &y, 4000);
        return;
    }
}

/* ---------------------------------------------------------------- the main menu and the searching screen */

#define HOME_ROW_H 27
#define HOME_LIST_W 176                 /* 55% of the screen: the list; the rest is the preview pane (the iPod Video look of the drafts) */

/* three bars of rising height, filled when the network is up */
static void wifi_bars(int x, int y, bool up)
{
    for (int i = 0; i < 3; i++) {
        int h = 5 + i * 4;
        mini_fill(x + i * 6, y + 13 - h, 4, h, up ? MINI_INK : MINI_EDGE);
    }
}

static void menu_bar(const mini_home_t *info)
{
    mini_fill_gradient(0, 0, MINI_W, BAR_H - 2, MINI_SILVER0, MINI_SILVER1);
    mini_fill(0, BAR_H - 2, MINI_W, 1, MINI_EDGE);
    mini_fill(0, BAR_H - 1, MINI_W, 1, MINI_HAIR);
    uint16_t bg = mini_mix(MINI_SILVER0, MINI_SILVER1, 100);
    wifi_bars(8, 3, info->wifi != NULL);
    mini_draw_text_in(70, 2, MINI_W - 140, 1, &mini_font_row, "PURR OS", MINI_INK, bg);
    if (info->host != NULL) {
        char t[24];
        snprintf(t, sizeof(t), "%.14s", info->host);
        int w = mini_text_width(&mini_font_small, t);
        mini_fill(MINI_W - w - 20, 8, 6, 6, info->host_online ? MINI_GOOD : MINI_EDGE);
        mini_draw_text_in(MINI_W - w - 10, 5, w + 6, 2, &mini_font_small, t, MINI_INK, bg);
    }
}

static const char *k_home_name[7] = {"Virtual display", "Images", "Music", "Video", "Settings", "Mini PDA", "Server Tools"};
static const uint16_t k_home_tile[7] = {MINI_RGB(0x1B, 0x58, 0xC0), MINI_RGB(0x6B, 0x7A, 0x94), MINI_RGB(0xB0, 0x50, 0x21), MINI_RGB(0x2F, 0x9E, 0x6B), MINI_RGB(0x6B, 0x7A, 0x94), MINI_RGB(0x4A, 0x51, 0x5D), MINI_RGB(0x17, 0x6B, 0x5F)};

/* one row: its name and a chevron, nothing under the name (no summaries, owner 2026-11-26); the chosen row is the accent gradient */
static void home_row(int top, int id, int pos, int selected)
{
    int y = top + pos * HOME_ROW_H;
    uint16_t bg = MINI_WHITE;
    if (selected) {
        mini_fill_gradient(0, y, HOME_LIST_W, HOME_ROW_H - 1, MINI_ACCENT_LIGHT, MINI_ACCENT_DARK);
        bg = mini_mix(MINI_ACCENT_LIGHT, MINI_ACCENT_DARK, 128);
    } else {
        mini_fill(0, y, HOME_LIST_W, HOME_ROW_H - 1, MINI_WHITE);
    }
    mini_fill(0, y + HOME_ROW_H - 1, HOME_LIST_W, 1, selected ? MINI_ACCENT_DARK : MINI_HAIR);
    uint16_t fg = selected ? MINI_WHITE : MINI_INK;
    uint16_t dim = selected ? MINI_WHITE : MINI_DIM;
    mini_draw_text_in(10, y + 5, HOME_LIST_W - 32, 0, &mini_font_row, k_home_name[id], fg, bg);
    mini_draw_text_in(HOME_LIST_W - 20, y + 5, 14, 0, &mini_font_row, ">", dim, bg);
}

/* the preview pane: the picture of the chosen row, a rounded square in its colour with its first letter */
static void home_preview(int top, int id)
{
    int h = MINI_H - top;
    mini_fill_gradient(HOME_LIST_W, top, MINI_W - HOME_LIST_W, h, MINI_PREV0, MINI_PREV1);
    mini_fill(HOME_LIST_W, top, 1, h, MINI_EDGE);
    int s = 64, x = HOME_LIST_W + (MINI_W - HOME_LIST_W - s) / 2, y = top + (h - s) / 2;
    uint16_t c = k_home_tile[id];
    mini_fill(x + 6, y, s - 12, s, c);
    mini_fill(x, y + 6, s, s - 12, c);
    mini_fill(x + 2, y + 2, s - 4, s - 4, c);
    char one[2] = {k_home_name[id][0], 0};
    mini_draw_text_in(x, y + (s - 20) / 2, s, 1, &mini_font_title, one, MINI_WHITE, c);
}

/* the rows shown, as MINI_HOME_* ids: Server Tools only while a host is paired */
static int home_rows(const mini_home_t *info, int ids[8])
{
    int n = 0;
    ids[n++] = MINI_HOME_VGPU;
    ids[n++] = MINI_HOME_PHOTOS;
    ids[n++] = MINI_HOME_MUSIC;
    ids[n++] = MINI_HOME_VIDEO;
    if (info->host != NULL) {
        ids[n++] = MINI_HOME_SERVER;
    }
    ids[n++] = MINI_HOME_SETTINGS;
    ids[n++] = MINI_HOME_DESKTOP;
    return n;
}

/* A first tap on a row chooses it (its picture shows in the pane); a tap on the chosen row, or on the pane, opens it. */
int mini_ui_home(const mini_home_t *info)
{
    int ids[8];
    int n = home_rows(info, ids);
    mini_fill(0, 0, MINI_W, MINI_H, MINI_WHITE);
    menu_bar(info);
    int top = BAR_H;
    if (info->strip != NULL) {
        uint16_t sb = mini_mix(MINI_WHITE, MINI_ACCENT_LIGHT, 60);
        mini_fill(0, top, MINI_W, 18, sb);
        mini_draw_text_in(10, top + 2, MINI_W - 20, 0, &mini_font_small, info->strip, MINI_INK, sb);
        top += 18;
    }
    int sel = 0;
    for (int i = 0; i < n; i++) {
        home_row(top, ids[i], i, i == sel);
    }
    mini_fill(0, top + n * HOME_ROW_H, HOME_LIST_W, MINI_H - top - n * HOME_ROW_H, MINI_HAIR);
    home_preview(top, ids[sel]);
    for (;;) {
        int x, y;
        tap_irq(&x, &y, 0);
        if (y < 0) {
            return MINI_HOME_NONE;
        }
        if (y < top) {
            continue;
        }
        if (x >= HOME_LIST_W) {
            return ids[sel];
        }
        int i = (y - top) / HOME_ROW_H;
        if (i < 0 || i >= n) {
            continue;
        }
        if (i == sel) {
            return ids[i];
        }
        home_row(top, ids[sel], sel, 0);
        sel = i;
        home_row(top, ids[sel], sel, 1);
        home_preview(top, ids[sel]);
    }
}

int mini_ui_settings(bool have_paired)
{
    static const char *name[7] = {"Wi-Fi", "Forget paired devices", "Touch calibration", "Touch test", "About PURR OS Mini", "Accent colour", "Password lock"};
    mini_fill(0, 0, MINI_W, MINI_H, MINI_WHITE);
    bar("Settings");
    for (int i = 0; i < 7; i++) {
        int y = BAR_H + i * 27;
        bool grey = i == 1 && !have_paired;
        mini_fill(0, y + 26, MINI_W, 1, MINI_HAIR);
        mini_draw_text_in(12, y + 4, MINI_W - 40, 0, &mini_font_row, name[i], grey ? MINI_EDGE : MINI_INK, MINI_WHITE);
        mini_draw_text_in(MINI_W - 24, y + 4, 16, 0, &mini_font_row, ">", MINI_DIM, MINI_WHITE);
    }
    button(MINI_W / 2 - 60, 120, "Back");
    for (;;) {
        int x, y;
        tap_irq(&x, &y, 0);
        if (y >= BTN_Y || y < BAR_H) {
            return MINI_SET_BACK;
        }
        int i = (y - BAR_H) / 27;
        if (i >= 0 && i < 7 && !(i == 1 && !have_paired)) {
            return i;
        }
    }
}

/* The lock screen: the same silver and accent as the rest of the Mini; a tap asks for the password (the keyboard, stars), a wrong one is said and costs a pause that grows with each miss.
 * `check` says whether a password is right. Returns when it is. */
void mini_ui_lock(int (*check)(const char *password))
{
    int misses = 0;
    for (;;) {
        mini_fill_gradient(0, 0, MINI_W, MINI_H, MINI_WHITE, MINI_SILVER1);
        mini_fill_gradient(0, 0, MINI_W, BAR_H - 2, MINI_ACCENT_LIGHT, MINI_ACCENT_DARK);
        mini_draw_text_in(0, 2, MINI_W, 1, &mini_font_row, "Locked", MINI_WHITE, mini_mix(MINI_ACCENT_LIGHT, MINI_ACCENT_DARK, 128));
        mini_draw_text_in(0, 84, MINI_W, 1, &mini_font_title, "PURR OS Mini", MINI_INK, mini_mix(MINI_WHITE, MINI_SILVER1, 100));
        mini_draw_text_in(0, 118, MINI_W, 1, &mini_font_small, "tap to unlock", MINI_DIM, mini_mix(MINI_WHITE, MINI_SILVER1, 130));
        int x, y;
        mini_ui_tap(&x, &y, 0);
        char pw[40] = "";
        if (!mini_ui_text("Unlock", "password", pw, sizeof(pw), true)) {
            continue;                                            /* Back: the lock screen again */
        }
        int ok = check(pw);
        memset(pw, 0, sizeof(pw));
        if (ok) {
            return;
        }
        misses++;
        mini_ui_status("Locked", "Wrong password", "wait a moment");
        int ms = misses < 3 ? 1200 : misses < 6 ? 5000 : 15000;
        for (int t = 0; t < ms; t += 100) {
            mini_ui_tap(&x, &y, 100);                            /* the pause, with the screen still answering */
        }
    }
}

/* The accent colour: eight to pick from, the one in use ringed; a tap applies it at once (the screen is drawn again in it). Returns 1 and the colour as 0xRRGGBB if one was picked, 0 on Back. */
static const uint32_t k_accent[8] = {0x2B72D6, 0x00A5A3, 0xE0701A, 0x9A2FD6, 0xD4287A, 0x5F7385, 0x3E9E2F, 0xB3223A};

int mini_ui_accent(uint32_t *rgb)
{
    int picked = -1;
    for (;;) {
        mini_fill(0, 0, MINI_W, MINI_H, MINI_WHITE);
        bar("Accent colour");
        for (int i = 0; i < 8; i++) {
            int x = 12 + (i % 4) * 76, y = BAR_H + 14 + (i / 4) * 64;
            uint32_t c = k_accent[i];
            mini_fill(x, y, 64, 52, MINI_RGB(c >> 16, (c >> 8) & 255, c & 255));
            if (i == picked || (picked < 0 && MINI_RGB(c >> 16, (c >> 8) & 255, c & 255) == mini_accent)) {
                mini_frame(x - 3, y - 3, 70, 58, MINI_INK);
            }
        }
        button(MINI_W / 2 - 60, 120, "Back");
        int x, y;
        tap_irq(&x, &y, 0);
        if (y >= BTN_Y || y < BAR_H) {
            if (picked >= 0 && rgb != NULL) {
                *rgb = k_accent[picked];
            }
            return picked >= 0;
        }
        int col = (x - 12) / 76, row = (y - BAR_H - 14) / 64;
        if (col >= 0 && col < 4 && row >= 0 && row < 2) {
            picked = row * 4 + col;
            uint32_t c = k_accent[picked];
            mini_accent_set((uint8_t)(c >> 16), (uint8_t)(c >> 8), (uint8_t)c);
        }
    }
}

/* The three modes of the VirtualGPU (RemoteDisplay/SPEC.md section 7b). Returns MINI_GPU_* or MINI_GPU_BACK. */
int mini_ui_vgpu(const char *host)
{
    static const char *name[3] = {"Mirror", "Extend", "Secondary GPU"};
    char sub0[48];
    snprintf(sub0, sizeof(sub0), "the screen of %.20s, here", host != NULL ? host : "a host");
    const char *sub[3] = {sub0, "a second display of the host (coming soon)", "this Mini draws, the host computes (coming soon)"};
    mini_fill(0, 0, MINI_W, MINI_H, MINI_WHITE);
    bar("VirtualGPU");
    for (int i = 0; i < 3; i++) {
        int y = BAR_H + i * 40;
        mini_fill(0, y + 39, MINI_W, 1, MINI_HAIR);
        mini_draw_text_in(12, y + 4, MINI_W - 40, 0, &mini_font_row, name[i], i == 0 ? MINI_INK : MINI_DIM, MINI_WHITE);
        mini_draw_text_in(12, y + 22, MINI_W - 40, 0, &mini_font_small, sub[i], MINI_DIM, MINI_WHITE);
        mini_draw_text_in(MINI_W - 24, y + 10, 16, 0, &mini_font_row, ">", MINI_DIM, MINI_WHITE);
    }
    button(MINI_W / 2 - 60, 120, "Back");
    for (;;) {
        int x, y;
        tap_irq(&x, &y, 0);
        if (y >= BTN_Y || y < BAR_H) {
            return MINI_GPU_BACK;
        }
        int i = (y - BAR_H) / 40;
        if (i >= 0 && i < 3) {
            return i;
        }
    }
}

/* Where each touch lands: a dot at the calibrated point and the numbers, for finding a part of the panel that answers wrongly. Done leaves. */
void mini_ui_touch_test(void)
{
    mini_fill(0, 0, MINI_W, MINI_H, MINI_WHITE);
    for (int gx = 40; gx < MINI_W; gx += 40) {
        mini_fill(gx, 0, 1, MINI_H, MINI_HAIR);
    }
    for (int gy = 40; gy < MINI_H; gy += 40) {
        mini_fill(0, gy, MINI_W, 1, MINI_HAIR);
    }
    bar("Touch test");
    button(MINI_W - 90, 80, "Done");
    bool was_down = false;
    for (;;) {
        mini_touch_t t;
        mini_touch_read(&t);
        if (t.down) {
            if (t.x >= MINI_W - 90 && t.y >= BTN_Y) {
                return;
            }
            bool raw_down;
            int rx, ry;
            mini_touch_read_raw(&raw_down, &rx, &ry);
            char line[64];
            snprintf(line, sizeof(line), "touch %3d,%3d   raw %3d,%3d", t.x, t.y, rx, ry);
            mini_draw_text_in(8, 26, 250, 0, &mini_font_small, line, MINI_INK, MINI_WHITE);
            mini_fill(t.x - 3, t.y - 3, 7, 7, MINI_ACCENT);
            was_down = true;
        } else if (was_down) {
            was_down = false;
        }
        vTaskDelay(pdMS_TO_TICKS(15));
    }
}

static int menu_impl(const char *title, const char *const *names, const char *const *values, int n)
{
    if (n > 7) {
        n = 7;
    }
    mini_fill(0, 0, MINI_W, MINI_H, MINI_WHITE);
    bar(title);
    for (int i = 0; i < n; i++) {
        int y = BAR_H + i * 27;
        mini_fill(0, y + 26, MINI_W, 1, MINI_HAIR);
        int vw = values != NULL && values[i][0] ? 96 : 0;           /* a value (a time, a count) takes the right of the row: the name is cut short for it */
        mini_draw_text_in(12, y + 5, MINI_W - 40 - vw, 0, &mini_font_row, names[i], MINI_INK, MINI_WHITE);
        if (vw > 0) {
            mini_draw_text_in(MINI_W - 28 - vw, y + 5, vw, 2, &mini_font_row, values[i], MINI_DIM, MINI_WHITE);
        }
        mini_draw_text_in(MINI_W - 24, y + 5, 16, 0, &mini_font_row, ">", MINI_DIM, MINI_WHITE);
    }
    button(MINI_W / 2 - 60, 120, "Back");
    for (;;) {
        int x, y;
        tap_irq(&x, &y, 0);
        if (y >= BTN_Y || y < BAR_H) {
            return -1;
        }
        int i = (y - BAR_H) / 27;
        if (i >= 0 && i < n) {
            return i;
        }
    }
}

int mini_ui_menu(const char *title, const char *const *names, const char *const *subs, int n)
{
    (void)subs;                                              /* the tool lists have no summaries on the Mini */
    return menu_impl(title, names, NULL, n);
}

int mini_ui_list(const char *title, const char *const *names, const char *const *values, int n)
{
    return menu_impl(title, names, values, n);
}

/* Wraps text into lines of at most `cols` characters (a newline ends one). Returns how many lines; line i starts at starts[i] and has lens[i] characters. */
#define VIEW_MAX_LINES 160
static int wrap_lines(const char *text, int cols, int *starts, int *lens)
{
    int n = 0, i = 0, len = (int)strlen(text);
    while (i < len && n < VIEW_MAX_LINES) {
        int j = i, w = 0;
        while (j < len && text[j] != '\n' && w < cols) {
            j++;
            w++;
        }
        starts[n] = i;
        lens[n] = j - i;
        n++;
        i = j;
        if (i < len && text[i] == '\n') {
            i++;
        }
    }
    return n;
}

void mini_ui_view(const char *title, const char *text)
{
    static int starts[VIEW_MAX_LINES], lens[VIEW_MAX_LINES];
    int n = wrap_lines(text, 50, starts, lens);
    const int rows = (BTN_Y - BAR_H - 2) / 12;
    int first = 0;
    for (;;) {
        mini_fill(0, 0, MINI_W, MINI_H, MINI_WHITE);
        bar(title);
        for (int r = 0; r < rows && first + r < n; r++) {
            char line[56];
            int l = lens[first + r] < 55 ? lens[first + r] : 55;
            memcpy(line, text + starts[first + r], (size_t)l);
            line[l] = '\0';
            mini_draw_text_in(6, BAR_H + 2 + r * 12, MINI_W - 12, 0, &mini_font_small, line, MINI_INK, MINI_WHITE);
        }
        button(0, 106, "Up");
        button(107, 106, "Down");
        button(214, 106, "Back");
        for (;;) {
            int x, y;
            tap_irq(&x, &y, 0);
            if (y < 0) {
                return;
            }
            if (y < BAR_H) {
                return;
            }
            if (y >= BTN_Y) {
                if (x >= 214) {
                    return;
                }
                if (x < 107) {
                    first = first > rows - 1 ? first - (rows - 1) : 0;
                } else if (first + rows < n) {
                    first += rows - 1;
                }
                break;
            }
        }
    }
}

void mini_ui_search(const char *line1, const char *line2)
{
    mini_ui_status("VirtualGPU", line1, line2);
    mini_fill_gradient(100, 190, 120, 32, MINI_KEY0, MINI_KEY1);
    mini_frame(100, 190, 120, 32, MINI_EDGE);
    mini_draw_text_in(101, 197, 118, 1, &mini_font_row, "Cancel", MINI_INK, mini_mix(MINI_KEY0, MINI_KEY1, 128));
}

bool mini_ui_cancel_hit(int x, int y)
{
    return x >= 90 && x < 230 && y >= 180;
}

/* ---------------------------------------------------------------- hosts and the pairing code */

int mini_ui_hosts(const char *title, const char names[][20], const unsigned char *paired, int n, int wait_ms)
{
    mini_fill(0, 0, MINI_W, MINI_H, MINI_WHITE);
    bar(title);
    bool setup = strcmp(title, "Remote setup") == 0;
    for (int i = 0; i < n && i < LIST_ROWS; i++) {
        int y = BAR_H + i * ROW_H;
        mini_fill(0, y + ROW_H - 1, MINI_W, 1, MINI_HAIR);
        char line[40];
        snprintf(line, sizeof(line), "%.18s", names[i]);
        mini_draw_text_in(10, y + 5, MINI_W - 90, 0, &mini_font_row, line, MINI_INK, MINI_WHITE);
        mini_draw_text_in(MINI_W - 80, y + 7, 72, 2, &mini_font_small, setup ? "tap to set up" : (paired[i] ? "paired" : "tap to pair"), MINI_DIM, MINI_WHITE);
    }
    if (n == 0) {
        mini_draw_text_in(10, 90, MINI_W - 20, 1, &mini_font_row, strcmp(title, "Remote setup") == 0 ? "No device asking for setup" : "No host in range yet", MINI_DIM, MINI_WHITE);
    }
    button(MINI_W / 2 - 60, 120, "Cancel");
    int x, y;
    if (!tap_irq(&x, &y, wait_ms)) {
        return -2;
    }
    if (y >= BTN_Y) {
        return -1;
    }
    int i = (y - BAR_H) / ROW_H;
    return (y >= BAR_H && i < n && i < LIST_ROWS) ? i : -2;
}

int mini_ui_code(const char *name, int code, int wait_ms)
{
    mini_fill(0, 0, MINI_W, MINI_H, MINI_WHITE);
    bar("Pair");
    char l1[40], digits[16];
    snprintf(l1, sizeof(l1), "Pair with %.20s?", name);
    snprintf(digits, sizeof(digits), "%03d %03d", code / 1000, code % 1000);
    mini_draw_text_in(10, 40, MINI_W - 20, 1, &mini_font_row, l1, MINI_INK, MINI_WHITE);
    mini_draw_text_in(10, 78, MINI_W - 20, 1, &mini_font_title, digits, MINI_INK, MINI_WHITE);
    mini_draw_text_in(10, 130, MINI_W - 20, 1, &mini_font_small, "The same six digits must show on the host.", MINI_DIM, MINI_WHITE);
    button(10, MINI_W / 2 - 15, "Pair");
    button(MINI_W / 2 + 5, MINI_W / 2 - 15, "Cancel");
    int x, y;
    if (!mini_ui_tap(&x, &y, wait_ms)) {
        return -1;
    }
    if (y < BTN_Y) {
        return -1;
    }
    return x < MINI_W / 2 ? 1 : 0;
}

/* ---------------------------------------------------------------- the boot screen */

#define BOOT_BG MINI_RGB(0, 0, 0)

static void boot_bar(int progress)
{
    const int x = 90, y = 208, w = 140, h = 7;
    mini_fill(x, y, w, h, MINI_RGB(0x2A, 0x2D, 0x34));
    mini_frame(x - 1, y - 1, w + 2, h + 2, MINI_RGB(0x6A, 0x70, 0x7C));
    int fill = (w * (progress < 0 ? 0 : (progress > 100 ? 100 : progress))) / 100;
    if (fill > 0) {
        mini_fill_gradient(x, y, fill, h, MINI_ACCENT_LIGHT, MINI_ACCENT_DARK);
    }
}

/* the sitting cat (mini_logo.c): 4 bits of white a pixel on the black screen */
static void boot_logo(int x, int y)
{
    uint16_t row[160];
    for (int r = 0; r < mini_logo_h; r++) {
        for (int c = 0; c < mini_logo_w; c++) {
            int i = r * mini_logo_w + c;
            int v = (mini_logo_bits[i >> 1] >> ((i & 1) ? 0 : 4)) & 15;
            int g = v * 17;
            row[c] = MINI_RGB(g, g, g);
        }
        mini_lcd_write(x, y + r, mini_logo_w, 1, row);
    }
}

void mini_ui_boot(int progress, const char *hint)
{
    if (progress <= 0) {
        mini_fill(0, 0, MINI_W, MINI_H, BOOT_BG);
        boot_logo((MINI_W - mini_logo_w) / 2, 18);
        mini_draw_text_in(0, 158, MINI_W, 1, &mini_font_title, "PURR OS", MINI_WHITE, BOOT_BG);
        mini_draw_text_in(0, 182, MINI_W, 1, &mini_font_row, "Mini", MINI_RGB(0xA0, 0xA6, 0xB2), BOOT_BG);
    }
    if (hint != NULL) {
        mini_draw_text_in(0, 222, MINI_W, 1, &mini_font_small, hint, MINI_RGB(0x8A, 0x90, 0x9B), BOOT_BG);
    }
    boot_bar(progress);
}

/* ---------------------------------------------------------------- the desktop (Mini PDA) */

#define DESK_BG MINI_RGB(0x00, 0x80, 0x80)
#define DESK_ICON 56
#define DESK_X0 14
#define DESK_PITCH 78
#define TASK_H 26

/* a drawn picture for each icon: a square with a simple shape, no bitmaps */
static void desk_icon(int x, int y, int kind, const char *label)
{
    mini_fill(x, y, DESK_ICON, DESK_ICON, MINI_RGB(0xC0, 0xC0, 0xC0));
    mini_fill(x, y, DESK_ICON, 2, MINI_WHITE);
    mini_fill(x, y, 2, DESK_ICON, MINI_WHITE);
    mini_fill(x + DESK_ICON - 2, y, 2, DESK_ICON, MINI_RGB(0x40, 0x40, 0x40));
    mini_fill(x, y + DESK_ICON - 2, DESK_ICON, 2, MINI_RGB(0x40, 0x40, 0x40));
    uint16_t ink = MINI_RGB(0x10, 0x10, 0x60);
    if (kind == 0) {                                            /* remote setup: a node with waves going out */
        mini_fill(x + 12, y + 30, 14, 14, ink);
        mini_fill(x + 30, y + 22, 3, 22, ink);
        mini_fill(x + 36, y + 16, 3, 28, ink);
        mini_fill(x + 42, y + 10, 3, 34, ink);
    } else if (kind == 3) {                                     /* terminal: a dark screen with a prompt */
        mini_fill(x + 8, y + 10, 40, 32, MINI_RGB(0x10, 0x10, 0x10));
        mini_fill(x + 12, y + 16, 8, 2, MINI_RGB(0xC0, 0xC0, 0xC0));
        mini_fill(x + 20, y + 20, 3, 2, MINI_RGB(0xC0, 0xC0, 0xC0));
        mini_fill(x + 12, y + 24, 16, 2, MINI_RGB(0xC0, 0xC0, 0xC0));
        mini_fill(x + 12, y + 32, 6, 2, MINI_RGB(0x40, 0xC0, 0x40));
    } else if (kind == 1) {                                     /* Wi-Fi: bars rising */
        for (int i = 0; i < 4; i++) {
            mini_fill(x + 10 + i * 9, y + 38 - i * 8, 6, 8 + i * 8, ink);
        }
    } else {                                                    /* settings: sliders */
        for (int i = 0; i < 3; i++) {
            mini_fill(x + 10, y + 14 + i * 12, 36, 3, ink);
            mini_fill(x + 14 + i * 12, y + 10 + i * 12, 6, 11, MINI_RGB(0x80, 0x00, 0x00));
        }
    }
    mini_draw_text_in(x - 12, y + DESK_ICON + 2, DESK_ICON + 24, 1, &mini_font_small, label, MINI_WHITE, DESK_BG);
}

int mini_ui_desktop(void)
{
    static const char *label[4] = {"Remote setup", "Wi-Fi", "Settings", "Terminal"};
    static const int kind[4] = {0, 1, 2, 3};
    mini_fill(0, 0, MINI_W, MINI_H, DESK_BG);
    for (int i = 0; i < 4; i++) {
        desk_icon(DESK_X0 + i * DESK_PITCH, 20, kind[i], label[i]);
    }
    /* the taskbar: a Menu button and the name of the mode */
    mini_fill(0, MINI_H - TASK_H, MINI_W, TASK_H, MINI_RGB(0xC0, 0xC0, 0xC0));
    mini_fill(0, MINI_H - TASK_H, MINI_W, 2, MINI_WHITE);
    mini_fill(4, MINI_H - TASK_H + 4, 70, TASK_H - 8, MINI_RGB(0xC0, 0xC0, 0xC0));
    mini_frame(4, MINI_H - TASK_H + 4, 70, TASK_H - 8, MINI_RGB(0x40, 0x40, 0x40));
    mini_draw_text_in(5, MINI_H - TASK_H + 6, 68, 1, &mini_font_row, "Menu", MINI_INK, MINI_RGB(0xC0, 0xC0, 0xC0));
    mini_fill(80, MINI_H - TASK_H + 4, 86, TASK_H - 8, MINI_RGB(0xC0, 0xC0, 0xC0));
    mini_frame(80, MINI_H - TASK_H + 4, 86, TASK_H - 8, MINI_RGB(0x40, 0x40, 0x40));
    mini_draw_text_in(81, MINI_H - TASK_H + 6, 84, 1, &mini_font_row, "Windows", MINI_INK, MINI_RGB(0xC0, 0xC0, 0xC0));      /* the MiniWin desktop (stage 1 of plan1.md "Mini PDA desktop = MiniWin") */
    mini_draw_text_in(MINI_W - 120, MINI_H - TASK_H + 8, 116, 2, &mini_font_small, "Mini PDA", MINI_INK, MINI_RGB(0xC0, 0xC0, 0xC0));
    for (;;) {
        int x, y;
        tap_irq(&x, &y, 0);
        if (y < 0) {
            return -1;                                           /* something took over the screen: draw again */
        }
        if (y >= MINI_H - TASK_H) {
            if (x < 80) {
                return 4;                                        /* Menu */
            }
            if (x < 170) {
                return 5;                                        /* Windows */
            }
            continue;
        }
        for (int i = 0; i < 4; i++) {
            int ix = DESK_X0 + i * DESK_PITCH;
            if (x >= ix - 8 && x < ix + DESK_ICON + 8 && y >= 14 && y < 20 + DESK_ICON + 20) {
                return i;
            }
        }
    }
}

/* ---------------------------------------------------------------- remote setup screens */

int mini_ui_setup_nodes(const char names[][20], int n, int wait_ms)
{
    unsigned char none[8] = {0};
    return mini_ui_hosts("Remote setup", names, none, n, wait_ms);
}

int mini_ui_choice(const char *title, const char *l1, const char *l2, const char *yes, const char *no)
{
    mini_fill(0, 0, MINI_W, MINI_H, MINI_WHITE);
    bar(title);
    mini_draw_text_in(10, 60, MINI_W - 20, 1, &mini_font_row, l1, MINI_INK, MINI_WHITE);
    if (l2 != NULL) {
        mini_draw_text_in(10, 96, MINI_W - 20, 1, &mini_font_small, l2, MINI_DIM, MINI_WHITE);
    }
    button(10, MINI_W / 2 - 15, yes);
    button(MINI_W / 2 + 5, MINI_W / 2 - 15, no);
    for (;;) {
        int x, y;
        mini_ui_tap(&x, &y, 0);
        if (y >= BTN_Y) {
            return x < MINI_W / 2 ? 1 : 0;
        }
    }
}
