/* purr_epd_home.c - see purr_epd_home.h. */
#include "purr_epd_home.h"

#include <stdio.h>
#include <string.h>

#include "mini_gfx.h"
#include "purr_epd_quant.h"

#define K PURR_EPD_RGB(0)
#define D PURR_EPD_RGB(1)
#define L PURR_EPD_RGB(2)
#define W PURR_EPD_RGB(3)

#define SCREEN   200
#define TITLE_H  24
#define ROW_H    26
#define FOOT_H   20

enum { PAGE_HOME, PAGE_STATUS, PAGE_DISPLAY, PAGE_ABOUT, PAGE_FIRST };

static const epd_home_ops_t *s_ops;
static int s_page, s_sel;

static const char *const k_home[] = {"Status", "Display", "About"};
static const char *const k_modes[] = {"Fast", "Grayscale", "Standard", "Clean the screen"};

static int count(void)
{
    return s_page == PAGE_HOME ? 3 : s_page == PAGE_DISPLAY ? 4 : s_page == PAGE_FIRST ? 3 : 0;
}

/* a small chevron, five rows high */
static void chevron(int x, int y, uint16_t c)
{
    for (int i = 0; i < 3; i++) {
        mini_fill(x + i, y + i, 2, 1, c);
        mini_fill(x + i, y + 4 - i, 2, 1, c);
    }
}

static void title(const char *text)
{
    mini_fill(0, 0, SCREEN, TITLE_H - 1, L);
    mini_fill(0, TITLE_H - 1, SCREEN, 1, D);
    if (s_page != PAGE_HOME) {
        chevron(8, 9, D);                                   /* the back marker: hold PWR */
        mini_fill(8, 9, 1, 1, D);
    }
    mini_draw_text_in(0, (TITLE_H - 1 - mini_font_row.line_h) / 2, SCREEN, 1, &mini_font_row, text, K, L);
    epd_home_status_t st;
    memset(&st, 0, sizeof(st));
    st.battery_pct = -1;
    s_ops->status(&st);
    /* the battery: an outline with a nub and a fill in proportion */
    mini_fill(168, 7, 22, 10, K);
    mini_fill(169, 8, 20, 8, W);
    mini_fill(190, 10, 2, 4, K);
    if (st.battery_pct >= 0) {
        int w = 18 * (st.battery_pct > 100 ? 100 : st.battery_pct) / 100;
        mini_fill(170, 9, w, 6, D);
    }
}

static void row(int y, const char *text, int sel, int chev, int mark)
{
    uint16_t bg = sel ? D : W, fg = sel ? W : K;
    mini_fill(0, y, SCREEN, ROW_H, bg);
    if (!sel) {
        mini_fill(0, y + ROW_H - 1, SCREEN, 1, L);
    }
    mini_draw_text(10, y + (ROW_H - mini_font_row.line_h) / 2, &mini_font_row, text, fg, bg);
    if (chev) {
        chevron(SCREEN - 16, y + (ROW_H - 5) / 2, fg);
    }
    if (mark) {                                             /* the mode in use */
        mini_fill(SCREEN - 20, y + (ROW_H - 8) / 2, 8, 8, fg);
    }
}

static void footer(const char *text)
{
    mini_fill(0, SCREEN - FOOT_H, SCREEN, FOOT_H, L);
    mini_fill(0, SCREEN - FOOT_H, SCREEN, 1, D);
    mini_draw_text_in(0, SCREEN - FOOT_H + (FOOT_H - mini_font_small.line_h) / 2, SCREEN, 1, &mini_font_small, text, K, L);
}

static void info(int y, const char *label, const char *value)
{
    mini_fill(0, y, SCREEN, ROW_H, W);
    mini_fill(0, y + ROW_H - 1, SCREEN, 1, L);
    mini_draw_text(10, y + (ROW_H - mini_font_small.line_h) / 2, &mini_font_small, label, K, W);
    mini_draw_text_in(80, y + (ROW_H - mini_font_row.line_h) / 2, SCREEN - 80 - 10, 2, &mini_font_row, value, K, W);
}

static void line(int y, const char *text, uint16_t fg)
{
    mini_draw_text(10, y, &mini_font_small, text, fg, W);
}

static void body_clear(void)
{
    mini_fill(0, TITLE_H, SCREEN, SCREEN - TITLE_H - FOOT_H, W);
}

void epd_home_draw(void)
{
    if (s_ops == NULL) {
        return;
    }
    body_clear();
    char buf[48];
    switch (s_page) {
    case PAGE_HOME:
        title("PURR OS");
        for (int i = 0; i < 3; i++) {
            row(TITLE_H + i * ROW_H, k_home[i], i == s_sel, 1, 0);
        }
        footer("PWR next   BOOT open");
        break;
    case PAGE_STATUS: {
        epd_home_status_t st;
        memset(&st, 0, sizeof(st));
        st.battery_pct = -1;
        s_ops->status(&st);
        title("Status");
        int y = TITLE_H;
        if (st.battery_pct >= 0) {
            snprintf(buf, sizeof(buf), "%d%%", st.battery_pct);
        } else {
            snprintf(buf, sizeof(buf), "?");
        }
        info(y, "Battery", buf);
        y += ROW_H;
        if (st.battery_mv > 0) {
            snprintf(buf, sizeof(buf), "%d.%02d V", st.battery_mv / 1000, (st.battery_mv % 1000) / 10);
        } else {
            snprintf(buf, sizeof(buf), "?");
        }
        info(y, "Voltage", buf);
        y += ROW_H;
        snprintf(buf, sizeof(buf), "%u KB", st.free_kb);
        info(y, "Memory", buf);
        y += ROW_H;
        snprintf(buf, sizeof(buf), "%ld:%02ld:%02ld", st.uptime_s / 3600, (st.uptime_s / 60) % 60, st.uptime_s % 60);
        info(y, "Up", buf);
        y += ROW_H;
        info(y, "Wi-Fi", st.wifi);
        y += ROW_H;
        static const char *const names[] = {"Fast", "Grayscale", "Standard"};
        int m = s_ops->get_mode();
        info(y, "Screen", m >= 0 && m <= 2 ? names[m] : "?");
        footer("BOOT back");
        break;
    }
    case PAGE_DISPLAY: {
        title("Display");
        int mode = s_ops->get_mode();
        for (int i = 0; i < 4; i++) {
            row(TITLE_H + i * ROW_H, k_modes[i], i == s_sel, 0, i < 3 && i == mode);
        }
        int y = TITLE_H + 4 * ROW_H + 6;
        if (s_ops->forced() == 1) {
            line(y, "Standard: the boot key", K);
            line(y + 14, "was held at start.", K);
        } else if (s_ops->forced() == 2) {
            line(y, "Standard: the screen", K);
            line(y + 14, "had an error.", K);
        } else {
            line(y, "Fast and gray use custom", K);
            line(y + 14, "waveforms. See About.", K);
        }
        footer("BOOT choose  PWR hold: back");
        break;
    }
    case PAGE_FIRST: {                                  /* the first start: how should the screen be driven? Fast is chosen; Standard is one press away */
        title("Welcome");
        static const char *const names[] = {"Fast (recommended)", "Grayscale", "Standard (safest)"};
        for (int i = 0; i < 3; i++) {
            row(TITLE_H + i * ROW_H, names[i], i == s_sel, 0, 0);
        }
        int y = TITLE_H + 3 * ROW_H + 6;
        line(y, "Fast and gray use custom", K);
        line(y + 14, "waveforms: your own risk.", K);
        line(y + 28, "Change it later in Display.", K);
        footer("PWR next   BOOT choose");
        break;
    }
    case PAGE_ABOUT: {
        epd_home_status_t st;
        memset(&st, 0, sizeof(st));
        st.battery_pct = -1;
        s_ops->status(&st);
        title("About");
        int y = TITLE_H + 6;
        snprintf(buf, sizeof(buf), "PURR OS %s", st.version[0] ? st.version : "1.3");
        mini_draw_text(10, y, &mini_font_row, buf, K, W);
        y += 22;
        line(y, "Waveshare ESP32-S3-ePaper-1.54", K);     /* this device (the home is only built for this board) */
        y += 16;
        line(y, "Fast screen: InkBoy and", K);
        line(y + 13, "esp32-ws154 by kuslota (MIT)", K);
        line(y + 26, "Idea: PaperBoy, Zephray", K);
        line(y + 42, "Fast and gray drive the panel", K);
        line(y + 55, "with custom waveforms: use at", K);
        line(y + 68, "your own risk. Tried on the", K);
        line(y + 81, "V2 board only. Full credits", K);
        line(y + 94, "are in the README.", K);
        footer("BOOT back");
        break;
    }
    }
}

void epd_home_start(const epd_home_ops_t *ops)
{
    s_ops = ops;
    s_page = PAGE_HOME;
    s_sel = 0;
    if (ops != NULL && ops->first_run != NULL && ops->first_run()) {
        s_page = PAGE_FIRST;
    }
    mini_fill(0, 0, SCREEN, SCREEN, W);
    epd_home_draw();
}

int epd_home_live(void) { return s_page == PAGE_STATUS; }

int epd_home_event(int ev)
{
    if (s_ops == NULL) {
        return 0;
    }
    int n = count();
    switch (ev) {
    case EPD_EV_NEXT:
        if (n > 0) {
            s_sel = (s_sel + 1) % n;
        }
        return 1;
    case EPD_EV_PREV:
        if (n > 0) {
            s_sel = (s_sel + n - 1) % n;
        }
        return 1;
    case EPD_EV_BACK:
        if (s_page == PAGE_FIRST) {
            return 0;                                       /* the question is answered first (BOOT tap); a hold does nothing */
        }
        if (s_page != PAGE_HOME) {
            s_sel = s_page == PAGE_STATUS ? 0 : s_page == PAGE_DISPLAY ? 1 : 2;
            s_page = PAGE_HOME;
            return 1;
        }
        return 0;
    case EPD_EV_SELECT:
        if (s_page == PAGE_FIRST) {
            s_ops->set_mode(s_sel);
            if (s_ops->first_done != NULL) {
                s_ops->first_done();
            }
            s_page = PAGE_HOME;
            s_sel = 0;
            return 1;
        }
        if (s_page == PAGE_HOME) {
            s_page = s_sel == 0 ? PAGE_STATUS : s_sel == 1 ? PAGE_DISPLAY : PAGE_ABOUT;
            s_sel = s_page == PAGE_DISPLAY ? s_ops->get_mode() : 0;
            if (s_sel < 0 || s_sel > 3) {
                s_sel = 0;
            }
            return 1;
        }
        if (s_page == PAGE_DISPLAY) {
            if (s_sel < 3) {
                s_ops->set_mode(s_sel);
            } else {
                s_ops->clean();
            }
            return 1;
        }
        return epd_home_event(EPD_EV_BACK);                 /* Status and About: any BOOT tap goes back */
    }
    return 0;
}
