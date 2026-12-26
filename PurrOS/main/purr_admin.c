/*
 * purr_admin.c - see purr_admin.h. The screens follow the owner's mock-up (2026-12-24): "Remote administrator" warning, "Cancel the sign-in",
 * "In use from elsewhere", and on the remote's second screen the administrator's desktop (Terminal, Files, Meshtastic admin).
 *
 * The session: at the end of the 30 second warning every app closes and the session becomes the administrator's. While it runs, this device
 * shows only "In use from elsewhere" and its keys reach only that screen. It ends with a restart, so nothing of the administrator's session
 * stays in memory, and the next start asks who is there.
 */
#include "purr_admin.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "commands.h"
#include "login.h"
#include "purr_catrt.h"
#include "purr_cli.h"
#include "purr_fs.h"
#include "purr_lvgl.h"
#include "purr_net.h"
#include "purr_notify.h"
#include "purr_power_plat.h"
#include "purr_runtime.h"
#include "purr_settings.h"
#include "purr_takeover.h"
#include "purr_ui_move.h"
#include "purr_ui_service.h"
#include "purr_ui_theme.h"
#include "purr_ui_widgets.h"
#include "purr_ui_metrics.h"

#define TAG          "admin"
#define PASS_MAX     72
#define TERM_CAP     4096
#define TERM_STACK   12288
#define FILES_MAX    100
#define PREVIEW_MAX  1500

typedef enum { VIEW_NONE, VIEW_WARNING, VIEW_PASSWORD, VIEW_INUSE, VIEW_ENDING } view_t;

static purr_takeover_t s_take;

/* This device's side: what it shows and who the session is for. */
static struct {
    lv_timer_t *timer;
    char user[PURR_USER_NAME_LEN];          /* the administrator account that asked */
    time_t since;                           /* when the session began */
    int ended;                              /* over: the device is about to restart */
    view_t view;
    lv_obj_t *root, *right, *secs, *bar, *pick, *pass, *msg;
    lv_group_t *group, *before;             /* the keyboard while this module's screens are up */
    int captured;
    int checking;                           /* a password is being checked */
    int fails;                              /* wrong passwords typed on this device */
    uint32_t wait_until;
    uint32_t shown_secs;
    unsigned ticks;
    char admins[8][PURR_USER_NAME_LEN];
    int n_admins;
} s_a;

/* The remote's side: the desktop on its second screen. */
typedef struct { char name[64]; uint32_t size; uint8_t dir; } entry_t;
static struct {
    lv_obj_t *screen;
    lv_group_t *keys;
    char path[256];
    entry_t *files;
    int n_files, more;
    lv_obj_t *log_box, *log, *line;
    lv_timer_t *log_timer;
    uint32_t log_gen;
} s_d;

/* The terminal's output, written by the command task and read by the UI task. */
static char *s_term;
static size_t s_term_len;
static SemaphoreHandle_t s_term_mu;
static volatile uint32_t s_term_gen;
static volatile int s_term_busy;

static void show_warning(void);
static void show_password(void);
static void show_inuse(void);
static void desk_home(void);
static void files_page(const char *path);

static uint32_t now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

int purr_admin_allowed(void)
{
    return purr_settings_kv_int("remote.admin", 0) != 0;
}

void purr_admin_set_allowed(int on)
{
    (void)purr_settings_kv_set("remote.admin", on ? "1" : "0");
}

static int on_wifi(void)
{
    purr_net_status_t ns;
    purr_net_status(&ns);
    return ns.ssid[0] != '\0';
}

static void clock_text(time_t t, char *out, size_t cap)
{
    if (t < 1000000000) {
        snprintf(out, cap, "the start");
        return;
    }
    struct tm tm;
    localtime_r(&t, &tm);
    if (purr_settings_kv_int("time.clock24", 1)) {
        snprintf(out, cap, "%02d:%02d", tm.tm_hour, tm.tm_min);
    } else {
        int h = tm.tm_hour % 12;
        snprintf(out, cap, "%d:%02d %s", h == 0 ? 12 : h, tm.tm_min, tm.tm_hour < 12 ? "AM" : "PM");
    }
}

/* ---------------------------------------------------------------- the look: a title with a blue rule, then a column (purr_ui_page) */

static lv_obj_t *plain(lv_obj_t *parent)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    return o;
}

static lv_obj_t *wrapped(lv_obj_t *label)
{
    lv_obj_set_width(label, LV_PCT(100));
    lv_label_set_long_mode(label, LV_LABEL_LONG_WRAP);
    return label;
}

/* ---------------------------------------------------------------- this device's screens */

/* While one of these is up, the keys typed here go only to it (the shell's Back and d-pad keys included). */
static void capture(void)
{
    if (s_a.group == NULL) {
        s_a.group = lv_group_create();
    }
    if (!s_a.captured) {
        lv_indev_t *kb = purr_lvgl_keypad();
        s_a.before = kb != NULL ? lv_indev_get_group(kb) : NULL;
        s_a.captured = 1;
    }
    purr_lvgl_set_key_capture(s_a.group);
}

static void close_view(void)
{
    if (s_a.root != NULL) {
        lv_obj_delete(s_a.root);
        s_a.root = NULL;
    }
    s_a.right = s_a.secs = s_a.bar = s_a.pick = s_a.pass = s_a.msg = NULL;
    s_a.view = VIEW_NONE;
    if (s_a.captured) {
        purr_lvgl_set_key_capture(NULL);
        lv_indev_t *kb = purr_lvgl_keypad();
        if (kb != NULL) {
            lv_indev_set_group(kb, s_a.before);
        }
        s_a.captured = 0;
    }
}

static lv_obj_t *open_view(view_t view, const char *title, const char *right)
{
    if (s_a.root != NULL) {
        lv_obj_delete(s_a.root);
        s_a.root = NULL;
    }
    s_a.right = s_a.secs = s_a.bar = s_a.pick = s_a.pass = s_a.msg = NULL;
    capture();
    lv_group_remove_all_objs(s_a.group);
    lv_obj_t *body = purr_ui_page(lv_layer_sys(), title, right, &s_a.right, NULL);     /* above the lock screen and every dialog */
    s_a.root = lv_obj_get_parent(body);
    s_a.view = view;
    s_a.shown_secs = 0;
    return body;
}

static void countdown(void)
{
    uint32_t left = purr_takeover_seconds_left(&s_take, now_ms());
    if (s_a.view == VIEW_WARNING && s_a.bar != NULL) {
        uint32_t ms = now_ms() - s_take.since_ms;
        lv_bar_set_value(s_a.bar, ms < PURR_TAKE_WARNING_MS ? (int32_t)((PURR_TAKE_WARNING_MS - ms) / 100) : 0, LV_ANIM_OFF);
    }
    if (left == s_a.shown_secs) {
        return;
    }
    s_a.shown_secs = left;
    if (s_a.view == VIEW_WARNING && s_a.secs != NULL) {
        lv_label_set_text_fmt(s_a.secs, "Signing you out in 0:%02u", (unsigned)left);
    } else if (s_a.view == VIEW_PASSWORD && s_take.state == PURR_TAKE_WARNING && s_a.right != NULL) {
        lv_label_set_text_fmt(s_a.right, "0:%02u", (unsigned)left);
    }
}

static void cancel_clicked(lv_event_t *e)
{
    (void)e;
    show_password();
}

static void show_warning(void)
{
    lv_obj_t *b = open_view(VIEW_WARNING, "Remote administrator", NULL);
    s_a.secs = purr_ui_title(b, "");
    lv_obj_t *t = wrapped(purr_ui_text(b, ""));
    lv_label_set_text_fmt(t, "An administrator is signing in over %s. Save your work.", on_wifi() ? "Wi-Fi" : "the network");
    s_a.bar = lv_bar_create(b);
    lv_obj_set_size(s_a.bar, LV_PCT(100), PURR_PX(5));
    lv_obj_set_style_radius(s_a.bar, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(s_a.bar, 0, LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(s_a.bar, purr_theme_accent_color(), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_a.bar, LV_OPA_20, LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_a.bar, purr_theme_accent_color(), LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(s_a.bar, LV_OPA_COVER, LV_PART_INDICATOR);
    lv_bar_set_range(s_a.bar, 0, PURR_TAKE_WARNING_MS / 100);
    wrapped(purr_ui_dim(b, "Only an administrator of this device can cancel."));
    lv_group_add_obj(s_a.group, purr_ui_button(b, "Cancel (administrator)", cancel_clicked, NULL));
    countdown();
}

static void find_admins(void)
{
    const purr_user_list_t *users = purr_login_users();
    s_a.n_admins = 0;
    for (size_t i = 0; i < (size_t)users->count && s_a.n_admins < 8; i++) {
        if (users->users[i].role == PURR_ROLE_USER_ADMIN) {
            snprintf(s_a.admins[s_a.n_admins++], PURR_USER_NAME_LEN, "%s", users->users[i].name);
        }
    }
}

/* The session is over: tell the remote (the host sees ENDED), then restart to the sign-in screen. */
static void restart_cb(lv_timer_t *t)
{
    (void)t;
    esp_restart();
}

static void finish(void)
{
    if (s_a.ended) {
        return;
    }
    s_a.ended = 1;
    (void)purr_settings_kv_set("login.skip_once", "1");     /* the next start asks who is there, even with automatic sign-in set */
    ESP_LOGW(TAG, "the remote administrator's session is over: restarting");
    lv_obj_t *b = open_view(VIEW_ENDING, "Remote administrator", NULL);
    purr_ui_title(b, "The session has ended");
    wrapped(purr_ui_text(b, "Restarting. The sign-in screen comes back in a moment."));
    lv_timer_t *t = lv_timer_create(restart_cb, 1500, NULL);
    lv_timer_set_repeat_count(t, 1);
}

static void stop_here(void)
{
    purr_take_event_t ev = PURR_TAKE_NOTHING;
    if (!purr_takeover_stop_here(&s_take, 1, &ev)) {
        close_view();
        return;
    }
    if (ev == PURR_TAKE_END) {
        finish();
    } else {
        close_view();
        purr_notify_add("Remote administrator", "An administrator cancelled the sign-in.");
    }
}

typedef struct {
    char name[PURR_USER_NAME_LEN];
    char pass[PASS_MAX];
    int ok;
} check_t;

static void *checked_cb(void *arg)
{
    check_t *c = arg;
    s_a.checking = 0;
    if (!c->ok) {                              /* counted whatever is on screen by now: leaving the page must not skip the delay */
        s_a.fails++;
        s_a.wait_until = now_ms() + purr_login_delay_seconds((uint32_t)s_a.fails) * 1000u;
        if (s_a.view == VIEW_PASSWORD) {
            lv_label_set_text(s_a.msg, "That password is wrong.");
            lv_textarea_set_text(s_a.pass, "");
        }
    } else if (s_take.state != PURR_TAKE_IDLE && !s_a.ended) {
        s_a.fails = 0;                         /* a right password counts even if the warning ran out while it was checked */
        stop_here();
    }
    free(c);
    return NULL;
}

static void check_task(void *arg)
{
    check_t *c = arg;
    c->ok = purr_login_check_admin(c->name, c->pass);
    memset(c->pass, 0, sizeof(c->pass));
    purr_ui_service_run(checked_cb, c, NULL);
    vTaskDelete(NULL);
}

static void stop_clicked(lv_event_t *e)
{
    (void)e;
    if (s_a.checking || s_a.pass == NULL || s_a.n_admins == 0) {
        return;
    }
    if ((int32_t)(s_a.wait_until - now_ms()) > 0) {
        lv_label_set_text_fmt(s_a.msg, "Too many tries. Wait %u s.", (unsigned)((s_a.wait_until - now_ms() + 999) / 1000));
        return;
    }
    check_t *c = calloc(1, sizeof(*c));
    if (c == NULL) {
        lv_label_set_text(s_a.msg, "Out of memory.");
        return;
    }
    uint32_t i = s_a.pick != NULL ? lv_dropdown_get_selected(s_a.pick) : 0;
    snprintf(c->name, sizeof(c->name), "%s", s_a.admins[i < (uint32_t)s_a.n_admins ? i : 0]);
    snprintf(c->pass, sizeof(c->pass), "%s", lv_textarea_get_text(s_a.pass));
    s_a.checking = 1;
    lv_label_set_text(s_a.msg, "Checking...");
    if (xTaskCreate(check_task, "admin-check", 6144, c, 4, NULL) != pdPASS) {
        s_a.checking = 0;
        lv_label_set_text(s_a.msg, "Out of memory.");
        free(c);
    }
}

static void back_clicked(lv_event_t *e)
{
    (void)e;
    if (s_take.state == PURR_TAKE_WARNING) {
        show_warning();
    } else if (s_take.state == PURR_TAKE_ACTIVE) {
        show_inuse();
    } else {
        close_view();
    }
}

static void show_password(void)
{
    int active = s_take.state == PURR_TAKE_ACTIVE;
    lv_obj_t *b = open_view(VIEW_PASSWORD, active ? "End the session" : "Cancel the sign-in", active ? NULL : "");
    lv_obj_set_style_pad_row(b, PURR_PX(8), 0);
    purr_ui_text(b, "Administrator");
    find_admins();
    if (s_a.n_admins > 1) {
        char opts[8 * PURR_USER_NAME_LEN];
        opts[0] = '\0';
        for (int i = 0; i < s_a.n_admins; i++) {
            strlcat(opts, s_a.admins[i], sizeof(opts));
            if (i + 1 < s_a.n_admins) {
                strlcat(opts, "\n", sizeof(opts));
            }
        }
        s_a.pick = purr_ui_dropdown(b, opts, 0, 200, NULL);
    } else {
        lv_obj_t *who = purr_ui_dim(b, s_a.n_admins == 1 ? s_a.admins[0] : "none on this device");
        lv_obj_set_style_margin_top(who, PURR_PX(-8), 0);                /* the name sits under "Administrator" */
    }
    s_a.pass = purr_ui_input(b, s_a.group, "Password", 1);
    lv_obj_add_event_cb(s_a.pass, stop_clicked, LV_EVENT_READY, NULL);
    lv_group_add_obj(s_a.group, purr_ui_button(b, active ? "End the session" : "Cancel the sign-in", stop_clicked, NULL));
    lv_group_add_obj(s_a.group, purr_ui_button(b, "Back", back_clicked, NULL));
    s_a.msg = wrapped(purr_ui_dim(b, ""));
    lv_group_focus_obj(s_a.pass);
    countdown();
}

static void end_it_clicked(lv_event_t *e)
{
    (void)e;
    show_password();
}

static void show_inuse(void)
{
    lv_obj_t *b = open_view(VIEW_INUSE, "Remote administrator", on_wifi() ? "Wi-Fi" : "Network");
    purr_ui_title(b, "In use from elsewhere");
    wrapped(purr_ui_text(b, "You were signed out. The sign-in screen comes back when the administrator is done."));
    char at[16];
    clock_text(s_a.since, at, sizeof(at));
    lv_obj_t *n = wrapped(purr_ui_dim(b, ""));
    lv_label_set_text_fmt(n, "Since %s. Nothing of the session shows on this screen.", at);
    lv_group_add_obj(s_a.group, purr_ui_button(b, "End it (administrator)", end_it_clicked, NULL));
}

/* The warning ran out: the local user's apps close and the session becomes the administrator's. */
static void start_session(void)
{
    if (!purr_login_take_over(s_a.user)) {                  /* the account went away during the warning */
        purr_take_event_t ev;
        (void)purr_takeover_stop_here(&s_take, 1, &ev);
        close_view();
        return;
    }
    for (int i = 0; i < PURR_RT_MAX_APPS; i++) {
        purr_catrt_close_slot(i);
    }
    purr_notify_clear();
    purr_login_set_root(0);
    s_a.since = time(NULL);
    ESP_LOGW(TAG, "%s signed in from a paired device in place of the local user", s_a.user);
    show_inuse();
}

static void tick(lv_timer_t *t)
{
    (void)t;
    if (s_take.state == PURR_TAKE_IDLE) {
        return;
    }
    switch (purr_takeover_tick(&s_take, now_ms())) {
    case PURR_TAKE_NOW:
        start_session();
        break;
    case PURR_TAKE_END:                                     /* the remote said nothing for too long */
        finish();
        break;
    case PURR_TAKE_GONE:
        ESP_LOGW(TAG, "nobody was there when the warning ran out: nobody is signed out");
        close_view();
        break;
    default:
        break;
    }
    if (s_take.state == PURR_TAKE_WARNING) {
        countdown();
        if (s_a.ticks++ % 8 == 0) {
            (void)purr_power_sys_activity();                /* the warning stays on screen */
        }
    }
}

static void ensure(void)
{
    if (s_a.timer == NULL) {
        purr_takeover_init(&s_take);
        s_a.timer = lv_timer_create(tick, 250, NULL);
    }
}

/* ---------------------------------------------------------------- the display host */

typedef struct {
    const uint8_t *peer;
    const char *user;
    int ok;
    const char *why;
} ask_t;

/* A game draws straight to the panel and reads the keys itself, under anything this module puts up: send it home. */
static void stop_games(void)
{
    purr_catrt_slot_info_t si;
    for (int i = 0; i < PURR_RT_MAX_APPS; i++) {
        if (purr_catrt_slot_info(i, &si) == 0 && si.foreground && si.kind == PURR_APP_KIND_GAME) {
            purr_catrt_home();
            return;
        }
    }
}

static void *ask_cb(void *arg)
{
    ask_t *q = arg;
    ensure();
    uint32_t now = now_ms();
    if (s_a.ended) {
        q->why = "this device is restarting";
    } else if (purr_login_remote_wait() > 0) {
        q->why = "too many tries: wait a moment";
    } else if (s_take.state != PURR_TAKE_IDLE && memcmp(s_take.peer, q->peer, sizeof(s_take.peer)) == 0) {
        int ok = q->ok && strcmp(q->user, s_a.user) == 0;   /* this device's own session, after its connection dropped */
        purr_login_remote_result(ok);
        if (ok) {
            purr_takeover_heard(&s_take, q->peer, now);
        }
        q->why = ok ? NULL : "wrong account or password";
    } else {
        q->why = purr_takeover_may_ask(&s_take, q->peer, purr_admin_allowed(), 1, now);
        if (q->why == NULL) {
            purr_login_remote_result(q->ok);
            if (!purr_takeover_answer(&s_take, q->peer, q->ok, now)) {
                q->why = "wrong administrator account or password";
            } else {
                snprintf(s_a.user, sizeof(s_a.user), "%s", q->user);
                (void)purr_power_sys_activity();
                stop_games();
                show_warning();
                ESP_LOGW(TAG, "%s is signing in from a paired device: the local user has 30 seconds", s_a.user);
            }
        }
    }
    return NULL;
}

const char *purr_admin_ask(const uint8_t peer[8], const char *user, const char *password)
{
    /* The password is checked here, off the UI task; whether the answer counts is decided there. */
    ask_t q = {peer, user, purr_login_check_admin(user, password), "the device is busy"};
    (void)purr_ui_service_run(ask_cb, &q, NULL);
    return q.why;
}

typedef struct {
    const uint8_t *peer;
    int heard;
    uint32_t seconds;
    purr_admin_state_t state;
} poll_t;

static void *poll_cb(void *arg)
{
    poll_t *p = arg;
    if (s_a.ended) {
        p->state = PURR_ADMIN_ENDED;
    } else if (s_take.state == PURR_TAKE_IDLE || memcmp(s_take.peer, p->peer, sizeof(s_take.peer)) != 0) {
        p->state = PURR_ADMIN_IDLE;
    } else {
        if (p->heard) {
            purr_takeover_heard(&s_take, p->peer, now_ms());
        }
        p->state = s_take.state == PURR_TAKE_ACTIVE ? PURR_ADMIN_ACTIVE : PURR_ADMIN_WARNING;
        p->seconds = purr_takeover_seconds_left(&s_take, now_ms());
    }
    return NULL;
}

purr_admin_state_t purr_admin_poll(const uint8_t peer[8], int heard, uint32_t *seconds)
{
    poll_t p = {peer, heard, 0, PURR_ADMIN_IDLE};
    (void)purr_ui_service_run(poll_cb, &p, NULL);
    if (seconds != NULL) {
        *seconds = p.seconds;
    }
    return p.state;
}

static void *remote_end_cb(void *arg)
{
    const uint8_t *peer = arg;
    if (s_take.state == PURR_TAKE_IDLE || memcmp(s_take.peer, peer, sizeof(s_take.peer)) != 0) {
        return NULL;
    }
    if (purr_takeover_stop_there(&s_take, peer) == PURR_TAKE_END) {
        finish();
    } else {
        close_view();                                        /* the request was withdrawn during the warning */
    }
    return NULL;
}

void purr_admin_remote_end(const uint8_t peer[8])
{
    uint8_t p[8];
    memcpy(p, peer, sizeof(p));
    (void)purr_ui_service_run(remote_end_cb, p, NULL);
}

/* ---------------------------------------------------------------- the administrator's desktop, on the remote's screen */

static void desk_gone(void)
{
    if (s_d.log_timer != NULL) {
        lv_timer_delete(s_d.log_timer);
        s_d.log_timer = NULL;
    }
    s_d.log = s_d.log_box = s_d.line = NULL;
}

static lv_obj_t *desk_page(const char *title, lv_event_cb_t back)
{
    purr_ui_move_return();                                  /* an app shown here steps back first */
    desk_gone();
    lv_obj_clean(s_d.screen);
    lv_group_remove_all_objs(s_d.keys);
    return purr_ui_page(s_d.screen, title, on_wifi() ? "Wi-Fi" : "Network", NULL, back);
}

static void back_home(lv_event_t *e)
{
    (void)e;
    desk_home();
}

/* Terminal */

static void term_append(const char *s, size_t n)
{
    xSemaphoreTake(s_term_mu, portMAX_DELAY);
    if (n >= TERM_CAP / 2) {
        s += n - TERM_CAP / 2;
        n = TERM_CAP / 2;
    }
    if (s_term_len + n >= TERM_CAP) {                       /* drop the oldest half, at a line end */
        size_t cut = s_term_len / 2;
        while (cut < s_term_len && s_term[cut] != '\n') {
            cut++;
        }
        cut = cut < s_term_len ? cut + 1 : s_term_len;
        memmove(s_term, s_term + cut, s_term_len - cut);
        s_term_len -= cut;
    }
    memcpy(s_term + s_term_len, s, n);
    s_term_len += n;
    s_term[s_term_len] = '\0';
    s_term_gen++;
    xSemaphoreGive(s_term_mu);
}

static void term_put(void *ctx, char c)
{
    (void)ctx;
    if (c != '\r') {
        term_append(&c, 1);
    }
}

static void term_task(void *arg)
{
    static purr_cli_t cli;                                  /* one command at a time (s_term_busy) */
    int n = 0;
    const purr_cmd_t *cmds = purr_commands(&n);
    purr_cli_init(&cli, cmds, n, term_put, NULL, "");
    (void)purr_cli_run(&cli, arg);
    free(arg);
    s_term_busy = 0;
    vTaskDelete(NULL);
}

static void term_show(lv_timer_t *t)
{
    (void)t;
    if (s_d.log == NULL || s_d.log_gen == s_term_gen) {
        return;
    }
    xSemaphoreTake(s_term_mu, portMAX_DELAY);
    s_d.log_gen = s_term_gen;
    lv_label_set_text(s_d.log, s_term);
    xSemaphoreGive(s_term_mu);
    lv_obj_update_layout(s_d.log_box);
    lv_obj_scroll_to_y(s_d.log_box, LV_COORD_MAX, LV_ANIM_OFF);
}

static void run_line(lv_event_t *e)
{
    (void)e;
    const char *text = lv_textarea_get_text(s_d.line);
    if (text[0] == '\0') {
        return;
    }
    if (strcmp(text, "clear") == 0) {
        xSemaphoreTake(s_term_mu, portMAX_DELAY);
        s_term_len = 0;
        s_term[0] = '\0';
        s_term_gen++;
        xSemaphoreGive(s_term_mu);
        lv_textarea_set_text(s_d.line, "");
        return;
    }
    if (s_term_busy) {
        return;                                             /* the line stays: press Enter again when the last one finished */
    }
    char head[64];
    snprintf(head, sizeof(head), "%s@%s> ", s_a.user, purr_system_name());
    term_append(head, strlen(head));
    term_append(text, strlen(text));
    term_append("\n", 1);
    char *copy = strdup(text);
    s_term_busy = 1;
    if (copy == NULL || xTaskCreate(term_task, "admin-sh", TERM_STACK, copy, 3, NULL) != pdPASS) {
        free(copy);
        s_term_busy = 0;
        term_append("not enough memory to run that\n", 30);
    }
    lv_textarea_set_text(s_d.line, "");
}

static void open_terminal(lv_event_t *e)
{
    (void)e;
    if (s_term == NULL) {
        s_term = heap_caps_calloc(1, TERM_CAP + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        s_term_mu = xSemaphoreCreateMutex();
    }
    lv_obj_t *b = desk_page("Terminal", back_home);
    if (s_term == NULL || s_term_mu == NULL) {
        purr_ui_text(b, "Not enough memory.");
        return;
    }
    s_d.log_box = plain(b);
    lv_obj_set_width(s_d.log_box, LV_PCT(100));
    lv_obj_set_flex_grow(s_d.log_box, 1);
    lv_obj_add_flag(s_d.log_box, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(s_d.log_box, LV_DIR_VER);
    s_d.log = wrapped(lv_label_create(s_d.log_box));
    lv_obj_set_style_text_font(s_d.log, PURR_FONT(12), 0);
    purr_theme_apply(s_d.log, PURR_TH_TEXT);
    lv_label_set_text(s_d.log, "");
    s_d.line = purr_ui_input(b, s_d.keys, "Command", 0);
    lv_obj_add_event_cb(s_d.line, run_line, LV_EVENT_READY, NULL);
    lv_group_focus_obj(s_d.line);
    s_d.log_gen = s_term_gen - 1;
    s_d.log_timer = lv_timer_create(term_show, 150, NULL);
}

/* Files */

static void add_entry(const char *name, int dir, uint32_t size)
{
    if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0) {
        return;
    }
    if (s_d.n_files >= FILES_MAX) {
        s_d.more++;
        return;
    }
    entry_t *f = &s_d.files[s_d.n_files++];
    snprintf(f->name, sizeof(f->name), "%s", name);
    f->dir = (uint8_t)(dir != 0);
    f->size = size;
}

static void list_cb(void *ctx, const char *name, int is_dir, uint32_t size)
{
    (void)ctx;
    add_entry(name, is_dir, size);
}

static int by_name(const void *a, const void *b)
{
    const entry_t *x = a, *y = b;
    return x->dir != y->dir ? y->dir - x->dir : strcasecmp(x->name, y->name);
}

/* 0 listed; -1 could not be. */
static int read_dir(const char *path)
{
    s_d.n_files = s_d.more = 0;
    if (strncmp(path, "/sd", 3) == 0 && (path[3] == '/' || path[3] == '\0')) {
        DIR *d = opendir(path);
        if (d == NULL) {
            return -1;
        }
        struct dirent *de;
        while ((de = readdir(d)) != NULL) {
            char full[400];
            struct stat st = {0};
            snprintf(full, sizeof(full), "%s/%s", path, de->d_name);
            (void)stat(full, &st);
            add_entry(de->d_name, de->d_type == DT_DIR, (uint32_t)st.st_size);
        }
        closedir(d);
    } else if (!fs_allowed(path, PURR_FS_MODE_OREAD) || purr_fs_list(purr_login_fs(), path, list_cb, NULL) != 0) {
        return -1;
    }
    qsort(s_d.files, (size_t)s_d.n_files, sizeof(entry_t), by_name);
    return 0;
}

static void join(const char *dir, const char *name, char *out, size_t cap)
{
    snprintf(out, cap, "%s%s%s", dir, strcmp(dir, "/") == 0 ? "" : "/", name);
}

static void size_text(uint32_t n, char *out, size_t cap)
{
    if (n < 1024) {
        snprintf(out, cap, "%u bytes", (unsigned)n);
    } else if (n < 1024 * 1024) {
        snprintf(out, cap, "%u KB", (unsigned)((n + 512) / 1024));
    } else {
        unsigned t = (unsigned)((n / 1024 * 10 + 512) / 1024);
        snprintf(out, cap, "%u.%u MB", t / 10, t % 10);
    }
}

static void parent_of(const char *path, char *out, size_t cap)
{
    if (strcmp(path, "/") == 0 || strcmp(path, "/sd") == 0) {
        out[0] = '\0';
        return;
    }
    snprintf(out, cap, "%s", path);
    char *slash = strrchr(out, '/');
    if (slash == out) {
        slash[1] = '\0';
    } else if (slash != NULL) {
        *slash = '\0';
    }
}

static void files_up(lv_event_t *e)
{
    (void)e;
    if (s_d.path[0] == '\0') {
        desk_home();
        return;
    }
    char up[sizeof(s_d.path)];
    parent_of(s_d.path, up, sizeof(up));
    files_page(up);
}

static void file_back(lv_event_t *e)
{
    (void)e;
    char dir[sizeof(s_d.path)];
    snprintf(dir, sizeof(dir), "%s", s_d.path);
    files_page(dir);
}

static void file_page(const char *path, const entry_t *f)
{
    lv_obj_t *b = desk_page(f->name, file_back);
    char size[24];
    size_text(f->size, size, sizeof(size));
    if (strncmp(path, "/etc/shadow", 11) == 0 || strncmp(path, "/etc/wifi", 9) == 0) {
        purr_ui_text(b, "Passwords are not shown.");
        return;
    }
    char *buf = heap_caps_malloc(PREVIEW_MAX + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    uint32_t got = 0, total = f->size;
    int ok = 0;
    if (buf != NULL && strncmp(path, "/sd/", 4) == 0) {
        FILE *fp = fopen(path, "rb");
        if (fp != NULL) {
            got = (uint32_t)fread(buf, 1, PREVIEW_MAX, fp);
            fclose(fp);
            ok = 1;
        }
    } else if (buf != NULL && fs_allowed(path, PURR_FS_MODE_OREAD)) {
        ok = purr_fs_read_at(purr_login_fs(), path, 0, buf, PREVIEW_MAX, &got, &total) == 0;
    }
    int text = ok;
    for (uint32_t i = 0; text && i < got; i++) {
        unsigned char c = (unsigned char)buf[i];
        text = c >= 32 || c == '\n' || c == '\r' || c == '\t';
    }
    if (!ok) {
        purr_ui_text(b, "Could not read this file.");
    } else if (!text) {
        wrapped(purr_ui_text(b, "Not a text file."));
        purr_ui_dim(b, size);
    } else {
        buf[got] = '\0';
        lv_obj_t *l = wrapped(lv_label_create(b));
        lv_obj_set_style_text_font(l, PURR_FONT(12), 0);
        purr_theme_apply(l, PURR_TH_TEXT);
        lv_label_set_text(l, buf);
        if (total > got) {
            lv_obj_t *n = wrapped(purr_ui_dim(b, ""));
            lv_label_set_text_fmt(n, "The first %u bytes of %s.", (unsigned)got, size);
        }
    }
    heap_caps_free(buf);
}

static void entry_clicked(lv_event_t *e)
{
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    if (i < 0 || i >= s_d.n_files) {
        return;
    }
    entry_t f = s_d.files[i];
    char full[sizeof(s_d.path)];
    join(s_d.path, f.name, full, sizeof(full));
    if (f.dir) {
        files_page(full);
    } else {
        file_page(full, &f);
    }
}

static void place_clicked(lv_event_t *e)
{
    files_page((const char *)lv_event_get_user_data(e));
}

static void files_page(const char *path)
{
    snprintf(s_d.path, sizeof(s_d.path), "%s", path);
    const char *name = strrchr(s_d.path, '/');
    lv_obj_t *b = desk_page(s_d.path[0] == '\0' ? "Files" : (name != NULL && name[1] != '\0' ? name + 1 : "Internal storage"), files_up);
    lv_obj_set_style_pad_row(b, 0, 0);
    if (s_d.path[0] == '\0') {
        purr_ui_row(b, "Internal storage", "Everything on this device", 1, place_clicked, (void *)"/");
        purr_ui_row(b, "SD card", "The card in this device", 1, place_clicked, (void *)"/sd");
        return;
    }
    if (s_d.files == NULL) {
        s_d.files = heap_caps_calloc(FILES_MAX, sizeof(entry_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    }
    if (s_d.files == NULL || read_dir(s_d.path) != 0) {
        purr_ui_text(b, "Could not open this folder.");
        return;
    }
    if (s_d.n_files == 0) {
        purr_ui_dim(b, "Empty.");
    }
    for (int i = 0; i < s_d.n_files; i++) {
        const entry_t *f = &s_d.files[i];
        char sub[24];
        if (f->dir) {
            snprintf(sub, sizeof(sub), "Folder");
        } else {
            size_text(f->size, sub, sizeof(sub));
        }
        purr_ui_row(b, f->name, sub, 1, entry_clicked, (void *)(intptr_t)i);
    }
    if (s_d.more > 0) {
        lv_obj_t *n = purr_ui_dim(b, "");
        lv_label_set_text_fmt(n, "%d more not listed: use the Terminal.", s_d.more);
    }
}

static void open_files(lv_event_t *e)
{
    (void)e;
    files_page("");
}

/* Meshtastic admin: the Meshtastic app, on this screen (its admin page manages the nodes). */
static void mesh_failed(const char *why)
{
    lv_obj_t *b = desk_page("Meshtastic admin", back_home);
    wrapped(purr_ui_text(b, why));
}

static void open_mesh(lv_event_t *e)
{
    (void)e;
    purr_ui_move_open("meshtastic", s_d.screen, 0, mesh_failed);
}

static void end_clicked(lv_event_t *e)
{
    (void)e;
    purr_take_event_t ev = PURR_TAKE_NOTHING;
    if (s_take.state == PURR_TAKE_ACTIVE) {
        ev = purr_takeover_stop_there(&s_take, s_take.peer);
    }
    if (ev == PURR_TAKE_END) {
        finish();
    }
}

static void desk_home(void)
{
    lv_obj_t *b = desk_page("Administrator", NULL);
    lv_obj_set_style_pad_row(b, 0, 0);
    purr_ui_row(b, "Terminal", "This device's command line", 1, open_terminal, NULL);
    purr_ui_row(b, "Files", "Storage and the SD card", 1, open_files, NULL);
    purr_ui_row(b, "Meshtastic admin", "Nodes you manage", 1, open_mesh, NULL);
    purr_ui_space(b, 8);
    purr_ui_button(b, "End session", end_clicked, NULL);
}

static void desk_deleted(lv_event_t *e)
{
    (void)e;
    desk_gone();
    s_d.screen = NULL;
    s_d.keys = NULL;
}

void purr_admin_build_desktop(lv_obj_t *screen, lv_group_t *keys)
{
    s_d.screen = screen;
    s_d.keys = keys;
    s_d.path[0] = '\0';
    lv_obj_add_event_cb(screen, desk_deleted, LV_EVENT_DELETE, NULL);
    desk_home();
}
