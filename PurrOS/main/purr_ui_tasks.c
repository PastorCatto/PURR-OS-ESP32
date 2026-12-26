/*
 * purr_ui_tasks.c - the task manager: every running app in a list, with what it holds and an End button (plan7.md, "Multitasking").
 *
 * Opened by the Tasks tile in the control center. A row shows the app's name, whether it is in front, paused or a background service, and the main
 * memory it holds; End closes it (the runtime saves its state first). Tapping a row brings that app to the front. The top shows how much fast (internal)
 * RAM and main memory are free: the internal RAM is what limits how many apps can run (plan6.md), so it is the number to watch. Home steps the app in
 * front back to the start screen without closing it. The list redraws when the set of apps changes and the numbers refresh every two seconds. UI task only.
 */
#include <stdio.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "lvgl.h"

#include "purr_catrt.h"
#include "purr_runtime.h"
#include "purr_systasks.h"
#include "purr_ui_appscreen.h"
#include "purr_ui_core.h"
#include "purr_ui_icons.h"
#include "purr_ui_metrics.h"
#include "purr_ui_theme.h"
#include "purr_ui_move.h"

#define ROW_H PURR_PX(40)
#define ROW_GAP PURR_PX(5)
#define MAX_TASKS 12
#define MAX_SYS 14

static lv_obj_t *s_view, *s_list, *s_empty, *s_title, *s_home, *s_summary;
static lv_timer_t *s_tick;
static lv_obj_t *s_info, *s_info_label;                              /* Recents' Details button */
static int s_details;                                               /* 1 = the memory numbers and the system services are shown */
static uint32_t s_sig;                                              /* what the list was last built from */

static void rebuild(void);

static void y_cb(void *obj, int32_t v)
{
    lv_obj_set_y((lv_obj_t *)obj, v);
}

lv_obj_t *w10m_tasks_root(void)
{
    return w10m_tasks_is_open() ? s_view : NULL;
}

int w10m_tasks_is_open(void)
{
    return s_view != NULL && !lv_obj_has_flag(s_view, LV_OBJ_FLAG_HIDDEN);
}

void w10m_tasks_close(void)
{
    purr_ui_move_menu_close();
    if (s_view != NULL) {
        lv_obj_add_flag(s_view, LV_OBJ_FLAG_HIDDEN);
    }
    if (s_tick != NULL) {
        lv_timer_pause(s_tick);
    }
}

/* A daemon that serves views (Messages) is a service with a screen: the shell paints it, so it belongs in Recents and a tap brings it back. */
static int has_screen(const purr_catrt_task_t *t) { return !t->service || purr_catrt_serves_views(t->name); }

static void row_clicked(lv_event_t *e)
{
    int slot = (int)(intptr_t)lv_event_get_user_data(e);
    purr_catrt_slot_info_t si;
    purr_catrt_focus_slot(slot);
    w10m_tasks_close();
    if (purr_catrt_slot_info(slot, &si) == 0 && purr_catrt_serves_views(si.name)) {
        purr_appscreen_open(si.name);                               /* a view-serving app has no window: its screens are painted by the shell */
    }
}

/* A long press on an app: show it on the second screen (or bring it back), its info, close. */
static void row_held(lv_event_t *e)
{
    int slot = (int)(intptr_t)lv_event_get_user_data(e);
    purr_catrt_slot_info_t si;
    lv_indev_wait_release(lv_indev_active());                       /* the release does not also open the app */
    if (s_view != NULL && purr_catrt_slot_info(slot, &si) == 0) {
        purr_ui_move_menu(s_view, si.name, si.kind == PURR_APP_KIND_GAME);
    }
}

static void refresh_cb(lv_timer_t *t)
{
    (void)t;
    if (w10m_tasks_is_open()) {
        rebuild();
    }
}

static void end_clicked(lv_event_t *e)
{
    purr_catrt_close_slot((int)(intptr_t)lv_event_get_user_data(e));
    lv_timer_t *t = lv_timer_create(refresh_cb, 500, NULL);         /* the app is gone a moment later: draw the list again */
    lv_timer_set_repeat_count(t, 1);
}

static void home_clicked(lv_event_t *e)
{
    (void)e;
    purr_catrt_home();                                              /* the app in front steps back; it is not closed */
    w10m_tasks_close();
}

static void info_clicked(lv_event_t *e)
{
    (void)e;
    s_details = !s_details;                                         /* the numbers behind the cards: shown on request */
    s_sig = 0;
    rebuild();
}

static void background_clicked(lv_event_t *e)
{
    if (lv_event_get_target(e) == s_view) {
        w10m_tasks_close();
    }
}

static void fmt_bytes(char *out, size_t cap, uint32_t bytes)
{
    if (bytes >= 1024u * 1024u) {
        snprintf(out, cap, "%u.%u MB", (unsigned)(bytes >> 20), (unsigned)(((bytes & 0xFFFFFu) * 10u) >> 20));
    } else {
        snprintf(out, cap, "%u KB", (unsigned)((bytes + 512u) >> 10));
    }
}

/* The 4.4-style Recents card (UI/holo-444-preview.html): the app's icon and name above a card with a coloured top strip (blue for the app in front), the icon large in
 * the body (there is no snapshot of a window to show) and what it holds at the bottom. A tap brings the app forward; the cross in the strip's corner ends it (4.4 swipes). */
static lv_obj_t *s_hsum;                                            /* the memory summary inside the Recents list */

static lv_obj_t *put_icon(lv_obj_t *parent, const char *app, int px, lv_align_t al, int x, int y)
{
    const lv_image_dsc_t *d = purr_ui_app_icon(app);
    lv_obj_t *im = NULL;
    if (d != NULL) {
        im = lv_image_create(parent);
        lv_image_set_src(im, d);
        if (d->header.w > 0) {
            lv_image_set_scale(im, (uint32_t)(256 * px / d->header.w));
        }
        lv_obj_remove_flag(im, LV_OBJ_FLAG_CLICKABLE);
        if (al == LV_ALIGN_TOP_LEFT) {
            lv_image_set_pivot(im, 0, 0);                           /* the scale grows from the corner the picture is placed by */
        }
        lv_obj_align(im, al, x, y);
    }
    return im;
}

static lv_obj_t *card_text(lv_obj_t *parent, const char *txt, int sp, uint32_t color, int w)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_label_set_text(l, txt);
    lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
    lv_obj_set_width(l, w);
    lv_obj_set_style_text_font(l, purr_ui_font(sp), 0);
    lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
    return l;
}

static void make_card(const purr_catrt_task_t *t, lv_obj_t *strip, int cw, int ch)
{
    int head = purr_ui_dp(28);
    lv_obj_t *col = lv_obj_create(strip);
    lv_obj_remove_style_all(col);
    lv_obj_set_size(col, cw, ch + head);
    lv_obj_clear_flag(col, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_clear_flag(col, LV_OBJ_FLAG_CLICKABLE);
    put_icon(col, t->name, purr_ui_dp(24), LV_ALIGN_TOP_LEFT, 0, 0);   /* the picture and the name above the card */
    char name[32];
    snprintf(name, sizeof(name), "%s", t->name);
    if (name[0] >= 'a' && name[0] <= 'z') {
        name[0] = (char)(name[0] - 32);
    }
    lv_obj_align(card_text(col, name, 12, 0xFFFFFF, cw - purr_ui_dp(28)), LV_ALIGN_TOP_LEFT, purr_ui_dp(28), purr_ui_dp(6));

    lv_obj_t *c = lv_obj_create(col);
    lv_obj_remove_style_all(c);
    lv_obj_set_size(c, cw, ch);
    lv_obj_align(c, LV_ALIGN_TOP_LEFT, 0, head);
    lv_obj_set_style_bg_color(c, lv_color_hex(0x222222), 0);
    lv_obj_set_style_bg_opa(c, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(c, purr_theme_accent_color(), LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(c, LV_OPA_40, LV_STATE_PRESSED);
    lv_obj_set_style_border_width(c, PURR_PX(1), 0);
    lv_obj_set_style_border_color(c, lv_color_hex(0x555555), 0);
    lv_obj_clear_flag(c, LV_OBJ_FLAG_SCROLLABLE);
    if (has_screen(t)) {
        lv_obj_add_flag(c, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(c, row_clicked, LV_EVENT_CLICKED, (void *)(intptr_t)t->slot);
        lv_obj_add_event_cb(c, row_held, LV_EVENT_LONG_PRESSED, (void *)(intptr_t)t->slot);
    }
    lv_obj_t *bar = lv_obj_create(c);
    lv_obj_remove_style_all(bar);
    lv_obj_set_size(bar, cw - PURR_PX(2), purr_ui_dp(12));
    lv_obj_set_style_bg_color(bar, t->foreground ? purr_theme_accent_color() : lv_color_hex(0x555555), 0);
    lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, 0);
    lv_obj_align(bar, LV_ALIGN_TOP_LEFT, 0, 0);
    lv_obj_remove_flag(bar, LV_OBJ_FLAG_CLICKABLE);
    put_icon(c, t->name, purr_ui_dp(36), LV_ALIGN_CENTER, 0, 0);
    char mem[16], detail[40];
    fmt_bytes(mem, sizeof(mem), t->memory);
    snprintf(detail, sizeof(detail), "%s%s", mem, t->frozen ? "  paused" : (t->service ? "  service" : ""));
    lv_obj_align(card_text(c, detail, 10, 0xBEBEBE, cw - 4), LV_ALIGN_BOTTOM_MID, 0, -purr_ui_dp(3));
    lv_obj_t *end = lv_obj_create(c);                               /* the dismiss cross: a wide tap area in the corner */
    lv_obj_remove_style_all(end);
    lv_obj_set_size(end, purr_ui_dp(32), purr_ui_dp(28));
    lv_obj_add_flag(end, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_align(end, LV_ALIGN_TOP_RIGHT, 0, 0);
    lv_obj_add_event_cb(end, end_clicked, LV_EVENT_CLICKED, (void *)(intptr_t)t->slot);
    lv_obj_t *x = lv_label_create(end);
    lv_label_set_text(x, "x");                                      /* the Roboto subset has no cross symbol */
    lv_obj_set_style_text_font(x, purr_ui_font(14), 0);
    lv_obj_set_style_text_color(x, lv_color_white(), 0);
    lv_obj_align(x, LV_ALIGN_TOP_RIGHT, -purr_ui_dp(4), purr_ui_dp(1));
}

static void make_row(const purr_catrt_task_t *t, int w)
{
    lv_obj_t *row = lv_obj_create(s_list);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, w, ROW_H);
    purr_theme_apply(row, PURR_TH_SURFACE);
    lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);
    if (!t->service) {                                              /* a service has no screen to bring forward */
        lv_obj_add_flag(row, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(row, row_clicked, LV_EVENT_CLICKED, (void *)(intptr_t)t->slot);
        lv_obj_add_event_cb(row, row_held, LV_EVENT_LONG_PRESSED, (void *)(intptr_t)t->slot);
    }
    if (t->foreground) {
        lv_obj_set_style_outline_width(row, PURR_PX(2), 0);
        lv_obj_set_style_outline_color(row, purr_theme_accent_color(), 0);
    }

    char name[32];
    snprintf(name, sizeof(name), "%s", t->name);
    if (name[0] >= 'a' && name[0] <= 'z') {
        name[0] = (char)(name[0] - 32);
    }
    lv_obj_t *label = lv_label_create(row);
    lv_label_set_text(label, name);
    lv_label_set_long_mode(label, LV_LABEL_LONG_DOT);
    lv_obj_set_width(label, w - PURR_PX(84));
    lv_obj_set_style_text_font(label, PURR_FONT(14), 0);
    purr_theme_apply(label, PURR_TH_TEXT);
    lv_obj_align(label, LV_ALIGN_TOP_LEFT, PURR_PX(8), PURR_PX(3));

    char mem[16], detail[64];
    fmt_bytes(mem, sizeof(mem), t->memory);
    const char *state = t->foreground ? "In front" : t->service ? "Service" : t->frozen ? "Paused" : "In the background";
    snprintf(detail, sizeof(detail), "%s  -  %s", state, mem);
    lv_obj_t *sub = lv_label_create(row);
    lv_label_set_text(sub, detail);
    lv_label_set_long_mode(sub, LV_LABEL_LONG_DOT);
    lv_obj_set_width(sub, w - PURR_PX(84));
    lv_obj_set_style_text_font(sub, PURR_FONT(12), 0);
    purr_theme_apply(sub, PURR_TH_DIM);
    lv_obj_align(sub, LV_ALIGN_BOTTOM_LEFT, PURR_PX(8), PURR_PX(-4));

    lv_obj_t *end = lv_obj_create(row);                             /* End: a wide tap area, the whole right edge of the row */
    lv_obj_remove_style_all(end);
    lv_obj_set_size(end, PURR_PX(64), ROW_H - PURR_PX(10));
    purr_theme_apply(end, PURR_TH_BUTTON);
    lv_obj_clear_flag(end, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(end, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_align(end, LV_ALIGN_RIGHT_MID, PURR_PX(-5), 0);
    lv_obj_add_event_cb(end, end_clicked, LV_EVENT_CLICKED, (void *)(intptr_t)t->slot);
    lv_obj_t *end_label = lv_label_create(end);
    lv_label_set_text(end_label, "End");
    lv_obj_set_style_text_font(end_label, PURR_FONT(14), 0);
    lv_obj_set_style_text_color(end_label, purr_theme_button_text_color(), 0);
    lv_obj_center(end_label);
}

static void make_header(const char *text, int w)
{
    lv_obj_t *l = lv_label_create(s_list);
    lv_label_set_text(l, text);
    lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
    lv_obj_set_width(l, w);
    lv_obj_set_style_text_font(l, PURR_FONT(12), 0);
    purr_theme_apply(l, PURR_TH_ACCENT_TEXT);
}

/* A system task: nothing to bring forward and no End (stopping the Wi-Fi or the display from here would only break the device); it is here to be seen. */
static void make_sys_row(const purr_systask_t *t, int w)
{
    lv_obj_t *row = lv_obj_create(s_list);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, w, ROW_H);
    purr_theme_apply(row, PURR_TH_SURFACE);
    lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *label = lv_label_create(row);
    lv_label_set_text(label, t->name);
    lv_label_set_long_mode(label, LV_LABEL_LONG_DOT);
    lv_obj_set_width(label, w - PURR_PX(16));
    lv_obj_set_style_text_font(label, PURR_FONT(14), 0);
    purr_theme_apply(label, PURR_TH_TEXT);
    lv_obj_align(label, LV_ALIGN_TOP_LEFT, PURR_PX(8), PURR_PX(3));

    char stack[16], spare[16], detail[72];
    fmt_bytes(stack, sizeof(stack), t->stack);
    fmt_bytes(spare, sizeof(spare), t->spare);
    snprintf(detail, sizeof(detail), "%s%s  -  %s spare  -  %s", t->stack ? stack : "static stack", t->stack && t->internal ? " fast" : "", spare,
             t->blocked ? "waiting" : "running");
    lv_obj_t *sub = lv_label_create(row);
    lv_label_set_text(sub, detail);
    lv_label_set_long_mode(sub, LV_LABEL_LONG_DOT);
    lv_obj_set_width(sub, w - PURR_PX(16));
    lv_obj_set_style_text_font(sub, PURR_FONT(12), 0);
    purr_theme_apply(sub, PURR_TH_DIM);
    lv_obj_align(sub, LV_ALIGN_BOTTOM_LEFT, PURR_PX(8), PURR_PX(-4));
}

/* The 4.4-style shell has one page, Recents: the cards of the apps on top, then what the device holds in memory and the system services (the task manager, merged in, owner
 * 2026-12-19). The other shells keep the Task Manager list. */
static int switcher(void) { return purr_theme_holo(); }

static void layout(void)
{
    int w = w10m_disp_w() - W10M_NAV_W, h = w10m_disp_h();
    int vh = h - W10M_STATUS_H - W10M_NAV_H;
    lv_obj_set_size(s_view, w, vh);
    lv_obj_set_pos(s_view, 0, W10M_STATUS_H);
    lv_obj_align(s_title, LV_ALIGN_TOP_LEFT, PURR_PX(10), PURR_PX(6));
    lv_obj_align(s_home, LV_ALIGN_TOP_RIGHT, PURR_PX(-10), PURR_PX(4));
    lv_obj_set_width(s_summary, w - PURR_PX(20));
    lv_obj_set_height(s_summary, PURR_PX(44));
    lv_obj_align(s_summary, LV_ALIGN_TOP_LEFT, PURR_PX(10), PURR_PX(34));
    if (switcher()) {
        lv_label_set_text(s_title, "Recents");
        lv_obj_add_flag(s_home, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_summary, LV_OBJ_FLAG_HIDDEN);
        lv_obj_remove_flag(s_info, LV_OBJ_FLAG_HIDDEN);
        lv_obj_align(s_info, LV_ALIGN_TOP_RIGHT, PURR_PX(-10), PURR_PX(4));
        lv_label_set_text(s_info_label, s_details ? "Hide details" : "Details");
        lv_obj_set_size(s_list, w - PURR_PX(20), vh - PURR_PX(34) - PURR_PX(6));
        lv_obj_align(s_list, LV_ALIGN_TOP_LEFT, PURR_PX(10), PURR_PX(34));
    } else {
        lv_obj_add_flag(s_info, LV_OBJ_FLAG_HIDDEN);
        lv_label_set_text(s_title, "Task Manager");
        lv_label_set_text(s_empty, "No apps running");
        lv_obj_remove_flag(s_home, LV_OBJ_FLAG_HIDDEN);
        lv_obj_remove_flag(s_summary, LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_size(s_list, w - PURR_PX(20), vh - PURR_PX(84) - PURR_PX(6));
        lv_obj_align(s_list, LV_ALIGN_TOP_LEFT, PURR_PX(10), PURR_PX(84));
    }
    lv_obj_align(s_empty, LV_ALIGN_CENTER, 0, PURR_PX(10));
}

static void update_summary(int apps, lv_obj_t *dst)
{
    if (dst == NULL) {
        return;
    }
    static char line[320];                                         /* off the UI task's stack */
    char fast[16], big[16], low[16], main_mem[16], stk[16], spr[16], oth[16];
    uint32_t f, b, l, stacks, spare, total;
    purr_systasks_fast_ram(&f, &b, &l);
    purr_systasks_totals(&stacks, &spare, &total);
    fmt_bytes(stk, sizeof(stk), stacks);
    fmt_bytes(spr, sizeof(spr), spare);
    fmt_bytes(oth, sizeof(oth), total > f + stacks ? total - f - stacks : 0);
    fmt_bytes(fast, sizeof(fast), f);
    fmt_bytes(big, sizeof(big), b);
    fmt_bytes(low, sizeof(low), l);
    fmt_bytes(main_mem, sizeof(main_mem), (uint32_t)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
    snprintf(line, sizeof(line), "%d running  -  %s fast RAM free  -  %s memory free\nBiggest fast block %s  -  lowest fast RAM so far %s\nStacks %s (%s never used)  -  everything else %s", apps,
             fast, main_mem, big, low, stk, spr, oth);
    lv_label_set_text(dst, line);
}

static void rebuild(void)
{
    static purr_catrt_task_t all[PURR_RT_MAX_APPS], t[PURR_RT_MAX_APPS];   /* static: the UI task's stack is the scarce one (about 3 KB spare), and this runs on it only */
    int n = purr_catrt_tasks(all, PURR_RT_MAX_APPS);
    int k = 0;                                                      /* in front first, then the rest, services last */
    for (int pass = 0; pass < 3; pass++) {
        for (int i = 0; i < n && k < MAX_TASKS; i++) {
            int rank = all[i].foreground ? 0 : all[i].service ? 2 : 1;
            if (rank == pass) {
                t[k++] = all[i];
            }
        }
    }
    int apps = k;
    static purr_systask_t sys[MAX_SYS];
    int ns = purr_systasks(sys, MAX_SYS);

    uint32_t sig = 2166136261u;                                     /* the list only redraws when it would look different, so a scroll is not reset */
    for (int i = 0; i < k; i++) {
        sig = (sig ^ (uint32_t)t[i].id) * 16777619u;
        sig = (sig ^ (uint32_t)(t[i].foreground | (t[i].frozen << 1) | (t[i].service << 2))) * 16777619u;
        sig = (sig ^ (t[i].memory >> 10)) * 16777619u;
    }
    for (int i = 0; i < ns; i++) {
        for (const char *c = sys[i].name; *c; c++) {
            sig = (sig ^ (uint32_t)(uint8_t)*c) * 16777619u;
        }
        sig = (sig ^ (sys[i].stack >> 8)) * 16777619u;
    }
    if (switcher()) {                                               /* Recents: the apps only (a service has no screen to come back to) */
        int m = 0;
        for (int i = 0; i < k; i++) {
            if (has_screen(&t[i])) {
                t[m++] = t[i];
            }
        }
        k = m;
    }
    uint32_t rows = switcher() ? 1u + (s_details ? 1u + (ns > 0 ? (uint32_t)ns + 1u : 0u) : 0u)   /* Recents: the card strip; with Details the summary and the services */
                               : (uint32_t)k + (k == 0 && ns > 0 ? 1u : 0u) + (ns > 0 ? (uint32_t)ns + 1u : 0u);
    if (sig == s_sig && lv_obj_get_child_count(s_list) == rows) {
        update_summary(apps, switcher() ? s_hsum : s_summary);                       /* the numbers move, the list does not */
        layout();
        return;
    }
    s_sig = sig;
    int32_t keep_y = lv_obj_get_scroll_y(s_list);                   /* the list is drawn again from scratch: put it back where the person had scrolled it */
    s_hsum = NULL;
    lv_obj_clean(s_list);
    int w = w10m_disp_w() - W10M_NAV_W - PURR_PX(20);
    if (switcher()) {
        int ch = purr_ui_dp(86);
        lv_obj_t *strip = lv_obj_create(s_list);                    /* the cards side by side, scrolling sideways */
        lv_obj_remove_style_all(strip);
        lv_obj_set_size(strip, w, ch + purr_ui_dp(34));
        lv_obj_set_flex_flow(strip, LV_FLEX_FLOW_ROW);
        lv_obj_set_style_pad_column(strip, purr_ui_dp(10), 0);
        lv_obj_set_scroll_dir(strip, LV_DIR_HOR);
        lv_obj_set_scrollbar_mode(strip, LV_SCROLLBAR_MODE_OFF);
        lv_obj_remove_flag(strip, LV_OBJ_FLAG_CLICKABLE);
        for (int i = 0; i < k; i++) {
            make_card(&t[i], strip, purr_ui_dp(100), ch);
        }
        if (k == 0) {
            lv_obj_t *none = card_text(strip, "No recent apps", 16, 0xBEBEBE, w);
            lv_obj_align(none, LV_ALIGN_TOP_LEFT, 0, purr_ui_dp(30));
        }
        if (s_details) {
        s_hsum = lv_label_create(s_list);                           /* what the device holds: the task manager, merged into Recents */
        lv_label_set_long_mode(s_hsum, LV_LABEL_LONG_WRAP);
        lv_obj_set_width(s_hsum, w);
        lv_obj_set_style_text_font(s_hsum, purr_ui_font(12), 0);
        lv_obj_set_style_text_color(s_hsum, lv_color_hex(0xBEBEBE), 0);
        update_summary(apps, s_hsum);
        }
    }
    for (int i = 0; !switcher() && i < k; i++) {
        make_row(&t[i], w + 0);
    }
    if (ns > 0 && (!switcher() || s_details)) {
        if (k == 0 && !switcher()) {
            make_header("No apps running", w);
        }
        make_header("System services  -  what each holds in RAM", w);
        for (int i = 0; i < ns; i++) {
            make_sys_row(&sys[i], w);
        }
    }
    if (k == 0 && ns == 0 && !switcher()) {
        lv_obj_remove_flag(s_empty, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(s_empty, LV_OBJ_FLAG_HIDDEN);
    }
    if (!switcher()) {
        update_summary(apps, s_summary);
    }
    layout();
    lv_obj_update_layout(s_list);
    lv_obj_scroll_to_y(s_list, keep_y, LV_ANIM_OFF);
}

static void build(void)
{
    s_view = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(s_view);
    purr_theme_apply(s_view, PURR_TH_SHEET);
    lv_obj_clear_flag(s_view, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(s_view, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(s_view, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_event_cb(s_view, background_clicked, LV_EVENT_CLICKED, NULL);
    lv_obj_move_to_index(s_view, 0);                                /* above the app windows, beneath the status strip, the control center and the lock screen */

    s_title = lv_label_create(s_view);
    lv_label_set_text(s_title, "Task Manager");
    lv_obj_set_style_text_font(s_title, PURR_FONT(16), 0);
    purr_theme_apply(s_title, PURR_TH_ACCENT_TEXT);

    s_home = lv_obj_create(s_view);                                 /* leave the app in front running and go to the start screen */
    lv_obj_remove_style_all(s_home);
    lv_obj_set_size(s_home, PURR_PX(78), PURR_PX(26));
    purr_theme_apply(s_home, PURR_TH_BUTTON);
    lv_obj_clear_flag(s_home, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(s_home, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_home, home_clicked, LV_EVENT_CLICKED, NULL);
    lv_obj_t *home_label = lv_label_create(s_home);
    lv_label_set_text(home_label, LV_SYMBOL_HOME "  Home");
    lv_obj_set_style_text_font(home_label, PURR_FONT(14), 0);
    lv_obj_set_style_text_color(home_label, purr_theme_button_text_color(), 0);
    lv_obj_center(home_label);

    s_info = lv_obj_create(s_view);                                 /* Recents: Details shows the memory numbers and the system services */
    lv_obj_remove_style_all(s_info);
    lv_obj_set_size(s_info, LV_SIZE_CONTENT, PURR_PX(26));
    lv_obj_set_style_pad_hor(s_info, PURR_PX(10), 0);
    purr_theme_apply(s_info, PURR_TH_BUTTON);
    lv_obj_clear_flag(s_info, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(s_info, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_info, info_clicked, LV_EVENT_CLICKED, NULL);
    s_info_label = lv_label_create(s_info);
    lv_obj_set_style_text_font(s_info_label, PURR_FONT(14), 0);
    lv_obj_set_style_text_color(s_info_label, purr_theme_button_text_color(), 0);
    lv_obj_center(s_info_label);

    s_summary = lv_label_create(s_view);
    lv_label_set_long_mode(s_summary, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_font(s_summary, PURR_FONT(12), 0);
    purr_theme_apply(s_summary, PURR_TH_DIM);

    s_list = lv_obj_create(s_view);
    lv_obj_remove_style_all(s_list);
    lv_obj_set_flex_flow(s_list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(s_list, ROW_GAP, 0);
    lv_obj_set_scroll_dir(s_list, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(s_list, LV_SCROLLBAR_MODE_OFF);
    lv_obj_remove_flag(s_list, LV_OBJ_FLAG_CLICKABLE);              /* a tap on empty space reaches the view behind it and goes back; rows still scroll the list */

    s_empty = lv_label_create(s_view);
    lv_label_set_text(s_empty, "No apps running");
    lv_obj_set_style_text_font(s_empty, PURR_FONT(16), 0);
    purr_theme_apply(s_empty, PURR_TH_DIM);

    s_tick = lv_timer_create(refresh_cb, 2000, NULL);               /* the free-memory numbers move; the list only redraws when it changes */
    lv_timer_pause(s_tick);
}

static void open_page(int full)
{
    s_details = full;                                               /* the shade's Task manager entry opens Recents with the details showing */
    if (w10m_is_locked()) {
        return;                                                     /* nothing behind the lock screen is reachable */
    }
    if (s_view == NULL) {
        build();
    }
    if (w10m_tasks_is_open()) {
        w10m_tasks_close();                                         /* opening it again goes back */
        return;
    }
    s_sig = 0;
    rebuild();
    lv_obj_remove_flag(s_view, LV_OBJ_FLAG_HIDDEN);
    lv_timer_resume(s_tick);
    lv_anim_t a;                                                    /* slides up from the bottom */
    lv_anim_init(&a);
    lv_anim_set_var(&a, s_view);
    lv_anim_set_exec_cb(&a, y_cb);
    lv_anim_set_values(&a, w10m_disp_h(), W10M_STATUS_H);
    lv_anim_set_duration(&a, 160);
    lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
    lv_anim_start(&a);
}

void w10m_tasks_open(void) { open_page(0); }
void w10m_tasks_open_full(void) { open_page(1); }
