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

typedef struct {
    int battery_pct;            /* 0..100, or -1 if unknown */
    int battery_mv;             /* 0 if unknown */
    unsigned free_kb;           /* internal RAM */
    unsigned psram_kb;
    long uptime_s;
    char wifi[40];              /* "off", or the address */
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
} epd_home_ops_t;

void epd_home_start(const epd_home_ops_t *ops);     /* shows the home list */
int epd_home_event(int ev);                         /* returns 1 if the picture should be drawn again */
void epd_home_draw(void);
int epd_home_live(void);                            /* 1 while a page with changing numbers is up: the caller redraws it every few seconds */

/* The device side (purr_epd_home_task.c, Waveshare e-paper build only): starts the task that reads the two buttons and keeps the home on the screen. */
void purr_epd_home_start(void);

#ifdef __cplusplus
}
#endif

#endif
