/* purr_rd_extend.c - see purr_rd_extend.h.
 *
 * What it shows is the device's business, never the viewer's: the clock and battery always; the text of notifications only while somebody is signed in and the screen is not locked. */
#include "purr_rd_extend.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

#include "esp_heap_caps.h"
#include "lvgl.h"

#include "login.h"
#include "purr_battery.h"
#include "purr_net.h"
#include "purr_notify.h"
#include "purr_settings.h"
#include "purr_ui_core.h"
#include "purr_ui_service.h"

#define ROWS_PER_BUFFER 40
#define NOTES_MAX 5

static struct {
    lv_display_t *disp;
    lv_indev_t *indev;
    lv_timer_t *timer;
    uint8_t *buf;
    purr_rd_push_fn push;
    int w, h;
    lv_obj_t *time, *date, *status, *list, *clear;
    uint32_t shown;                  /* what the notification list was built from, so that it is only rebuilt when that changes */
    int built;
} s_x;

static struct {
    volatile uint8_t down;
    volatile uint8_t presses;
    volatile uint16_t x, y;
} s_touch;

static void flush_cb(lv_display_t *d, const lv_area_t *a, uint8_t *px)
{
    if (s_x.push != NULL) {
        s_x.push(a->x1, a->y1, lv_area_get_width(a), lv_area_get_height(a), (const uint16_t *)px);
    }
    lv_display_flush_ready(d);
}

static void touch_read_cb(lv_indev_t *indev, lv_indev_data_t *data)
{
    (void)indev;
    static uint8_t seen;
    uint8_t presses = s_touch.presses;
    int pressed = s_touch.down || presses != seen;                  /* a tap quicker than this is read still counts */
    seen = presses;
    data->point.x = s_touch.x;
    data->point.y = s_touch.y;
    data->state = pressed && !w10m_is_locked() ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;      /* a locked device: look, do not touch */
}

static lv_obj_t *box(lv_obj_t *parent)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    return o;
}

static lv_obj_t *text(lv_obj_t *parent, const lv_font_t *font, uint32_t colour)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(colour), 0);
    lv_label_set_text(l, "");
    return l;
}

static const lv_font_t *big_font(int height)
{
#if LV_FONT_MONTSERRAT_40
    if (height >= 200) {
        return &lv_font_montserrat_40;
    }
#endif
    (void)height;
#if LV_FONT_MONTSERRAT_28
    return &lv_font_montserrat_28;
#else
    return &lv_font_montserrat_14;
#endif
}

/* Who may read the notifications on the second screen. */
static int private_ok(void)
{
    return purr_login_current() != NULL && !w10m_is_locked();
}

static void clear_cb(lv_event_t *e)
{
    (void)e;
    if (private_ok()) {
        purr_notify_clear();
        s_x.built = 0;
    }
}

static uint32_t mix(uint32_t h, const char *s)
{
    while (*s != '\0') {
        h = (h ^ (uint8_t)*s++) * 16777619u;
    }
    return h;
}

static void notes_refresh(void)
{
    int n = purr_notify_count(), show = private_ok();
    char title[48], body[96];
    uint32_t h = 2166136261u ^ (uint32_t)(n * 4 + show);
    for (int i = 0; i < n && i < NOTES_MAX; i++) {
        if (purr_notify_get(i, title, sizeof(title), body, sizeof(body)) == 0) {
            h = mix(mix(h, title), body);
        }
    }
    if (s_x.built && h == s_x.shown) {
        return;
    }
    s_x.built = 1;
    s_x.shown = h;
    lv_obj_clean(s_x.list);
    if (n == 0 || !show) {
        lv_obj_t *l = text(s_x.list, &lv_font_montserrat_14, 0x7F8A99);
        if (n == 0) {
            lv_label_set_text(l, "No notifications");
        } else {
            lv_label_set_text_fmt(l, "%d notification%s. Unlock the device to read.", n, n == 1 ? "" : "s");
        }
        lv_obj_add_flag(s_x.clear, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    for (int i = 0; i < n && i < NOTES_MAX; i++) {
        if (purr_notify_get(i, title, sizeof(title), body, sizeof(body)) != 0) {
            continue;
        }
        lv_obj_t *row = box(s_x.list);
        lv_obj_set_width(row, LV_PCT(100));
        lv_obj_set_height(row, LV_SIZE_CONTENT);
        lv_obj_set_flex_flow(row, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_style_pad_all(row, 4, 0);
        lv_obj_set_style_bg_color(row, lv_color_hex(0x1B222C), 0);
        lv_obj_set_style_bg_opa(row, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(row, 2, 0);
        lv_obj_t *t = text(row, &lv_font_montserrat_14, 0xFFFFFF);
        lv_obj_set_width(t, LV_PCT(100));
        lv_label_set_long_mode(t, LV_LABEL_LONG_DOT);
        lv_obj_set_height(t, lv_font_montserrat_14.line_height);
        lv_label_set_text(t, title);
        lv_obj_t *x = text(row, &lv_font_montserrat_12, 0xA8B3C1);
        lv_obj_set_width(x, LV_PCT(100));
        lv_label_set_long_mode(x, LV_LABEL_LONG_DOT);
        lv_obj_set_height(x, lv_font_montserrat_12.line_height);
        lv_label_set_text(x, body);
    }
    lv_obj_remove_flag(s_x.clear, LV_OBJ_FLAG_HIDDEN);
}

static void refresh(lv_timer_t *timer)
{
    (void)timer;
    time_t now = time(NULL);
    char tb[16] = "--:--", db[40] = "Clock not set";
    if (now > 1000000000) {
        struct tm tm;
        localtime_r(&now, &tm);
        if (purr_settings_kv_int("time.clock24", 1)) {
            snprintf(tb, sizeof(tb), "%02d:%02d", tm.tm_hour, tm.tm_min);
        } else {
            int h = tm.tm_hour % 12;
            snprintf(tb, sizeof(tb), "%d:%02d %s", h == 0 ? 12 : h, tm.tm_min, tm.tm_hour < 12 ? "AM" : "PM");
        }
        size_t n = strftime(db, sizeof(db), "%A, %B ", &tm);
        snprintf(db + n, sizeof(db) - n, "%d", tm.tm_mday);
    }
    if (strcmp(lv_label_get_text(s_x.time), tb) != 0) {
        lv_label_set_text(s_x.time, tb);                 /* only a change is drawn, and only what is drawn is sent */
    }
    if (strcmp(lv_label_get_text(s_x.date), db) != 0) {
        lv_label_set_text(s_x.date, db);
    }
    char st[80] = "";
    int pct = purr_battery_percent();
    if (pct >= 0) {
        snprintf(st, sizeof(st), "Battery %d%%%s", pct, purr_battery_charging() ? " (charging)" : "");
    }
    purr_net_status_t ns;
    purr_net_status(&ns);
    if (ns.connected && ns.ssid[0] != '\0') {
        size_t n = strlen(st);
        snprintf(st + n, sizeof(st) - n, "%s%s", n ? "   " : "", ns.ssid);
    }
    if (strcmp(lv_label_get_text(s_x.status), st) != 0) {
        lv_label_set_text(s_x.status, st);
    }
    notes_refresh();
}

static void *build(void *arg)
{
    (void)arg;
    s_x.disp = lv_display_create(s_x.w, s_x.h);
    if (s_x.disp == NULL) {
        return NULL;
    }
    lv_display_set_color_format(s_x.disp, LV_COLOR_FORMAT_RGB565);
    lv_display_set_buffers(s_x.disp, s_x.buf, NULL, (uint32_t)s_x.w * ROWS_PER_BUFFER * 2, LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_set_flush_cb(s_x.disp, flush_cb);

    lv_obj_t *scr = lv_display_get_screen_active(s_x.disp);
    lv_obj_remove_style_all(scr);
    lv_obj_set_style_bg_color(scr, lv_color_hex(0x0B0F14), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_all(scr, 8, 0);
    lv_obj_set_style_pad_row(scr, 2, 0);
    lv_obj_set_flex_flow(scr, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(scr, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    s_x.time = text(scr, big_font(s_x.h), 0x33B5E5);
    s_x.date = text(scr, &lv_font_montserrat_14, 0xE6E6E6);
    s_x.status = text(scr, &lv_font_montserrat_12, 0x7F8A99);
    s_x.list = box(scr);
    lv_obj_set_width(s_x.list, LV_PCT(100));
    lv_obj_set_flex_grow(s_x.list, 1);
    lv_obj_add_flag(s_x.list, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(s_x.list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(s_x.list, 3, 0);
    lv_obj_set_style_pad_top(s_x.list, 6, 0);

    s_x.clear = lv_button_create(scr);
    lv_obj_remove_style_all(s_x.clear);
    lv_obj_set_size(s_x.clear, LV_PCT(100), 30);
    lv_obj_set_style_bg_color(s_x.clear, lv_color_hex(0x263040), 0);
    lv_obj_set_style_bg_opa(s_x.clear, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(s_x.clear, lv_color_hex(0x33B5E5), LV_STATE_PRESSED);
    lv_obj_add_event_cb(s_x.clear, clear_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *cl = text(s_x.clear, &lv_font_montserrat_14, 0xFFFFFF);
    lv_label_set_text(cl, "Clear notifications");
    lv_obj_center(cl);
    lv_obj_add_flag(s_x.clear, LV_OBJ_FLAG_HIDDEN);

    s_x.indev = lv_indev_create();
    lv_indev_set_type(s_x.indev, LV_INDEV_TYPE_POINTER);
    lv_indev_set_read_cb(s_x.indev, touch_read_cb);
    lv_indev_set_display(s_x.indev, s_x.disp);

    s_x.built = 0;
    refresh(NULL);
    s_x.timer = lv_timer_create(refresh, 1000, NULL);
    return s_x.disp;
}

static void *unbuild(void *arg)
{
    (void)arg;
    if (s_x.timer != NULL) {
        lv_timer_delete(s_x.timer);
    }
    if (s_x.indev != NULL) {
        lv_indev_delete(s_x.indev);
    }
    if (s_x.disp != NULL) {
        lv_display_delete(s_x.disp);
    }
    return NULL;
}

static void *invalidate(void *arg)
{
    (void)arg;
    if (s_x.disp != NULL) {
        lv_obj_invalidate(lv_display_get_screen_active(s_x.disp));
    }
    return NULL;
}

void purr_rd_extend_redraw(void)
{
    purr_ui_service_run(invalidate, NULL, NULL);
}

int purr_rd_extend_start(int width, int height, purr_rd_push_fn push)
{
    memset(&s_x, 0, sizeof(s_x));
    s_touch.down = 0;
    s_x.w = width;
    s_x.h = height;
    s_x.push = push;
    s_x.buf = heap_caps_malloc((size_t)width * ROWS_PER_BUFFER * 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (s_x.buf == NULL) {
        return -1;
    }
    void *made = NULL;
    if (purr_ui_service_run(build, NULL, &made) != ESP_OK || made == NULL) {
        heap_caps_free(s_x.buf);
        s_x.buf = NULL;
        return -1;
    }
    return 0;
}

void purr_rd_extend_stop(void)
{
    if (s_x.disp == NULL) {
        return;
    }
    if (purr_ui_service_run(unbuild, NULL, NULL) != ESP_OK) {
        return;                                      /* the UI task could not be asked: better to keep the memory than to free what it still draws into */
    }
    heap_caps_free(s_x.buf);
    memset(&s_x, 0, sizeof(s_x));
}

void purr_rd_extend_touch(int down, int x, int y)
{
    s_touch.x = (uint16_t)x;
    s_touch.y = (uint16_t)y;
    if (down && !s_touch.down) {
        s_touch.presses++;
    }
    s_touch.down = down ? 1 : 0;
}
