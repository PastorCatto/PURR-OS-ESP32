/*
 * purr_epd_home.h - the home screen of the Waveshare e-paper board (plan3.md, Release 1.2, W2): an iPod-style list in four shades (black, dark grey, light grey, white) on the 200 x 200
 * panel, driven by two buttons. It is drawn with the Mini's drawing code (PurrOSMini/main/mini_gfx.c and its Source Sans 3 bitmap fonts: no LVGL, which would not fit this board's
 * 1.5 MB kernel slot) onto whatever `mini_lcd_fill` and `mini_lcd_write` put on the screen. Plain C and events in, so it is tested on the host (tools/epd/hostrender).
 *
 * The buttons follow InkBoy's menus (the display driver's own project): PWR tap = next row, PWR hold = back; BOOT tap = open, BOOT hold = previous row.
 */
#ifndef PURR_EPD_HOME_H
#define PURR_EPD_HOME_H

#ifdef __cplusplus
extern "C" {
#endif

#define EPD_EV_NEXT   1     /* PWR tap */
#define EPD_EV_BACK   2     /* PWR hold */
#define EPD_EV_SELECT 3     /* BOOT tap */
#define EPD_EV_PREV   4     /* BOOT hold */

#define EPD_ASK_ARM_MS      3000    /* a "yes" counts only for a press that began this long after a pairing question went up: the glass needs that long to show the digits */
#define EPD_PAIR_WINDOW_S   120     /* how long the Pair page lets a new device ask */

typedef struct {
    int battery_pct;            /* 0..100, or -1 if unknown */
    int battery_mv;             /* 0 if unknown */
    unsigned free_kb;           /* internal RAM */
    unsigned psram_kb;
    long uptime_s;
    char wifi[40];              /* "off", or the address */
    char ssid[33];              /* the network joined, "" if none */
    int link;                   /* 1 while pairing runs on this device */
    char name[17];              /* the name other devices see, "" without pairing */
    int signed_in;              /* 0 until somebody signs in (on this board: over USB serial), which is when pairing starts */
    char version[24];
} epd_home_status_t;

/* What the home needs from the system: filled by purr_epd_home_task.c on the device, by the test harness on the host. */
typedef struct {
    void (*status)(epd_home_status_t *out);
    int (*get_mode)(void);              /* 0 fast, 1 gray, 2 standard (purr_epd.h) */
    void (*set_mode)(int mode);
    void (*clean)(void);                /* a clean full refresh */
    int (*forced)(void);                /* purr_epd_forced_standard() */
    int (*first_run)(void);             /* 1 until the first-run Display question has been answered (may be NULL: never asked) */
    void (*first_done)(void);           /* the question was answered: remember it */
    int (*answer)(int yes);             /* the person's answer to a pairing question, 1 once taken (may be NULL: none is shown) */
    int (*may_approve)(void);           /* 1 if a "yes" may be taken for this press (the digits could be read); NULL: always */
    int (*pair_window)(int seconds);    /* opens (> 0) or closes (0) the time a new device may ask to pair; -1000 only reads. Returns the seconds left. NULL: no Pair page */
} epd_home_ops_t;

void epd_home_start(const epd_home_ops_t *ops);     /* shows the home list */
int epd_home_event(int ev);                         /* returns 1 if the picture should be drawn again */
void epd_home_draw(void);
int epd_home_live(void);                            /* 1 while a page with changing numbers is up: the caller redraws it every few seconds */
/* A pairing question over the link, shown over whatever page is up: `name` asks, `code` is the six digits to check on both screens. A NULL name (or a code below 0) means the
 * question is gone. Returns 1 if the picture should be drawn again. While it is up, BOOT tap says yes and either PWR press says no. */
int epd_home_ask(const char *name, int code);
void purr_epd_home_prompt(const char *name, int code);      /* device: the same, from the link's task */
void purr_epd_home_signed_in(int yes);                      /* device: somebody is (or is no longer) signed in */

/* The device side (purr_epd_home_task.c, Waveshare e-paper build only): starts the task that reads the two buttons and keeps the home on the screen. */
void purr_epd_home_start(void);

#ifdef __cplusplus
}
#endif

#endif
