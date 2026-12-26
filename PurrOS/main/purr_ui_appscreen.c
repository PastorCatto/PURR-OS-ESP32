/*
 * purr_ui_appscreen.c - the screens of an app that serves views (ABI v3), painted from its description (purr_uidesc.h, plan6.md), for a shell that has no painter of its own.
 *
 * A v3 app such as Messages draws nothing: it answers for its views (rows of records) and actions, and carries a description of its screens (list, detail, chat, compose, with
 * links and a tap that opens a screen or runs an action). The iPod shell paints those in its own rows; this file does the same with the shared toolkit (purr_ui_widgets.h) and the
 * shared sheet metrics, so every other shell gets the app's screens without code of its own. It knows no shell: the shell calls purr_appscreen_open() when such an app is opened,
 * purr_appscreen_back() from its Back key and purr_appscreen_layout() after a relayout.
 *
 * Not painted yet (plan1.md D20): form screens, pictures named by a record, and apps of another device (Server Tools). A form screen says so instead of staying blank.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lvgl.h"

#include "purr_appmgr.h"
#include "purr_catcalls.h"
#include "purr_catrt.h"
#include "purr_lvgl.h"
#include "purr_ui_appscreen.h"
#include "purr_ui_core.h"
#include "purr_ui_icons.h"
#include "purr_ui_metrics.h"
#include "purr_ui_service.h"
#include "purr_ui_theme.h"
#include "purr_ui_widgets.h"
#include "purr_uidesc.h"

#define TAG "appscreen"
#define HEAD_H PURR_PX(30)
#define AP_MAX 16
#define AP_REC 200
#define AP_DEPTH 8
#define AP_PROFILE "android"                     /* the description profile of this shell family; an app without it gives its "default" */
#define AP_ARGS 320                              /* "name=value&..." for an action: the screen's own arguments and a whole message */
#define AP_NETS 6
#define SELECTED_BG 0x1E3A48                     /* the chosen row of a list that sends (Holo); other looks tint with their accent */

static lv_obj_t *s_sheet, *s_head, *s_title, *s_body, *s_ta;
static void (*s_moved_gone)(const char *app);    /* the mover's: a recovery build has no mover */
static void (*s_moved_back)(void);
static int s_moved;                 /* the sheet is on another display (purr_ui_move.c): the device's Back and Home leave it alone */
static lv_group_t *s_group;
static lv_timer_t *s_poll;
static int s_open;
static char s_app[PURR_APP_NAME_LEN];
static char s_screen[24], s_args[96];
static char s_stk_screen[AP_DEPTH][24], s_stk_args[AP_DEPTH][96];
static int s_depth;
static char s_rec[AP_MAX][AP_REC];
static int s_n, s_gen;
static volatile int s_dirty;                       /* the app said a view changed: the screen asks again at the next tick */
static volatile int s_busy;
static char s_link[8][100];

/* The bar of a screen that sends (send= on a chat or a list): the text box pinned under the list, with a pill over it naming the network the message will travel on. */
typedef struct {
    char key[16], name[24], state[10];          /* state: "online", "offline" or "missing" (not installed) */
    int max;                                     /* bytes in one message, 0 = not said */
} net_t;
static lv_obj_t *s_bar, *s_pill, *s_dot, *s_net_name, *s_pick;
static net_t s_nets[AP_NETS];
static int s_nnets;
static char s_net[16];                           /* the network of this chat, or of the row chosen */
static char s_sel[AP_ARGS];                      /* the chosen row of a list, by what sending to it would say: a repaint keeps who was chosen, not the place */
static int s_chosen;                             /* the first paint chooses a row; after that only the user does */
static lv_obj_t *s_row[AP_MAX];
static int s_shown;                              /* counts screens: an action that ends late must not touch the next one */

/* ---------------------------------------------------------------- fields of a record */

static int line_get(const char *text, char sep, const char *name, char *out, size_t cap)
{
    size_t nl = strlen(name);
    for (const char *p = text; *p;) {
        if (strncmp(p, name, nl) == 0 && p[nl] == '=') {
            size_t k = strcspn(p + nl + 1, sep == '\n' ? "\n" : "&");
            snprintf(out, cap, "%.*s", (int)(k < cap - 1 ? k : cap - 1), p + nl + 1);
            return 0;
        }
        const char *nx = strchr(p, sep);
        if (nx == NULL) {
            break;
        }
        p = nx + 1;
    }
    return -1;
}

typedef struct {
    const char *rec;
} ctx_t;

static int field(void *ctx, const char *name, char *out, size_t cap)
{
    const ctx_t *c = ctx;
    if (c->rec != NULL && line_get(c->rec, '\n', name, out, cap) == 0) {
        return 0;
    }
    return line_get(s_args, '&', name, out, cap);   /* then what the screen was opened with: {thread} in a title */
}

/* A value going into "name=value&name=value" must not be able to add one: what a row says can come over the air (a mesh node names itself). Only "&"
 * starts an argument (a value may hold "=", as line_get reads it). */
static int field_arg(void *ctx, const char *name, char *out, size_t cap)
{
    int rc = field(ctx, name, out, cap);
    if (rc == 0) {
        for (char *p = out; *p; p++) {
            if (*p == '&') {
                *p = ' ';
            }
        }
    }
    return rc;
}

/* The target of a tap or a link. One that is a single whole field ("{go}") was put together by the app itself and is taken as it is; in any other, each
 * field is one value inside the target and is cleaned as above. */
static void expand_target(const char *tpl, const ctx_t *c, char *out, size_t cap)
{
    size_t n = strlen(tpl);
    int whole = n > 1 && tpl[0] == '{' && strchr(tpl, '}') == tpl + n - 1;
    purr_uid_expand(tpl, whole ? field : field_arg, (void *)c, out, cap);
}

static int has_bar(const purr_uid_screen_t *s)
{
    return s->send != NULL && (s->kind == PURR_UID_CHAT || s->kind == PURR_UID_LIST);
}

static int screen_of(purr_uid_t *d, purr_uid_screen_t *s)
{
    uint32_t len = 0;
    const uint8_t *blob = purr_catrt_ui_desc(s_app, AP_PROFILE, &len);
    int o = blob != NULL ? (int)purr_uid_open(d, blob, len) : -99;
    int f = o == PURR_UID_OK ? (int)purr_uid_find(d, s_screen, s) : -99;
    if (f < 0) {
        ESP_LOGW(TAG, "screen '%s' of %s: description %p len %u open %d find %d", s_screen, s_app, (const void *)blob, (unsigned)len, o, f);
    }
    return f >= 0 ? 0 : -1;
}

/* ---------------------------------------------------------------- the sheet */

static void head_clicked(lv_event_t *e)
{
    (void)e;
    purr_appscreen_back();
}

void purr_appscreen_layout(void)
{
    if (s_sheet == NULL) {
        return;
    }
    int dw = w10m_disp_w(), dh = w10m_disp_h(), cw = dw - W10M_NAV_W, vh = dh - W10M_STATUS_H - W10M_NAV_H, top = W10M_STATUS_H;
    if (s_moved) {                                  /* the whole of the other display */
        lv_display_t *d = lv_obj_get_display(s_sheet);
        cw = lv_display_get_horizontal_resolution(d);
        vh = lv_display_get_vertical_resolution(d);
        top = 0;
    }
    lv_obj_set_size(s_sheet, cw, vh);
    lv_obj_set_pos(s_sheet, 0, top);
    lv_obj_set_size(s_head, cw, HEAD_H);
    int bh = 0;
    if (!lv_obj_has_flag(s_bar, LV_OBJ_FLAG_HIDDEN)) {
        lv_obj_set_width(s_bar, cw);
        lv_obj_update_layout(s_bar);
        bh = lv_obj_get_height(s_bar);
        lv_obj_align(s_bar, LV_ALIGN_BOTTOM_LEFT, 0, 0);
    }
    lv_obj_set_size(s_body, cw, vh - HEAD_H - bh);
    lv_obj_align(s_body, LV_ALIGN_TOP_LEFT, 0, HEAD_H);
}

static void build_sheet(void)
{
    s_sheet = lv_obj_create(lv_screen_active());
    lv_obj_remove_style_all(s_sheet);
    purr_theme_apply(s_sheet, PURR_TH_SHEET);
    lv_obj_clear_flag(s_sheet, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(s_sheet, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(s_sheet, LV_OBJ_FLAG_HIDDEN);

    s_head = lv_obj_create(s_sheet);
    lv_obj_remove_style_all(s_head);
    lv_obj_clear_flag(s_head, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(s_head, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_head, head_clicked, LV_EVENT_CLICKED, NULL);
    lv_obj_t *arrow = lv_label_create(s_head);
    lv_label_set_text(arrow, LV_SYMBOL_LEFT);
    purr_theme_apply(arrow, PURR_TH_TEXT);
    lv_obj_align(arrow, LV_ALIGN_LEFT_MID, PURR_PX(8), 0);
    s_title = lv_label_create(s_head);
    lv_label_set_text(s_title, "");
    lv_obj_set_style_text_font(s_title, PURR_FONT(16), 0);
    purr_theme_apply(s_title, PURR_TH_TEXT);
    lv_obj_align(s_title, LV_ALIGN_LEFT_MID, PURR_PX(34), 0);
    purr_theme_title_bar(s_head, arrow, s_title);

    s_body = lv_obj_create(s_sheet);
    lv_obj_remove_style_all(s_body);
    lv_obj_set_flex_flow(s_body, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(s_body, PURR_PX(4), 0);
    lv_obj_set_style_pad_hor(s_body, PURR_PX(10), 0);
    lv_obj_set_scrollbar_mode(s_body, LV_SCROLLBAR_MODE_OFF);
    lv_obj_set_scroll_dir(s_body, LV_DIR_VER);

    s_bar = lv_obj_create(s_sheet);
    lv_obj_remove_style_all(s_bar);
    lv_obj_clear_flag(s_bar, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_height(s_bar, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(s_bar, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_hor(s_bar, PURR_PX(8), 0);
    lv_obj_set_style_pad_bottom(s_bar, PURR_PX(3), 0);
    lv_obj_add_flag(s_bar, LV_OBJ_FLAG_HIDDEN);
    s_group = lv_group_create();
    purr_appscreen_layout();
}

int purr_appscreen_is_open(void) { return s_open && !s_moved; }

const char *purr_appscreen_app(void) { return s_open && !s_moved ? s_app : NULL; }

/* ---------------------------------------------------------------- actions (the app answers on its own task and may take a moment) */

typedef struct {
    char action[24];
    char args[AP_ARGS];
    int back_after;
    int rc, shown;
    char typed[PURR_MSGCC_TEXT];        /* what was in the box: put back if sending failed */
    char out[48];
} act_t;

static void *act_done(void *arg)
{
    act_t *a = arg;
    w10m_banner(a->out[0] ? a->out : "done", 0);
    s_busy = 0;
    if (a->rc != 0 && a->typed[0] != '\0' && a->shown == s_shown && s_ta != NULL && lv_textarea_get_text(s_ta)[0] == '\0') {
        lv_textarea_set_text(s_ta, a->typed);
    }
    if (a->back_after && a->rc == 0 && a->shown == s_shown) {
        purr_appscreen_back();
    }
    free(a);
    return NULL;
}

static void act_task(void *arg)
{
    act_t *a = arg;
    char out[48] = "";
    int rc = purr_catrt_view_action(s_app, a->action, a->args, out, sizeof(out));
    ESP_LOGI(TAG, "action %s -> %d '%s'", a->action, rc, out);
    a->rc = rc;
    snprintf(a->out, sizeof(a->out), "%s", out[0] ? out : (rc == 0 ? "done" : "the app did not do it"));
    purr_ui_service_run(act_done, a, NULL);
    vTaskDelete(NULL);
}

static int run_typed(const char *action, const char *args, int back_after, const char *typed)
{
    if (s_busy) {
        return 0;
    }
    act_t *a = calloc(1, sizeof(*a));
    if (a == NULL) {
        return 0;
    }
    snprintf(a->action, sizeof(a->action), "%s", action);
    snprintf(a->args, sizeof(a->args), "%s", args);
    snprintf(a->typed, sizeof(a->typed), "%s", typed);
    a->back_after = back_after;
    a->shown = s_shown;
    s_busy = 1;
    if (xTaskCreate(act_task, "appscr-act", 4096, a, 4, NULL) != pdPASS) {
        s_busy = 0;
        free(a);
        return 0;
    }
    return 1;
}

static void run_action(const char *action, const char *args, int back_after)
{
    run_typed(action, args, back_after, "");
}

/* ---------------------------------------------------------------- screens */

static void show_screen(void);

static void open_screen(const char *screen, const char *args, int push)
{
    if (push && s_screen[0] != '\0' && s_depth < AP_DEPTH) {
        snprintf(s_stk_screen[s_depth], sizeof(s_stk_screen[0]), "%s", s_screen);
        snprintf(s_stk_args[s_depth], sizeof(s_stk_args[0]), "%s", s_args);
        s_depth++;
    }
    snprintf(s_screen, sizeof(s_screen), "%s", screen);
    snprintf(s_args, sizeof(s_args), "%s", args != NULL ? args : "");
    show_screen();
}

static void follow_tap(const char *tpl, const ctx_t *c)
{
    char tap[160], target[24], args[96];
    expand_target(tpl, c, tap, sizeof(tap));
    int k = purr_uid_tap(tap, target, sizeof(target), args, sizeof(args));
    if (k == PURR_UID_TAP_OPEN) {
        open_screen(target, args, 1);
    } else if (k == PURR_UID_TAP_ACTION) {
        run_action(target, args, 0);
    }
}

static void row_clicked(lv_event_t *e)
{
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    purr_uid_t d;
    purr_uid_screen_t s;
    if (i < 0 || i >= s_n || screen_of(&d, &s) != 0 || s.tap == NULL) {
        return;
    }
    ctx_t c = {s_rec[i]};
    follow_tap(s.tap, &c);
}

/* 1 if one of the screen's links is the field itself ("Open|{open}"): wiring between the screen and the app, not something to show the person. */
static int link_field(const char *links, const char *name, size_t n)
{
    for (const char *p = links; p != NULL && (p = strstr(p, "|{")) != NULL; p += 2) {
        const char *f = p + 2;
        if (strncmp(f, name, n) == 0 && f[n] == '}' && (f[n + 1] == ';' || f[n + 1] == '\0')) {
            return 1;
        }
    }
    return 0;
}

static void link_clicked(lv_event_t *e)
{
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    if (i < 0 || i >= 8) {
        return;
    }
    ctx_t c = {s_n > 0 ? s_rec[0] : NULL};          /* a detail screen's links may use the fields of its one record */
    follow_tap(s_link[i], &c);
}

/* ---------------------------------------------------------------- the bar: network pill, network list and chosen row */

static void send_clicked(lv_event_t *e);

static const net_t *net_find(const char *key)
{
    for (int i = 0; i < s_nnets; i++) {
        if (strcmp(s_nets[i].key, key) == 0) {
            return &s_nets[i];
        }
    }
    return NULL;
}

/* What sending to row i would say: the part of the screen's tap after its "?", filled in from the row. */
static int row_target(const purr_uid_screen_t *s, int i, char *out, size_t cap)
{
    out[0] = '\0';
    if (s->tap == NULL || i < 0 || i >= s_n) {
        return 0;
    }
    ctx_t c = {s_rec[i]};
    char tap[AP_ARGS];
    expand_target(s->tap, &c, tap, sizeof(tap));
    const char *q = strchr(tap, '?');
    if (q != NULL) {
        snprintf(out, cap, "%s", q + 1);
    }
    return out[0] != '\0';
}

static int sel_row(const purr_uid_screen_t *s)
{
    char t[AP_ARGS];
    for (int i = 0; i < s_n; i++) {
        if (row_target(s, i, t, sizeof(t)) && strcmp(t, s_sel) == 0) {
            return i;
        }
    }
    return -1;
}

static lv_obj_t *dot(lv_obj_t *parent, uint32_t rgb)
{
    lv_obj_t *d = lv_obj_create(parent);
    lv_obj_remove_style_all(d);
    lv_obj_clear_flag(d, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_size(d, PURR_PX(8), PURR_PX(8));
    lv_obj_set_style_radius(d, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(d, lv_color_hex(rgb), 0);
    lv_obj_set_style_bg_opa(d, LV_OPA_COVER, 0);
    return d;
}

static lv_obj_t *small(lv_obj_t *parent, const char *text, uint32_t rgb)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_label_set_text(l, text);
    lv_obj_set_style_text_font(l, PURR_FONT(12), 0);
    lv_obj_set_style_text_color(l, lv_color_hex(rgb), 0);
    return l;
}

static lv_obj_t *box(lv_obj_t *parent)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_clear_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    return o;
}

static void pill_paint(void)
{
    if (s_pill == NULL) {
        return;
    }
    const net_t *n = net_find(s_net);
    uint32_t rgb = purr_theme_link_color(s_net);
    lv_obj_set_style_opa(s_pill, s_net[0] != '\0' ? LV_OPA_COVER : LV_OPA_TRANSP, 0);    /* kept in place while unknown, so nothing jumps */
    lv_obj_set_style_border_color(s_pill, lv_color_hex(rgb), 0);
    lv_obj_set_style_bg_color(s_dot, lv_color_hex(rgb), 0);
    lv_label_set_text(s_net_name, n != NULL && n->name[0] != '\0' ? n->name : s_net);
    if (s_ta != NULL) {
        lv_textarea_set_max_length(s_ta, n != NULL && n->max > 0 && n->max < PURR_MSGCC_TEXT ? (uint32_t)n->max : PURR_MSGCC_TEXT - 1);
    }
}

static void sel_paint(const purr_uid_screen_t *s)
{
    int at = sel_row(s);
    for (int i = 0; i < s_n && i < AP_MAX; i++) {
        if (s_row[i] != NULL) {
            lv_obj_set_style_bg_opa(s_row[i], i != at ? LV_OPA_TRANSP : purr_theme_holo() ? LV_OPA_COVER : LV_OPA_30, 0);
        }
    }
    if (at >= 0) {
        line_get(s_rec[at], '\n', "svc", s_net, sizeof(s_net));
    }
    pill_paint();
}

static void choose(const purr_uid_screen_t *s, int i)
{
    if (row_target(s, i, s_sel, sizeof(s_sel))) {
        s_chosen = 1;
        sel_paint(s);
        if (s_row[i] != NULL) {
            lv_obj_scroll_to_view(s_row[i], LV_ANIM_OFF);
        }
    }
}

static void bar_row_clicked(lv_event_t *e)
{
    purr_uid_t d;
    purr_uid_screen_t s;
    if (screen_of(&d, &s) == 0) {
        choose(&s, (int)(intptr_t)lv_event_get_user_data(e));
    }
}

/* A row of a list that sends: the network's dot, the name, the network's name at the right; the chosen one is tinted. */
static void bar_row(const purr_uid_screen_t *s, int i)
{
    ctx_t c = {s_rec[i]};
    char title[64], value[40], svc[16] = "";
    purr_uid_expand(s->row_title, field, &c, title, sizeof(title));
    purr_uid_expand(s->row_value, field, &c, value, sizeof(value));
    line_get(s_rec[i], '\n', "svc", svc, sizeof(svc));
    lv_obj_t *r = box(s_body);
    lv_obj_set_size(r, LV_PCT(100), PURR_PX(30));
    lv_obj_add_flag(r, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_color(r, purr_theme_holo() ? lv_color_hex(SELECTED_BG) : purr_theme_accent_color(), 0);
    lv_obj_add_event_cb(r, bar_row_clicked, LV_EVENT_CLICKED, (void *)(intptr_t)i);
    if (svc[0] != '\0') {
        lv_obj_align(dot(r, purr_theme_link_color(svc)), LV_ALIGN_LEFT_MID, PURR_PX(4), 0);
    }
    lv_obj_t *t = lv_label_create(r);
    lv_label_set_text(t, title);
    purr_theme_apply(t, PURR_TH_TEXT);
    lv_obj_set_style_text_font(t, PURR_FONT(12), 0);
    lv_label_set_long_mode(t, LV_LABEL_LONG_DOT);
    lv_obj_set_size(t, value[0] != '\0' ? LV_PCT(62) : LV_PCT(90), lv_font_get_line_height(PURR_FONT(12)));
    lv_obj_align(t, LV_ALIGN_LEFT_MID, PURR_PX(20), 0);
    if (value[0] != '\0') {
        lv_obj_align(small(r, value, 0x9A9A9A), LV_ALIGN_RIGHT_MID, PURR_PX(-4), 0);
    }
    s_row[i] = r;
}

static void pick_close(void)
{
    if (s_pick != NULL) {
        lv_obj_delete_async(s_pick);                /* often called from one of its own rows */
        s_pick = NULL;
    }
}

static void pick_backdrop(lv_event_t *e)
{
    (void)e;
    pick_close();
}

static void pick_row(lv_event_t *e)
{
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    purr_uid_t d;
    purr_uid_screen_t s, p;
    pick_close();
    if (i < 0 || i >= s_nnets || strcmp(s_nets[i].key, s_net) == 0 || screen_of(&d, &s) != 0) {
        return;
    }
    if (s.kind == PURR_UID_LIST) {
        char svc[16];
        for (int k = 0; k < s_n; k++) {
            if (line_get(s_rec[k], '\n', "svc", svc, sizeof(svc)) == 0 && strcmp(svc, s_nets[i].key) == 0) {
                choose(&s, k);
                return;
            }
        }
        w10m_banner("No one to write to there yet", 0);
    } else if (purr_uid_find(&d, "people", &p) >= 0) {   /* a chat stays on its network: writing on another is a new message there */
        char args[24];
        snprintf(args, sizeof(args), "net=%s", s_nets[i].key);
        open_screen("people", args, 1);
    }
}

static void pill_clicked(lv_event_t *e)
{
    (void)e;
    if (s_pick != NULL || s_nnets == 0) {
        pick_close();
        return;
    }
    s_pick = box(s_sheet);                          /* a tap anywhere outside the list closes it */
    lv_obj_set_size(s_pick, LV_PCT(100), LV_PCT(100));
    lv_obj_add_flag(s_pick, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_pick, pick_backdrop, LV_EVENT_CLICKED, NULL);
    lv_obj_t *card = box(s_pick);
    lv_obj_set_size(card, PURR_PX(196), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_radius(card, PURR_PX(6), 0);
    lv_obj_set_style_bg_color(card, lv_color_hex(0x262626), 0);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(card, PURR_PX(1), 0);
    lv_obj_set_style_border_color(card, lv_color_hex(0x555555), 0);
    lv_obj_align(card, LV_ALIGN_BOTTOM_LEFT, PURR_PX(8), -lv_obj_get_height(s_bar));
    for (int i = 0; i < s_nnets; i++) {
        const net_t *n = &s_nets[i];
        int here = strcmp(n->key, s_net) == 0, on = here || strcmp(n->state, "online") == 0;
        const char *what = here ? "sending here" : strcmp(n->state, "missing") == 0 ? "not installed" : on ? "" : "off";
        lv_obj_t *r = box(card);
        lv_obj_set_size(r, LV_PCT(100), PURR_PX(27));
        lv_obj_add_flag(r, LV_OBJ_FLAG_CLICKABLE);   /* an unavailable one swallows the tap */
        if (on) {
            lv_obj_add_event_cb(r, pick_row, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        }
        lv_obj_align(dot(r, purr_theme_link_color(n->key)), LV_ALIGN_LEFT_MID, PURR_PX(9), 0);
        lv_obj_align(small(r, n->name, on ? 0xFFFFFF : 0x808080), LV_ALIGN_LEFT_MID, PURR_PX(24), 0);
        lv_obj_align(small(r, what, 0x808080), LV_ALIGN_RIGHT_MID, PURR_PX(-8), 0);
    }
}

/* Up and down (the trackball) while the text box has the keys: scroll the chat, or move the choice in a list. */
static void bar_key(lv_event_t *e)
{
    uint32_t k = lv_event_get_key(e);
    purr_uid_t d;
    purr_uid_screen_t s;
    if ((k != LV_KEY_UP && k != LV_KEY_DOWN) || screen_of(&d, &s) != 0) {
        return;
    }
    if (s.kind == PURR_UID_CHAT) {
        lv_obj_scroll_by_bounded(s_body, 0, k == LV_KEY_UP ? PURR_PX(40) : PURR_PX(-40), LV_ANIM_OFF);
        return;
    }
    int at = sel_row(&s), to = at < 0 ? 0 : at + (k == LV_KEY_UP ? -1 : 1);
    if (to >= 0 && to < s_n) {
        choose(&s, to);
    }
}

static void bar_build(void)
{
    s_pill = box(s_bar);
    lv_obj_set_size(s_pill, LV_SIZE_CONTENT, PURR_PX(18));
    lv_obj_add_flag(s_pill, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_ext_click_area(s_pill, PURR_PX(6));
    lv_obj_set_flex_flow(s_pill, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(s_pill, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(s_pill, PURR_PX(5), 0);
    lv_obj_set_style_pad_hor(s_pill, PURR_PX(8), 0);
    lv_obj_set_style_radius(s_pill, PURR_PX(7), 0);
    lv_obj_set_style_bg_color(s_pill, lv_color_hex(0x222222), 0);
    lv_obj_set_style_bg_opa(s_pill, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(s_pill, PURR_PX(1), 0);
    lv_obj_add_event_cb(s_pill, pill_clicked, LV_EVENT_CLICKED, NULL);
    s_dot = dot(s_pill, 0x808080);
    s_net_name = small(s_pill, "", 0xFFFFFF);
    small(s_pill, LV_SYMBOL_UP, 0x9A9A9A);

    lv_obj_t *row = box(s_bar);
    lv_obj_set_size(row, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(row, PURR_PX(6), 0);
    s_ta = purr_ui_input(row, s_group, "Message", 0);
    lv_obj_set_width(s_ta, 0);
    lv_obj_set_flex_grow(s_ta, 1);
    lv_obj_add_event_cb(s_ta, send_clicked, LV_EVENT_READY, NULL);
    lv_obj_add_event_cb(s_ta, bar_key, LV_EVENT_KEY, NULL);
    lv_group_focus_obj(s_ta);
    lv_obj_set_width(purr_ui_button(row, "Send", send_clicked, NULL), PURR_PX(64));
}

static void send_clicked(lv_event_t *e)
{
    (void)e;
    purr_uid_t d;
    purr_uid_screen_t s;
    if (s_ta == NULL || screen_of(&d, &s) != 0 || s.send == NULL) {
        return;
    }
    char typed[PURR_MSGCC_TEXT], text[PURR_MSGCC_TEXT], to[AP_ARGS], args[AP_ARGS];
    snprintf(typed, sizeof(typed), "%s", lv_textarea_get_text(s_ta));
    snprintf(text, sizeof(text), "%s", typed);
    for (char *p = text; *p; p++) {
        if (*p == '&' || *p == '=') {
            *p = ' ';                               /* the args are "name=value&name=value": a typed & or = must not change them */
        }
    }
    if (text[0] == '\0') {
        return;
    }
    int bar = has_bar(&s), list = bar && s.kind == PURR_UID_LIST;
    if (list) {
        if (!row_target(&s, sel_row(&s), to, sizeof(to))) {
            w10m_banner("Choose who to write to", 0);
            return;
        }
    } else {
        snprintf(to, sizeof(to), "%s", s_args);
    }
    size_t n = (size_t)snprintf(args, sizeof(args), "%s%stext=", to, to[0] ? "&" : "");
    if (n < sizeof(args)) {
        strlcpy(args + n, text, sizeof(args) - n);
    }
    if (bar) {
        lv_textarea_set_text(s_ta, "");             /* at once, before the send can change the screen; put back if it fails */
    }
    if (!run_typed(s.send, args, !bar || list, bar ? typed : "") && bar) {
        lv_textarea_set_text(s_ta, typed);
    }
}

static void cancel_clicked(lv_event_t *e)
{
    (void)e;
    purr_appscreen_back();
}

static void paint_chat(const purr_uid_screen_t *s)
{
    int w = lv_obj_get_width(s_body) - PURR_PX(20), last_mine = -1;
    for (int i = 0; i < s_n; i++) {
        ctx_t c = {s_rec[i]};
        char mine[8];
        purr_uid_expand(s->row_badge, field, &c, mine, sizeof(mine));
        if (mine[0] == '1') {
            last_mine = i;
        }
    }
    char prev_when[16] = "";
    for (int i = 0; i < s_n; i++) {
        ctx_t c = {s_rec[i]};
        char text[96], mine[8], link[24], when[16], state[20] = "";
        purr_uid_expand(s->row_title, field, &c, text, sizeof(text));
        purr_uid_expand(s->row_badge, field, &c, mine, sizeof(mine));
        purr_uid_expand(s->row_sub, field, &c, link, sizeof(link));
        purr_uid_expand(s->row_value, field, &c, when, sizeof(when));
        line_get(s_rec[i], '\n', "state", state, sizeof(state));
        int out = mine[0] == '1';
        if (!purr_theme_holo() && when[0] != '\0' && strcmp(when, prev_when) != 0) {   /* Holo puts the time inside the bubble instead */
            lv_obj_t *t = purr_ui_dim(s_body, when);
            lv_obj_set_style_text_align(t, LV_TEXT_ALIGN_CENTER, 0);
            lv_obj_set_width(t, LV_PCT(100));
            snprintf(prev_when, sizeof(prev_when), "%s", when);
        }
        lv_obj_t *wrap = lv_obj_create(s_body);                   /* a full-width strip: the bubble sits at its right (sent) or left (received) */
        lv_obj_remove_style_all(wrap);
        lv_obj_set_size(wrap, LV_PCT(100), LV_SIZE_CONTENT);
        lv_obj_clear_flag(wrap, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_flex_flow(wrap, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(wrap, out ? LV_FLEX_ALIGN_END : LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
        purr_theme_bubble_at(wrap, text, when, out, purr_theme_link_color(link), w * 76 / 100);
        if (i == last_mine && state[0] != '\0') {
            lv_obj_t *t = purr_ui_dim(s_body, state);
            lv_obj_set_style_text_align(t, LV_TEXT_ALIGN_RIGHT, 0);
            lv_obj_set_width(t, LV_PCT(100));
        }
    }
    if (!has_bar(s)) {                                            /* room under the last bubble so it can scroll clear of the edge; over a bar the pill follows it */
        lv_obj_t *pad = lv_obj_create(s_body);
        lv_obj_remove_style_all(pad);
        lv_obj_set_size(pad, PURR_PX(1), PURR_PX(6));
    }
    lv_obj_update_layout(s_body);
    lv_obj_scroll_to_y(s_body, LV_COORD_MAX, LV_ANIM_OFF);
}

/* The 4.4-style conversation row (AOSP Messaging's list): a round avatar with the initial, the name over the last message, the time at the right. Unread shows as a larger name and
 * an accent-coloured time. Only the Holo shell paints it; every other shell keeps the plain row. */
static void thread_row(const char *title, const char *sub, const char *value, int unread, int index)
{
    static const uint32_t k_pal[9] = {0x1BA1E2, 0xAA00FF, 0x66A818, 0xF472D0, 0x0050EF, 0x00AAAA, 0xA6C800, 0x6A00FF, 0x00B800};
    unsigned h = 0;
    for (const char *q = title; *q; q++) {
        h = h * 31u + (unsigned char)*q;
    }
    lv_obj_t *r = lv_obj_create(s_body);
    lv_obj_remove_style_all(r);
    lv_obj_set_size(r, LV_PCT(100), PURR_PX(46));
    lv_obj_clear_flag(r, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(r, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_EVENT_BUBBLE);
    purr_theme_apply(r, PURR_TH_ROW_PRESSED);
    lv_obj_add_event_cb(r, row_clicked, LV_EVENT_CLICKED, (void *)(intptr_t)index);
    lv_obj_t *av = lv_obj_create(r);
    lv_obj_remove_style_all(av);
    lv_obj_clear_flag(av, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_size(av, PURR_PX(34), PURR_PX(34));
    lv_obj_set_style_radius(av, PURR_PX(17), 0);
    lv_obj_set_style_bg_color(av, lv_color_hex(k_pal[h % 9]), 0);
    lv_obj_set_style_bg_opa(av, LV_OPA_COVER, 0);
    lv_obj_align(av, LV_ALIGN_LEFT_MID, PURR_PX(2), PURR_PX(-1));
    lv_obj_t *al = lv_label_create(av);
    char ini[2] = {title[0] != '\0' ? title[0] : '?', '\0'};
    lv_label_set_text(al, ini);
    lv_obj_set_style_text_color(al, lv_color_white(), 0);
    lv_obj_center(al);
    lv_obj_t *n = purr_ui_text(r, title);
    lv_obj_set_style_text_font(n, unread ? PURR_FONT(16) : PURR_FONT(14), 0);
    lv_obj_set_width(n, lv_obj_get_width(s_body) - PURR_PX(44) - PURR_PX(64));
    lv_label_set_long_mode(n, LV_LABEL_LONG_CLIP);
    lv_obj_align(n, LV_ALIGN_TOP_LEFT, PURR_PX(44), PURR_PX(4));
    lv_obj_t *sn = lv_label_create(r);
    lv_obj_set_width(sn, lv_obj_get_width(s_body) - PURR_PX(44) - PURR_PX(64));
    lv_label_set_long_mode(sn, LV_LABEL_LONG_CLIP);
    lv_label_set_text(sn, sub);
    lv_obj_set_style_text_font(sn, PURR_FONT(12), 0);
    purr_theme_apply(sn, unread ? PURR_TH_TEXT : PURR_TH_DIM);
    lv_obj_align(sn, LV_ALIGN_BOTTOM_LEFT, PURR_PX(44), PURR_PX(-6));
    lv_obj_t *w = lv_label_create(r);
    lv_label_set_text(w, value);
    lv_obj_set_style_text_font(w, PURR_FONT(12), 0);
    if (unread) {
        lv_obj_set_style_text_color(w, purr_theme_accent_color(), 0);
    } else {
        purr_theme_apply(w, PURR_TH_DIM);
    }
    lv_obj_align(w, LV_ALIGN_BOTTOM_RIGHT, PURR_PX(-4), PURR_PX(-6));
}

static void *render_cb(void *arg)
{
    int gen = (int)(intptr_t)arg;
    purr_uid_t d;
    purr_uid_screen_t s;
    if (!s_open || gen != s_gen || screen_of(&d, &s) != 0) {
        return NULL;
    }
    lv_obj_clean(s_body);
    memset(s_row, 0, sizeof(s_row));
    lv_obj_update_layout(s_sheet);                 /* rows size their text from the list's width, which a sheet not yet drawn does not have */
    int bar_list = has_bar(&s) && s.kind == PURR_UID_LIST;
    if (has_bar(&s) && !bar_list) {
        pill_paint();
    }
    int rows = 0;
    char below[8][32] = {{0}};                                    /* links whose label starts with "+": buttons under the rows */
    if (s.links != NULL) {                                        /* "Label|tap;Label|tap": rows above the list (New message, Write) */
        const char *p = s.links;
        for (int k = 0; k < 8 && *p; k++) {
            const char *semi = strchr(p, ';');
            size_t ll = semi != NULL ? (size_t)(semi - p) : strlen(p);
            const char *bar = memchr(p, '|', ll);
            if (bar != NULL) {
                char label[32];
                size_t ln = (size_t)(bar - p);
                snprintf(label, sizeof(label), "%.*s", (int)(ln < sizeof(label) - 1 ? ln : sizeof(label) - 1), p);
                size_t tn = ll - ln - 1;
                snprintf(s_link[k], sizeof(s_link[k]), "%.*s", (int)(tn < sizeof(s_link[k]) - 1 ? tn : sizeof(s_link[k]) - 1), bar + 1);
                char target[24], a[96];
                purr_uid_screen_t t;
                int replaced = has_bar(&s) && purr_uid_tap(s_link[k], target, sizeof(target), a, sizeof(a)) == PURR_UID_TAP_OPEN &&
                               purr_uid_find(&d, target, &t) >= 0 && t.kind == PURR_UID_COMPOSE;   /* the bar is that screen */
                if (!replaced && label[0] == '+') {
                    snprintf(below[k], sizeof(below[k]), "%s", label + 1);
                } else if (!replaced) {
                    purr_ui_row(s_body, label, NULL, 1, link_clicked, (void *)(intptr_t)k);
                    rows++;
                }
            }
            if (semi == NULL) {
                break;
            }
            p = semi + 1;
        }
    }
    if (s.kind == PURR_UID_CHAT && s_n > 0) {
        paint_chat(&s);
        return NULL;
    }
    for (int i = 0; i < s_n; i++) {
        ctx_t c = {s_rec[i]};
        if (s.kind == PURR_UID_DETAIL) {                          /* a record, field by field */
            for (const char *p = s_rec[i]; *p;) {
                const char *nl = strchr(p, '\n');
                size_t ll = nl != NULL ? (size_t)(nl - p) : strlen(p);
                const char *eq = memchr(p, '=', ll);
                if (eq != NULL && !(eq - p == 2 && strncmp(p, "id", 2) == 0) && !link_field(s.links, p, (size_t)(eq - p))) {
                    char title[32], value[64];
                    size_t tn = (size_t)(eq - p), vn = ll - tn - 1;
                    snprintf(title, sizeof(title), "%.*s", (int)(tn < sizeof(title) - 1 ? tn : sizeof(title) - 1), p);
                    snprintf(value, sizeof(value), "%.*s", (int)(vn < sizeof(value) - 1 ? vn : sizeof(value) - 1), eq + 1);
                    if (title[0] >= 'a' && title[0] <= 'z') {
                        title[0] = (char)(title[0] - 32);
                    }
                    purr_ui_row(s_body, title, value, 0, NULL, NULL);
                    rows++;
                }
                if (nl == NULL) {
                    break;
                }
                p = nl + 1;
            }
            continue;
        }
        char title[64], sub[64], value[40], badge[12];
        purr_uid_expand(s.row_title, field, &c, title, sizeof(title));
        purr_uid_expand(s.row_sub, field, &c, sub, sizeof(sub));
        purr_uid_expand(s.row_value, field, &c, value, sizeof(value));
        purr_uid_expand(s.row_badge, field, &c, badge, sizeof(badge));
        if (bar_list) {
            bar_row(&s, i);
            rows++;
            continue;
        }
        int unread = badge[0] != '\0' && strcmp(badge, "0") != 0;
        int plain = s.row_icon != NULL && strcmp(s.row_icon, "none") == 0;           /* a list without pictures (files) */
        if (purr_theme_holo() && !plain && s.kind == PURR_UID_LIST && s.tap != NULL && sub[0] != '\0') {   /* a list of conversations: the 4.4 row */
            thread_row(title, sub, value, unread, i);
            rows++;
            continue;
        }
        char head[80], line[112];
        snprintf(head, sizeof(head), "%s%s", unread ? "\xE2\x97\x8F " : "", title);      /* a dot before an unread row */
        snprintf(line, sizeof(line), "%s%s%s", sub, sub[0] && value[0] ? "  -  " : "", value);
        lv_obj_t *row = purr_ui_row(s_body, head, line, s.tap != NULL, row_clicked, (void *)(intptr_t)i);
        if (plain) {
            lv_obj_set_style_border_width(row, 0, 0);       /* the designed list has no rules between its rows */
        }
        rows++;
    }
    if (rows == 0) {
        purr_ui_dim(s_body, s.kind == PURR_UID_CHAT && has_bar(&s) ? "No messages yet"
                            : s.hint != NULL && s.hint[0] != '\0' ? s.hint : "Nothing here yet");   /* a screen may say what an empty list means (hint) */
    }
    for (int k = 0; k < 8; k++) {
        if (below[k][0] != '\0') {
            purr_ui_button(s_body, below[k], link_clicked, (void *)(intptr_t)k);
        }
    }
    if (bar_list) {
        if (!s_chosen && s_n > 0) {                  /* first paint: the first row, or the first on the network asked for */
            char want[16] = "", svc[16];
            line_get(s_args, '&', "net", want, sizeof(want));
            int first = 0;
            for (int i = 0; want[0] != '\0' && i < s_n; i++) {
                if (line_get(s_rec[i], '\n', "svc", svc, sizeof(svc)) == 0 && strcmp(svc, want) == 0) {
                    first = i;
                    break;
                }
            }
            choose(&s, first);
        } else {
            sel_paint(&s);
        }
    }
    return NULL;
}

typedef struct {
    int gen, bar;
    char view[24];
    char args[96];
} fetch_t;

/* The networks a bar can name, from the app's "networks" view: rows of key, name, state and max. An app without it gets a pill with no list behind it. */
static void fetch_nets(void)
{
    int count = purr_catrt_view_count(s_app, "networks", ""), got = 0;
    for (int i = 0; i < count && got < AP_NETS; i++) {
        char rec[AP_REC], max[8] = "";
        if (purr_catrt_view_row(s_app, "networks", "", i, rec, sizeof(rec)) <= 0) {
            continue;
        }
        net_t *n = &s_nets[got];
        memset(n, 0, sizeof(*n));
        line_get(rec, '\n', "key", n->key, sizeof(n->key));
        line_get(rec, '\n', "name", n->name, sizeof(n->name));
        line_get(rec, '\n', "state", n->state, sizeof(n->state));
        line_get(rec, '\n', "max", max, sizeof(max));
        n->max = atoi(max);
        got += n->key[0] != '\0';
    }
    s_nnets = got;
}

static void fetch_task(void *arg)
{
    fetch_t *f = arg;
    if (f->bar) {
        fetch_nets();
    }
    int n = purr_catrt_view_count(s_app, f->view, f->args);
    s_n = 0;
    for (int i = 0; i < n && i < AP_MAX; i++) {
        if (purr_catrt_view_row(s_app, f->view, f->args, i, s_rec[s_n], AP_REC) > 0) {
            s_n++;
        }
    }
    purr_ui_service_run(render_cb, (void *)(intptr_t)f->gen, NULL);
    free(f);
    vTaskDelete(NULL);
}

static void fetch(const purr_uid_screen_t *s)
{
    fetch_t *f = calloc(1, sizeof(*f));
    if (f == NULL) {
        return;
    }
    f->gen = ++s_gen;
    f->bar = has_bar(s);
    snprintf(f->view, sizeof(f->view), "%.*s", (int)strcspn(s->source, "?"), s->source);
    snprintf(f->args, sizeof(f->args), "%s", s_args);
    if (xTaskCreate(fetch_task, "appscr-view", 5120, f, 4, NULL) != pdPASS) {
        free(f);
    }
}

static void poll_cb(lv_timer_t *t)
{
    (void)t;
    purr_uid_t d;
    purr_uid_screen_t s;
    if (s_open && s_dirty && screen_of(&d, &s) == 0 && s.kind != PURR_UID_COMPOSE && s.kind != PURR_UID_FORM) {
        s_dirty = 0;
        fetch(&s);
    }
}

void purr_appscreen_view_changed(const char *app)
{
    if (s_open && strcmp(app, s_app) == 0) {
        s_dirty = 1;                                 /* only a flag: this is the app's task, and the UI task may be waiting for it */
    }
}

static void show_screen(void)
{
    purr_uid_t d;
    purr_uid_screen_t s;
    s_ta = NULL;
    s_dirty = 0;
    s_gen++;                                         /* a fetch still on its way belongs to the screen before */
    s_shown++;
    pick_close();
    lv_group_remove_all_objs(s_group);
    lv_obj_clean(s_body);
    lv_obj_clean(s_bar);
    lv_obj_add_flag(s_bar, LV_OBJ_FLAG_HIDDEN);
    s_pill = s_dot = s_net_name = NULL;
    memset(s_row, 0, sizeof(s_row));
    s_sel[0] = s_net[0] = '\0';
    s_chosen = s_nnets = 0;
    purr_appscreen_layout();
    if (screen_of(&d, &s) != 0) {
        lv_label_set_text(s_title, s_app);
        purr_ui_dim(s_body, "This app has no screen to show");
        return;
    }
    ctx_t none = {NULL};
    char title[48];
    purr_uid_expand(s.title, field, &none, title, sizeof(title));
    lv_label_set_text(s_title, title);
    lv_obj_set_style_pad_row(s_body, has_bar(&s) && s.kind == PURR_UID_LIST ? PURR_PX(1) : PURR_PX(4), 0);
    if (has_bar(&s)) {
        line_get(s_args, '&', "svc", s_net, sizeof(s_net));
        lv_obj_remove_flag(s_bar, LV_OBJ_FLAG_HIDDEN);
        bar_build();
        pill_paint();
        purr_appscreen_layout();
    }
    if (s.kind == PURR_UID_FORM) {
        purr_ui_dim(s_body, "This screen is a form, which this shell does not paint yet.");
        return;
    }
    if (s.kind == PURR_UID_COMPOSE) {
        if (purr_theme_holo()) {                          /* 4.4 Messaging's compose panel: a divider, the text box and Send side by side (Back cancels) */
            lv_obj_t *div = lv_obj_create(s_body);
            lv_obj_remove_style_all(div);
            lv_obj_set_size(div, LV_PCT(100), PURR_PX(2));
            lv_obj_set_style_bg_color(div, purr_theme_accent_color(), 0);
            lv_obj_set_style_bg_opa(div, LV_OPA_COVER, 0);
            lv_obj_t *bar = lv_obj_create(s_body);
            lv_obj_remove_style_all(bar);
            lv_obj_set_size(bar, LV_PCT(100), LV_SIZE_CONTENT);
            lv_obj_clear_flag(bar, LV_OBJ_FLAG_SCROLLABLE);
            lv_obj_set_flex_flow(bar, LV_FLEX_FLOW_ROW);
            lv_obj_set_flex_align(bar, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
            lv_obj_set_style_pad_column(bar, PURR_PX(6), 0);
            lv_obj_set_style_pad_top(bar, PURR_PX(6), 0);
            s_ta = purr_ui_input(bar, s_group, s.hint != NULL ? s.hint : "", 0);
            lv_obj_set_width(s_ta, 0);
            lv_obj_set_flex_grow(s_ta, 1);
            lv_obj_add_event_cb(s_ta, send_clicked, LV_EVENT_READY, NULL);
            lv_group_focus_obj(s_ta);
            purr_ui_button(bar, "Send", send_clicked, NULL);
            return;
        }
        purr_ui_space(s_body, 8);
        s_ta = purr_ui_input(s_body, s_group, s.hint != NULL ? s.hint : "", 0);
        lv_obj_add_event_cb(s_ta, send_clicked, LV_EVENT_READY, NULL);
        lv_group_focus_obj(s_ta);
        purr_ui_space(s_body, 6);
        purr_ui_button(s_body, "Send", send_clicked, NULL);
        purr_ui_button(s_body, "Cancel", cancel_clicked, NULL);
        return;
    }
    purr_ui_dim(s_body, "Loading...");
    fetch(&s);
}

/* ---------------------------------------------------------------- open, back, close */

void purr_appscreen_open(const char *app)
{
    if (s_sheet == NULL) {
        build_sheet();
        s_poll = lv_timer_create(poll_cb, 1000, NULL);
    }
    int same = s_open && strcmp(app, s_app) == 0;
    if (s_moved) {                                  /* opening an app here brings the screen back first */
        char was[sizeof(s_app)];
        snprintf(was, sizeof(was), "%s", s_app);
        purr_appscreen_move(NULL, NULL, NULL);
        if (s_moved_gone != NULL) {
            s_moved_gone(was);
        }
        same = strcmp(app, was) == 0;
        s_open = same;
    }
    snprintf(s_app, sizeof(s_app), "%s", app);
    s_open = 1;
    lv_obj_remove_flag(s_sheet, LV_OBJ_FLAG_HIDDEN);
    w10m_place_sheet(s_sheet);
    lv_indev_t *kb = purr_lvgl_keypad();
    if (kb != NULL) {
        lv_indev_set_group(kb, s_group);
    }
    purr_appscreen_layout();
    if (!same) {
        s_depth = 0;
        s_screen[0] = '\0';
        open_screen("home", "", 0);
    } else {
        show_screen();
    }
}

int purr_appscreen_move(lv_obj_t *screen, void (*gone)(const char *app), void (*back)(void))
{
    if (s_sheet == NULL || (screen != NULL && !s_open)) {
        return 0;
    }
    lv_indev_t *kb = purr_lvgl_keypad();
    if (screen != NULL) {
        if (kb != NULL && lv_indev_get_group(kb) == s_group) {
            lv_indev_set_group(kb, NULL);
        }
        lv_obj_set_parent(s_sheet, screen);
        s_moved = 1;
        s_moved_gone = gone;
        s_moved_back = back;
    } else if (s_moved) {
        lv_obj_set_parent(s_sheet, lv_screen_active());
        s_moved = 0;
        s_open = 0;                                  /* back on this device, closed until it is opened */
        lv_obj_add_flag(s_sheet, LV_OBJ_FLAG_HIDDEN);
    }
    purr_appscreen_layout();
    return 1;
}

lv_group_t *purr_appscreen_group(void) { return s_group; }
lv_obj_t *purr_appscreen_head(void) { return s_head; }

void purr_appscreen_close(void)
{
    if (!s_open || s_moved) {
        return;
    }
    s_open = 0;
    s_gen++;                                         /* a fetch in flight is dropped */
    pick_close();
    lv_obj_add_flag(s_sheet, LV_OBJ_FLAG_HIDDEN);
    lv_indev_t *kb = purr_lvgl_keypad();
    if (kb != NULL && lv_indev_get_group(kb) == s_group) {
        lv_indev_set_group(kb, NULL);
    }
}

int purr_appscreen_back(void)
{
    if (!s_open) {
        return 0;
    }
    if (s_depth > 0) {
        s_depth--;
        snprintf(s_screen, sizeof(s_screen), "%s", s_stk_screen[s_depth]);
        snprintf(s_args, sizeof(s_args), "%s", s_stk_args[s_depth]);
        show_screen();
        return 1;
    }
    if (s_moved) {
        if (s_moved_back != NULL) {
            s_moved_back();                          /* leaving the first screen on the other display brings it back */
        }
        return 1;
    }
    purr_appscreen_close();
    purr_catrt_home();                               /* the app steps back to the start screen; it is not closed */
    return 1;
}
