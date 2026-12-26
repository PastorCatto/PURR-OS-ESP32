/* SPDX-License-Identifier: Apache-2.0
 * The 4.4-style (Holo) shell is licensed under the Apache License, Version 2.0, the licence the Android Open Source Project uses, in respect of its pictures (Android 4.4.4).
 * The licence text is in UI/holo-assets/NOTICE; the rest of PURR OS is under the GNU GPL version 3 (LICENSE). See THIRD_PARTY.md. */
/*
 * purr_holo_shade.c - the notification shade of the 4.4-style shell, with quick settings (purr_holo.c, plan1.md D20; sizes in dp, purr_ui_metrics.h).
 *
 * Pulled down from the status bar (a tap or a drag down) it is a dark panel under the bar: the time and date with three buttons (clear all, quick settings, Settings), the
 * ongoing rows (the task manager; the Developer Portal in developer mode), the notifications (a tap removes one) and a handle at the bottom. The quick settings button swaps the
 * list for the tiles: Wi-Fi, Brightness, Rotate, Battery (the 4.4 battery meter with the level), Lock and Settings. Only what this device can really do has a tile (no Bluetooth,
 * no GPS, no airplane mode here). The lock screen shows the same notification rows.
 */
#define PURR_SHELL_IMPL_ANDROID
#include "purr_shell_names.h"
#include "purr_holo.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

#include "lvgl.h"

#include "commands.h"
#include "purr_brand.h"
#include "purr_holo_priv.h"
#include "purr_lvgl.h"
#include "purr_net.h"
#include "purr_settings.h"
#include "purr_ui_icons.h"
#include "purr_ui_metrics.h"
#include "purr_ui_theme.h"

#define MAX_NOTES 8
#define N_TILES   6

static lv_obj_t *s_shade;               /* the dimmed area, between the bars */
static lv_obj_t *s_panel;               /* the panel that slides down */
static lv_obj_t *s_time, *s_date;
static lv_obj_t *s_dev_row;
static lv_obj_t *s_notes;               /* the notification rows, newest first */
static lv_obj_t *s_empty;
static lv_obj_t *s_list;                /* ongoing rows, notifications, "No notifications": the part that scrolls */
static lv_obj_t *s_qs;                  /* the tiles */
static lv_obj_t *s_tile_sub[N_TILES];   /* the second line of a tile: its state */
static lv_obj_t *s_bat_sub;
static int s_open, s_qs_on;

static int area_h(void) { return w10m_disp_h() - HL_STATUS_H - HL_KEYS_H; }
static int cw(void) { return w10m_disp_w() - HL_KEYS_W; }

/* ---------------------------------------------------------------- pieces */

static lv_obj_t *label(lv_obj_t *parent, const char *text, int sp, uint32_t color)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_label_set_text(l, text);
    lv_obj_set_style_text_font(l, purr_ui_font(sp), 0);
    lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
    return l;
}

/* A square button with a pack picture in it (the header's), `cb` on a tap. */
static lv_obj_t *icon_button(lv_obj_t *parent, const char *asset, lv_event_cb_t cb)
{
    lv_obj_t *b = lv_obj_create(parent);
    lv_obj_remove_style_all(b);
    lv_obj_set_size(b, purr_ui_dp(48), purr_ui_dp(48));
    lv_obj_clear_flag(b, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_color(b, purr_theme_accent_color(), LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(b, LV_OPA_40, LV_STATE_PRESSED);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, NULL);
    const lv_image_dsc_t *d = w10m_img(asset);
    if (d != NULL) {
        lv_obj_t *im = lv_image_create(b);
        lv_image_set_src(im, d);
        lv_image_set_scale(im, (uint32_t)(256 * purr_ui_scale_q() / 4));
        lv_obj_center(im);
        lv_obj_remove_flag(im, LV_OBJ_FLAG_CLICKABLE);
    }
    return b;
}

/* A notification or ongoing row: the app's picture at the left, a title (16 sp) and a line of text (14 sp, light grey), a 1 px divider; the Holo blue wash while pressed. */
static lv_obj_t *make_row(lv_obj_t *parent, const char *title, const char *text, lv_event_cb_t cb, void *ud, lv_obj_t **sub_out)
{
    lv_obj_t *r = lv_obj_create(parent);
    lv_obj_remove_style_all(r);
    lv_obj_set_size(r, LV_PCT(100), purr_ui_dp(64));
    lv_obj_set_style_bg_color(r, lv_color_hex(0x161616), 0);
    lv_obj_set_style_bg_opa(r, LV_OPA_COVER, 0);
    lv_obj_set_style_border_side(r, LV_BORDER_SIDE_BOTTOM, 0);
    lv_obj_set_style_border_width(r, PURR_PX(1), 0);
    lv_obj_set_style_border_color(r, lv_color_hex(0x303030), 0);
    lv_obj_set_style_bg_color(r, purr_theme_accent_color(), LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(r, LV_OPA_40, LV_STATE_PRESSED);
    lv_obj_clear_flag(r, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(r, LV_OBJ_FLAG_CLICKABLE);
    if (cb != NULL) {
        lv_obj_add_event_cb(r, cb, LV_EVENT_CLICKED, ud);
    }
    int ic = purr_ui_dp(40), pad = purr_ui_dp(12);
    const lv_image_dsc_t *d = purr_ui_app_icon(title);
    if (d != NULL) {
        lv_obj_t *im = lv_image_create(r);
        lv_image_set_src(im, d);
        if (d->header.w > 0) {
            lv_image_set_scale(im, (uint32_t)(256 * ic / d->header.w));
        }
        lv_obj_align(im, LV_ALIGN_LEFT_MID, pad, 0);
        lv_obj_remove_flag(im, LV_OBJ_FLAG_CLICKABLE);
    }
    int tx = pad + ic + purr_ui_dp(10), tw = cw() - tx - pad;
    lv_obj_t *a = label(r, title, 16, 0xFFFFFF);
    lv_label_set_long_mode(a, LV_LABEL_LONG_DOT);
    lv_obj_set_width(a, tw);
    lv_obj_align(a, LV_ALIGN_TOP_LEFT, tx, purr_ui_dp(10));
    lv_obj_t *b = label(r, text, 14, 0xBEBEBE);
    lv_label_set_long_mode(b, LV_LABEL_LONG_DOT);
    lv_obj_set_width(b, tw);
    lv_obj_align(b, LV_ALIGN_TOP_LEFT, tx, purr_ui_dp(10) + purr_ui_font(16)->line_height + purr_ui_dp(2));
#if CONFIG_PURR_UI_DENSITY16 > 12
    /* a narrow dense screen (PURR Studio's) wraps more: the row grows with its text, up to three lines, instead of cutting it */
    lv_obj_set_style_max_height(b, 3 * purr_ui_font(14)->line_height, 0);
    lv_obj_update_layout(b);
    int need = purr_ui_dp(10) + purr_ui_font(16)->line_height + purr_ui_dp(2) + lv_obj_get_height(b) + purr_ui_dp(8);
    if (need > purr_ui_dp(64)) {
        lv_obj_set_height(r, need);
    }
#endif
    if (sub_out != NULL) {
        *sub_out = b;
    }
    return r;
}

/* ---------------------------------------------------------------- opening and closing */

static void panel_y_cb(void *obj, int32_t v) { lv_obj_set_y((lv_obj_t *)obj, v); }

static void closed_cb(lv_anim_t *a)
{
    (void)a;
    if (!s_open) {
        lv_obj_add_flag(s_shade, LV_OBJ_FLAG_HIDDEN);                   /* nothing to draw while it is shut */
    }
}

static void slide(int open)
{
    lv_obj_update_layout(s_panel);
    int ph = lv_obj_get_height(s_panel);
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, s_panel);
    lv_anim_set_exec_cb(&a, panel_y_cb);
    lv_anim_set_values(&a, lv_obj_get_y(s_panel), open ? 0 : -ph);
    lv_anim_set_duration(&a, 250);                                      /* config_shortAnimTime of 4.4: 200; the panel is long */
    lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
    lv_anim_set_completed_cb(&a, closed_cb);
    lv_anim_start(&a);
}

static void qs_refresh(void);

static void refresh_ongoing(void)
{
    if (purr_security_dev_active()) {
        lv_obj_remove_flag(s_dev_row, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(s_dev_row, LV_OBJ_FLAG_HIDDEN);
    }
    time_t now = time(NULL);
    if (now > 1000000000) {
        struct tm tm;
        char db[40], tb[12];
        localtime_r(&now, &tm);
        strftime(db, sizeof(db), "%A, %d %B", &tm);
        if (purr_settings_kv_int("time.clock24", 1)) {
            snprintf(tb, sizeof(tb), "%02d:%02d", tm.tm_hour, tm.tm_min);
        } else {
            snprintf(tb, sizeof(tb), "%d:%02d", tm.tm_hour % 12 == 0 ? 12 : tm.tm_hour % 12, tm.tm_min);
        }
        lv_label_set_text(s_date, db);
        lv_label_set_text(s_time, tb);
    } else {
        lv_label_set_text(s_date, "clock not set");
        lv_label_set_text(s_time, "--:--");
    }
    qs_refresh();
}

void hl_shade_toggle(void)
{
    if (s_open) {
        hl_shade_close();
        return;
    }
    hl_menu_close();
    s_open = 1;
    refresh_ongoing();
    lv_obj_remove_flag(s_shade, LV_OBJ_FLAG_HIDDEN);
    lv_obj_update_layout(s_panel);
    lv_obj_scroll_to(s_list, 0, 0, LV_ANIM_OFF);                        /* newest notifications first */
    lv_obj_scroll_to(s_qs, 0, 0, LV_ANIM_OFF);
    lv_obj_set_y(s_panel, -lv_obj_get_height(s_panel));
    slide(1);
}

void hl_shade_close(void)
{
    if (s_shade == NULL || !s_open) {
        return;
    }
    s_open = 0;
    slide(0);
}

int hl_shade_is_open(void) { return s_open; }

/* ---------------------------------------------------------------- notifications */

int hl_shade_count(void) { return s_notes != NULL ? (int)lv_obj_get_child_count(s_notes) : 0; }

/* A notification row in the shade's own look, for the lock screen; not clickable there. */
lv_obj_t *hl_note_row(lv_obj_t *parent, const char *title, const char *text)
{
    lv_obj_t *r = make_row(parent, title, text, NULL, NULL, NULL);
    lv_obj_remove_flag(r, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_width(r, LV_PCT(100));
    lv_obj_update_layout(r);
    int lw = lv_obj_get_width(r) - purr_ui_dp(12) * 2 - purr_ui_dp(50);   /* the labels were sized for the shade's width: the lock column is narrower, so the dots must come earlier */
    for (uint32_t k = 0; lw > 20 && k < lv_obj_get_child_count(r); k++) {
        lv_obj_t *c = lv_obj_get_child(r, k);
        if (lv_obj_check_type(c, &lv_label_class)) {
            lv_obj_set_width(c, lw);
        }
    }
    return r;
}

/* A notification arrived (purr_notify.c, on the UI task): it goes in the shade, whose rows the lock screen shows too. */
void purr_shell_notified(const char *title, const char *text) { hl_shade_add(title, text); }

int hl_shade_peek(int i, char *title, size_t tcap, char *text, size_t xcap)
{
    if (s_notes == NULL || i < 0 || i >= hl_shade_count()) {
        return -1;
    }
    lv_obj_t *row = lv_obj_get_child(s_notes, i);
    int seen = 0;
    title[0] = text[0] = '\0';
    for (uint32_t k = 0; row != NULL && k < lv_obj_get_child_count(row); k++) {       /* a row is an icon, then the title label, then the text label */
        lv_obj_t *c = lv_obj_get_child(row, k);
        if (lv_obj_check_type(c, &lv_label_class)) {
            snprintf(seen == 0 ? title : text, seen == 0 ? tcap : xcap, "%s", lv_label_get_text(c));
            if (++seen == 2) {
                break;
            }
        }
    }
    return seen > 0 ? 0 : -1;
}

static void note_changed(void)
{
    int n = hl_shade_count();
    if (n == 0) {
        lv_obj_remove_flag(s_empty, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(s_empty, LV_OBJ_FLAG_HIDDEN);
    }
    hl_status_notes(n);
    hl_lock_notes_refresh();
}

static void note_clicked(lv_event_t *e)
{
    lv_obj_delete(lv_event_get_target(e));
    note_changed();
}

void hl_shade_add(const char *title, const char *text)
{
    if (s_notes == NULL) {
        return;
    }
    while (hl_shade_count() >= MAX_NOTES) {
        lv_obj_delete(lv_obj_get_child(s_notes, hl_shade_count() - 1));
    }
    lv_obj_t *r = make_row(s_notes, title, text, note_clicked, NULL, NULL);
    lv_obj_move_to_index(r, 0);
    note_changed();
    char line[96];
    snprintf(line, sizeof(line), "%s: %s", title, text);               /* a new notification takes the bar for 5 seconds */
    w10m_banner(line, 0);
}

static void clear_clicked(lv_event_t *e)
{
    (void)e;
    lv_obj_clean(s_notes);
    note_changed();
}

static void dev_clicked(lv_event_t *e)
{
    (void)e;
    hl_shade_close();
    hl_open_app("Developer Portal", 2);
}

static void settings_clicked(lv_event_t *e)
{
    (void)e;
    hl_shade_close();
    hl_open_app("Settings", 1);
}

static void scrim_clicked(lv_event_t *e)
{
    if (lv_event_get_target(e) == s_shade) {
        hl_shade_close();
    }
}

static void grip_clicked(lv_event_t *e)
{
    (void)e;
    hl_shade_close();
}

/* ---------------------------------------------------------------- quick settings */

static void qs_show(int on)
{
    s_qs_on = on;
    if (on) {
        lv_obj_add_flag(s_list, LV_OBJ_FLAG_HIDDEN);
        lv_obj_remove_flag(s_qs, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_remove_flag(s_list, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_qs, LV_OBJ_FLAG_HIDDEN);
    }
}

static void quick_clicked(lv_event_t *e)
{
    (void)e;
    qs_show(!s_qs_on);
}

static void wifi_toggle(void)
{
    int on = !purr_net_enabled();
    purr_net_set_enabled(on);
    purr_settings_kv_set("net.wifi_off", on ? "0" : "1");               /* the same key as Settings > Network, so it survives a restart */
}

static const int k_bright[] = {32, 96, 160, 255};

static void bright_cycle(void)
{
    int cur = w10m_get_brightness(), next = k_bright[0];
    for (int i = 0; i < 4; i++) {
        if (cur < k_bright[i]) {
            next = k_bright[i];
            break;
        }
    }
    w10m_set_brightness(next);
    w10m_save_display();
}

static void tile_clicked(lv_event_t *e)
{
    switch ((int)(intptr_t)lv_event_get_user_data(e)) {
    case 0: wifi_toggle(); break;
    case 1: bright_cycle(); break;
    case 2: hl_rotate_next(); break;
    case 3: hl_shade_close(); w10m_settings_open_page("battery"); break;
    case 4: hl_shade_close(); hl_lock_show(); break;
    case 5: settings_clicked(NULL); break;
    }
    qs_refresh();
}

static void qs_refresh(void)
{
    if (s_qs == NULL) {
        return;
    }
    char t[40];
    purr_net_status_t st;
    purr_net_status(&st);
    lv_label_set_text(s_tile_sub[0], !purr_net_enabled() ? "Off" : (st.connected ? (st.ssid[0] ? st.ssid : "Connected") : "Not connected"));
    snprintf(t, sizeof(t), "%d%%", w10m_get_brightness() * 100 / 255);
    lv_label_set_text(s_tile_sub[1], t);
    lv_label_set_text(s_tile_sub[2], purr_lvgl_get_rotation() == 0 ? "0" : (purr_lvgl_get_rotation() == 90 ? "90" : (purr_lvgl_get_rotation() == 180 ? "180" : "270")));
    int plugged, lvl = hl_battery_level(&plugged);
    if (lvl < 0) {
        snprintf(t, sizeof(t), "Battery");
    } else if (plugged) {
        snprintf(t, sizeof(t), lvl >= 100 ? "Charged" : "Charging, %d%%", lvl);
    } else {
        snprintf(t, sizeof(t), "%d%%", lvl);
    }
    lv_label_set_text(s_bat_sub, t);
}

static void qs_build(lv_obj_t *parent)
{
    static const struct { const char *name, *icon; } k_t[N_TILES] = {
        {"Wi-Fi", "qs_wifi"}, {"Brightness", "qs_brightness"}, {"Rotate", "qs_rotate"}, {"Battery", NULL}, {"Lock", "qs_settings"}, {"Settings", "qs_settings"},
    };
    s_qs = lv_obj_create(parent);
    lv_obj_remove_style_all(s_qs);
    lv_obj_set_width(s_qs, LV_PCT(100));
    lv_obj_set_flex_grow(s_qs, 1);                                    /* as the list: the handle stays at the bottom */
    lv_obj_set_scroll_dir(s_qs, LV_DIR_VER);
    lv_obj_set_flex_flow(s_qs, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_style_pad_all(s_qs, purr_ui_dp(4), 0);
    lv_obj_set_style_pad_gap(s_qs, purr_ui_dp(4), 0);                    /* the 4 dp between tiles (quick_settings_tile spacing) */
    lv_obj_set_style_bg_color(s_qs, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(s_qs, LV_OPA_COVER, 0);
    lv_obj_clear_flag(s_qs, LV_OBJ_FLAG_SCROLLABLE);
    int tw = (cw() - purr_ui_dp(4) * 4) / 3, th = purr_ui_dp(86);
    for (int i = 0; i < N_TILES; i++) {
        lv_obj_t *tile = lv_obj_create(s_qs);
        lv_obj_remove_style_all(tile);
        lv_obj_set_size(tile, tw, th);
        lv_obj_set_style_bg_color(tile, lv_color_hex(0x1F1F1F), 0);
        lv_obj_set_style_bg_opa(tile, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(tile, purr_theme_accent_color(), LV_STATE_PRESSED);
        lv_obj_set_style_bg_opa(tile, LV_OPA_60, LV_STATE_PRESSED);
        lv_obj_clear_flag(tile, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_flag(tile, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(tile, tile_clicked, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        if (k_t[i].icon != NULL) {
            const lv_image_dsc_t *d = w10m_img(k_t[i].icon);
            if (d != NULL) {
                lv_obj_t *im = lv_image_create(tile);
                lv_image_set_src(im, d);
                lv_image_set_scale(im, (uint32_t)(256 * purr_ui_scale_q() / 4));
                lv_obj_align(im, LV_ALIGN_TOP_MID, 0, purr_ui_dp(8));
                lv_obj_remove_flag(im, LV_OBJ_FLAG_CLICKABLE);
            }
        } else {
            lv_obj_t *m = hl_battery_tile_meter(tile);                  /* the 4.4 meter, 22 x 32 dp */
            lv_obj_align(m, LV_ALIGN_TOP_MID, 0, purr_ui_dp(6));
        }
        lv_obj_t *n = label(tile, k_t[i].name, 14, 0xFFFFFF);
        lv_obj_align(n, LV_ALIGN_BOTTOM_MID, 0, -purr_ui_dp(22));
        lv_obj_t *sub = label(tile, "", 12, 0xBEBEBE);
        lv_label_set_long_mode(sub, LV_LABEL_LONG_DOT);
        lv_obj_set_width(sub, tw - purr_ui_dp(8));
        lv_obj_set_style_text_align(sub, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_align(sub, LV_ALIGN_BOTTOM_MID, 0, -purr_ui_dp(6));
        if (i == 3) {
            s_bat_sub = sub;
        }
        s_tile_sub[i] = sub;
    }
    lv_obj_add_flag(s_qs, LV_OBJ_FLAG_HIDDEN);
}

/* ---------------------------------------------------------------- build and layout */

void hl_shade_build(void)
{
    s_shade = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(s_shade);
    lv_obj_set_style_bg_color(s_shade, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(s_shade, hl_transparent() ? LV_OPA_60 : LV_OPA_COVER, 0);
    lv_obj_clear_flag(s_shade, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(s_shade, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(s_shade, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_event_cb(s_shade, scrim_clicked, LV_EVENT_CLICKED, NULL);

    s_panel = lv_obj_create(s_shade);
    lv_obj_remove_style_all(s_panel);
    lv_obj_set_width(s_panel, cw());
    lv_obj_set_style_bg_color(s_panel, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(s_panel, LV_OPA_COVER, 0);
    lv_obj_set_flex_flow(s_panel, LV_FLEX_FLOW_COLUMN);
    lv_obj_clear_flag(s_panel, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *head = lv_obj_create(s_panel);                            /* the header (status_bar_expanded_header: 48 dp): time and date, three buttons */
    lv_obj_remove_style_all(head);
    lv_obj_set_size(head, LV_PCT(100), purr_ui_dp(56));
    lv_obj_clear_flag(head, LV_OBJ_FLAG_SCROLLABLE);
    s_time = label(head, "", 30, 0xFFFFFF);
    lv_obj_align(s_time, LV_ALIGN_LEFT_MID, purr_ui_dp(14), -purr_ui_dp(6));
    s_date = label(head, "", 12, 0xBEBEBE);
    lv_obj_align(s_date, LV_ALIGN_LEFT_MID, purr_ui_dp(14) + purr_ui_dp(86), purr_ui_dp(4));
    lv_obj_t *b3 = icon_button(head, "shade_settings", settings_clicked);
    lv_obj_align(b3, LV_ALIGN_RIGHT_MID, 0, 0);
    lv_obj_t *b2 = icon_button(head, "shade_quick", quick_clicked);
    lv_obj_align(b2, LV_ALIGN_RIGHT_MID, -purr_ui_dp(48), 0);
    lv_obj_t *b1 = icon_button(head, "shade_clear", clear_clicked);
    lv_obj_align(b1, LV_ALIGN_RIGHT_MID, -purr_ui_dp(96), 0);

    s_list = lv_obj_create(s_panel);
    lv_obj_remove_style_all(s_list);
    lv_obj_set_width(s_list, LV_PCT(100));
    lv_obj_set_flex_grow(s_list, 1);                                    /* all the room between the header and the handle */
    lv_obj_set_flex_flow(s_list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_scroll_dir(s_list, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(s_list, LV_SCROLLBAR_MODE_AUTO);
    s_dev_row = make_row(s_list, "Developer mode", "Open the Developer Portal", dev_clicked, NULL, NULL);

    s_notes = lv_obj_create(s_list);
    lv_obj_remove_style_all(s_notes);
    lv_obj_set_width(s_notes, LV_PCT(100));
    lv_obj_set_height(s_notes, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(s_notes, LV_FLEX_FLOW_COLUMN);
    lv_obj_clear_flag(s_notes, LV_OBJ_FLAG_SCROLLABLE);

    s_empty = lv_obj_create(s_list);
    lv_obj_remove_style_all(s_empty);
    lv_obj_set_size(s_empty, LV_PCT(100), purr_ui_dp(48));
    lv_obj_clear_flag(s_empty, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_center(label(s_empty, "No notifications", 14, 0x8C8C8C));

    qs_build(s_panel);

    lv_obj_t *grip = lv_obj_create(s_panel);                            /* the handle at the bottom (4.4's, added on the owner's word): tap it to close */
    lv_obj_remove_style_all(grip);
    lv_obj_set_size(grip, LV_PCT(100), purr_ui_dp(22));
    lv_obj_clear_flag(grip, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(grip, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(grip, grip_clicked, LV_EVENT_CLICKED, NULL);
    lv_obj_t *bump = lv_obj_create(grip);
    lv_obj_remove_style_all(bump);
    lv_obj_set_size(bump, purr_ui_dp(48), purr_ui_dp(5));
    lv_obj_set_style_radius(bump, purr_ui_dp(2), 0);
    lv_obj_set_style_bg_color(bump, purr_theme_accent_color(), 0);
    lv_obj_set_style_bg_opa(bump, LV_OPA_COVER, 0);
    lv_obj_center(bump);
    lv_obj_remove_flag(bump, LV_OBJ_FLAG_CLICKABLE);

    note_changed();
    hl_shade_layout();
}

void hl_shade_layout(void)
{
    if (s_shade == NULL) {
        return;
    }
    lv_obj_set_size(s_shade, cw(), area_h());
    lv_obj_set_style_bg_opa(s_shade, hl_transparent() ? LV_OPA_60 : LV_OPA_COVER, 0);
    lv_obj_set_pos(s_shade, 0, HL_STATUS_H);
    lv_obj_set_width(s_panel, cw());
    lv_obj_set_height(s_panel, area_h());                             /* down to the nav bar, whatever it holds */
    int th = (area_h() - purr_ui_dp(56 + 22) - 3 * purr_ui_dp(4)) / 2;   /* two rows of tiles between the header and the handle */
    th = th > purr_ui_dp(86) ? purr_ui_dp(86) : th < purr_ui_dp(72) ? purr_ui_dp(72) : th;
    for (uint32_t i = 0; i < lv_obj_get_child_count(s_qs); i++) {
        lv_obj_set_height(lv_obj_get_child(s_qs, i), th);
    }
    if (!s_open) {
        lv_obj_add_flag(s_shade, LV_OBJ_FLAG_HIDDEN);
    }
}
