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
#include "purr_rdisp.h"
#include "purr_ui_core.h"
#include "purr_ui_move.h"
#include "purr_ui_service.h"

#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"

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
    purr_rd_build_fn custom;         /* the session draws its own screen (the remote administrator's desktop) */
    lv_indev_t *keys_in;
    lv_group_t *keys;
    uint32_t key;
    int key_down;
} s_x;

static QueueHandle_t s_key_q;        /* keys from the viewer (the host's task fills it) */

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
    /* A locked device: look, do not touch. A screen of the session's own (the administrator signed in on it) is not the locked one. */
    data->state = pressed && (s_x.custom != NULL || !w10m_is_locked()) ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
}

static uint32_t lv_key_of(uint16_t k)
{
    switch (k) {
    case PURR_RD_KEY_UP:    return LV_KEY_UP;
    case PURR_RD_KEY_DOWN:  return LV_KEY_DOWN;
    case PURR_RD_KEY_LEFT:  return LV_KEY_LEFT;
    case PURR_RD_KEY_RIGHT: return LV_KEY_RIGHT;
    case PURR_RD_KEY_HOME:  return LV_KEY_HOME;
    case '\r': case '\n':   return LV_KEY_ENTER;
    case 8: case 127:       return LV_KEY_BACKSPACE;
    case 27:                return LV_KEY_ESC;
    case '\t':              return LV_KEY_NEXT;
    default:                return k;
    }
}

static void key_read_cb(lv_indev_t *indev, lv_indev_data_t *data)
{
    (void)indev;
    uint16_t k;
    data->state = LV_INDEV_STATE_RELEASED;
    data->key = s_x.key;
    if (s_x.key_down) {                                /* each key is a press, then a release */
        s_x.key_down = 0;
        return;
    }
    if (s_key_q != NULL && xQueueReceive(s_key_q, &k, 0) == pdTRUE && (s_x.custom != NULL || !w10m_is_locked())) {
        s_x.key = lv_key_of(k);
        s_x.key_down = 1;
        data->key = s_x.key;
        data->state = LV_INDEV_STATE_PRESSED;
    }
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
    s_x.indev = lv_indev_create();
    lv_indev_set_type(s_x.indev, LV_INDEV_TYPE_POINTER);
    lv_indev_set_read_cb(s_x.indev, touch_read_cb);
    lv_indev_set_display(s_x.indev, s_x.disp);
    s_x.keys = lv_group_create();
    s_x.keys_in = lv_indev_create();
    lv_indev_set_type(s_x.keys_in, LV_INDEV_TYPE_KEYPAD);
    lv_indev_set_read_cb(s_x.keys_in, key_read_cb);
    lv_indev_set_display(s_x.keys_in, s_x.disp);
    lv_indev_set_group(s_x.keys_in, s_x.keys);
    if (s_x.custom != NULL) {
        s_x.custom(scr, s_x.keys);
        return s_x.disp;
    }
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

    s_x.built = 0;
    refresh(NULL);
    s_x.timer = lv_timer_create(refresh, 1000, NULL);
    return s_x.disp;
}

static void *unbuild(void *arg)
{
    (void)arg;
    purr_ui_move_return();                             /* an app shown here goes back to the device */
    if (s_x.timer != NULL) {
        lv_timer_delete(s_x.timer);
    }
    if (s_x.indev != NULL) {
        lv_indev_delete(s_x.indev);
    }
    if (s_x.keys_in != NULL) {
        lv_indev_delete(s_x.keys_in);
    }
    if (s_x.disp != NULL) {
        lv_display_delete(s_x.disp);
    }
    if (s_x.keys != NULL) {
        lv_group_delete(s_x.keys);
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

/* ---------------------------------------------------------------- the second screen as a description (the secondary GPU) */

static uint8_t font_code(const lv_font_t *f)
{
    if (f == &lv_font_montserrat_12) {
        return 12;
    }
    if (f == &lv_font_montserrat_14) {
        return 14;
    }
#if LV_FONT_MONTSERRAT_28
    if (f == &lv_font_montserrat_28) {
        return 28;
    }
#endif
#if LV_FONT_MONTSERRAT_40
    if (f == &lv_font_montserrat_40) {
        return 40;
    }
#endif
    int size = f != NULL ? f->line_height * 7 / 8 : 14;
    return (uint8_t)(size < 8 ? 8 : size > 127 ? 127 : size);
}

typedef struct {
    purr_scene_host_t *h;
    purr_scene_emit_fn emit;
    void *ctx;
} walk_t;

static void set_text(purr_scene_node_t *n, const char *t)
{
    size_t len = t != NULL ? strlen(t) : 0;
    n->text = t;
    n->text_len = (uint16_t)(len > PURR_SCENE_MAX_TEXT ? PURR_SCENE_MAX_TEXT : len);
}

static void walk_obj(walk_t *w, lv_obj_t *obj, uint16_t parent, uint32_t place, int depth)
{
    if (depth > 12 || lv_obj_has_flag(obj, LV_OBJ_FLAG_HIDDEN) || lv_obj_get_style_opa(obj, LV_PART_MAIN) == LV_OPA_TRANSP) {
        return;
    }
    purr_scene_node_t n;
    memset(&n, 0, sizeof(n));
    n.id = purr_scene_id(w->h, (uintptr_t)obj);
    if (n.id == 0) {
        return;                                          /* more than the protocol carries */
    }
    lv_area_t a;
    lv_obj_get_coords(obj, &a);
    n.parent = parent;
    n.place = (uint16_t)place;
    n.kind = PURR_SCENE_BOX;
    n.x = (int16_t)a.x1;
    n.y = (int16_t)a.y1;
    n.w = (int16_t)lv_area_get_width(&a);
    n.h = (int16_t)lv_area_get_height(&a);
    n.bg = lv_color_to_u16(lv_obj_get_style_bg_color(obj, LV_PART_MAIN));
    n.bg_opa = lv_obj_get_style_bg_opa(obj, LV_PART_MAIN);
    int32_t radius = lv_obj_get_style_radius(obj, LV_PART_MAIN);
    n.radius = (uint8_t)(radius < 0 ? 0 : radius > 255 ? 255 : radius);
    int32_t border = lv_obj_get_style_border_width(obj, LV_PART_MAIN);
    if (border > 0 && lv_obj_get_style_border_opa(obj, LV_PART_MAIN) != LV_OPA_TRANSP) {
        n.border_w = (uint8_t)(border > 255 ? 255 : border);
        n.border = lv_color_to_u16(lv_obj_get_style_border_color(obj, LV_PART_MAIN));
    }
    n.fg = lv_color_to_u16(lv_obj_get_style_text_color(obj, LV_PART_MAIN));
    n.font = font_code(lv_obj_get_style_text_font(obj, LV_PART_MAIN));
    if (lv_obj_check_type(obj, &lv_label_class)) {
        n.kind = PURR_SCENE_LABEL;
        set_text(&n, lv_label_get_text(obj));
    } else if (lv_obj_check_type(obj, &lv_image_class)) {
        n.kind = PURR_SCENE_IMAGE;                       /* pictures are not sent yet: the client shows the box */
    } else if (lv_obj_check_type(obj, &lv_button_class)) {
        n.flags |= PURR_SCENE_CLICKABLE;
#if LV_USE_CHECKBOX
    } else if (lv_obj_check_type(obj, &lv_checkbox_class)) {
        n.kind = PURR_SCENE_CHECKBOX;
        n.flags |= PURR_SCENE_CLICKABLE;
        set_text(&n, lv_checkbox_get_text(obj));
#endif
#if LV_USE_SWITCH
    } else if (lv_obj_check_type(obj, &lv_switch_class)) {
        n.kind = PURR_SCENE_SWITCH;
        n.flags |= PURR_SCENE_CLICKABLE;
#endif
#if LV_USE_SLIDER
    } else if (lv_obj_check_type(obj, &lv_slider_class)) {
        n.kind = PURR_SCENE_SLIDER;
        n.flags |= PURR_SCENE_CLICKABLE;
        int32_t lo = lv_slider_get_min_value(obj), hi = lv_slider_get_max_value(obj);
        n.value = hi > lo ? (uint16_t)((lv_slider_get_value(obj) - lo) * 1000 / (hi - lo)) : 0;
#endif
#if LV_USE_BAR
    } else if (lv_obj_check_type(obj, &lv_bar_class)) {
        n.kind = PURR_SCENE_BAR;
        int32_t lo = lv_bar_get_min_value(obj), hi = lv_bar_get_max_value(obj);
        n.value = hi > lo ? (uint16_t)((lv_bar_get_value(obj) - lo) * 1000 / (hi - lo)) : 0;
#endif
    }
    if (lv_obj_has_state(obj, LV_STATE_CHECKED)) {
        n.flags |= PURR_SCENE_CHECKED;
    }
    (void)purr_scene_update(w->h, &n, w->emit, w->ctx);  /* before the children: a client has a node's parent first */
    uint32_t count = lv_obj_get_child_count(obj);
    for (uint32_t i = 0; i < count; i++) {
        walk_obj(w, lv_obj_get_child(obj, (int32_t)i), n.id, i, depth + 1);
    }
}

static void *describe_cb(void *arg)
{
    walk_t *w = arg;
    if (s_x.disp == NULL) {
        return NULL;
    }
    lv_obj_t *scr = lv_display_get_screen_active(s_x.disp);
    lv_obj_update_layout(scr);
    purr_scene_begin(w->h);
    walk_obj(w, scr, 0, 0, 0);
    (void)purr_scene_end(w->h, w->emit, w->ctx);
    return NULL;
}

int purr_rd_extend_describe(purr_scene_host_t *h, purr_scene_emit_fn emit, void *ctx)
{
    walk_t w = {h, emit, ctx};
    return s_x.disp != NULL && purr_ui_service_run(describe_cb, &w, NULL) == ESP_OK ? 0 : -1;      /* runs before it returns: `w` may live here */
}

void purr_rd_extend_redraw(void)
{
    purr_ui_service_run(invalidate, NULL, NULL);
}

lv_obj_t *purr_rd_extend_screen(void)
{
    return s_x.disp != NULL && s_x.custom == NULL ? lv_display_get_screen_active(s_x.disp) : NULL;
}

void purr_rd_extend_set_keys(lv_group_t *group)
{
    if (s_x.keys_in != NULL) {
        lv_indev_set_group(s_x.keys_in, group != NULL ? group : s_x.keys);
    }
}

void purr_rd_extend_key(uint16_t key)
{
    if (s_key_q != NULL) {
        (void)xQueueSend(s_key_q, &key, 0);            /* typed faster than it is read: dropped */
    }
}

int purr_rd_extend_start(int width, int height, purr_rd_push_fn push)
{
    return purr_rd_extend_start_with(width, height, push, NULL);
}

int purr_rd_extend_start_with(int width, int height, purr_rd_push_fn push, purr_rd_build_fn custom)
{
    if (s_key_q == NULL) {
        s_key_q = xQueueCreate(32, sizeof(uint16_t));
    } else {
        xQueueReset(s_key_q);
    }
    memset(&s_x, 0, sizeof(s_x));
    s_touch.down = 0;
    s_x.w = width;
    s_x.h = height;
    s_x.push = push;
    s_x.custom = custom;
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
