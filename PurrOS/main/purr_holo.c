/* SPDX-License-Identifier: Apache-2.0
 * The 4.4-style (Holo) shell is licensed under the Apache License, Version 2.0, the licence the Android Open Source Project uses, in respect of its pictures (Android 4.4.4).
 * The licence text is in UI/holo-assets/NOTICE; the rest of PURR OS is under the GNU GPL version 3 (LICENSE). See THIRD_PARTY.md. */
/*
 * purr_holo.c - the 4.4-style (Holo) shell, the core (purr_holo.h, plan1.md D20; the numbers are UI/holo-444-spec.md, read from the 4.4.4 source).
 *
 * The same job as purr_android.c (the Froyo shell this was started from) and the same contract (purr_ui_core.h): the shared Settings, Developer Portal, task manager,
 * permission prompt and the windows of the `ui` catcall call the w10m_* functions below and draw themselves with the theme roles, so they run in this shell with no
 * change of their own (the theme's Holo look paints them). This file builds the shell, the status bar (clock, the 4.4 battery meter, Wi-Fi, service), the navigation bar
 * (Back, Home, Recents, at the bottom or at the side), and keeps the banner and busy states, brightness, orientation and the settings keys. The rest of the shell is in
 * purr_holo_home.c (home, hotseat, drawer, options menu), purr_holo_shade.c (the notification shade with quick settings) and purr_holo_lock.c (lock and sign-in).
 *
 * Sizes are in dp (purr_ui_metrics.h): 0.75 px per dp at scale 1x, scale 1x to 3x in quarter steps (ui.scale). The status bar is 25 dp, the navigation bar 48 dp (42 dp
 * wide at the side), as in 4.4.4's dimens.xml.
 *
 * Everything here runs on the UI service task, the only place LVGL may be called from. The entry points other tasks use hop over with purr_ui_service_run().
 *
 * Keys: Back, Home and Recents are the three keys of the navigation bar. Home is also a hold of the trackball's button (0.6 s), Back is also Esc, Menu (a keyboard key)
 * opens the options menu on the home screen. Esc on the lock screen does nothing; the lock screen is left with a swipe or the Menu key.
 */
/* the shared shell interface this file implements gets its own names (purr_shell_names.h): purr_shell.c defines the real ones */
#define PURR_SHELL_IMPL_ANDROID
#include "purr_shell_names.h"
#include "purr_brand.h"
#include "esp_attr.h"
#include "purr_holo.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "esp_log.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lvgl.h"
#include "sdkconfig.h"

#include "commands.h"
#include "login.h"
#include "purr_shell.h"
#include "purr_holo_priv.h"
#if CONFIG_PURR_BOARD_STUDIO
#include "studio/purr_ui_studio.h"
#endif
#include "purr_appmgr.h"
#include "purr_battery.h"
#include "purr_radio_bars.h"
#include "purr_catrt.h"
#include "purr_catrt_game.h"
#include "purr_catrt_ui.h"
#include "purr_console.h"
#include "purr_kernel.h"
#include "purr_lvgl.h"
#include "purr_power_plat.h"
#include "purr_settings.h"
#include "purr_statusicons.h"
#include "purr_ui_assets.h"
#include "purr_ui_appscreen.h"
#include "purr_ui_metrics.h"
#include "purr_ui_config.h"
#include "purr_ui_service.h"
#include "purr_ui_theme.h"
#include "purr_wallpaper.h"

static void lock_on_sleep(int on);

static const char *TAG = "holo";

static int s_nav_side;                  /* ui.nav: 0 the bar is at the bottom, 1 at the side */
static int s_bat_pct_on;                /* ui.battery_percent: the number beside the battery meter */
static int s_translucent = -1;               /* the bars are 40% black over the wallpaper (home, lock) and solid elsewhere */

#define HOLD_HOME_MS 600                /* a trackball hold that means Home */
#define BANNER_MS    5000

/* ---------------------------------------------------------------- assets as LVGL images */

typedef struct {
    char name[24];
    lv_image_dsc_t dsc;
    int ok;
} img_slot_t;

static EXT_RAM_BSS_ATTR img_slot_t s_imgs[96];
static int s_nimgs;

/* The icon pack (UI/android-assets), as packed: RGB565 with an alpha plane. The pixels stay in the mapped flash partition; only this small
 * descriptor is built. NULL if the asset is missing, in which case callers draw without it. */
const lv_image_dsc_t *w10m_img(const char *name)
{
    for (int i = 0; i < s_nimgs; i++) {
        if (strcmp(s_imgs[i].name, name) == 0) {
            return s_imgs[i].ok ? &s_imgs[i].dsc : NULL;
        }
    }
    if (s_nimgs >= (int)(sizeof(s_imgs) / sizeof(s_imgs[0]))) {
        return NULL;
    }
    img_slot_t *s = &s_imgs[s_nimgs++];
    snprintf(s->name, sizeof(s->name), "%s", name);
    const purr_asset_t *a = purr_ui_assets_find(name);
    if (a == NULL) {
        s->ok = 0;
        return NULL;
    }
    int alpha = a->color_format == PURR_ASSET_RGB565A8;
    s->dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
    s->dsc.header.cf = alpha ? LV_COLOR_FORMAT_RGB565A8 : LV_COLOR_FORMAT_RGB565;
    s->dsc.header.flags = 0;
    s->dsc.header.w = a->width;
    s->dsc.header.h = a->height;
    s->dsc.header.stride = (uint32_t)a->width * 2;
    s->dsc.data_size = (uint32_t)a->width * a->height * (alpha ? 3 : 2);
    s->dsc.data = (const uint8_t *)a->pixels;
    s->ok = 1;
    return &s->dsc;
}

static int disp_w(void) { return (int)lv_display_get_horizontal_resolution(NULL); }
static int disp_h(void) { return (int)lv_display_get_vertical_resolution(NULL); }

int w10m_disp_w(void) { return disp_w(); }
int w10m_disp_h(void) { return disp_h(); }

/* ---------------------------------------------------------------- shell state */

static lv_obj_t *s_wall;                /* the wallpaper gradient lives in purr_holo_home.c; this is the screen's own background */
static lv_obj_t *s_strip;               /* the status strip, always on top */
static lv_obj_t *s_clock, *s_wifi, *s_sig, *s_ticker, *s_dev;
static lv_obj_t *s_nicon[4];            /* a small icon for each of the first four notifications */
static lv_obj_t *s_keys;                /* the navigation bar */
static int s_signed_in;
static int s_brightness = 255;

lv_obj_t *hl_strip(void) { return s_strip; }
int hl_signed_in(void) { return s_signed_in; }
void hl_signed_in_set(void) { s_signed_in = 1; }

/* ---------------------------------------------------------------- the status strip */

/* 24-hour or 12-hour, from the time.clock24 setting (Settings > Date and time). */
static void fmt_hm(const struct tm *tm, char *buf, size_t cap)
{
    if (purr_settings_kv_int("time.clock24", 1)) {
        snprintf(buf, cap, "%02d:%02d", tm->tm_hour, tm->tm_min);
    } else {
        int h = tm->tm_hour % 12;
        snprintf(buf, cap, "%d:%02d %s", h == 0 ? 12 : h, tm->tm_min, tm->tm_hour < 12 ? "AM" : "PM");
    }
}

static void set_icon(lv_obj_t *obj, const char *asset)
{
    const lv_image_dsc_t *d = obj != NULL && asset != NULL ? w10m_img(asset) : NULL;
    if (d != NULL) {
        lv_image_set_src(obj, d);
        lv_obj_remove_flag(obj, LV_OBJ_FLAG_HIDDEN);
    } else if (obj != NULL) {
        lv_obj_add_flag(obj, LV_OBJ_FLAG_HIDDEN);
    }
}

/* half a dp, for the battery meter (10.5 x 16 dp): px for `x2` half-dps */
static int dp2(int x2) { return (x2 * CONFIG_PURR_UI_DENSITY16 * purr_ui_scale_q() + 64) / 128; }     /* halves of a dp */

typedef struct {
    lv_obj_t *box, *nub, *body, *fill, *bolt;
} meter_t;
static meter_t s_m;
static lv_obj_t *s_pct;                 /* the number beside the meter (ui.battery_percent) */
static int s_bat_level = -1, s_bat_plugged;

/* The 4.4.4 BatteryMeterView, ported (tools/holo_spec.py rows "battery"): a 10.5 x 16 dp view, the nub 25% to 75% of the width and 12% of the height, a body of 40% white, filled
 * from the bottom in white, red (#ff3300) at 15% or less and not plugged, a bolt in 70% black while it charges. Rebuilt when the scale changes. */
static void meter_make(meter_t *m, lv_obj_t *parent)
{
    memset(m, 0, sizeof(*m));
    m->box = lv_obj_create(parent);
    lv_obj_remove_style_all(m->box);
    lv_obj_clear_flag(m->box, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    m->nub = lv_obj_create(m->box);
    m->body = lv_obj_create(m->box);
    m->fill = lv_obj_create(m->box);
    lv_obj_t *parts[3] = {m->nub, m->body, m->fill};
    for (int i = 0; i < 3; i++) {
        lv_obj_remove_style_all(parts[i]);
        lv_obj_clear_flag(parts[i], LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_style_bg_opa(parts[i], LV_OPA_COVER, 0);
    }
    lv_obj_set_style_bg_color(m->nub, lv_color_white(), 0);
    lv_obj_set_style_bg_opa(m->nub, LV_OPA_40, 0);
    lv_obj_set_style_bg_color(m->body, lv_color_white(), 0);
    lv_obj_set_style_bg_opa(m->body, LV_OPA_40, 0);                    /* #66FFFFFF: the empty part */
    lv_obj_set_style_bg_color(m->fill, lv_color_white(), 0);
    m->bolt = lv_label_create(m->box);
    lv_label_set_text(m->bolt, LV_SYMBOL_CHARGE);
    lv_obj_set_style_text_font(m->bolt, PURR_FONT(12), 0);
    lv_obj_set_style_text_color(m->bolt, lv_color_hex(0x262626), 0);   /* batterymeter_bolt_color #B2000000 on white */
    lv_obj_add_flag(m->bolt, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(m->box, LV_OBJ_FLAG_HIDDEN);
}

/* Draws one meter into a box of w x h px for a level (-1: hide it) */
static void meter_paint(meter_t *m, int w, int h, int pct, int plugged)
{
    if (m->box == NULL) {
        return;
    }
    if (pct < 0) {
        lv_obj_add_flag(m->box, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    int nub_h = h * 12 / 100 > 0 ? h * 12 / 100 : 1;
    int body_h = h - nub_h;
    lv_obj_set_size(m->box, w, h);
    lv_obj_set_size(m->nub, w / 2, nub_h);
    lv_obj_set_pos(m->nub, w / 4, 0);
    lv_obj_set_size(m->body, w, body_h);
    lv_obj_set_pos(m->body, 0, nub_h);
    int level = pct >= 96 ? 100 : (pct <= 4 ? 0 : pct);                   /* FULL and EMPTY, as BatteryMeterView */
    int fh = body_h * level / 100;
    lv_obj_set_size(m->fill, w, fh);
    lv_obj_set_pos(m->fill, 0, nub_h + body_h - fh);
    lv_obj_set_style_bg_color(m->fill, !plugged && pct <= 15 ? lv_color_hex(0xFF3300) : lv_color_white(), 0);
    if (fh == 0) {
        lv_obj_add_flag(m->fill, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_remove_flag(m->fill, LV_OBJ_FLAG_HIDDEN);
    }
    if (plugged) {
        lv_obj_remove_flag(m->bolt, LV_OBJ_FLAG_HIDDEN);
        lv_obj_align(m->bolt, LV_ALIGN_CENTER, 0, nub_h / 2);
    } else {
        lv_obj_add_flag(m->bolt, LV_OBJ_FLAG_HIDDEN);
    }
    lv_obj_remove_flag(m->box, LV_OBJ_FLAG_HIDDEN);
}

static meter_t s_tm;                    /* the quick settings tile's meter (22 x 32 dp), when the shade has made it */

static void meter_draw(int pct, int plugged)
{
    s_bat_level = pct;
    s_bat_plugged = plugged;
    meter_paint(&s_m, dp2(21), purr_ui_dp(16), pct, plugged);
    meter_paint(&s_tm, purr_ui_dp(22), purr_ui_dp(32), pct, plugged);
    if (s_pct == NULL) {
        return;
    }
    if (pct >= 0 && s_bat_pct_on) {
        char t[16];
        snprintf(t, sizeof(t), "%d%%", pct);
        lv_label_set_text(s_pct, t);
        lv_obj_remove_flag(s_pct, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(s_pct, LV_OBJ_FLAG_HIDDEN);
    }
}

/* The shade's Battery tile asks for a meter of its own (22 x 32 dp, as quick_settings_tile_battery.xml) and for the level to write under it. */
lv_obj_t *hl_battery_tile_meter(lv_obj_t *parent)
{
    meter_make(&s_tm, parent);
    meter_paint(&s_tm, purr_ui_dp(22), purr_ui_dp(32), s_bat_level, s_bat_plugged);
    return s_tm.box;
}

int hl_battery_level(int *plugged)
{
    if (plugged != NULL) {
        *plugged = s_bat_plugged;
    }
    return s_bat_level;
}

/* The status strip. The clock is at the right (4.4), the left or the centre (ui.clock). The battery meter, its number, Wi-Fi and the service icon always sit from the right edge leftwards
 * (after the clock when the clock is at the right, 4 dip between them). The notification dots and the ticker use the left, after the clock when the clock is at the left. Every item
 * is centred in the strip by its own height, so nothing rides high or low. */
static int s_clock_pos;                 /* ui.clock: 0 right, 1 left, 2 centre */

static void put_mid(lv_obj_t *o, int x_from_left)
{
    int sh = HL_STATUS_H;
    lv_obj_update_layout(o);
    lv_obj_set_align(o, LV_ALIGN_TOP_LEFT);         /* an earlier lv_obj_align left an alignment on it: x and y would be offsets from that */
    lv_obj_set_pos(o, x_from_left, (sh - lv_obj_get_height(o)) / 2);
}

static void put_mid_r(lv_obj_t *o, int x_from_right)
{
    lv_obj_update_layout(o);                        /* the width is only right after a layout pass */
    put_mid(o, disp_w() - x_from_right - lv_obj_get_width(o));
}

static void status_layout(void)
{
    if (s_strip == NULL || s_clock == NULL || s_ticker == NULL || s_dev == NULL) {
        return;                                     /* the strip is still being built (the DEV badge asks for a layout as soon as it exists) */
    }
    int sh = HL_STATUS_H, dw = disp_w(), pad = purr_ui_dp(6), gap = purr_ui_dp(4), cw = purr_ui_dp(46);
    lv_obj_set_size(s_strip, dw, sh);
    lv_obj_set_pos(s_strip, 0, 0);
    lv_obj_set_style_text_font(s_clock, purr_ui_font(14), 0);
    lv_obj_set_width(s_clock, cw);
    int xr = pad;                                   /* distance from the right edge of the next item on the right */
    int left_free = purr_ui_dp(8);                  /* where the notification dots and the ticker may start */
    if (s_clock_pos == 1) {
        lv_obj_set_style_text_align(s_clock, LV_TEXT_ALIGN_LEFT, 0);
        put_mid(s_clock, pad);
        left_free = pad + cw + gap;
    } else if (s_clock_pos == 2) {
        lv_obj_set_style_text_align(s_clock, LV_TEXT_ALIGN_CENTER, 0);
        put_mid(s_clock, (dw - cw) / 2);
    } else {
        lv_obj_set_style_text_align(s_clock, LV_TEXT_ALIGN_RIGHT, 0);
        put_mid_r(s_clock, pad);
        xr = pad + cw + gap;
    }
    if (s_m.box != NULL && !lv_obj_has_flag(s_m.box, LV_OBJ_FLAG_HIDDEN)) {
        put_mid_r(s_m.box, xr);
        xr += lv_obj_get_width(s_m.box) + gap;
    }
    if (s_pct != NULL && !lv_obj_has_flag(s_pct, LV_OBJ_FLAG_HIDDEN)) {
        lv_obj_set_style_text_font(s_pct, purr_ui_font(12), 0);
        put_mid_r(s_pct, xr);
        xr += lv_obj_get_width(s_pct) + purr_ui_dp(5);
    }
    lv_obj_t *icons[2] = {s_wifi, s_sig};
    for (int i = 0; i < 2; i++) {
        if (icons[i] != NULL && !lv_obj_has_flag(icons[i], LV_OBJ_FLAG_HIDDEN)) {
            put_mid_r(icons[i], xr);
            xr += lv_obj_get_width(icons[i]) + purr_ui_dp(5);
        }
    }
    int left_end = s_clock_pos == 2 ? (dw - cw) / 2 - gap : dw - xr - purr_ui_dp(4);     /* the ticker ends before the clock (centre) or the first right-hand icon */
    lv_obj_set_style_text_font(s_ticker, purr_ui_font(14), 0);
    lv_obj_set_width(s_ticker, left_end - left_free > purr_ui_dp(20) ? left_end - left_free : purr_ui_dp(20));
    put_mid(s_ticker, left_free);
    for (int i = 0; i < 4; i++) {
        if (s_nicon[i] != NULL) {
            lv_obj_set_size(s_nicon[i], purr_ui_dp(8), purr_ui_dp(8));
            put_mid(s_nicon[i], left_free + i * purr_ui_dp(14));
        }
    }
    lv_obj_set_style_text_font(s_dev, purr_ui_font(12), 0);
    lv_obj_update_layout(s_dev);
    if (s_clock_pos == 2) {
        put_mid(s_dev, (dw + cw) / 2 + gap);                            /* the DEV badge beside the centred clock */
    } else {
        put_mid(s_dev, (dw - lv_obj_get_width(s_dev)) / 2);
    }
    lv_obj_update_layout(s_strip);
}

void hl_status_notes(int count)
{
    for (int i = 0; i < 4; i++) {
        if (s_nicon[i] == NULL) {
            continue;
        }
        if (i < count) {
            lv_obj_remove_flag(s_nicon[i], LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(s_nicon[i], LV_OBJ_FLAG_HIDDEN);
        }
    }
}

/* ---- the ticker: a banner, or work in progress. Froyo's own status bar ticks a new notification's text across the left for a few seconds. */

static int s_work_on;                   /* work in progress (w10m_busy_begin) */
static char s_work_text[64];
static lv_timer_t *s_banner_timer, *s_done_timer;

static void ticker_show(const char *text, int bad)
{
    lv_label_set_text(s_ticker, text);
    lv_obj_set_style_text_color(s_ticker, bad ? lv_color_hex(0xFFB900) : lv_color_white(), 0);
    lv_obj_remove_flag(s_ticker, LV_OBJ_FLAG_HIDDEN);
    for (int i = 0; i < 4; i++) {
        if (s_nicon[i] != NULL) {
            lv_obj_add_flag(s_nicon[i], LV_OBJ_FLAG_HIDDEN);        /* the text covers the notification icons while it is up */
        }
    }
    if (s_dev != NULL) {
        lv_obj_set_style_opa(s_dev, LV_OPA_TRANSP, 0);               /* and the developer badge, for those few seconds: it would draw through the words */
    }
}

static void ticker_hide(void)
{
    lv_obj_add_flag(s_ticker, LV_OBJ_FLAG_HIDDEN);
    if (s_dev != NULL) {
        lv_obj_set_style_opa(s_dev, LV_OPA_COVER, 0);
    }
    hl_status_notes(hl_shade_count());
}

static void banner_end_cb(lv_timer_t *t)
{
    (void)t;
    s_banner_timer = NULL;
    if (s_work_on) {
        ticker_show(s_work_text, 0);                    /* the work is still going: its words come back */
    } else {
        ticker_hide();
    }
}

static void done_cb(lv_timer_t *t)
{
    (void)t;
    s_done_timer = NULL;
    if (s_banner_timer == NULL && !s_work_on) {
        ticker_hide();
    }
}

/* Any status, error or new notification takes over the left of the strip for 5 seconds (an error in amber). A second one replaces the first and
 * restarts the five seconds. Work in progress waits behind it and comes back. */
void w10m_banner(const char *msg, int bad)
{
    if (s_strip == NULL || msg == NULL || msg[0] == '\0') {
        return;
    }
    if (s_done_timer != NULL) {
        lv_timer_delete(s_done_timer);
        s_done_timer = NULL;
    }
    if (s_banner_timer != NULL) {
        lv_timer_delete(s_banner_timer);
    }
    ticker_show(msg, bad);
    s_banner_timer = lv_timer_create(banner_end_cb, BANNER_MS, NULL);
    lv_timer_set_repeat_count(s_banner_timer, 1);
}

typedef struct {
    char msg[96];
    int bad;
} banner_req_t;

static void *banner_ui(void *arg)
{
    banner_req_t *r = arg;
    w10m_banner(r->msg, r->bad);
    return NULL;
}

/* The same from any task (an app's catcall, a worker). */
void w10m_banner_post(const char *msg, int bad)
{
    banner_req_t r = {.bad = bad};
    snprintf(r.msg, sizeof(r.msg), "%s", msg != NULL ? msg : "");
    purr_ui_service_run(banner_ui, &r, NULL);
}

void w10m_busy_begin(const char *msg)
{
    if (s_strip == NULL) {
        return;
    }
    if (s_done_timer != NULL) {
        lv_timer_delete(s_done_timer);
        s_done_timer = NULL;
    }
    snprintf(s_work_text, sizeof(s_work_text), "%s", msg != NULL && msg[0] ? msg : "Working...");
    s_work_on = 1;
    if (s_banner_timer != NULL) {                       /* a banner is up: the work shows when it ends */
        return;
    }
    ticker_show(s_work_text, 0);
}

void w10m_busy_end(void)
{
    if (!s_work_on) {
        return;
    }
    s_work_on = 0;
    if (s_banner_timer != NULL) {                       /* a banner is on the strip: let it finish */
        return;
    }
    ticker_show("Done", 0);
    s_done_timer = lv_timer_create(done_cb, 500, NULL);
    lv_timer_set_repeat_count(s_done_timer, 1);
}

/* ---- DEV badge */

void w10m_dev_badge_update(void)
{
    if (s_dev == NULL) {
        return;
    }
    if (purr_security_unsigned_apps_allowed()) {
        lv_label_set_text(s_dev, "UNSIGNED APPS OK");
        lv_obj_remove_flag(s_dev, LV_OBJ_FLAG_HIDDEN);
    } else if (purr_security_dev_active()) {
        lv_label_set_text(s_dev, "DEV");
        lv_obj_remove_flag(s_dev, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(s_dev, LV_OBJ_FLAG_HIDDEN);
    }
    status_layout();
}

/* ---- the once-a-second tick: the clock, the battery and the Wi-Fi picture */

static void clock_tick(lv_timer_t *timer)
{
    (void)timer;
    char notice[64];
    if (purr_catrt_take_notice(notice, sizeof(notice))) {      /* the runtime closed an app for room, or refused a service */
        w10m_banner(notice, 0);
    }
    time_t now = time(NULL);
    char buf[12];
    if (now > 1000000000) {
        struct tm tm;
        localtime_r(&now, &tm);
        fmt_hm(&tm, buf, sizeof(buf));
    } else {
        snprintf(buf, sizeof(buf), "--:--");            /* the clock has not been set */
    }
    lv_label_set_text(s_clock, buf);

    int pct;
    if (purr_battery_get(&pct, NULL)) {
        meter_draw(pct, purr_battery_charging());
    } else {
        meter_draw(-1, 0);
    }

    wifi_ap_record_t ap;
    if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) {
        set_icon(s_wifi, "st_wifi");
    } else {
        lv_obj_add_flag(s_wifi, LV_OBJ_FLAG_HIDDEN);    /* not connected */
    }
    if (purr_radio_bars() >= 0) {                       /* service = the LoRa radio's last-heard signal; no radio, no icon */
        set_icon(s_sig, "st_signal");
    } else {
        lv_obj_add_flag(s_sig, LV_OBJ_FLAG_HIDDEN);
    }
    hl_chrome_update();
    status_layout();
}

/* Pull the shade down from the strip: a tap toggles it, a drag down opens it, a drag up closes it. */
static void strip_cb(lv_event_t *e)
{
    static int y0;
    lv_event_code_t code = lv_event_get_code(e);
    lv_indev_t *in = lv_indev_active();
    if (in == NULL) {
        return;
    }
    lv_point_t p;
    lv_indev_get_point(in, &p);
    if (code == LV_EVENT_PRESSED) {
        y0 = p.y;
    } else if (code == LV_EVENT_RELEASED && !hl_lock_is_on()) {
        int dy = p.y - y0;
        if (dy > 10 && !hl_shade_is_open()) {
            hl_shade_toggle();
        } else if (dy < -10 && hl_shade_is_open()) {
            hl_shade_close();
        } else if (dy >= -10 && dy <= 10) {
            hl_shade_toggle();
        }
    }
}

static void build_status(void)
{
    s_strip = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(s_strip);
    lv_obj_set_size(s_strip, LV_PCT(100), HL_STATUS_H);
    lv_obj_align(s_strip, LV_ALIGN_TOP_MID, 0, 0);
    lv_obj_set_style_bg_color(s_strip, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(s_strip, LV_OPA_COVER, 0);
    lv_obj_clear_flag(s_strip, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(s_strip, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_strip, strip_cb, LV_EVENT_ALL, NULL);

    for (int i = 0; i < 4; i++) {                       /* a small blue mark for each of the first four notifications, left to right (4.4 shows the app's own glyph; this OS has none) */
        s_nicon[i] = lv_obj_create(s_strip);
        lv_obj_remove_style_all(s_nicon[i]);
        lv_obj_set_style_radius(s_nicon[i], LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_color(s_nicon[i], purr_theme_accent_color(), 0);
        lv_obj_set_style_bg_opa(s_nicon[i], LV_OPA_COVER, 0);
        lv_obj_add_flag(s_nicon[i], LV_OBJ_FLAG_HIDDEN);
        lv_obj_remove_flag(s_nicon[i], LV_OBJ_FLAG_CLICKABLE);
    }

    s_ticker = lv_label_create(s_strip);
    lv_label_set_long_mode(s_ticker, LV_LABEL_LONG_DOT);
    lv_obj_add_flag(s_ticker, LV_OBJ_FLAG_HIDDEN);

    s_dev = lv_label_create(s_strip);
    lv_obj_set_style_text_color(s_dev, lv_color_hex(0xFFB900), 0);
    lv_obj_align(s_dev, LV_ALIGN_CENTER, 0, 0);
    w10m_dev_badge_update();

    s_clock = lv_label_create(s_strip);
    lv_obj_set_style_text_color(s_clock, lv_color_white(), 0);
    lv_obj_set_style_text_align(s_clock, LV_TEXT_ALIGN_RIGHT, 0);

    meter_make(&s_m, s_strip);
    s_pct = lv_label_create(s_strip);
    lv_obj_set_style_text_color(s_pct, lv_color_white(), 0);
    lv_obj_add_flag(s_pct, LV_OBJ_FLAG_HIDDEN);
    s_sig = lv_image_create(s_strip);
    s_wifi = lv_image_create(s_strip);
    lv_obj_t *icons[2] = {s_sig, s_wifi};
    for (int i = 0; i < 2; i++) {
        lv_obj_remove_flag(icons[i], LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_flag(icons[i], LV_OBJ_FLAG_HIDDEN);
    }
    status_layout();
    clock_tick(NULL);
    lv_timer_create(clock_tick, 1000, NULL);
}

/* ---------------------------------------------------------------- the navigation bar: Back, Home, Recents */

typedef enum { KEY_BACK, KEY_HOME, KEY_RECENTS } hl_key_t;
static lv_obj_t *s_navk[3], *s_navimg[3];

static void key_clicked(lv_event_t *e)
{
    switch ((hl_key_t)(intptr_t)lv_event_get_user_data(e)) {
    case KEY_BACK: hl_back(); break;
    case KEY_HOME: hl_go_home(); break;
    case KEY_RECENTS: hl_recents(); break;
    }
}

/* 48 dp tall at the bottom, 42 dp wide at the side (the bar the 4.4 tablets and landscape phones have), keys 80 dp long. The pictures are the official 4.4.4 key glyphs;
 * the side bar has its own (the same glyphs turned). The theme is told how much room the bar takes, so Settings, the windows and every sheet end where it begins. */
static void nav_layout(void)
{
    int bottom_h = s_nav_side ? 0 : purr_ui_dp(48), side_w = s_nav_side ? purr_ui_dp(42) : 0;
    purr_theme_set_status_h(purr_ui_dp(25));
    purr_theme_set_nav(bottom_h, side_w);
    if (s_keys == NULL) {
        return;
    }
    int w = disp_w(), h = disp_h(), sh = HL_STATUS_H, key = purr_ui_dp(80);
    if (s_nav_side) {
        lv_obj_set_size(s_keys, side_w, h - sh);
        lv_obj_set_pos(s_keys, w - side_w, sh);
    } else {
        lv_obj_set_size(s_keys, w, bottom_h);
        lv_obj_set_pos(s_keys, 0, h - bottom_h);
    }
    static const char *const glyph[2][3] = {{"nav_back", "nav_home", "nav_recent"}, {"nav_back_land", "nav_home_land", "nav_recent_land"}};
    int span = 3 * key, off = s_nav_side ? (h - sh - span) / 2 : (w - span) / 2;
    for (int i = 0; i < 3; i++) {
        int slot = s_nav_side ? 2 - i : i;                          /* at the side Back is at the bottom and Recents at the top */
        lv_obj_set_size(s_navk[i], s_nav_side ? side_w : key, s_nav_side ? key : bottom_h);
        lv_obj_set_pos(s_navk[i], s_nav_side ? 0 : off + slot * key, s_nav_side ? off + slot * key : 0);
        const lv_image_dsc_t *d = w10m_img(glyph[s_nav_side][i]);
        if (d != NULL && s_navimg[i] != NULL) {
            lv_image_set_src(s_navimg[i], d);
            lv_image_set_scale(s_navimg[i], 256 * purr_ui_scale_q() / 4);        /* the pictures are made for 1x */
            lv_obj_center(s_navimg[i]);
        }
    }
}

static void build_keys(void)
{
    s_keys = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(s_keys);
    lv_obj_set_style_bg_color(s_keys, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(s_keys, LV_OPA_COVER, 0);
    lv_obj_clear_flag(s_keys, LV_OBJ_FLAG_SCROLLABLE);
    for (int i = 0; i < 3; i++) {
        lv_obj_t *b = lv_obj_create(s_keys);
        s_navk[i] = b;
        lv_obj_remove_style_all(b);
        lv_obj_clear_flag(b, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_style_bg_color(b, lv_color_white(), LV_STATE_PRESSED);
        lv_obj_set_style_bg_opa(b, LV_OPA_20, LV_STATE_PRESSED);
        lv_obj_add_event_cb(b, key_clicked, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        s_navimg[i] = lv_image_create(b);
        lv_obj_remove_flag(s_navimg[i], LV_OBJ_FLAG_CLICKABLE);
        if (w10m_img(i == KEY_BACK ? "nav_back" : i == KEY_HOME ? "nav_home" : "nav_recent") == NULL) {     /* without the pack: words, so the keys still work */
            lv_obj_t *l = lv_label_create(b);
            lv_label_set_text(l, i == KEY_BACK ? "Back" : i == KEY_HOME ? "Home" : "Recent");
            lv_obj_set_style_text_color(l, lv_color_hex(0xAAB4B9), 0);
            lv_obj_center(l);
        }
    }
    nav_layout();
}

/* ---- what the three keys do */

/* Whether the home screen is what the user is looking at: no sheet, window, shade, menu or drawer over it. */
static int home_is_showing(void)
{
    return !w10m_settings_is_open() && !w10m_devportal_is_open() && !w10m_tasks_is_open() && !hl_shade_is_open() &&
           !hl_drawer_is_open() && !purr_catrt_ui_is_open() && !purr_appscreen_is_open()
#if CONFIG_PURR_BOARD_STUDIO
           && !w10m_studio_is_open()
#endif
           ;
}

void hl_go_home(void)
{
    if (hl_lock_is_on() || !s_signed_in || w10m_perm_is_open()) {
        return;
    }
    hl_shade_close();
    w10m_tasks_close();
    for (int i = 0; i < 4 && w10m_settings_is_open(); i++) {
        w10m_settings_back();                           /* up a page at a time, the last one closes it */
    }
    for (int i = 0; i < 4 && w10m_devportal_is_open(); i++) {
        w10m_devportal_back();
    }
#if CONFIG_PURR_BOARD_STUDIO
    w10m_studio_close();
#endif
    purr_appscreen_close();                             /* the screens of a view-serving app (Messages) */
    purr_catrt_home();                                  /* the app in front steps back; it is not closed */
    hl_home_reset();
    hl_chrome_update();
}

/* Recents: the running apps as cards (purr_ui_tasks.c); a second press goes back, as 4.4's does. */
void hl_recents(void)
{
    if (hl_lock_is_on() || !s_signed_in || w10m_perm_is_open()) {
        return;
    }
    hl_shade_close();
    if (w10m_tasks_is_open()) {
        w10m_tasks_close();
    } else {
        w10m_tasks_open();
    }
    hl_chrome_update();
}

/* The status and navigation bars are 40% black over the wallpaper (home, lock) and solid black over anything else, as 4.4's translucent bars (config_... dimens.xml
 * system_bar_background_semi_transparent). Called on the one-second tick and after every key. */
int hl_transparent(void)
{
    return purr_theme_transparency();                    /* Settings > PURR tweaks > Transparency; off by default (owner 2026-12-18) */
}

void hl_chrome_update(void)
{
    int tr = s_signed_in ? (hl_lock_is_on() || home_is_showing()) : 0;
    tr = tr ? (hl_transparent() ? 1 : 2) : 0;             /* 1 = 40% black, 2 = a settled solid black over the wallpaper, 0 = solid */
    if (tr == s_translucent && s_strip != NULL) {
        return;
    }
    s_translucent = tr;
    lv_opa_t opa = tr == 1 ? LV_OPA_40 : LV_OPA_COVER;
    if (s_strip != NULL) {
        lv_obj_set_style_bg_opa(s_strip, opa, 0);
    }
    if (s_keys != NULL) {
        lv_obj_set_style_bg_opa(s_keys, opa, 0);
    }
}

void hl_back(void)
{
    if (!s_signed_in && !hl_lock_is_on()) {
        hl_signin_back();                              /* the sign-in screen: from the password back to the accounts */
        return;
    }
    if (hl_lock_is_on() || !s_signed_in || w10m_perm_is_open()) {
        return;
    }
    if (hl_shade_is_open()) {
        hl_shade_close();
    } else if (hl_home_back()) {
        /* the options menu or the drawer closed */
    } else if (w10m_tasks_is_open()) {
        w10m_tasks_close();
    } else if (w10m_settings_is_open()) {
        w10m_settings_back();
    } else if (w10m_devportal_is_open()) {
        w10m_devportal_back();
#if CONFIG_PURR_BOARD_STUDIO
    } else if (w10m_studio_is_open()) {
        w10m_studio_back();
#endif
    } else if (purr_appscreen_is_open()) {
        purr_appscreen_back();
    } else {
        purr_catrt_ui_back();                           /* an app's window goes back or closes; on the home screen there is nothing to do */
    }
}

void hl_keys_visible(int on)                            /* the navigation bar is hidden on the lock screen and the sign-in screen (owner 2026-12-17: the 4.4 lock screen has none) */
{
    if (s_keys == NULL) {
        return;
    }
    if (on) {
        lv_obj_remove_flag(s_keys, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(s_keys, LV_OBJ_FLAG_HIDDEN);
    }
}

void hl_menu_key(void)
{
    if (hl_lock_is_on()) {
        hl_lock_unlock();                              /* Froyo's Menu key unlocks */
    } else if (!s_signed_in || w10m_perm_is_open()) {
        return;
    } else if (hl_shade_is_open()) {
        hl_shade_close();
    } else if (home_is_showing()) {
        hl_menu_toggle();
    }
}

static void home_hold(void)
{
    hl_go_home();
}

/* Esc is Back. On a device with a gamepad instead of a touch screen the other two keys of the key strip have keys too: Home is LV_KEY_HOME and Menu is
 * PURR_KEY_MENU (purr_lvgl.h); the gamepad driver sends them (Modules/drivers/gamepad_mcp23017_module.c: Y is Home, X is Menu). */
static int key_hook(uint32_t key)
{
    if (!s_signed_in) {
        return 0;
    }
    switch (key) {
    case LV_KEY_ESC:
        hl_back();
        return 1;
    case LV_KEY_HOME:
        hl_go_home();
        return 1;
    case PURR_KEY_MENU:
        hl_menu_key();
        return 1;
    default:
        return 0;
    }
}

/* ---------------------------------------------------------------- brightness and orientation */

void w10m_set_brightness(int level)
{
    level = level < 1 ? 1 : (level > 255 ? 255 : level);
    s_brightness = level;
    const purr_display_v2_t *d = purr_kernel_display();
    if (d != NULL && d->set_brightness != NULL) {
        d->set_brightness((uint8_t)level);
    }
}

int w10m_get_brightness(void) { return s_brightness; }

void w10m_save_display(void)
{
    char v[12];
    snprintf(v, sizeof(v), "%d", s_brightness);
    purr_settings_kv_set("display.brightness", v);
}

static void size_for_orientation(void)
{
    int w = disp_w(), h = disp_h();
    lv_obj_set_size(s_wall, w, h);
    lv_obj_align(s_wall, LV_ALIGN_TOP_LEFT, 0, 0);
}

static void relayout(void)
{
    nav_layout();
    size_for_orientation();
    hl_home_layout();
    hl_shade_layout();
    w10m_settings_layout();
    w10m_devportal_layout();
#if CONFIG_PURR_BOARD_STUDIO
    w10m_studio_layout();
#endif
    purr_catrt_ui_layout();
    purr_appscreen_layout();
    hl_lock_layout();
    hl_signin_layout();
    meter_draw(s_bat_level, s_bat_plugged);
    status_layout();
    hl_chrome_update();
}

void w10m_apply_orientation(int degrees)
{
    w10m_tasks_close();
    if (purr_lvgl_set_rotation(degrees) == 0) {
        relayout();
        ESP_LOGI(TAG, "orientation %d: %dx%d", degrees, disp_w(), disp_h());
        char v[8];
        snprintf(v, sizeof(v), "%d", degrees);
        purr_settings_kv_set("display.rotation", v);
    }
}

void hl_rotate_next(void)
{
    w10m_apply_orientation((purr_lvgl_get_rotation() + 90) % 360);
}

static void *orient_cb(void *arg)
{
    int deg = (int)(intptr_t)arg;
    if (purr_lvgl_set_rotation(deg) != 0) {
        return (void *)(intptr_t)-1;
    }
    w10m_apply_orientation(deg);                        /* relayout, and remember it */
    return NULL;
}

esp_err_t purr_holo_set_orientation(int degrees)
{
    void *r = NULL;
    esp_err_t e = purr_ui_service_run(orient_cb, (void *)(intptr_t)degrees, &r);
    if (e != ESP_OK) {
        return e;
    }
    return r == NULL ? ESP_OK : ESP_ERR_INVALID_ARG;
}

/* ---------------------------------------------------------------- settings by key (display, shell) */

static int bright_get(char *o, size_t c) { snprintf(o, c, "%d", s_brightness); return 0; }

static int bright_set(const char *v, char *e, size_t c)
{
    int n = atoi(v);
    if (n < 1 || n > 255) {
        snprintf(e, c, "expected 1-255");
        return -1;
    }
    w10m_set_brightness(n);
    w10m_save_display();
    return 0;
}

static int rot_get(char *o, size_t c) { snprintf(o, c, "%d", purr_lvgl_get_rotation()); return 0; }

static int rot_set(const char *v, char *e, size_t c)
{
    int n = atoi(v);
    if (n < 0 || n > 270 || n % 90 != 0) {
        snprintf(e, c, "expected 0, 90, 180 or 270");
        return -1;
    }
    if (purr_holo_set_orientation(n) != ESP_OK) {
        snprintf(e, c, "the screen is not running");
        return -1;
    }
    return 0;
}

static int shell_get(char *o, size_t c)
{
    return purr_shell_mode_get(o, c);
}

static int shell_set(const char *v, char *e, size_t c)
{
    return purr_shell_mode_set(v, e, c);                /* takes effect at the next start */
}

/* The PURR tweaks (Settings > PURR tweaks, owner 2026-12-17): where the navigation bar is, the UI scale, the number beside the battery, the columns of the home screen. Each applies at
 * once: the shell is laid out again on the UI task. The keys are saved with purr_settings_kv_set, so the next start reads them (read_prefs). */
static void *apply_ui_cb(void *arg)
{
    (void)arg;
    relayout();
    hl_home_reload();
    return NULL;
}

static void apply_ui(void)
{
    if (strcmp(pcTaskGetName(NULL), "ui_service") == 0) {        /* Settings calls the keys from the UI task: waiting for it there would wait for itself */
        apply_ui_cb(NULL);
    } else {
        purr_ui_service_run(apply_ui_cb, NULL, NULL);
    }
}

static void read_prefs(void)
{
    char v[12] = "";
    purr_settings_kv_get("ui.nav", v, sizeof(v));
    s_nav_side = strcmp(v, "side") == 0;
    s_bat_pct_on = purr_settings_kv_int("ui.battery_percent", 0) != 0;
    purr_settings_kv_get("ui.clock", v, sizeof(v));
    s_clock_pos = strcmp(v, "left") == 0 ? 1 : (strcmp(v, "center") == 0 ? 2 : 0);
    purr_ui_scale_load();
}

static int nav_get(char *o, size_t c) { snprintf(o, c, "%s", s_nav_side ? "side" : "bottom"); return 0; }

static int nav_set(const char *v, char *e, size_t c)
{
    if (strcmp(v, "bottom") != 0 && strcmp(v, "side") != 0) {
        snprintf(e, c, "expected bottom or side");
        return -1;
    }
    purr_settings_kv_set("ui.nav", v);
    s_nav_side = strcmp(v, "side") == 0;
    apply_ui();
    return 0;
}

static int scale_get(char *o, size_t c) { snprintf(o, c, "%d", purr_ui_scale_q()); return 0; }

static int scale_set(const char *v, char *e, size_t c)
{
    int n = atoi(v);
    if (n < PURR_UI_SCALE_MIN || n > PURR_UI_SCALE_MAX) {
        snprintf(e, c, "expected %d-%d (quarters: 4 is 1x, 6 is 1.5x, 12 is 3x)", PURR_UI_SCALE_MIN, PURR_UI_SCALE_MAX);
        return -1;
    }
    purr_ui_scale_set(n);
    apply_ui();
    return 0;
}

static int batpct_get(char *o, size_t c) { snprintf(o, c, "%d", s_bat_pct_on); return 0; }

static int batpct_set(const char *v, char *e, size_t c)
{
    int on;
    if (purr_settings_parse_bool(v, &on) != 0) {
        snprintf(e, c, "expected on or off");
        return -1;
    }
    purr_settings_kv_set("ui.battery_percent", on ? "1" : "0");
    s_bat_pct_on = on;
    apply_ui();
    return 0;
}

static int clock_get(char *o, size_t c) { snprintf(o, c, "%s", s_clock_pos == 1 ? "left" : (s_clock_pos == 2 ? "center" : "right")); return 0; }

static int clock_set(const char *v, char *e, size_t c)
{
    if (strcmp(v, "left") != 0 && strcmp(v, "center") != 0 && strcmp(v, "right") != 0) {
        snprintf(e, c, "expected left, center or right");
        return -1;
    }
    purr_settings_kv_set("ui.clock", v);
    s_clock_pos = strcmp(v, "left") == 0 ? 1 : (strcmp(v, "center") == 0 ? 2 : 0);
    apply_ui();
    return 0;
}

static int transp_get(char *o, size_t c) { snprintf(o, c, "%d", purr_theme_transparency()); return 0; }

static int transp_set(const char *v, char *e, size_t c)
{
    int on;
    if (purr_settings_parse_bool(v, &on) != 0) {
        snprintf(e, c, "expected on or off");
        return -1;
    }
    purr_theme_set_transparency(on);
    s_translucent = -1;                                  /* the bars are painted again */
    apply_ui();
    return 0;
}

static int cols_get(char *o, size_t c) { snprintf(o, c, "%d", purr_settings_kv_int("ui.cols", 5)); return 0; }

static int cols_set(const char *v, char *e, size_t c)
{
    int n = atoi(v);
    if (n < 3 || n > 6) {
        snprintf(e, c, "expected 3-6");
        return -1;
    }
    char t[4];
    snprintf(t, sizeof(t), "%d", n);
    purr_settings_kv_set("ui.cols", t);
    apply_ui();
    return 0;
}

static const purr_setting_t s_keys_table[] = {
    {"ui.nav", "navigation bar: at the bottom or at the side", "bottom|side", 0, nav_get, nav_set},
    {"ui.scale", "UI scale in quarters (4 is 1x, 12 is 3x)", "4-12", 0, scale_get, scale_set},
    {"ui.battery_percent", "the battery's number beside its icon", "on|off", 0, batpct_get, batpct_set},
    {"ui.clock", "where the clock is in the status bar", "left|center|right", 0, clock_get, clock_set},
    {"ui.transparency", "see-through bars, shade and drawer (a little buggy, off by default)", "on|off", 0, transp_get, transp_set},
    {"ui.cols", "icons across on the home screen", "3-6", 0, cols_get, cols_set},
    {"display.brightness", "backlight", "1-255", 0, bright_get, bright_set},
    {"display.rotation", "screen orientation in degrees", "0|90|180|270", 0, rot_get, rot_set},
    {"ui.shell", "which shell starts (next boot)", "builtin|<id>|nav", 1, shell_get, shell_set},
};

/* ---------------------------------------------------------------- sheets, the wallpaper, apps */

void w10m_place_sheet(lv_obj_t *sheet)
{
    /* The lock screen, sign-in, shade, status strip and key strip are on the top layer, which is always above the screen. The sheets (Settings, the
     * portal, an app window) are children of the screen, so the newest on top is all that is needed. */
    lv_obj_move_foreground(sheet);
}

int w10m_is_locked(void)
{
    return hl_lock_is_on() || !s_signed_in;
}

void w10m_apps_changed(void)
{
    hl_home_reload();
}

static void *apps_changed_ui(void *arg)
{
    (void)arg;
    w10m_apps_changed();
    return NULL;
}

void w10m_apps_changed_post(void)
{
    purr_ui_service_run(apps_changed_ui, NULL, NULL);
}

typedef struct {
    char title[32], text[96];
} note_req_t;

static void *note_ui(void *arg)
{
    note_req_t *r = arg;
    hl_shade_add(r->title, r->text);
    return NULL;
}

void w10m_note_post(const char *title, const char *text)
{
    note_req_t r;
    snprintf(r.title, sizeof(r.title), "%s", title != NULL ? title : "");
    snprintf(r.text, sizeof(r.text), "%s", text != NULL ? text : "");
    purr_ui_service_run(note_ui, &r, NULL);
}

/* The wallpaper choice is device-wide (purr_wallpaper.h); this shell only draws it. A change comes from whichever task made it. */
static void *wallpaper_apply_cb(void *arg)
{
    (void)arg;
    hl_wallpaper_apply();
    return NULL;
}

static void wallpaper_changed(void)
{
    if (strcmp(pcTaskGetName(NULL), "ui_service") == 0) {
        wallpaper_apply_cb(NULL);
    } else {
        purr_ui_service_run(wallpaper_apply_cb, NULL, NULL);
    }
}

/* ---------------------------------------------------------------- start */

static void theme_changed(void)
{
    hl_home_reload();                                  /* what was coloured by hand follows the accent */
}

static void *build_cb(void *arg)
{
    (void)arg;
    purr_theme_init();
    int saved_b = purr_settings_kv_int("display.brightness", 255);
    w10m_set_brightness(saved_b < 1 ? 255 : saved_b);
    int saved_r = purr_settings_kv_int("display.rotation", -1);
    if (saved_r >= 0 && saved_r <= 270 && saved_r % 90 == 0) {
        purr_lvgl_set_rotation(saved_r);                /* before anything is laid out */
    }
    lv_obj_t *scr = lv_screen_active();
    lv_obj_set_style_bg_color(scr, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
    lv_obj_clear_flag(scr, LV_OBJ_FLAG_SCROLLABLE);

    s_wall = lv_obj_create(scr);                        /* the screen's own backdrop; the home screen draws the wallpaper on it */
    lv_obj_remove_style_all(s_wall);
    lv_obj_set_style_bg_color(s_wall, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(s_wall, LV_OPA_COVER, 0);
    lv_obj_remove_flag(s_wall, LV_OBJ_FLAG_CLICKABLE);

    s_signed_in = purr_login_current()->name[0] != '\0';   /* a session already exists (first-time setup) */

    hl_home_build(scr);
#if CONFIG_PURR_BOARD_STUDIO
    w10m_studio_build();                                /* under the other sheets: they open over it */
#endif
    w10m_settings_build();
    w10m_devportal_build();
    hl_lock_build();                                   /* beneath the strips, which stay visible over it */
    hl_shade_build();
    build_status();
    build_keys();
    hl_signin_build();                                 /* last, so it covers everything until someone signs in */
    purr_theme_on_change(theme_changed);
    if (purr_login_autologin_used()) {
        char msg[80];
        snprintf(msg, sizeof(msg), "Signed in automatically as %s (developer mode).", purr_login_current()->name);
        hl_shade_add(PURR_BRAND_PRODUCT, msg);
    }
    if (s_signed_in) {
        purr_theme_load_user(purr_login_current()->name);
        hl_signin_hidden_check();
    }
    relayout();
    hl_wallpaper_apply();
    ESP_LOGI(TAG, "shell up: %dx%d, accent %s", disp_w(), disp_h(), purr_theme_accent_at(purr_theme_accent())->name);
    return NULL;
}

/* the listener is given the view too; the painter only wants the app */
static void view_changed(const char *app, const char *view)
{
    (void)view;
    purr_appscreen_view_changed(app);
}

esp_err_t purr_holo_start(void)
{
    purr_theme_set_skin(PURR_SKIN_ANDROID);              /* the Android layout of the shared screens (Back is a key, lists) in the 4.4 look */
    purr_theme_set_holo_look(1);
    read_prefs();
    nav_layout();                                        /* the bars' sizes are known before anything is laid out */
    purr_lvgl_set_scroll_handler(purr_catrt_ui_scroll);              /* the trackball scrolls the app window on screen */
    purr_lvgl_set_key_hook(key_hook);                                /* Esc is Back */
    purr_lvgl_set_trackball_hold(home_hold, HOLD_HOME_MS);           /* holding the trackball's button is Home */
    purr_wallpaper_set_listener(wallpaper_changed);
    purr_wallpaper_register();
    purr_catrt_set_view_listener(view_changed);
    purr_catrt_ui_init();
    purr_catrt_game_init();
    purr_power_sys_set_repaint(purr_ui_service_repaint);              /* the panel sleeps with the screen; wake draws the current picture first */
    purr_power_sys_set_screen_hook(lock_on_sleep);                    /* and it locks when the screen goes off (security.lock_on_sleep, on unless set to 0) */
    w10m_perm_init();
    purr_console_set_muted(1);                                        /* the text console must not paint over the shell */
    for (size_t i = 0; i < sizeof(s_keys_table) / sizeof(s_keys_table[0]); i++) {
        purr_settings_register(&s_keys_table[i]);
    }
    return purr_ui_service_run(build_cb, NULL, NULL);
}

static void *refresh_cb(void *arg)
{
    (void)arg;
    hl_home_reload();
    return NULL;
}

esp_err_t purr_holo_refresh_apps(void)
{
    return purr_ui_service_run(refresh_cb, NULL, NULL);
}

typedef struct {
    char title[40];
    char text[120];
} note_args_t;

static void *notify_cb(void *arg)
{
    const note_args_t *n = arg;
    hl_shade_add(n->title, n->text);
    return NULL;
}

esp_err_t purr_holo_notify(const char *title, const char *text)
{
    note_args_t n;
    snprintf(n.title, sizeof(n.title), "%s", title ? title : "");
    snprintf(n.text, sizeof(n.text), "%s", text ? text : "");
    return purr_ui_service_run(notify_cb, &n, NULL);
}

static void *lock_cb(void *arg)
{
    (void)arg;
    if (s_signed_in) {
        hl_lock_show();
    }
    return NULL;
}

esp_err_t purr_holo_lock(void)
{
    return purr_ui_service_run(lock_cb, NULL, NULL);
}

static void lock_on_sleep(int on)
{
    if (!on && purr_settings_kv_int("security.lock_on_sleep", 1)) {
        purr_holo_lock();
    }
}
