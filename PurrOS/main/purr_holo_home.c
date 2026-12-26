/* SPDX-License-Identifier: Apache-2.0
 * The 4.4-style (Holo) shell is licensed under the Apache License, Version 2.0, the licence the Android Open Source Project uses, in respect of its pictures (Android 4.4.4).
 * The licence text is in UI/holo-assets/NOTICE; the rest of PURR OS is under the GNU GPL version 3 (LICENSE). See THIRD_PARTY.md. */
/*
 * purr_holo_home.c - the home screen of the 4.4-style shell (purr_holo.c, plan1.md D20; sizes in dp, purr_ui_metrics.h).
 *
 * What is on screen, bottom to top: the wallpaper (a deep blue gradient, or the chosen picture when the pack has it), the search bar (a tap opens the app drawer: there is no
 * search service in this OS), pages of app icons that scroll sideways and snap (five across by default, ui.cols; as many rows as fit), the page dots, and the hotseat: five
 * slots, the all-apps button in the middle and two apps each side. The app drawer is a black sheet over the home screen with the APPS tab and every installed app in
 * alphabetical order. Menu on the home screen opens the options menu.
 *
 * Which apps are on the home pages is the user's choice, as on Android: a long press on an icon (in the drawer or on a page) adds it to the home screen or takes it off.
 * The choice is the file /home/<you>/.config/home.pins (app names, comma separated, in order; the first four are the hotseat), so each user has their own home screen.
 * Until something is pinned, the first eight installed apps are. Reordering is not built yet.
 *
 * The app list is the same as the other shells': the shell's own Settings, then every installed app that verifies for the signed-in user (an unsigned one only while
 * developer mode allows it), then the Developer Portal and the developer apps in developer mode. An app's picture comes from purr_ui_app_icon() (the app's own, else the pack's
 * picture for its generic name).
 *
 * Objects are kept few (UI/SHELL-OPTIMIZATION.md): an icon is three objects, the pages hold only the pinned apps, and the drawer is built when it opens and deleted when it closes.
 */
/* the shared shell interface this file implements gets its own names (purr_shell_names.h): purr_shell.c defines the real ones */
#define PURR_SHELL_IMPL_ANDROID
#include "esp_attr.h"
#include "purr_shell_names.h"
#include "purr_holo.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lvgl.h"

#include "commands.h"
#include "login.h"
#include "purr_holo_priv.h"
#if CONFIG_PURR_BOARD_STUDIO
#include "studio/purr_ui_studio.h"
#endif
#include "purr_store.h"
#include "purr_appmgr.h"
#include "purr_catrt.h"
#include "purr_fs.h"
#include "purr_settings.h"
#include "purr_ui_assets.h"
#include "purr_ui_appscreen.h"
#include "purr_ui_icons.h"
#include "purr_ui_metrics.h"
#include "purr_ui_service.h"
#include "purr_ui_theme.h"
#include "purr_wallpaper.h"

static const char *TAG = "holo-home";

#define MAX_APPS   40
#define MAX_PINS   12
#define HOTSEAT_SLOTS 5                 /* four pins and the all-apps button in the middle */
#define DOCK_APPS     4                 /* the first four pins are the hotseat */
#define MENU_ROW_H_DP 52

typedef struct {
    char name[PURR_APP_NAME_LEN];
    uint8_t system;                     /* 1 = Settings, 2 = the Developer Portal */
    uint8_t dev;                        /* a developer app: shown with a DEV mark */
} app_t;

static app_t s_apps[MAX_APPS];
static int s_napps;

static char s_pins[MAX_PINS][PURR_APP_NAME_LEN];
static int s_npins;
static int s_pins_set;                  /* the user has chosen; otherwise the defaults stand in */

static lv_obj_t *s_home;                /* everything on the home screen, below the bars */
static lv_obj_t *s_wall_grad, *s_wall_img;
static lv_obj_t *s_search;              /* the search bar */
static lv_obj_t *s_pages;               /* the pages, scrolling sideways */
static lv_obj_t *s_dots;
static lv_obj_t *s_dock;                /* the hotseat */
static lv_obj_t *s_drawer;              /* NULL while closed */
static lv_obj_t *s_menu;
static int s_npages = 1;

/* The content rectangle the shell reports: the whole screen less the status bar on top, and the navigation bar at the bottom or at the side. */
static int disp_w(void) { return w10m_disp_w() - HL_KEYS_W; }
static int area_h(void) { return w10m_disp_h() - HL_STATUS_H - HL_KEYS_H; }
static int search_h(void) { return purr_ui_dp(40); }
static int dock_h(void) { return purr_ui_dp(60); }
static int cell_h(void) { return purr_ui_dp(48) + purr_ui_font(13)->line_height + purr_ui_dp(6); }
static int cols(void) { int c = purr_settings_kv_int("ui.cols", 5); return c < 3 ? 3 : (c > 6 ? 6 : c); }
static int cell_w(void) { return disp_w() / cols(); }
static int pages_h(void) { return area_h() - search_h() - dock_h(); }
static int rows(void) { int r = (pages_h() - purr_ui_dp(10)) / cell_h(); return r < 1 ? 1 : r; }

/* ---------------------------------------------------------------- the app list */

/* The shell's Settings, then the installed apps that verify (an unsigned app is never listed, so it can never be started from here either). */
/* A just-installed app whose approval could not be checked yet stays hidden, and purr_store asks to be asked again: the list is read
 * again a little later, a few times, and an open drawer is redrawn (the TP and WH home screens do the same). */
static void drawer_open(void);
static int s_vouch_tries;

static void vouch_retry_cb(lv_timer_t *t)
{
    (void)t;                                                            /* one shot: LVGL deletes it */
    int drawer = s_drawer != NULL;
    hl_home_reload();
    if (drawer) {
        drawer_open();
    }
}

static void load_apps(void)
{
    static EXT_RAM_BSS_ATTR purr_app_registry_t reg;                     /* ~1.6 KB: not for the UI task's stack */
    s_napps = 0;
    app_t *d = &s_apps[s_napps++];
    memset(d, 0, sizeof(*d));
    snprintf(d->name, sizeof(d->name), "Settings");
    d->system = 1;

    /* "Security" (what apps asked the system for) is for administrators: the log covers every app. */
    if (purr_login_is_root() || purr_login_current()->role == PURR_ROLE_USER_ADMIN) {
        d = &s_apps[s_napps++];
        memset(d, 0, sizeof(*d));
        snprintf(d->name, sizeof(d->name), "Security");
        d->system = 3;
    }
#if CONFIG_PURR_BOARD_STUDIO
    if (w10m_studio_allowed()) {
        d = &s_apps[s_napps++];
        memset(d, 0, sizeof(*d));
        snprintf(d->name, sizeof(d->name), "Studio");
        d->system = 4;
    }
#endif

    memset(&reg, 0, sizeof(reg));
    if (purr_login_current()->name[0] != '\0') {
        purr_apps_scan_current_user(&reg);
    }
    if (purr_store_vouch_retry_pending()) {
        if (s_vouch_tries++ < 6) {
            lv_timer_t *rt = lv_timer_create(vouch_retry_cb, 3000, NULL);
            lv_timer_set_repeat_count(rt, 1);
        }
    } else {
        s_vouch_tries = 0;
    }
    for (int i = 0; i < reg.count && s_napps < MAX_APPS; i++) {
        const purr_app_entry_t *a = &reg.apps[i];
        if (!a->chip_ok || !(a->verified || purr_security_unsigned_apps_allowed()) || strcmp(a->name, "Settings") == 0 ||
            strcmp(a->name, "Security") == 0 || strcmp(a->name, "Studio") == 0 || strcmp(a->name, "storesvc") == 0) {
            continue;                                   /* storesvc is the Store's background companion, not something to open */
        }
        d = &s_apps[s_napps++];
        memset(d, 0, sizeof(*d));
        snprintf(d->name, sizeof(d->name), "%s", a->name);
        d->dev = !a->verified;
    }

    /* Developer mode: the Developer Portal is an app of its own, and what it installed (the devapps folder) is listed with a DEV mark. A developer
     * app wins over an installed one of the same name, as it does when it is opened. */
    if (purr_security_dev_active() && purr_login_current()->name[0] != '\0' && s_napps < MAX_APPS) {
        d = &s_apps[s_napps++];
        memset(d, 0, sizeof(*d));
        snprintf(d->name, sizeof(d->name), "Developer Portal");
        d->system = 2;
        d->dev = 1;
        memset(&reg, 0, sizeof(reg));
        purr_devapps_scan(&reg);
        for (int i = 0; i < reg.count; i++) {
            const purr_app_entry_t *a = &reg.apps[i];
            if (!a->chip_ok || !(a->verified || purr_security_unsigned_apps_allowed())) {
                continue;
            }
            app_t *slot = NULL;
            for (int k = 0; k < s_napps; k++) {
                if (strcmp(s_apps[k].name, a->name) == 0) {
                    slot = &s_apps[k];
                }
            }
            if (slot == NULL && s_napps < MAX_APPS) {
                slot = &s_apps[s_napps++];
            }
            if (slot != NULL) {
                memset(slot, 0, sizeof(*slot));
                snprintf(slot->name, sizeof(slot->name), "%s", a->name);
                slot->dev = 1;
            }
        }
    }
}

static int find_app(const char *name)
{
    for (int i = 0; i < s_napps; i++) {
        if (strcmp(s_apps[i].name, name) == 0) {
            return i;
        }
    }
    return -1;
}

/* ---------------------------------------------------------------- the pins */

static void pins_default(void)
{
    s_npins = 0;
    for (int i = 0; i < s_napps && s_npins < 8; i++) {
        snprintf(s_pins[s_npins++], PURR_APP_NAME_LEN, "%s", s_apps[i].name);
    }
}

typedef struct {
    char *buf;
    uint32_t cap, len;
} rd_t;

static int rd_cb(void *ctx, const void *data, uint32_t len)
{
    rd_t *r = ctx;
    if (r->len + len > r->cap) {
        len = r->cap - r->len;
    }
    memcpy(r->buf + r->len, data, len);
    r->len += len;
    return 0;
}

/* Not the shared settings file: that one holds 768 bytes for every setting on the device, and a list of apps would not fit beside them. */
static int pins_path(char *out, size_t cap)
{
    const char *user = purr_login_current()->name;
    if (user[0] == '\0') {
        return -1;
    }
    snprintf(out, cap, "/home/%s/.config/home.pins", user);
    return 0;
}

static void pins_load(void)
{
    char path[96], buf[(MAX_PINS * PURR_APP_NAME_LEN) + MAX_PINS];
    s_npins = 0;
    s_pins_set = 0;
    purr_fs_t *fs = purr_login_fs();
    if (pins_path(path, sizeof(path)) == 0 && fs != NULL && purr_fs_mounted(fs)) {
        rd_t r = {buf, sizeof(buf) - 1, 0};
        if (purr_fs_read(fs, path, rd_cb, &r) >= 0) {
            buf[r.len] = '\0';
            s_pins_set = 1;                                 /* the file exists: the user's choice, even if it is empty */
            for (char *p = strtok(buf, ",\r\n"); p != NULL && s_npins < MAX_PINS; p = strtok(NULL, ",\r\n")) {
                if (p[0] != '\0') {
                    snprintf(s_pins[s_npins++], PURR_APP_NAME_LEN, "%s", p);
                }
            }
        }
    }
    if (!s_pins_set) {
        pins_default();
    }
}

static void pins_save(void)
{
    char path[96], buf[(MAX_PINS * PURR_APP_NAME_LEN) + MAX_PINS];
    buf[0] = '\0';
    for (int i = 0; i < s_npins; i++) {
        size_t n = strlen(buf);
        snprintf(buf + n, sizeof(buf) - n, "%s%s", i ? "," : "", s_pins[i]);
    }
    s_pins_set = 1;
    purr_fs_t *fs = purr_login_fs();
    if (pins_path(path, sizeof(path)) != 0 || fs == NULL || !purr_fs_mounted(fs)) {
        return;
    }
    for (size_t i = 1; path[i] != '\0'; i++) {              /* make /home/<you>/.config; an existing directory is just an ignored error */
        if (path[i] == '/') {
            char dir[96];
            memcpy(dir, path, i);
            dir[i] = '\0';
            purr_fs_mkdir(fs, dir);
        }
    }
    if (purr_fs_write(fs, path, buf, (uint32_t)strlen(buf)) < 0) {
        ESP_LOGW(TAG, "could not save %s", path);
    }
}

static int pin_index(const char *name)
{
    for (int i = 0; i < s_npins; i++) {
        if (strcmp(s_pins[i], name) == 0) {
            return i;
        }
    }
    return -1;
}

/* The apps on the home screen, in pin order: indexes into s_apps (a pinned app that is no longer installed is skipped). */
static int pinned_apps(int *out)
{
    int n = 0;
    for (int i = 0; i < s_npins; i++) {
        int a = find_app(s_pins[i]);
        if (a >= 0) {
            out[n++] = a;
        }
    }
    return n;
}

static void toggle_pin(int app)
{
    const char *name = s_apps[app].name;
    int at = pin_index(name);
    if (at >= 0) {
        for (int i = at; i + 1 < s_npins; i++) {
            memcpy(s_pins[i], s_pins[i + 1], PURR_APP_NAME_LEN);
        }
        s_npins--;
        w10m_banner("Removed from Home", 0);
    } else if (s_npins < MAX_PINS) {
        snprintf(s_pins[s_npins++], PURR_APP_NAME_LEN, "%s", name);
        w10m_banner("Added to Home", 0);
    } else {
        w10m_banner("The home screen is full", 1);
        return;
    }
    pins_save();
}

/* ---------------------------------------------------------------- opening an app */

typedef struct {
    char name[PURR_APP_NAME_LEN];
} open_job_t;

static void *appscreen_open_cb(void *arg)
{
    purr_appscreen_open((const char *)arg);
    hl_chrome_update();
    return NULL;
}

static void open_task(void *arg)
{
    open_job_t *j = arg;
    char line[PURR_APP_NAME_LEN + 8], out[160];
    snprintf(line, sizeof(line), "%s %s", purr_catrt_slot_of(j->name) >= 0 ? "focus" : "open", j->name);     /* a running app comes to the front: a second tap must not start a second copy */
    out[0] = '\0';
    int rc = purr_catrt_dispatch(line, out, sizeof(out));
    if (rc != 0) {
        char msg[200];
        snprintf(msg, sizeof(msg), "%s", out[0] ? out : "could not start");
        purr_holo_notify(j->name, msg);
    } else {
        for (int i = 0; i < 20 && !purr_catrt_serves_views(j->name); i++) {
            vTaskDelay(pdMS_TO_TICKS(100));             /* a v3 app is up a moment after the open */
        }
        if (purr_catrt_serves_views(j->name)) {         /* it draws nothing (Messages): the shell paints its description, with the app in front so that it can ask for a permission */
            snprintf(line, sizeof(line), "focus %s", j->name);
            purr_catrt_dispatch(line, out, sizeof(out));
            purr_ui_service_run(appscreen_open_cb, j->name, NULL);
        }
    }
    free(j);
    vTaskDelete(NULL);
}

static void drawer_close(void);

void hl_open_app(const char *name, int system)
{
    drawer_close();
    hl_menu_close();
    if (system == 2) {
        w10m_devportal_open();
        return;
    }
    if (system == 1) {
        w10m_settings_open();
        return;
    }
    if (system == 3) {
        w10m_settings_open_page("activity");
        return;
    }
#if CONFIG_PURR_BOARD_STUDIO
    if (system == 4) {
        w10m_studio_open();
        return;
    }
#endif
    open_job_t *j = malloc(sizeof(*j));
    if (j == NULL) {
        w10m_banner("Not enough memory to open the app", 0);
        return;
    }
    snprintf(j->name, sizeof(j->name), "%s", name);
    if (xTaskCreate(open_task, "and-open", 4096, j, 4, NULL) != pdPASS) {      /* the task's stack is internal RAM: with none to spare, say so instead of doing nothing */
        free(j);
        w10m_banner("Not enough memory to open the app", 0);
    }
}

/* ---------------------------------------------------------------- icons */

static void icon_clicked(lv_event_t *e)
{
    int a = (int)(intptr_t)lv_event_get_user_data(e);
    if (a >= 0 && a < s_napps) {
        hl_open_app(s_apps[a].name, s_apps[a].system);
    }
}

static void fill_home(void);

/* The pages are rebuilt after the press has finished: a long press may be on an icon that the rebuild deletes. The drawer stays open. */
static void pins_changed_cb(void *arg)
{
    (void)arg;
    fill_home();
}

/* Add or remove an icon on the home screen: hold it, in the drawer, on a page or in the dock. */
static void icon_long(lv_event_t *e)
{
    int a = (int)(intptr_t)lv_event_get_user_data(e);
    if (a >= 0 && a < s_napps) {
        int before = s_npins;
        toggle_pin(a);
        if (s_npins != before) {
            lv_async_call(pins_changed_cb, NULL);
        }
    }
}

/* An icon: the picture (purr_ui_app_icon: the app's own, else the pack's for its generic name; 48 dp, the pack's pictures are made for 1x so they are scaled for the others),
 * and under it the name (13 sp, white, a one-line shadow-less label as Launcher3's) unless it is in the hotseat. Three objects (two in the hotseat). Pressed: the Holo blue wash. */
static lv_obj_t *make_icon(lv_obj_t *parent, int app, int x, int y, int w, int h, int label)
{
    const app_t *a = &s_apps[app];
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_set_size(o, w, h);
    lv_obj_set_pos(o, x, y);
    lv_obj_clear_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(o, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_radius(o, purr_ui_dp(2), 0);
    lv_obj_set_style_bg_color(o, purr_theme_accent_color(), LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(o, LV_OPA_40, LV_STATE_PRESSED);
    lv_obj_add_event_cb(o, icon_clicked, LV_EVENT_CLICKED, (void *)(intptr_t)app);
    lv_obj_add_event_cb(o, icon_long, LV_EVENT_LONG_PRESSED, (void *)(intptr_t)app);

    const lv_image_dsc_t *d = purr_ui_app_icon(a->system == 1 ? "settings" : (a->system == 2 ? "tools" : (a->system == 4 ? "devices" : a->name)));
    if (d != NULL) {
        lv_obj_t *im = lv_image_create(o);
        lv_image_set_src(im, d);
        int px = purr_ui_dp(48);
        if (d->header.w > 0 && px != d->header.w) {
            lv_image_set_scale(im, (uint32_t)(256 * px / d->header.w));
        }
        lv_obj_align(im, label ? LV_ALIGN_TOP_MID : LV_ALIGN_CENTER, 0, label ? purr_ui_dp(2) : 0);
        lv_obj_remove_flag(im, LV_OBJ_FLAG_CLICKABLE);
    }
    if (label) {
        lv_obj_t *n = lv_label_create(o);
        char text[PURR_APP_NAME_LEN + 6];                   /* the name, with a star in front when it is a developer app */
        snprintf(text, sizeof(text), "%s%s", a->dev ? "* " : "", a->name);
        lv_label_set_text(n, text);
        lv_label_set_long_mode(n, LV_LABEL_LONG_DOT);
        lv_obj_set_width(n, w - PURR_PX(2));
        lv_obj_set_height(n, lv_font_get_line_height(purr_ui_font(13)));   /* one line: a long name ends in dots instead of wrapping up over the icon */
        lv_obj_set_style_text_align(n, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_set_style_text_font(n, purr_ui_font(13), 0);
        lv_obj_set_style_text_color(n, a->dev ? lv_color_hex(0xFFB900) : lv_color_white(), 0);
        lv_obj_align(n, LV_ALIGN_BOTTOM_MID, 0, 0);
    }
    return o;
}

/* ---------------------------------------------------------------- the home pages and the hotseat */

/* The page indicator: a dot per page, the current one white and the others white at 40%. */
static void dots_update(void)
{
    int w = disp_w();
    int page = w > 0 ? (lv_obj_get_scroll_x(s_pages) + w / 2) / w : 0;
    for (uint32_t i = 0; i < lv_obj_get_child_count(s_dots); i++) {
        lv_obj_set_style_bg_opa(lv_obj_get_child(s_dots, (int32_t)i), (int)i == page ? LV_OPA_COVER : LV_OPA_40, 0);
    }
}

static void pages_scrolled(lv_event_t *e)
{
    (void)e;
    dots_update();
}

static void apps_button_clicked(lv_event_t *e)
{
    (void)e;
    hl_drawer_toggle();
}

static void search_clicked(lv_event_t *e)
{
    (void)e;
    hl_drawer_toggle();
}

static void fill_home(void)
{
    int w = disp_w(), ph = pages_h();
    int idx[MAX_PINS];
    int n = pinned_apps(idx);
    lv_obj_clean(s_pages);
    lv_obj_clean(s_dock);
    lv_obj_clean(s_dots);

    int per = cols() * rows();
    int rest = n > DOCK_APPS ? n - DOCK_APPS : 0;
    s_npages = rest > 0 ? (rest + per - 1) / per : 1;
    int cw = cell_w(), x0 = (w - cols() * cw) / 2;
    for (int p = 0; p < s_npages; p++) {
        lv_obj_t *page = lv_obj_create(s_pages);
        lv_obj_remove_style_all(page);
        lv_obj_set_size(page, w, ph);
        lv_obj_set_pos(page, p * w, 0);
        lv_obj_clear_flag(page, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_flag(page, LV_OBJ_FLAG_SNAPPABLE);
        for (int i = 0; i < per; i++) {
            int k = DOCK_APPS + p * per + i;
            if (k >= n) {
                break;
            }
            make_icon(page, idx[k], x0 + (i % cols()) * cw, purr_ui_dp(4) + (i / cols()) * cell_h(), cw, cell_h(), 1);
        }
    }

    /* the hotseat: two apps, the all-apps button, two apps */
    int slot_w = w / HOTSEAT_SLOTS;
    for (int sl = 0; sl < HOTSEAT_SLOTS; sl++) {
        int pin = sl < 2 ? sl : sl - 1;                 /* slots 0 1 [all apps] 3 4 hold pins 0 1 2 3 */
        if (sl == 2) {
            lv_obj_t *b = lv_obj_create(s_dock);
            lv_obj_remove_style_all(b);
            lv_obj_set_size(b, slot_w, dock_h());
            lv_obj_set_pos(b, sl * slot_w, 0);
            lv_obj_clear_flag(b, LV_OBJ_FLAG_SCROLLABLE);
            lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
            lv_obj_set_style_radius(b, purr_ui_dp(2), 0);
            lv_obj_set_style_bg_color(b, purr_theme_accent_color(), LV_STATE_PRESSED);
            lv_obj_set_style_bg_opa(b, LV_OPA_40, LV_STATE_PRESSED);
            lv_obj_add_event_cb(b, apps_button_clicked, LV_EVENT_CLICKED, NULL);
            const lv_image_dsc_t *d = w10m_img("home_allapps");
            if (d != NULL) {
                lv_obj_t *im = lv_image_create(b);
                lv_image_set_src(im, d);
                lv_image_set_scale(im, (uint32_t)(256 * purr_ui_scale_q() / 4));
                lv_obj_center(im);
                lv_obj_remove_flag(im, LV_OBJ_FLAG_CLICKABLE);
            } else {
                lv_obj_t *l = lv_label_create(b);
                lv_label_set_text(l, LV_SYMBOL_LIST);
                lv_obj_center(l);
            }
        } else if (pin < n) {
            make_icon(s_dock, idx[pin], sl * slot_w, 0, slot_w, dock_h(), 0);
        }
    }

    /* the dots: only when there is more than one page */
    if (s_npages > 1) {
        for (int p = 0; p < s_npages; p++) {
            lv_obj_t *dot = lv_obj_create(s_dots);
            lv_obj_remove_style_all(dot);
            lv_obj_set_size(dot, purr_ui_dp(7), purr_ui_dp(7));
            lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, 0);
            lv_obj_set_style_bg_color(dot, lv_color_white(), 0);
            lv_obj_set_style_bg_opa(dot, LV_OPA_COVER, 0);
            lv_obj_remove_flag(dot, LV_OBJ_FLAG_CLICKABLE);
        }
        dots_update();
    }
    lv_obj_scroll_to_x(s_pages, 0, LV_ANIM_OFF);
}

/* ---------------------------------------------------------------- the app drawer */

static int s_sorted[MAX_APPS];

static void drawer_close(void)
{
    if (s_drawer != NULL) {
        lv_obj_delete(s_drawer);
        s_drawer = NULL;
    }
}

/* The drawer: a black sheet (90%) over the home screen, the APPS tab with its 2 dp blue rule (Launcher3's tab strip is 52 dp), then the apps, `cols()` across. */
static void drawer_open(void)
{
    if (s_drawer != NULL) {
        return;
    }
    for (int i = 0; i < s_napps; i++) {                 /* alphabetical, case blind */
        int k = i;
        while (k > 0 && strcasecmp(s_apps[s_sorted[k - 1]].name, s_apps[i].name) > 0) {
            s_sorted[k] = s_sorted[k - 1];
            k--;
        }
        s_sorted[k] = i;
    }
    int w = disp_w(), tab_h = purr_ui_dp(52);
    s_drawer = lv_obj_create(lv_screen_active());
    lv_obj_remove_style_all(s_drawer);
    lv_obj_set_style_bg_color(s_drawer, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(s_drawer, hl_transparent() ? LV_OPA_90 : LV_OPA_COVER, 0);
    lv_obj_set_size(s_drawer, w, area_h());
    lv_obj_set_pos(s_drawer, 0, HL_STATUS_H);
    lv_obj_clear_flag(s_drawer, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(s_drawer, LV_OBJ_FLAG_CLICKABLE);                       /* nothing below may be touched through it */

    lv_obj_t *tab = lv_label_create(s_drawer);
    lv_label_set_text(tab, "APPS");
    lv_obj_set_style_text_font(tab, purr_ui_font(14), 0);
    lv_obj_set_style_text_color(tab, purr_theme_accent_color(), 0);
    lv_obj_set_style_border_side(tab, LV_BORDER_SIDE_BOTTOM, 0);
    lv_obj_set_style_border_width(tab, purr_ui_dp(2), 0);
    lv_obj_set_style_border_color(tab, purr_theme_accent_color(), 0);
    lv_obj_set_style_pad_hor(tab, purr_ui_dp(16), 0);
    lv_obj_set_style_pad_bottom(tab, purr_ui_dp(8), 0);
    lv_obj_align(tab, LV_ALIGN_TOP_LEFT, purr_ui_dp(12), tab_h - purr_ui_font(14)->line_height - purr_ui_dp(12));

    lv_obj_t *grid = lv_obj_create(s_drawer);
    lv_obj_remove_style_all(grid);
    lv_obj_set_size(grid, w, area_h() - tab_h);
    lv_obj_set_pos(grid, 0, tab_h);
    lv_obj_set_scrollbar_mode(grid, LV_SCROLLBAR_MODE_OFF);
    lv_obj_set_scroll_dir(grid, LV_DIR_VER);
    int c = cols(), cw = cell_w(), x0 = (w - c * cw) / 2;
    for (int i = 0; i < s_napps; i++) {
        make_icon(grid, s_sorted[i], x0 + (i % c) * cw, purr_ui_dp(4) + (i / c) * cell_h(), cw, cell_h(), 1);
    }
    lv_obj_move_foreground(s_drawer);
}

int hl_drawer_is_open(void) { return s_drawer != NULL; }

void hl_drawer_toggle(void)
{
    if (s_drawer != NULL) {
        drawer_close();
    } else {
        hl_menu_close();
        drawer_open();
    }
}

/* ---------------------------------------------------------------- the options menu (Menu on the home screen) */

static const struct {
    const char *text;
    int act;
} k_menu[] = {
    {LV_SYMBOL_IMAGE "\nWallpaper", 0},
    {LV_SYMBOL_BELL "\nNotifications", 1},
    {LV_SYMBOL_LIST "\nTasks", 2},
    {LV_SYMBOL_REFRESH "\nRotate", 3},
    {LV_SYMBOL_EYE_CLOSE "\nLock", 4},
    {LV_SYMBOL_SETTINGS "\nSettings", 5},
};

static void menu_clicked(lv_event_t *e)
{
    int act = (int)(intptr_t)lv_event_get_user_data(e);
    hl_menu_close();
    switch (act) {
    case 0: {
        int next = (purr_wallpaper_get() + 1) % purr_wallpaper_count();
        if (purr_wallpaper_set(next) == 0) {
            w10m_banner(purr_wallpaper_name(next), 0);
        }
        break;
    }
    case 1: hl_shade_toggle(); break;
    case 2: w10m_tasks_open(); break;
    case 3: hl_rotate_next(); break;
    case 4: hl_lock_show(); break;
    case 5: hl_open_app("Settings", 1); break;
    }
}

static void build_menu(lv_obj_t *screen)
{
    s_menu = lv_obj_create(screen);
    lv_obj_remove_style_all(s_menu);
    lv_obj_set_style_bg_color(s_menu, lv_color_hex(0x1A1A1A), 0);
    lv_obj_set_style_bg_opa(s_menu, LV_OPA_COVER, 0);
    lv_obj_set_style_border_side(s_menu, LV_BORDER_SIDE_TOP, 0);
    lv_obj_set_style_border_width(s_menu, PURR_PX(2), 0);
    lv_obj_set_style_border_color(s_menu, purr_theme_accent_color(), 0);
    lv_obj_clear_flag(s_menu, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(s_menu, LV_OBJ_FLAG_HIDDEN);
    for (int i = 0; i < 6; i++) {
        lv_obj_t *b = lv_obj_create(s_menu);
        lv_obj_remove_style_all(b);
        lv_obj_set_style_bg_color(b, lv_color_hex(0x1A1A1A), 0);
        lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(b, purr_theme_accent_color(), LV_STATE_PRESSED);
        lv_obj_set_style_bg_opa(b, LV_OPA_50, LV_STATE_PRESSED);
        lv_obj_set_style_border_width(b, PURR_PX(1), 0);
        lv_obj_set_style_border_color(b, lv_color_hex(0x333333), 0);
        lv_obj_clear_flag(b, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(b, menu_clicked, LV_EVENT_CLICKED, (void *)(intptr_t)k_menu[i].act);
        lv_obj_t *l = lv_label_create(b);
        lv_label_set_text(l, k_menu[i].text);
        lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_set_style_text_font(l, purr_ui_font(14), 0);
        lv_obj_set_style_text_color(l, lv_color_hex(0xDDDDDD), 0);
        lv_obj_center(l);
    }
}

static void menu_layout(void)
{
    int w = disp_w(), h = w10m_disp_h(), MENU_ROW_H = purr_ui_dp(MENU_ROW_H_DP);
    int cw = w / 3;
    lv_obj_set_size(s_menu, w, 2 * MENU_ROW_H + PURR_PX(2));
    lv_obj_set_pos(s_menu, 0, h - HL_KEYS_H - (2 * MENU_ROW_H + PURR_PX(2)));
    for (int i = 0; i < 6; i++) {
        lv_obj_t *b = lv_obj_get_child(s_menu, i);
        lv_obj_set_size(b, i % 3 == 2 ? w - 2 * cw : cw, MENU_ROW_H);
        lv_obj_set_pos(b, (i % 3) * cw, PURR_PX(2) + (i / 3) * MENU_ROW_H);
    }
}

int hl_menu_is_open(void) { return s_menu != NULL && !lv_obj_has_flag(s_menu, LV_OBJ_FLAG_HIDDEN); }

void hl_menu_close(void)
{
    if (s_menu != NULL) {
        lv_obj_add_flag(s_menu, LV_OBJ_FLAG_HIDDEN);
    }
}

void hl_menu_toggle(void)
{
    if (hl_menu_is_open()) {
        hl_menu_close();
    } else {
        lv_obj_move_foreground(s_menu);
        lv_obj_remove_flag(s_menu, LV_OBJ_FLAG_HIDDEN);
    }
}

/* ---------------------------------------------------------------- wallpaper, layout, entry points */

void hl_wallpaper_apply(void)
{
    if (s_wall_img == NULL) {
        return;
    }
    const lv_image_dsc_t *d = w10m_img(purr_wallpaper_asset(PURR_WP_START));
    if (d != NULL) {
        lv_image_set_src(s_wall_img, d);
        lv_image_set_inner_align(s_wall_img, LV_IMAGE_ALIGN_CENTER);     /* cropped to the screen, not scaled */
        lv_obj_remove_flag(s_wall_img, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(s_wall_img, LV_OBJ_FLAG_HIDDEN);                 /* the gradient shows */
    }
}

void hl_home_layout(void)
{
    if (s_home == NULL) {
        return;
    }
    drawer_close();
    hl_menu_close();
    int w = disp_w(), fw = w10m_disp_w(), h = w10m_disp_h();      /* w: the content width (the navigation bar may be at the side); the wallpaper is the full screen */
    lv_obj_set_size(s_home, fw, h);                     /* the home screen is the full screen so the wallpaper reaches both bars (they are 40% black over it) */
    lv_obj_set_pos(s_home, 0, 0);
    lv_obj_set_size(s_wall_grad, fw, h);
    lv_obj_set_size(s_wall_img, fw, h);
    int m = purr_ui_dp(10);
    lv_obj_set_size(s_search, w - 2 * m, search_h() - purr_ui_dp(8));
    lv_obj_set_pos(s_search, m, HL_STATUS_H + purr_ui_dp(4));
    lv_obj_set_style_text_font(lv_obj_get_child(s_search, 1), purr_ui_font(14), 0);
    lv_obj_set_size(s_pages, w, pages_h());
    lv_obj_set_pos(s_pages, 0, HL_STATUS_H + search_h());
    lv_obj_set_size(s_dock, w, dock_h());
    lv_obj_set_pos(s_dock, 0, h - HL_KEYS_H - dock_h());
    lv_obj_set_size(s_dots, w, purr_ui_dp(10));
    lv_obj_set_pos(s_dots, 0, h - HL_KEYS_H - dock_h() - purr_ui_dp(10));
    lv_obj_set_style_pad_column(s_dots, purr_ui_dp(6), 0);
    menu_layout();
    fill_home();
}

void hl_home_reload(void)
{
    if (s_home == NULL) {
        return;
    }
    load_apps();
    pins_load();
    drawer_close();
    fill_home();
    ESP_LOGI(TAG, "%d apps, %d pinned", s_napps, s_npins);
}

void hl_home_reset(void)
{
    drawer_close();
    hl_menu_close();
    lv_obj_scroll_to_x(s_pages, 0, LV_ANIM_OFF);
    dots_update();
}

int hl_home_back(void)
{
    if (hl_menu_is_open()) {
        hl_menu_close();
        return 1;
    }
    if (s_drawer != NULL) {
        drawer_close();
        return 1;
    }
    return 0;
}

void hl_home_build(lv_obj_t *screen)
{
    s_home = lv_obj_create(screen);
    lv_obj_remove_style_all(s_home);
    lv_obj_clear_flag(s_home, LV_OBJ_FLAG_SCROLLABLE);

    s_wall_grad = lv_obj_create(s_home);                /* the default wallpaper: a deep blue fading to night, drawn with no picture at all */
    lv_obj_remove_style_all(s_wall_grad);
    lv_obj_set_style_bg_color(s_wall_grad, lv_color_hex(0x0B3C5D), 0);
    lv_obj_set_style_bg_grad_color(s_wall_grad, lv_color_hex(0x01070C), 0);
    lv_obj_set_style_bg_grad_dir(s_wall_grad, LV_GRAD_DIR_VER, 0);
    lv_obj_set_style_bg_opa(s_wall_grad, LV_OPA_COVER, 0);
    lv_obj_remove_flag(s_wall_grad, LV_OBJ_FLAG_CLICKABLE);

    s_wall_img = lv_image_create(s_home);
    lv_obj_remove_flag(s_wall_img, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(s_wall_img, LV_OBJ_FLAG_HIDDEN);

    s_search = lv_obj_create(s_home);                   /* the search bar: a dark translucent box with the magnifier and the hint; a tap opens the app drawer */
    lv_obj_remove_style_all(s_search);
    lv_obj_set_style_bg_color(s_search, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(s_search, hl_transparent() ? LV_OPA_50 : LV_OPA_COVER, 0);
    if (!hl_transparent()) {
        lv_obj_set_style_bg_color(s_search, lv_color_hex(0x0A1E2C), 0);             /* solid: a dark blue-grey instead of black at 50% */
    }
    lv_obj_set_style_radius(s_search, purr_ui_dp(2), 0);
    lv_obj_set_style_bg_color(s_search, purr_theme_accent_color(), LV_STATE_PRESSED);
    lv_obj_clear_flag(s_search, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(s_search, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_search, search_clicked, LV_EVENT_CLICKED, NULL);
    const lv_image_dsc_t *mag = w10m_img("home_search");
    lv_obj_t *mi = lv_image_create(s_search);           /* child 0: the magnifier */
    if (mag != NULL) {
        lv_image_set_src(mi, mag);
    }
    lv_obj_align(mi, LV_ALIGN_LEFT_MID, purr_ui_dp(10), 0);
    lv_obj_remove_flag(mi, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_t *hint = lv_label_create(s_search);         /* child 1: the hint */
    lv_label_set_text(hint, "Search");
    lv_obj_set_style_text_color(hint, lv_color_hex(0xBEBEBE), 0);
    lv_obj_align(hint, LV_ALIGN_LEFT_MID, purr_ui_dp(40), 0);

    s_pages = lv_obj_create(s_home);
    lv_obj_remove_style_all(s_pages);
    lv_obj_set_scroll_dir(s_pages, LV_DIR_HOR);
    lv_obj_set_scroll_snap_x(s_pages, LV_SCROLL_SNAP_START);
    lv_obj_set_scrollbar_mode(s_pages, LV_SCROLLBAR_MODE_OFF);
    lv_obj_add_event_cb(s_pages, pages_scrolled, LV_EVENT_SCROLL_END, NULL);

    s_dots = lv_obj_create(s_home);
    lv_obj_remove_style_all(s_dots);
    lv_obj_set_flex_flow(s_dots, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(s_dots, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_clear_flag(s_dots, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(s_dots, LV_OBJ_FLAG_CLICKABLE);

    s_dock = lv_obj_create(s_home);                     /* the hotseat: no panel of its own, the wallpaper shows through (as on 4.4) */
    lv_obj_remove_style_all(s_dock);
    lv_obj_clear_flag(s_dock, LV_OBJ_FLAG_SCROLLABLE);

    build_menu(screen);                                 /* a child of the screen, above the home screen and below the sheets */
    load_apps();
    pins_load();
}
