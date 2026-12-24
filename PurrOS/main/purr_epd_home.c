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

enum { PAGE_HOME, PAGE_STATUS, PAGE_WIFI, PAGE_PAIR, PAGE_DISPLAY, PAGE_ABOUT, PAGE_FIRST };
#define HOME_ROWS 5

static const epd_home_ops_t *s_ops;
static int s_page, s_sel;

static const char *const k_home[HOME_ROWS] = {"Status", "Wi-Fi", "Pair", "Display", "About"};
static const int k_home_page[HOME_ROWS] = {PAGE_STATUS, PAGE_WIFI, PAGE_PAIR, PAGE_DISPLAY, PAGE_ABOUT};

/* the pairing question up, if any (epd_home_ask) */
static struct {
    int up;
    int code;
    int said;                   /* 0 not answered, 1 yes, 2 no */
    char name[20];
} s_ask;
static const char *const k_modes[] = {"Fast", "Grayscale", "Standard", "Clean the screen"};

static int count(void)
{
    return s_page == PAGE_HOME ? HOME_ROWS : s_page == PAGE_DISPLAY ? 4 : s_page == PAGE_FIRST ? 3 : 0;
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

/* The pairing question: the other device's name and the six digits, large, to compare with its screen. */
static void draw_ask(void)
{
    title("Pair");
    int y = TITLE_H + 14;
    mini_draw_text_in(0, y, SCREEN, 1, &mini_font_small, "Pair with", K, W);
    mini_draw_text_in(8, y + 16, SCREEN - 16, 1, &mini_font_row, s_ask.name, K, W);
    char code[12];
    unsigned c = (unsigned)s_ask.code % 1000000u;                   /* six digits */
    snprintf(code, sizeof(code), "%03u %03u", c / 1000, c % 1000);
    mini_draw_text_in(0, y + 50, SCREEN, 1, &mini_font_title, code, K, W);
    const char *note = s_ask.said == 1 ? "Yes. Waiting for the other." : s_ask.said == 2 ? "Refused." : "Same digits on its screen?";
    mini_draw_text_in(0, y + 84, SCREEN, 1, &mini_font_small, note, K, W);
    footer(s_ask.said ? "" : "BOOT yes    PWR no");
}

void epd_home_draw(void)
{
    if (s_ops == NULL) {
        return;
    }
    body_clear();
    char buf[48];
    if (s_ask.up) {
        draw_ask();
        return;
    }
    switch (s_page) {
    case PAGE_HOME: {
        epd_home_status_t st;
        memset(&st, 0, sizeof(st));
        s_ops->status(&st);
        title("PURR OS");
        for (int i = 0; i < HOME_ROWS; i++) {
            row(TITLE_H + i * ROW_H, k_home[i], i == s_sel, 1, 0);
        }
        if (!st.signed_in) {                                /* a two-button board cannot type a password: this is where it is done */
            line(TITLE_H + HOME_ROWS * ROW_H + 6, "Sign in over USB serial.", K);
        }
        footer("PWR next   BOOT open");
        break;
    }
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
    case PAGE_WIFI: {
        epd_home_status_t st;
        memset(&st, 0, sizeof(st));
        st.battery_pct = -1;
        s_ops->status(&st);
        title("Wi-Fi");
        int joined = st.ssid[0] != 0;
        info(TITLE_H, "Network", joined ? st.ssid : "none");
        info(TITLE_H + ROW_H, "Address", joined ? st.wifi : "-");
        int y = TITLE_H + 2 * ROW_H + 10;
        if (st.link) {                                      /* a paired computer can send a network over the link */
            line(y, joined ? "Add another from a paired" : "Add one from a paired", K);
            line(y + 14, "computer:", K);
            line(y + 28, "purrlink wifi NAME NETWORK", K);
        } else {
            line(y, "Pairing is not running on", K);
            line(y + 14, "this device yet.", K);
        }
        footer("BOOT back");
        break;
    }
    case PAGE_PAIR: {
        epd_home_status_t st;
        memset(&st, 0, sizeof(st));
        st.battery_pct = -1;
        s_ops->status(&st);
        title("Pair");
        info(TITLE_H, "This is", st.name[0] ? st.name : "-");
        int y = TITLE_H + ROW_H + 8;
        int can = st.link && st.signed_in && s_ops->pair_window != NULL;      /* as on a phone: a new device is let in by somebody signed in */
        int left = can ? s_ops->pair_window(-1000) : 0;
        if (!can) {
            line(y, st.signed_in ? "Pairing is not running on" : "Sign in over USB serial", K);
            line(y + 14, st.signed_in ? "this device yet." : "first: pairing starts then.", K);
            footer("BOOT back");
        } else if (left > 0) {
            snprintf(buf, sizeof(buf), "Open for %d:%02d more.", left / 60, left % 60);
            line(y, buf, K);
            line(y + 20, "On a computer on the same", K);
            line(y + 34, "network:", K);
            snprintf(buf, sizeof(buf), "purrlink pair %s", st.name);
            line(y + 48, buf, K);
            footer("BOOT stop   PWR hold: back");
        } else {
            line(y, "Lets one new device ask to", K);
            line(y + 14, "pair. Both screens then show", K);
            line(y + 28, "the same digits.", K);
            if (st.ssid[0] == 0) {
                line(y + 48, "A computer needs Wi-Fi first.", K);
            }
            footer("BOOT open   PWR hold: back");
        }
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
    s_ask.up = 0;
    mini_fill(0, 0, SCREEN, SCREEN, W);
    epd_home_draw();
}

int epd_home_live(void) { return !s_ask.up && (s_page == PAGE_STATUS || s_page == PAGE_WIFI || s_page == PAGE_PAIR); }

/* The window for a new device never outlives the person's interest in it: closed on leaving the page and once a device has been let in. */
static void close_window(void)
{
    if (s_ops->pair_window != NULL) {
        s_ops->pair_window(0);
    }
}

int epd_home_ask(const char *name, int code)
{
    if (name == NULL || code < 0) {
        int was = s_ask.up;
        s_ask.up = 0;
        return was;
    }
    if (s_ask.up && s_ask.code == code && strncmp(s_ask.name, name, sizeof(s_ask.name) - 1) == 0) {
        return 0;                                           /* the same question, still up */
    }
    s_ask.up = 1;
    s_ask.said = 0;
    s_ask.code = code;
    snprintf(s_ask.name, sizeof(s_ask.name), "%s", name);
    return 1;
}

int epd_home_event(int ev)
{
    if (s_ops == NULL) {
        return 0;
    }
    if (s_ask.up) {                                         /* nothing but the answer until the question goes */
        if (s_ask.said || s_ops->answer == NULL || ev == EPD_EV_PREV) {
            return 0;                                       /* a long BOOT press is not an answer */
        }
        if (ev == EPD_EV_SELECT && s_ops->may_approve != NULL && !s_ops->may_approve()) {
            return 0;                                       /* pressed before the digits could be read: not an approval ("no" is always taken) */
        }
        if (!s_ops->answer(ev == EPD_EV_SELECT)) {
            return 0;                                       /* not taken (the link was busy): the question stays, press again */
        }
        s_ask.said = ev == EPD_EV_SELECT ? 1 : 2;
        if (ev == EPD_EV_SELECT) {
            close_window();                                 /* one new device per opening */
        }
        return 1;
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
            if (s_page == PAGE_PAIR) {
                close_window();
            }
            s_sel = 0;
            for (int i = 0; i < HOME_ROWS; i++) {
                if (k_home_page[i] == s_page) {
                    s_sel = i;                              /* back on the row that was opened */
                }
            }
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
            s_page = k_home_page[s_sel];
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
        if (s_page == PAGE_PAIR && s_ops->pair_window != NULL) {
            epd_home_status_t st;
            memset(&st, 0, sizeof(st));
            s_ops->status(&st);
            if (st.link && st.signed_in) {                  /* BOOT opens the window, and closes it again */
                s_ops->pair_window(s_ops->pair_window(-1000) > 0 ? 0 : EPD_PAIR_WINDOW_S);
                return 1;
            }
        }
        return epd_home_event(EPD_EV_BACK);                 /* Status, Wi-Fi and About: any BOOT tap goes back */
    }
    return 0;
}
