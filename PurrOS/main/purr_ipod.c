/*
 * purr_ipod.c - the iPod Video shell for full PURR OS (plan7.md, "iPod Video build"; the drafts are the design canvas boards Full 1 to 8).
 *
 * A loadable shell: the same source is built by `purrstrap shells build` into shell.cat (entry file shell_modules/purr_ipod_module.c). Everything here runs on the UI service
 * task; the entry points other tasks use hop over with purr_ui_service_run(). Pages are lists of rows; the row that has the focus is the blue one, a trackball or the arrow keys
 * move it, Enter or a tap picks it, the corner at the top left and a double tap on Backspace go back (the corner) or up one page.
 *
 * Built so far: the status strip, sign-in (Sign in, Connect to a server, Remote setup), the server picker, remote setup (the shared wizard purr_rsetup over these pages), home,
 * the app list, the lock screen. Not yet: the colours settings, the Server Tools handover after a server is connected, the iPod skin for the shared Settings screens.
 */
#include "purr_shell_headers.h"

#include "purr_ipod.h"
#include "purr_link.h"
#include "purr_net.h"
#include "purr_rsetup.h"

#define TAG "ipod"

#define HDR_H     W10M_STATUS_H                 /* the shared sheets (Settings, windows) start below this */
#define ROW_H     24
#define MAX_ROWS  24
#define ROLE_SETUP (1u << 5)                    /* PURR_PX_ROLE_SETUP (purr_prox.h): a device that asks to be set up */

#define C_BLUE    0x1B58C0
#define C_INK     0x15171C
#define C_DIM     0x4A515D
#define C_LINE    0xE3E6EA
#define C_SILVER  0xD3D7DE
#define C_TEAL    0x176B5F

typedef void (*show_fn)(void);
static void show_lock(void);

static lv_obj_t *s_hdr, *s_back, *s_title, *s_clock, *s_batt, *s_body, *s_list, *s_prev, *s_prev_l, *s_toast;
static lv_obj_t *s_rows[MAX_ROWS];
static lv_obj_t *s_ta_user, *s_ta_pass, *s_msg, *s_lock;
static lv_group_t *s_group;
static int s_nrows, s_signed_in, s_locked, s_busy;
static lv_obj_t *s_primary;                    /* the filled button of a page (Sign in, Unlock): blue and white whether or not it has the focus */
static int s_list_w;                            /* the width of the current row list, kept here: LVGL has not laid a new object out yet when its width is read back */
static show_fn s_cur, s_stack[8];
static int s_depth;
static uint32_t s_back_at;                      /* the tick of the last Backspace, for the double tap */
static int s_brightness = 255;

/* ---------------------------------------------------------------- basics */

static int disp_w(void) { return (int)lv_display_get_horizontal_resolution(NULL); }
static int disp_h(void) { return (int)lv_display_get_vertical_resolution(NULL); }
int ipod_disp_w(void) { return disp_w(); }
int ipod_disp_h(void) { return disp_h(); }
const lv_image_dsc_t *ipod_img(const char *name) { (void)name; return NULL; }       /* this shell draws with shapes, not pictures */

static lv_color_t ink(void) { return lv_color_hex(C_INK); }
static lv_color_t blue(void) { return lv_color_hex(C_BLUE); }

static void say(const char *msg)
{
    if (s_msg != NULL) {
        lv_label_set_text(s_msg, msg);
    }
}

/* ---------------------------------------------------------------- navigation */

static void go(show_fn f)
{
    if (s_cur != NULL && s_cur != f && s_depth < 8) {
        s_stack[s_depth++] = s_cur;
    }
    s_cur = f;
    f();
}

static void back(void)
{
    if (s_busy || s_cur == show_lock) {                  /* nothing goes back out of the lock screen: only the password opens it */
        return;
    }
    if (s_depth > 0) {
        s_cur = s_stack[--s_depth];
        s_cur();
    }
}

static void back_clicked(lv_event_t *e)
{
    (void)e;
    back();
}

static void key_cb(lv_event_t *e)
{
    uint32_t k = lv_event_get_key(e);
    if (k == LV_KEY_ESC) {
        back();
    } else if (k == LV_KEY_BACKSPACE) {                  /* a double tap goes back; one tap does nothing on a row */
        uint32_t now = esp_log_timestamp();
        if (now - s_back_at < 450) {
            s_back_at = 0;
            back();
        } else {
            s_back_at = now;
        }
    }
}

/* ---------------------------------------------------------------- the status strip and the page frame */

static void clock_tick(lv_timer_t *t)
{
    (void)t;
    time_t now = time(NULL);
    struct tm tm;
    char buf[8];
    localtime_r(&now, &tm);
    strftime(buf, sizeof(buf), "%H:%M", &tm);
    lv_label_set_text(s_clock, buf);
    int pct = -1, mv = 0;
    if (purr_battery_get(&pct, &mv) == 0 && pct >= 0) {
        char b[16];
        snprintf(b, sizeof(b), "%d%%", pct);
        lv_label_set_text(s_batt, b);
    }
}

static void set_title(const char *t)
{
    lv_label_set_text(s_title, t);
    lv_obj_align(s_title, LV_ALIGN_CENTER, 0, 0);
    if (s_depth > 0 && s_cur != show_lock) {
        lv_obj_remove_flag(s_back, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(s_back, LV_OBJ_FLAG_HIDDEN);
    }
}

static lv_obj_t *label(lv_obj_t *parent, const char *text, const lv_font_t *font, uint32_t color)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_label_set_text(l, text);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
    return l;
}

/* Starts a page: clears the body and the focus group, sets the title. list_w is the width of the row list (the whole width, or a part with a preview beside it). */
static void page_begin(const char *title, int list_w)
{
    int w = disp_w(), h = disp_h();
    lv_obj_set_size(s_hdr, w, HDR_H);
    lv_obj_set_size(s_body, w, h - HDR_H);
    lv_obj_set_pos(s_body, 0, HDR_H);
    lv_group_remove_all_objs(s_group);
    lv_obj_clean(s_body);
    s_list = NULL;
    s_prev = s_prev_l = NULL;
    s_ta_user = s_ta_pass = s_msg = NULL;
    s_nrows = 0;
    s_primary = NULL;
    set_title(title);
    s_list_w = list_w;
    s_list = lv_obj_create(s_body);
    lv_obj_remove_style_all(s_list);
    lv_obj_set_size(s_list, list_w, h - HDR_H);
    lv_obj_set_pos(s_list, 0, 0);
    lv_obj_set_style_bg_color(s_list, lv_color_hex(C_LINE), 0);
    lv_obj_set_style_bg_opa(s_list, LV_OPA_COVER, 0);
    lv_obj_set_scroll_dir(s_list, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(s_list, LV_SCROLLBAR_MODE_OFF);
    if (list_w < w) {                                    /* the preview pane: dark, one big letter for the row that has the focus */
        s_prev = lv_obj_create(s_body);
        lv_obj_remove_style_all(s_prev);
        lv_obj_set_size(s_prev, w - list_w, h - HDR_H);
        lv_obj_set_pos(s_prev, list_w, 0);
        lv_obj_set_style_bg_color(s_prev, lv_color_hex(0x101723), 0);
        lv_obj_set_style_bg_opa(s_prev, LV_OPA_COVER, 0);
        lv_obj_remove_flag(s_prev, LV_OBJ_FLAG_CLICKABLE);
        s_prev_l = label(s_prev, "", &lv_font_montserrat_40, 0xFFFFFF);
        lv_obj_center(s_prev_l);
    }
}

static void row_paint(lv_obj_t *row, int focused)
{
    if (row == s_primary) {
        focused = 1;
    }
    lv_obj_set_style_bg_color(row, focused ? blue() : lv_color_white(), 0);
    for (uint32_t i = 0; i < lv_obj_get_child_count(row); i++) {
        lv_obj_set_style_text_color(lv_obj_get_child(row, (int32_t)i), focused ? lv_color_white() : (i == 0 ? ink() : lv_color_hex(C_DIM)), 0);
    }
}

static void row_focused(lv_event_t *e)
{
    lv_obj_t *row = lv_event_get_target(e);
    row_paint(row, lv_event_get_code(e) == LV_EVENT_FOCUSED);
    if (lv_event_get_code(e) == LV_EVENT_FOCUSED && s_prev_l != NULL) {
        lv_obj_t *first = lv_obj_get_child(row, 0);
        const char *t = first != NULL ? lv_label_get_text(first) : "";
        char one[2] = {t[0], 0};
        lv_label_set_text(s_prev_l, one);
        lv_obj_center(s_prev_l);
    }
}

/* One row: label on the left, an optional value and a chevron on the right. cb gets the row as its target and arg as user data. */
static lv_obj_t *add_row(const char *text, const char *value, int chevron, lv_event_cb_t cb, void *arg)
{
    if (s_nrows >= MAX_ROWS) {
        return NULL;
    }
    int w = s_list_w;
    lv_obj_t *row = lv_obj_create(s_list);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, w, ROW_H - 1);
    lv_obj_set_pos(row, 0, s_nrows * ROW_H);
    lv_obj_set_style_bg_opa(row, LV_OPA_COVER, 0);
    lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(row, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_t *l = label(row, text, &lv_font_montserrat_14, C_INK);
    lv_label_set_long_mode(l, LV_LABEL_LONG_CLIP);
    lv_obj_set_width(l, w - 16 - (value != NULL ? 80 : 0));
    lv_obj_align(l, LV_ALIGN_LEFT_MID, 8, 0);
    if (value != NULL && value[0] != '\0') {
        lv_obj_t *v = label(row, value, &lv_font_montserrat_12, C_DIM);
        lv_obj_align(v, LV_ALIGN_RIGHT_MID, chevron ? -20 : -8, 0);
    } else {
        lv_obj_t *v = label(row, "", &lv_font_montserrat_12, C_DIM);
        lv_obj_align(v, LV_ALIGN_RIGHT_MID, -8, 0);
    }
    if (chevron) {
        lv_obj_t *c = label(row, LV_SYMBOL_RIGHT, &lv_font_montserrat_12, C_DIM);
        lv_obj_align(c, LV_ALIGN_RIGHT_MID, -6, 0);
    }
    row_paint(row, 0);
    lv_obj_add_event_cb(row, row_focused, LV_EVENT_FOCUSED, NULL);
    lv_obj_add_event_cb(row, row_focused, LV_EVENT_DEFOCUSED, NULL);
    lv_obj_add_event_cb(row, key_cb, LV_EVENT_KEY, NULL);
    if (cb != NULL) {
        lv_obj_add_event_cb(row, cb, LV_EVENT_CLICKED, arg);
    }
    lv_group_add_obj(s_group, row);
    s_rows[s_nrows++] = row;
    return row;
}

/* A silver strip that names the group of rows below it. Not focusable. */
static void add_strip(const char *text)
{
    if (s_nrows >= MAX_ROWS) {
        return;
    }
    int w = s_list_w;
    lv_obj_t *row = lv_obj_create(s_list);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, w, ROW_H - 6);
    lv_obj_set_pos(row, 0, s_nrows * ROW_H);
    lv_obj_set_style_bg_color(row, lv_color_hex(C_SILVER), 0);
    lv_obj_set_style_bg_opa(row, LV_OPA_COVER, 0);
    lv_obj_remove_flag(row, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_t *l = label(row, text, &lv_font_montserrat_12, C_INK);
    lv_obj_align(l, LV_ALIGN_LEFT_MID, 8, 0);
    s_rows[s_nrows++] = row;
}

static void focus_row(int i)
{
    if (i >= 0 && i < s_nrows && lv_obj_has_flag(s_rows[i], LV_OBJ_FLAG_CLICKABLE)) {
        lv_group_focus_obj(s_rows[i]);
    }
}

static void focus_first(void)
{
    for (int i = 0; i < s_nrows; i++) {
        if (lv_obj_has_flag(s_rows[i], LV_OBJ_FLAG_CLICKABLE)) {
            lv_group_focus_obj(s_rows[i]);
            return;
        }
    }
}

/* ---------------------------------------------------------------- toast (banner, busy) */

static void toast_end(lv_timer_t *t)
{
    (void)t;
    if (s_toast != NULL) {
        lv_obj_add_flag(s_toast, LV_OBJ_FLAG_HIDDEN);
    }
}

void ipod_banner(const char *msg, int bad)
{
    if (s_toast == NULL) {
        return;
    }
    lv_label_set_text(s_toast, msg != NULL ? msg : "");
    lv_obj_set_style_bg_color(s_toast, bad ? lv_color_hex(0xB05021) : lv_color_hex(0x2B2F36), 0);
    lv_obj_remove_flag(s_toast, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(s_toast);
    lv_timer_t *t = lv_timer_create(toast_end, 4000, NULL);
    lv_timer_set_repeat_count(t, 1);
}

typedef struct {
    char text[96];
    int bad;
} toast_args_t;

static void *toast_cb(void *arg)
{
    const toast_args_t *a = arg;
    ipod_banner(a->text, a->bad);
    return NULL;
}

void ipod_banner_post(const char *msg, int bad)
{
    toast_args_t a;
    snprintf(a.text, sizeof(a.text), "%s", msg != NULL ? msg : "");
    a.bad = bad;
    purr_ui_service_run(toast_cb, &a, NULL);
}

void ipod_busy_begin(const char *msg) { ipod_banner(msg, 0); }
void ipod_busy_end(void) { toast_end(NULL); }
void ipod_dev_badge_update(void) {}
void ipod_note_post(const char *title, const char *text)
{
    char line[96];
    snprintf(line, sizeof(line), "%s: %s", title != NULL ? title : "", text != NULL ? text : "");
    ipod_banner_post(line, 0);
}
void ipod_shell_notified(const char *title, const char *text) { (void)title; (void)text; }
esp_err_t purr_ipod_notify(const char *title, const char *text)
{
    ipod_note_post(title, text);
    return ESP_OK;
}

/* ---------------------------------------------------------------- brightness */

void ipod_set_brightness(int level)
{
    level = level < 1 ? 1 : (level > 255 ? 255 : level);
    s_brightness = level;
    const purr_display_v2_t *d = purr_kernel_display();
    if (d != NULL && d->set_brightness != NULL) {
        d->set_brightness((uint8_t)level);
    }
}
int ipod_get_brightness(void) { return s_brightness; }
void ipod_save_display(void)
{
    char v[12];
    snprintf(v, sizeof(v), "%d", s_brightness);
    purr_settings_kv_set("display.brightness", v);
}

void ipod_place_sheet(lv_obj_t *sheet) { lv_obj_move_foreground(sheet); }
int ipod_is_locked(void) { return s_locked || !s_signed_in; }

/* ---------------------------------------------------------------- pages (declared first: they call each other) */

static void show_signin(void);
static void show_home(void);
static void show_apps(void);
static void show_servers(void);
static void show_setup(void);
static void show_lock(void);
static void show_unlock(void);
static void show_notice(void);

/* ---------------------------------------------------------------- sign-in */

typedef struct {
    char name[PURR_USER_NAME_LEN];
    char pass[64];
    purr_login_result_t result;
    uint32_t wait_s;
    int unlock;                                          /* 1: this is the lock screen's password, not a sign-in */
} signin_job_t;

static void *signin_done_cb(void *arg)
{
    signin_job_t *j = arg;
    s_busy = 0;
    if (j->result == PURR_LOGIN_OK) {
        if (j->unlock) {
            s_locked = 0;
            s_depth = 0;
            s_cur = NULL;
            go(show_home);
        } else {
            s_signed_in = 1;
            purr_theme_load_user(j->name);
            purr_session_started();
            s_depth = 0;
            s_cur = NULL;
            go(show_home);
            ESP_LOGI(TAG, "signed in as %s", j->name);
        }
    } else if (j->result == PURR_LOGIN_WAIT) {
        char msg[64];
        snprintf(msg, sizeof(msg), "Too many tries. Wait %u s.", (unsigned)j->wait_s);
        say(msg);
        if (s_ta_pass != NULL) {
            lv_textarea_set_text(s_ta_pass, "");
        }
    } else {
        say("The user name or password is incorrect.");
        if (s_ta_pass != NULL) {
            lv_textarea_set_text(s_ta_pass, "");
            lv_group_focus_obj(s_ta_pass);
        }
    }
    memset(j, 0, sizeof(*j));
    free(j);
    return NULL;
}

static void signin_task(void *arg)                       /* the password check is a long hash: its own task keeps the screen live */
{
    signin_job_t *j = arg;
    j->result = purr_login_try(j->name, j->pass, &j->wait_s);
    memset(j->pass, 0, sizeof(j->pass));
    purr_ui_service_run(signin_done_cb, j, NULL);
    vTaskDelete(NULL);
}

static void submit(int unlock)
{
    if (s_busy || s_ta_pass == NULL) {
        return;
    }
    const char *name = unlock ? purr_login_current()->name : lv_textarea_get_text(s_ta_user);
    if (name[0] == '\0') {
        lv_group_focus_obj(s_ta_user);
        return;
    }
    signin_job_t *j = calloc(1, sizeof(*j));
    if (j == NULL) {
        say("Out of memory.");
        return;
    }
    snprintf(j->name, sizeof(j->name), "%s", name);
    snprintf(j->pass, sizeof(j->pass), "%s", lv_textarea_get_text(s_ta_pass));
    j->unlock = unlock;
    s_busy = 1;
    say("Signing in...");
    if (xTaskCreatePinnedToCore(signin_task, "signin", 6144, j, 4, NULL, tskNO_AFFINITY) != pdPASS) {
        s_busy = 0;
        say("Could not start the sign-in.");
        free(j);
    }
}

static void sign_clicked(lv_event_t *e) { (void)e; submit(0); }
static void unlock_clicked(lv_event_t *e) { (void)e; submit(1); }
static void user_ready(lv_event_t *e) { (void)e; lv_group_focus_obj(s_ta_pass); }
static void pass_ready_signin(lv_event_t *e) { (void)e; submit(0); }
static void pass_ready_unlock(lv_event_t *e) { (void)e; submit(1); }
static void servers_clicked(lv_event_t *e) { (void)e; go(show_servers); }
static void setup_clicked(lv_event_t *e) { (void)e; go(show_setup); }

static lv_obj_t *field(lv_obj_t *parent, const char *placeholder, int password)
{
    lv_obj_t *ta = lv_textarea_create(parent);
    lv_textarea_set_one_line(ta, true);
    lv_textarea_set_placeholder_text(ta, placeholder);
    lv_textarea_set_password_mode(ta, password);
    lv_textarea_set_max_length(ta, password ? 63 : PURR_USER_NAME_LEN - 1);
    lv_obj_set_style_radius(ta, 4, 0);
    lv_obj_set_style_text_font(ta, &lv_font_montserrat_14, 0);
    lv_obj_set_style_bg_color(ta, lv_color_hex(0xF3F5F7), 0);
    lv_obj_set_style_bg_opa(ta, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(ta, 2, 0);
    lv_obj_set_style_border_color(ta, lv_color_hex(0x7F858F), 0);
    lv_obj_set_style_text_color(ta, ink(), 0);
    lv_obj_set_style_pad_top(ta, 3, 0);
    lv_obj_set_style_pad_bottom(ta, 3, 0);
    lv_obj_set_scrollbar_mode(ta, LV_SCROLLBAR_MODE_OFF);
    lv_obj_set_size(ta, disp_w() - 80, 26);
    return ta;
}

/* The three buttons sit under the fields as ordinary rows, so the same focus and tap rules apply to them. */
static void signin_rows(int y0, lv_event_cb_t sign_cb)
{
    int w = disp_w();
    lv_obj_t *holder = lv_obj_create(s_body);
    lv_obj_remove_style_all(holder);
    lv_obj_set_size(holder, w, disp_h() - HDR_H - y0);
    lv_obj_set_pos(holder, 0, y0);
    s_list = holder;
    s_list_w = w;
    s_nrows = 0;
    lv_obj_t *r = add_row("Sign in", NULL, 0, sign_cb, NULL);
    if (r != NULL) {
        s_primary = r;
        row_paint(r, 1);
    }
}

static void show_signin(void)
{
    s_locked = 0;
    page_begin("Sign in", disp_w());
    lv_obj_add_flag(s_list, LV_OBJ_FLAG_HIDDEN);
    lv_obj_t *av = lv_obj_create(s_body);
    lv_obj_remove_style_all(av);
    lv_obj_set_size(av, 36, 36);
    lv_obj_set_style_radius(av, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(av, blue(), 0);
    lv_obj_set_style_bg_opa(av, LV_OPA_COVER, 0);
    lv_obj_align(av, LV_ALIGN_TOP_MID, 0, 6);
    s_ta_user = field(s_body, "User name", 0);
    lv_obj_align(s_ta_user, LV_ALIGN_TOP_MID, 0, 48);
    s_ta_pass = field(s_body, "Password", 1);
    lv_obj_align(s_ta_pass, LV_ALIGN_TOP_MID, 0, 78);
    s_msg = label(s_body, "", &lv_font_montserrat_12, 0xB05021);
    lv_label_set_long_mode(s_msg, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(s_msg, disp_w() - 40);
    lv_obj_set_style_text_align(s_msg, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(s_msg, LV_ALIGN_TOP_MID, 0, 108);
    lv_obj_add_event_cb(s_ta_user, user_ready, LV_EVENT_READY, NULL);
    lv_obj_add_event_cb(s_ta_pass, pass_ready_signin, LV_EVENT_READY, NULL);
    lv_group_add_obj(s_group, s_ta_user);
    lv_group_add_obj(s_group, s_ta_pass);
    purr_user_list_t *ul = purr_login_users();
    if (ul != NULL && ul->count == 1) {
        lv_textarea_set_text(s_ta_user, ul->users[0].name);
    }
    char dn[PURR_USER_NAME_LEN];
    if (purr_login_store_unreadable()) {
        say("Can't read the account list. Your files are safe. Restart to try again.");
    } else if (purr_login_default_account(dn, sizeof(dn))) {
        say("Default account: MEOW, password MEOW. Change it in Settings.");
    }
    signin_rows(132, sign_clicked);
    char last[20] = "";
    purr_link_peer_t p[4];
    if (purr_link_present() && purr_link_paired(p, 4) > 0) {
        snprintf(last, sizeof(last), "%.16s", p[0].name);
    }
    add_row("Connect to a server", last, 1, servers_clicked, NULL);
    add_row("Remote setup", NULL, 1, setup_clicked, NULL);
    lv_group_focus_obj(ul != NULL && ul->count == 1 ? s_ta_pass : s_ta_user);
}

/* ---------------------------------------------------------------- the server picker */

typedef struct {
    purr_link_peer_t peer;
    int setup;                                           /* 1: remote setup of a device, 0: connecting to a server */
} connect_job_t;

static lv_timer_t *s_poll;
static int s_setup_mode;                                 /* the radio is lent to the link (purr_net_hold) */
static volatile int s_worker;                            /* a connect or setup task is running */

static void poll_stop(void)
{
    if (s_poll != NULL) {
        lv_timer_delete(s_poll);
        s_poll = NULL;
    }
}

static void hold_end(void)
{
    if (s_setup_mode) {
        s_setup_mode = 0;
        purr_net_hold(0);
    }
}

typedef struct {
    char l1[40], l2[96];
} notice_t;
static notice_t s_notice;

static void show_notice(void)
{
    page_begin(s_notice.l1, disp_w());
    lv_obj_add_flag(s_list, LV_OBJ_FLAG_HIDDEN);
    lv_obj_t *l = label(s_body, s_notice.l2, &lv_font_montserrat_14, C_INK);
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(l, disp_w() - 40);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_center(l);
}

static void *notice_cb(void *arg)
{
    (void)arg;
    s_cur = show_notice;                                  /* shown in place: Back returns to what was under it */
    show_notice();
    return NULL;
}

static void notice(const char *title, const char *text)
{
    snprintf(s_notice.l1, sizeof(s_notice.l1), "%s", title);
    snprintf(s_notice.l2, sizeof(s_notice.l2), "%s", text);
    purr_ui_service_run(notice_cb, NULL, NULL);
}

static int find_peer(const uint8_t id[8], purr_link_peer_t *out)
{
    purr_link_peer_t all[16];
    int n = purr_link_nearby(all, 16);
    for (int i = 0; i < n && i < 16; i++) {
        if (memcmp(all[i].id, id, 8) == 0) {
            *out = all[i];
            return 1;
        }
    }
    return 0;
}

static int is_paired(const uint8_t id[8])
{
    purr_link_peer_t p[16];
    int n = purr_link_paired(p, 16);
    for (int i = 0; i < n && i < 16; i++) {
        if (memcmp(p[i].id, id, 8) == 0) {
            return 1;
        }
    }
    return 0;
}

/* Pairs (the kernel's own dialog shows the six digits on both devices) and opens a session; true when it is up. Runs on a task. */
static int connect_peer(const purr_link_peer_t *peer)
{
    if (!is_paired(peer->id)) {
        notice("Pairing", "Confirm the six digits on both devices.");
        purr_link_pair(peer->id);
        for (int i = 0; i < 600 && !is_paired(peer->id); i++) {
            vTaskDelay(pdMS_TO_TICKS(100));
        }
        if (!is_paired(peer->id)) {
            return 0;
        }
    }
    purr_link_connect(peer->id);
    for (int i = 0; i < 100; i++) {
        purr_link_peer_t now;
        if (find_peer(peer->id, &now) && now.session) {
            return 1;
        }
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    return 0;
}

/* --- the screen side of the setup wizard: modal pages that a worker task waits on --- */

typedef struct {
    char title[32], prompt[64], sub[64], yes[16], no[16];
    char *out;
    int cap, secret, kind;                               /* kind 1 text, 2 choice, 3 status */
} modal_t;
static modal_t s_modal;
static volatile int s_m_done, s_m_ok;
static lv_obj_t *s_m_ta;

static void m_finish(int ok)
{
    if (ok && s_modal.kind == 1 && s_m_ta != NULL && s_modal.out != NULL) {
        snprintf(s_modal.out, (size_t)s_modal.cap, "%s", lv_textarea_get_text(s_m_ta));
    }
    s_m_ok = ok;
    s_m_done = 1;
}
static void m_ok(lv_event_t *e) { (void)e; m_finish(1); }
static void m_cancel(lv_event_t *e) { (void)e; m_finish(0); }

static void *modal_show(void *arg)
{
    (void)arg;
    page_begin(s_modal.title, disp_w());
    lv_obj_add_flag(s_list, LV_OBJ_FLAG_HIDDEN);
    s_m_ta = NULL;
    lv_obj_t *p = label(s_body, s_modal.prompt, &lv_font_montserrat_14, C_INK);
    lv_label_set_long_mode(p, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(p, disp_w() - 40);
    lv_obj_set_style_text_align(p, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(p, LV_ALIGN_TOP_MID, 0, 14);
    int y = 14 + 40;
    if (s_modal.kind == 2 && s_modal.sub[0] != '\0') {
        lv_obj_t *sub = label(s_body, s_modal.sub, &lv_font_montserrat_12, C_DIM);
        lv_label_set_long_mode(sub, LV_LABEL_LONG_WRAP);
        lv_obj_set_width(sub, disp_w() - 40);
        lv_obj_set_style_text_align(sub, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_align(sub, LV_ALIGN_TOP_MID, 0, 50);
    }
    if (s_modal.kind == 1) {
        s_m_ta = field(s_body, "", s_modal.secret);
        lv_textarea_set_max_length(s_m_ta, s_modal.cap - 1);
        lv_textarea_set_text(s_m_ta, s_modal.out != NULL ? s_modal.out : "");
        lv_obj_align(s_m_ta, LV_ALIGN_TOP_MID, 0, y);
        lv_obj_add_event_cb(s_m_ta, m_ok, LV_EVENT_READY, NULL);
        lv_group_add_obj(s_group, s_m_ta);
        y += 36;
    }
    if (s_modal.kind != 3) {
        lv_obj_t *holder = lv_obj_create(s_body);
        lv_obj_remove_style_all(holder);
        lv_obj_set_size(holder, disp_w(), 2 * ROW_H);
        lv_obj_align(holder, LV_ALIGN_BOTTOM_MID, 0, 0);
        s_list = holder;
        s_list_w = disp_w();
        s_nrows = 0;
        add_row(s_modal.yes, NULL, 0, m_ok, NULL);
        add_row(s_modal.no, NULL, 0, m_cancel, NULL);
        lv_group_focus_obj(s_m_ta != NULL ? s_m_ta : s_rows[0]);
    }
    return NULL;
}

static int modal_run(int kind, const char *title, const char *prompt, const char *sub, const char *yes, const char *no, char *out, int cap, int secret)
{
    s_modal.kind = kind;
    snprintf(s_modal.title, sizeof(s_modal.title), "%s", title);
    snprintf(s_modal.prompt, sizeof(s_modal.prompt), "%s", prompt);
    snprintf(s_modal.sub, sizeof(s_modal.sub), "%s", sub != NULL ? sub : "");
    snprintf(s_modal.yes, sizeof(s_modal.yes), "%s", yes);
    snprintf(s_modal.no, sizeof(s_modal.no), "%s", no);
    s_modal.out = out;
    s_modal.cap = cap;
    s_modal.secret = secret;
    s_m_done = 0;
    s_m_ok = 0;
    purr_ui_service_run(modal_show, NULL, NULL);
    while (kind != 3 && !s_m_done) {
        vTaskDelay(pdMS_TO_TICKS(50));
    }
    return s_m_ok;
}

static uint32_t rs_now(void *c) { (void)c; return esp_log_timestamp(); }
static void rs_sleep(void *c, uint32_t ms) { (void)c; vTaskDelay(pdMS_TO_TICKS(ms)); }
static int rs_send(void *c, const uint8_t id[8], uint8_t ch, const uint8_t *d, size_t n) { (void)c; return purr_link_send(id, ch, d, n); }
static int rs_recv(void *c, const uint8_t id[8], uint8_t *ch, uint8_t *b, size_t cap) { (void)c; return purr_link_recv(id, ch, b, cap); }
static const purr_rsetup_link_t s_rs_link = {rs_now, rs_sleep, rs_send, rs_recv};

static bool ui_text(void *c, const char *t, const char *p, char *out, int cap, bool secret)
{
    (void)c;
    return modal_run(1, t, p, NULL, "OK", "Cancel", out, cap, secret) != 0;
}
static int ui_choice(void *c, const char *t, const char *p, const char *sub, const char *yes, const char *no)
{
    (void)c;
    return modal_run(2, t, p, sub, yes, no, NULL, 0, 0);
}
static void ui_status(void *c, const char *t, const char *l1, const char *l2)
{
    (void)c;
    char both[96];
    snprintf(both, sizeof(both), "%s\n%s", l1, l2);
    modal_run(3, t, both, NULL, "", "", NULL, 0, 0);
}
static bool ui_wifi(void *c, char ssid[33], char pass[65])
{
    (void)c;
    purr_net_ap_t saved[2];
    ssid[0] = pass[0] = '\0';
    if (purr_net_saved(saved, 2) > 0) {
        snprintf(ssid, 33, "%s", saved[0].ssid);               /* this device's own network first */
        purr_net_saved_pass(ssid, pass);
    }
    if (ssid[0] != '\0' && modal_run(2, "Remote setup", "Wi-Fi for the device", ssid, "Use this one", "Choose another", NULL, 0, 0)) {
        return true;
    }
    ssid[0] = pass[0] = '\0';
    if (!modal_run(1, "Remote setup", "Wi-Fi network name", NULL, "OK", "Skip", ssid, 33, 0) || ssid[0] == '\0') {
        return false;
    }
    modal_run(1, "Remote setup", "Wi-Fi password", NULL, "OK", "Open network", pass, 65, 1);
    return true;
}
static const purr_rsetup_ui_t s_rs_ui = {ui_text, ui_choice, ui_status, ui_wifi};

static void *back_to_signin_cb(void *arg)
{
    (void)arg;
    s_depth = 0;
    s_cur = NULL;
    go(show_signin);
    return NULL;
}

static void setup_task(void *arg)
{
    connect_job_t *j = arg;
    s_worker = 1;
    if (connect_peer(&j->peer)) {
        purr_rsetup_t r = {&s_rs_link, &s_rs_ui, NULL, 0, 0, 0};
        purr_rsetup_run(&r, j->peer.id, j->peer.name);
    } else {
        notice("Remote setup", "Could not connect. Move closer and try again.");
        vTaskDelay(pdMS_TO_TICKS(2200));
    }
    s_worker = 0;
    free(j);
    purr_ui_service_run(back_to_signin_cb, NULL, NULL);
    hold_end();
    vTaskDelete(NULL);
}

static void *server_ready_cb(void *arg)
{
    (void)arg;
    s_cur = show_notice;
    show_notice();
    return NULL;
}

static void connect_task(void *arg)
{
    connect_job_t *j = arg;
    s_worker = 1;
    if (connect_peer(&j->peer)) {
        snprintf(s_notice.l1, sizeof(s_notice.l1), "%.16s", j->peer.name);
        snprintf(s_notice.l2, sizeof(s_notice.l2), "Connected. Server Tools opens here once it is installed.");
        ESP_LOGI(TAG, "connected to %s", j->peer.name);
    } else {
        snprintf(s_notice.l1, sizeof(s_notice.l1), "Connect to a server");
        snprintf(s_notice.l2, sizeof(s_notice.l2), "Could not connect to %.16s. Move closer and try again.", j->peer.name);
    }
    purr_ui_service_run(server_ready_cb, NULL, NULL);
    s_worker = 0;
    free(j);
    vTaskDelete(NULL);
}

static void peer_clicked(lv_event_t *e)
{
    if (s_worker) {
        return;
    }
    connect_job_t *j = calloc(1, sizeof(*j));
    if (j == NULL) {
        return;
    }
    purr_link_peer_t *p = lv_event_get_user_data(e);
    j->peer = *p;
    j->setup = s_setup_mode;
    if (xTaskCreatePinnedToCore(s_setup_mode ? setup_task : connect_task, "ipod-link", 6144, j, 4, NULL, tskNO_AFFINITY) != pdPASS) {
        free(j);
    }
}

static purr_link_peer_t s_peers[MAX_ROWS];

/* Fills the list from what the link hears. Setup mode lists the devices that ask to be set up; the server picker lists paired ones first, then what is nearby. */
static void fill_peers(int setup)
{
    int keep = 0;
    for (int i = 0; i < s_nrows; i++) {
        if (lv_obj_has_state(s_rows[i], LV_STATE_FOCUSED)) {
            keep = i;
        }
    }
    lv_obj_clean(s_list);
    lv_group_remove_all_objs(s_group);
    s_nrows = 0;
    int np = 0;
    if (!purr_link_present()) {
        add_strip("Starting the link...");
        return;
    }
    purr_link_peer_t all[16], paired[8];
    int n = purr_link_nearby(all, 16), pn = setup ? 0 : purr_link_paired(paired, 8);
    if (n > 16) n = 16;
    if (pn > 8) pn = 8;
    if (!setup) {
        add_strip("Last connected");
        for (int i = 0; i < pn && np < MAX_ROWS - 4; i++) {
            s_peers[np] = paired[i];
            add_row(paired[i].name, paired[i].online ? (paired[i].via == 1 ? "Wi-Fi" : "nearby") : "not heard", 1, peer_clicked, &s_peers[np]);
            np++;
        }
        add_strip("Nearby");
    } else {
        add_strip("Waiting to be set up");
    }
    for (int i = 0; i < n && np < MAX_ROWS - 2; i++) {
        int is_setup = (all[i].roles & ROLE_SETUP) != 0;
        if (!all[i].online || is_setup != setup) {
            continue;
        }
        if (!setup && all[i].paired) {
            continue;                                    /* already above */
        }
        s_peers[np] = all[i];
        add_row(all[i].name, setup ? "set up" : "pair", 1, peer_clicked, &s_peers[np]);
        np++;
    }
    focus_row(keep);
}

static void poll_cb(lv_timer_t *t)
{
    (void)t;
    if (!s_worker && (s_cur == show_servers || s_cur == show_setup)) {
        fill_peers(s_cur == show_setup);
    }
}

static void show_servers(void)
{
    purr_drivers_load_deferred();                        /* the proximity driver is held back until the first sign-in (commands.c): this page needs it now, and the call is once-only */
    hold_end();
    page_begin("Connect to a server", disp_w());
    fill_peers(0);
    focus_first();
    poll_stop();
    s_poll = lv_timer_create(poll_cb, 2000, NULL);
}

static void show_setup(void)
{
    purr_drivers_load_deferred();
    if (!s_setup_mode) {
        s_setup_mode = 1;
        purr_net_hold(1);                                /* the radio listens on channel 1 for the whole setup */
    }
    page_begin("Remote setup", disp_w());
    fill_peers(1);
    focus_first();
    poll_stop();
    s_poll = lv_timer_create(poll_cb, 1500, NULL);
}

/* ---------------------------------------------------------------- home, apps, lock */

static void open_task(void *arg)
{
    char *name = arg;
    char line[PURR_APP_NAME_LEN + 8], out[160];
    snprintf(line, sizeof(line), "%s %s", purr_catrt_slot_of(name) >= 0 ? "focus" : "open", name);
    out[0] = '\0';
    if (purr_catrt_dispatch(line, out, sizeof(out)) != 0) {
        ipod_banner_post(out[0] ? out : "could not start", 1);
    }
    free(name);
    vTaskDelete(NULL);
}

static void app_clicked(lv_event_t *e)
{
    const char *name = lv_event_get_user_data(e);
    char *copy = malloc(PURR_APP_NAME_LEN);
    if (copy == NULL) {
        return;
    }
    snprintf(copy, PURR_APP_NAME_LEN, "%s", name);
    if (xTaskCreatePinnedToCore(open_task, "ipod-open", 4096, copy, 4, NULL, tskNO_AFFINITY) != pdPASS) {
        free(copy);
    }
}

static char s_app_names[MAX_ROWS][PURR_APP_NAME_LEN];

static void show_apps(void)
{
    poll_stop();
    page_begin("Apps", disp_w());
    purr_app_registry_t *reg = calloc(1, sizeof(*reg));
    if (reg != NULL) {
        if (purr_login_current()->name[0] != '\0') {
            purr_apps_scan_current_user(reg);
        }
        int n = 0;
        for (int i = 0; i < reg->count && n < MAX_ROWS; i++) {
            const purr_app_entry_t *a = &reg->apps[i];
            if (!a->chip_ok || !(a->verified || purr_security_unsigned_apps_allowed()) || strcmp(a->name, "Settings") == 0) {
                continue;
            }
            snprintf(s_app_names[n], sizeof(s_app_names[n]), "%s", a->name);
            add_row(a->name, a->verified ? NULL : "DEV", 1, app_clicked, s_app_names[n]);
            n++;
        }
        free(reg);
    }
    if (s_nrows == 0) {
        add_strip("No apps installed yet");
    }
    focus_first();
}

static void settings_clicked(lv_event_t *e) { (void)e; w10m_settings_open(); }
static void apps_clicked(lv_event_t *e) { (void)e; go(show_apps); }
static void lock_clicked(lv_event_t *e) { (void)e; go(show_lock); }
static void devportal_clicked(lv_event_t *e) { (void)e; w10m_devportal_open(); }

static void show_home(void)
{
    poll_stop();
    hold_end();
    s_locked = 0;
    page_begin("PURR OS", disp_w() * 55 / 100);
    add_row("Apps", NULL, 1, apps_clicked, NULL);
    add_row("Settings", NULL, 1, settings_clicked, NULL);
    if (purr_security_dev_active()) {
        add_row("Developer Portal", NULL, 1, devportal_clicked, NULL);
    }
    add_row("Lock", NULL, 0, lock_clicked, NULL);
    focus_first();
}

static void lock_tick(lv_timer_t *t);

static void *lock_unlock_cb(void *arg)
{
    (void)arg;
    go(show_unlock);
    return NULL;
}

static void lock_any(lv_event_t *e)
{
    (void)e;
    lock_unlock_cb(NULL);
}

static lv_obj_t *s_lock_time, *s_lock_date;

static void lock_tick(lv_timer_t *t)
{
    (void)t;
    if (s_lock_time == NULL || s_cur != show_lock) {
        return;
    }
    time_t now = time(NULL);
    struct tm tm;
    char b[24];
    localtime_r(&now, &tm);
    strftime(b, sizeof(b), "%H:%M", &tm);
    lv_label_set_text(s_lock_time, b);
    strftime(b, sizeof(b), "%a %d %b", &tm);
    lv_label_set_text(s_lock_date, b);
}

static void show_lock(void)
{
    poll_stop();
    s_locked = 1;
    lv_obj_move_foreground(s_body);                      /* above any open sheet (Settings, an app window): they stay behind the lock */
    page_begin("Locked", disp_w());
    lv_obj_add_flag(s_list, LV_OBJ_FLAG_HIDDEN);
    s_lock_time = label(s_body, "", &lv_font_montserrat_40, C_INK);
    lv_obj_align(s_lock_time, LV_ALIGN_CENTER, 0, -20);
    s_lock_date = label(s_body, "", &lv_font_montserrat_16, C_DIM);
    lv_obj_align(s_lock_date, LV_ALIGN_CENTER, 0, 24);
    lv_obj_t *hint = label(s_body, "Press Enter or tap to unlock", &lv_font_montserrat_12, C_DIM);
    lv_obj_align(hint, LV_ALIGN_BOTTOM_MID, 0, -8);
    lv_obj_t *catch_all = lv_obj_create(s_body);                 /* the whole page unlocks on a tap or Enter */
    lv_obj_remove_style_all(catch_all);
    lv_obj_set_size(catch_all, disp_w(), disp_h() - HDR_H);
    lv_obj_add_flag(catch_all, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(catch_all, lock_any, LV_EVENT_CLICKED, NULL);
    lv_group_add_obj(s_group, catch_all);
    lv_group_focus_obj(catch_all);
    lock_tick(NULL);
    s_poll = lv_timer_create(lock_tick, 1000, NULL);
}

static void show_unlock(void)
{
    poll_stop();
    lv_obj_move_foreground(s_body);
    page_begin("Unlock", disp_w());
    lv_obj_add_flag(s_list, LV_OBJ_FLAG_HIDDEN);
    lv_obj_t *p = label(s_body, "Enter password", &lv_font_montserrat_16, C_INK);
    lv_obj_align(p, LV_ALIGN_TOP_MID, 0, 22);
    s_ta_user = NULL;
    s_ta_pass = field(s_body, "Password", 1);
    lv_obj_align(s_ta_pass, LV_ALIGN_TOP_MID, 0, 58);
    s_msg = label(s_body, "", &lv_font_montserrat_12, 0xB05021);
    lv_obj_align(s_msg, LV_ALIGN_TOP_MID, 0, 92);
    lv_obj_add_event_cb(s_ta_pass, pass_ready_unlock, LV_EVENT_READY, NULL);
    lv_group_add_obj(s_group, s_ta_pass);
    lv_group_focus_obj(s_ta_pass);
    signin_rows(116, unlock_clicked);
    lv_obj_t *r = s_rows[0];
    (void)r;
    lv_obj_t *lbl = lv_obj_get_child(s_rows[0], 0);
    lv_label_set_text(lbl, "Unlock");
}

/* Locks from anywhere (a key, the screen going off): the page stack is dropped, so nothing leads back out of the lock screen but the password. */
static void *lock_cb(void *arg)
{
    (void)arg;
    if (s_signed_in) {
        s_depth = 0;
        s_cur = NULL;
        go(show_lock);
    }
    return NULL;
}

esp_err_t purr_ipod_lock(void)
{
    return purr_ui_service_run(lock_cb, NULL, NULL) == ESP_OK ? ESP_OK : ESP_FAIL;
}

/* ---------------------------------------------------------------- building the shell */

static void *build_cb(void *arg)
{
    (void)arg;
    purr_theme_init();
    int saved_b = purr_settings_kv_int("display.brightness", 255);
    ipod_set_brightness(saved_b < 1 ? 255 : saved_b);
    int saved_r = purr_settings_kv_int("display.rotation", -1);
    if (saved_r >= 0 && saved_r <= 270 && saved_r % 90 == 0) {
        purr_lvgl_set_rotation(saved_r);
    }
    lv_obj_t *scr = lv_screen_active();
    lv_obj_set_style_bg_color(scr, lv_color_white(), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
    lv_obj_clear_flag(scr, LV_OBJ_FLAG_SCROLLABLE);

    s_group = lv_group_create();
    lv_indev_t *kb = purr_lvgl_keypad();
    if (kb != NULL) {
        lv_indev_set_group(kb, s_group);
    }

    s_body = lv_obj_create(scr);
    lv_obj_remove_style_all(s_body);
    lv_obj_set_style_bg_color(s_body, lv_color_white(), 0);
    lv_obj_set_style_bg_opa(s_body, LV_OPA_COVER, 0);
    lv_obj_clear_flag(s_body, LV_OBJ_FLAG_SCROLLABLE);

    s_hdr = lv_obj_create(lv_layer_top());                    /* the strip stays above sheets and apps */
    lv_obj_remove_style_all(s_hdr);
    lv_obj_set_pos(s_hdr, 0, 0);
    lv_obj_set_style_bg_color(s_hdr, lv_color_hex(0xB9BEC7), 0);
    lv_obj_set_style_bg_opa(s_hdr, LV_OPA_COVER, 0);
    lv_obj_clear_flag(s_hdr, LV_OBJ_FLAG_SCROLLABLE);
    s_back = lv_obj_create(s_hdr);                            /* the corner: tap it to go back */
    lv_obj_remove_style_all(s_back);
    lv_obj_set_size(s_back, 28, HDR_H);
    lv_obj_set_pos(s_back, 0, 0);
    lv_obj_set_style_bg_color(s_back, lv_color_hex(0x9AA0AA), 0);
    lv_obj_set_style_bg_opa(s_back, LV_OPA_50, 0);
    lv_obj_add_flag(s_back, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_ext_click_area(s_back, 6);
    lv_obj_add_event_cb(s_back, back_clicked, LV_EVENT_CLICKED, NULL);
    lv_obj_t *arrow = label(s_back, LV_SYMBOL_LEFT, &lv_font_montserrat_12, C_INK);
    lv_obj_center(arrow);
    s_title = label(s_hdr, "", &lv_font_montserrat_14, C_INK);
    s_clock = label(s_hdr, "", &lv_font_montserrat_12, C_INK);
    lv_obj_align(s_clock, LV_ALIGN_RIGHT_MID, -44, 0);
    s_batt = label(s_hdr, "", &lv_font_montserrat_12, C_INK);
    lv_obj_align(s_batt, LV_ALIGN_RIGHT_MID, -6, 0);
    lv_timer_create(clock_tick, 10000, NULL);

    s_toast = label(lv_layer_top(), "", &lv_font_montserrat_12, 0xFFFFFF);
    lv_obj_set_style_bg_opa(s_toast, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_left(s_toast, 6, 0);
    lv_obj_set_style_pad_right(s_toast, 6, 0);
    lv_obj_set_style_pad_top(s_toast, 3, 0);
    lv_obj_set_style_pad_bottom(s_toast, 3, 0);
    lv_obj_align(s_toast, LV_ALIGN_BOTTOM_MID, 0, -4);
    lv_obj_add_flag(s_toast, LV_OBJ_FLAG_HIDDEN);

    w10m_settings_build();
    w10m_devportal_build();
    purr_theme_on_change(NULL);

    s_signed_in = purr_login_current()->name[0] != '\0';
    s_cur = NULL;
    s_depth = 0;
    clock_tick(NULL);
    if (s_signed_in) {
        purr_theme_load_user(purr_login_current()->name);
        go(show_home);
    } else {
        go(show_signin);
    }
    ESP_LOGI(TAG, "shell up: %dx%d", disp_w(), disp_h());
    return NULL;
}

static void lock_on_sleep(int on)
{
    if (!on && purr_settings_kv_int("security.lock_on_sleep", 1)) {
        purr_ipod_lock();
    }
}

esp_err_t purr_ipod_start(void)
{
    purr_lvgl_set_scroll_handler(purr_catrt_ui_scroll);
    purr_catrt_ui_init();
    purr_catrt_game_init();
    purr_power_sys_set_repaint(purr_ui_service_repaint);
    purr_power_sys_set_screen_hook(lock_on_sleep);
    w10m_perm_init();
    purr_console_set_muted(1);
    return purr_ui_service_run(build_cb, NULL, NULL);
}

/* ---------------------------------------------------------------- orientation, app refresh */

void ipod_apply_orientation(int degrees)
{
    w10m_tasks_close();
    if (purr_lvgl_set_rotation(degrees) == 0) {
        if (s_cur != NULL) {
            s_cur();
        }
        w10m_settings_layout();
        w10m_devportal_layout();
        purr_catrt_ui_layout();
        char v[8];
        snprintf(v, sizeof(v), "%d", degrees);
        purr_settings_kv_set("display.rotation", v);
    }
}

static void *orient_cb(void *arg)
{
    int deg = (int)(intptr_t)arg;
    if (purr_lvgl_set_rotation(deg) != 0) {
        return (void *)(intptr_t)-1;
    }
    ipod_apply_orientation(deg);
    return NULL;
}

esp_err_t purr_ipod_set_orientation(int degrees)
{
    void *r = NULL;
    esp_err_t e = purr_ui_service_run(orient_cb, (void *)(intptr_t)degrees, &r);
    return e != ESP_OK ? e : (r == NULL ? ESP_OK : ESP_ERR_INVALID_ARG);
}

void ipod_apps_changed(void)
{
    if (s_cur == show_apps) {
        show_apps();
    }
}

static void *refresh_cb(void *arg)
{
    (void)arg;
    ipod_apps_changed();
    return NULL;
}

void ipod_apps_changed_post(void) { purr_ui_service_run(refresh_cb, NULL, NULL); }
esp_err_t purr_ipod_refresh_apps(void) { return purr_ui_service_run(refresh_cb, NULL, NULL); }
