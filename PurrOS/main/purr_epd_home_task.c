/*
 * purr_epd_home_task.c - the Waveshare e-paper board's home screen on the device (plan3.md, Release 1.2, W2): the two buttons, the numbers of the Status page, and the two panel
 * functions the Mini's drawing code (mini_gfx.c) calls, which here put pixels on the `display` catcall (the fast driver, kernel/src/epd_fast.c). The screen itself is purr_epd_home.c.
 */
#include "sdkconfig.h"

#if CONFIG_PURR_EPD_FAST

#include <stdio.h>
#include <string.h>

#include "driver/gpio.h"
#include "esp_app_desc.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "purr_battery.h"
#include "purr_board.h"
#include "purr_epd.h"
#include "purr_epd_home.h"
#include "purr_kernel.h"
#include "purr_net.h"
#include "purr_settings.h"
#include "purr_sysupdate.h"

static const char *TAG = "epd_home";

/* what mini_gfx.c needs of a panel (PurrOSMini/main/mini_lcd.h, which is the CYD's own): fill and write, onto the display catcall */
void mini_lcd_fill(int x, int y, int w, int h, uint16_t c)
{
    const purr_display_v2_t *d = purr_kernel_display();
    if (d != NULL) {
        d->fill(x, y, w, h, c);
    }
}

void mini_lcd_write(int x, int y, int w, int h, const uint16_t *px)
{
    const purr_display_v2_t *d = purr_kernel_display();
    if (d != NULL) {
        d->blit(x, y, w, h, px);
    }
}

static void status_cb(epd_home_status_t *o)
{
    int pct = -1, mv = 0;
    if (purr_battery_get(&pct, &mv)) {
        o->battery_pct = pct;
        o->battery_mv = mv;
    }
    o->free_kb = (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024);
    o->psram_kb = (unsigned)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024);
    o->uptime_s = (long)(esp_timer_get_time() / 1000000);
    purr_net_status_t ns;
    purr_net_status(&ns);
    snprintf(o->wifi, sizeof(o->wifi), "%s", ns.connected ? ns.ip : "off");
    /* The version of the system that is installed on this device (the signed kernel slot's header, as Settings > About shows it), not the build
     * string of the image: that is the tool's (studio's) own version and says nothing about this device. */
    char kv[16] = "", ov[16];
    purr_sysupdate_versions(kv, ov);
    snprintf(o->version, sizeof(o->version), "%.23s", kv[0] ? kv : esp_app_get_description()->version);
}

static int get_mode_cb(void) { return purr_epd_mode(); }
/* the choice is kept in the settings store (display.epd_mode: fast, gray or standard) and read back at the next start */
static const char *const k_mode_names[3] = {"fast", "gray", "standard"};
static void set_mode_cb(int m)
{
    purr_epd_set_mode(m);
    if (m >= 0 && m <= 2) {
        purr_settings_kv_set("display.epd_mode", k_mode_names[m]);
    }
}
static void clean_cb(void) { purr_epd_clean(); }
static int forced_cb(void) { return purr_epd_forced_standard(); }

/* the first start asks once how the screen is to be driven (plan3.md W8): "display.epd_asked" is set when it has been answered; the boot key held at power-up never shows a question (standard) */
static int first_run_cb(void)
{
    char v[4];
    return purr_settings_kv_get("display.epd_asked", v, sizeof(v)) != 0 && !purr_epd_forced_standard();
}
static void first_done_cb(void) { purr_settings_kv_set("display.epd_asked", "1"); }

static const epd_home_ops_t s_ops = {status_cb, get_mode_cb, set_mode_cb, clean_cb, forced_cb, first_run_cb, first_done_cb};

typedef struct {
    int pin;
    int was;
    int fired;
    int64_t down;
} btn_t;

/* 0 nothing, 1 a tap (on release), 2 a hold (as soon as it has lasted hold_ms) */
static int poll(btn_t *b, int64_t now, int hold_ms)
{
    int level = gpio_get_level((gpio_num_t)b->pin) == 0;        /* active low */
    int ret = 0;
    if (level && !b->was) {
        b->down = now;
        b->fired = 0;
    }
    if (level && !b->fired && now - b->down >= (int64_t)hold_ms * 1000) {
        b->fired = 1;
        ret = 2;
    }
    if (!level && b->was && !b->fired && now - b->down >= 30 * 1000) {      /* 30 ms: a bounce is not a tap */
        ret = 1;
    }
    b->was = level;
    return ret;
}

static void home_task(void *arg)
{
    (void)arg;
    const purr_board_t *b = purr_board();
    btn_t pwr = {.pin = b->btn_pwr_pin}, boot = {.pin = b->btn_boot_pin};
    int hold_ms = b->btn_hold_ms > 0 ? b->btn_hold_ms : 500;
    int64_t last_live = 0;
    purr_epd_set_invert(0);                       /* the home is drawn black on white */
    char saved[12];
    if (purr_settings_kv_get("display.epd_mode", saved, sizeof(saved)) == 0) {
        for (int m = 0; m < 3; m++) {
            if (strcmp(saved, k_mode_names[m]) == 0) {
                purr_epd_set_mode(m);                 /* a start with the boot key held stays standard (the driver ignores this then) */
            }
        }
    }
    epd_home_start(&s_ops);
    for (;;) {
        int64_t now = esp_timer_get_time();
        int ev = 0;
        int p = b->btn_pwr_pin >= 0 ? poll(&pwr, now, hold_ms) : 0;
        int k = b->btn_boot_pin >= 0 ? poll(&boot, now, hold_ms) : 0;
        if (p == 1) {
            ev = EPD_EV_NEXT;
        } else if (p == 2) {
            ev = EPD_EV_BACK;
        } else if (k == 1) {
            ev = EPD_EV_SELECT;
        } else if (k == 2) {
            ev = EPD_EV_PREV;
        }
        if (ev != 0 && epd_home_event(ev)) {
            epd_home_draw();
            last_live = now;
        } else if (epd_home_live() && now - last_live > 5 * 1000000) {       /* the Status page's numbers move */
            epd_home_draw();
            last_live = now;
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}

void purr_epd_home_start(void)
{
    if (xTaskCreate(home_task, "epd_home", 4096, NULL, 4, NULL) != pdPASS) {
        ESP_LOGE(TAG, "no task for the home screen");
    }
}

#endif
