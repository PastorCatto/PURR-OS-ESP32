/* See purr_kitten.h. */
#include "purr_kitten.h"

#include <stdio.h>
#include <string.h>

static const char *const k_items[10] = {"Reinstall (keep my files)", "Repair the broken part", "Choose version or channel", "Choose the source", "Wi-Fi network",
                                        "Browse the SD card", "Show the log", "Security", "Wipe everything...", "Reboot"};
enum { H_REINSTALL, H_REPAIR, H_VERSION, H_SOURCE, H_NET, H_SD, H_LOG, H_SECURITY, H_WIPE, H_REBOOT };

/* ---- geometry ---- */

static purr_tui_rect_t dlg(const purr_kitten_t *kt)
{
    return kt->small ? (purr_tui_rect_t){1, 1, kt->cols - 2, kt->rows - 3} : (purr_tui_rect_t){1, 1, kt->cols - 2, 13};
}
static int pitch(const purr_kitten_t *kt) { return kt->small ? 2 : 1; }
static purr_tui_rect_t menu_rect(const purr_kitten_t *kt)
{
    purr_tui_rect_t d = dlg(kt);
    return (purr_tui_rect_t){d.x + 1, d.y + 2, d.w - 2, d.h - 3};
}
static purr_tui_look_t look(const purr_kitten_t *kt) { return (purr_tui_look_t){kt->style->dlg, kt->style->hot, kt->style->dlg}; }
static int btn_x(const purr_kitten_t *kt) { return dlg(kt).x + 2; }
static int btn_y(const purr_kitten_t *kt) { purr_tui_rect_t d = dlg(kt); return d.y + d.h - 3; }
static int is_key(const purr_tui_event_t *ev, int k) { return ev->type == PURR_TUI_EV_KEY && ev->key == k; }

static void set_msg(purr_kitten_t *kt, const char *s) { snprintf(kt->msg, sizeof(kt->msg), "%s", s != NULL ? s : ""); }

/* ---- state ---- */

static void go_home(purr_kitten_t *kt)
{
    kt->screen = PURR_KT_HOME;
    kt->job_running = 0;
    kt->note[0] = '\0';
}

static void fail(purr_kitten_t *kt, const char *what, const char *why)
{
    snprintf(kt->title, sizeof(kt->title), "%s", what);
    set_msg(kt, why);
    kt->job_running = 0;
    kt->screen = PURR_KT_ERROR;
}

static void run_job(purr_kitten_t *kt, purr_kt_job_t job)
{
    if (kt->ops->job_start(kt->ctx, job) != 0) {
        fail(kt, "Could not start", "");
        return;
    }
    kt->job = job;
    kt->screen = PURR_KT_RUN;
    kt->job_running = 1;
    kt->per_mille = -1;
    snprintf(kt->title, sizeof(kt->title), "%s", job == PURR_KT_JOB_WIPE ? "Wiping" : job == PURR_KT_JOB_REPAIR ? "Repairing" :
             job == PURR_KT_JOB_REINSTALL_KEEP ? "Reinstalling" : "Changing security");
    set_msg(kt, "Working");
}

static void open_confirm(purr_kitten_t *kt, purr_kt_job_t job)
{
    static const char *const go_repair[2] = {"Repair", "Cancel"}, *const go_re[2] = {"Reinstall", "Cancel"}, *const go_off[2] = {"Turn off", "Cancel"},
                             *const go_on[2] = {"Turn on", "Cancel"}, *const go_keep[2] = {"I understand", "Cancel"};
    kt->job = job;
    switch (job) {
    case PURR_KT_JOB_REPAIR: purr_tui_buttons_init(&kt->btn, go_repair, 2); break;
    case PURR_KT_JOB_DEV_OFF: purr_tui_buttons_init(&kt->btn, go_off, 2); break;
    case PURR_KT_JOB_DEV_ON_WIPE: purr_tui_buttons_init(&kt->btn, go_on, 2); kt->btn.focus = 1; break;
    case PURR_KT_JOB_DEV_ON_KEEP: purr_tui_buttons_init(&kt->btn, go_keep, 2); kt->btn.focus = 1; break;
    default: purr_tui_buttons_init(&kt->btn, go_re, 2); break;
    }
    kt->screen = PURR_KT_CONFIRM;
}

static void need_gate(purr_kitten_t *kt, purr_kt_screen_t target)
{
    if (kt->ops->gate_open(kt->ctx) && target == PURR_KT_WIPE) {
        kt->confirm_buf[0] = '\0';
        purr_tui_field_init(&kt->confirm, kt->confirm_buf, sizeof(kt->confirm_buf), 0);
        static const char *const wipe[2] = {"Wipe", "Cancel"};
        purr_tui_buttons_init(&kt->btn, wipe, 2);
        kt->btn.focus = 1;
        kt->gate_field = 0;
        kt->screen = PURR_KT_WIPE;
        return;
    }
    kt->after_gate = target;                              /* security always needs an administrator; wipe does unless the system is damaged */
    kt->user_buf[0] = kt->pass_buf[0] = '\0';
    purr_tui_field_init(&kt->user, kt->user_buf, sizeof(kt->user_buf), 0);
    purr_tui_field_init(&kt->pass, kt->pass_buf, sizeof(kt->pass_buf), 1);
    kt->gate_field = 0;
    kt->note[0] = '\0';
    kt->screen = PURR_KT_GATE;
}

static void fill_versions(purr_kitten_t *kt)
{
    int cur = 0;
    kt->n_ver = kt->ops->versions(kt->ctx, kt->ver, PURR_KT_MAX_VER, &cur);
    if (kt->n_ver < 0) {
        kt->n_ver = 0;
    }
    for (int i = 0; i < kt->n_ver; i++) {
        kt->ver_item[i] = kt->ver[i];
    }
    purr_tui_menu_init(&kt->list, kt->ver_item, kt->n_ver);
    kt->list.sel = cur >= 0 && cur < kt->n_ver ? cur : 0;
}

static const char *src_label(int i, int chosen, char *buf, size_t cap)
{
    static const char *const names[3] = {"Release channel, over Wi-Fi", "SD card  /purr-recovery", "Dev server"};
    snprintf(buf, cap, "(%c) %s", i == chosen ? '*' : ' ', names[i]);
    return buf;
}

static char s_src[3][40];
static const char *s_src_item[3];

static void fill_source(purr_kitten_t *kt)
{
    int n = kt->ops->dev_allowed(kt->ctx) ? 3 : 2;
    kt->source = kt->ops->get_source(kt->ctx);
    for (int i = 0; i < n; i++) {
        s_src_item[i] = src_label(i, kt->source, s_src[i], sizeof(s_src[i]));
    }
    int sel = kt->list.sel;
    purr_tui_menu_init(&kt->list, s_src_item, n);
    kt->list.sel = sel < n ? sel : 0;
}

static void fill_dir(purr_kitten_t *kt)
{
    kt->no_card = 0;
    int n = kt->ops->sd_list(kt->ctx, kt->path, kt->dir, PURR_KT_MAX_DIR);
    kt->n_dir = 0;
    if (n < 0) {
        kt->no_card = 1;
        return;
    }
    if (strcmp(kt->path, "/") != 0) {
        snprintf(kt->dir_item[kt->n_dir], sizeof(kt->dir_item[0]), "..");
        kt->n_dir++;
    }
    for (int i = 0; i < n && kt->n_dir <= PURR_KT_MAX_DIR; i++) {
        if (kt->dir[i].is_dir) {
            snprintf(kt->dir_item[kt->n_dir], sizeof(kt->dir_item[0]), "%.20s/", kt->dir[i].name);
        } else {
            snprintf(kt->dir_item[kt->n_dir], sizeof(kt->dir_item[0]), "%-16.16s %5u K", kt->dir[i].name, kt->dir[i].kb);
        }
        kt->n_dir++;
    }
    for (int i = 0; i < kt->n_dir; i++) {
        kt->dir_ptr[i] = kt->dir_item[i];
    }
    purr_tui_menu_init(&kt->list, kt->dir_ptr, kt->n_dir);
}

static void home_choose(purr_kitten_t *kt, int i)
{
    switch (i) {
    case H_REINSTALL: open_confirm(kt, PURR_KT_JOB_REINSTALL_KEEP); break;
    case H_REPAIR: open_confirm(kt, PURR_KT_JOB_REPAIR); break;
    case H_VERSION:
        fill_versions(kt);
        kt->screen = PURR_KT_VERSION;
        break;
    case H_SOURCE:
        kt->list.sel = kt->ops->get_source(kt->ctx);
        fill_source(kt);
        kt->screen = PURR_KT_SOURCE;
        break;
    case H_NET:
        purr_bk_init(&kt->net, kt->net.ops, kt->net.ctx, kt->style, kt->cols, kt->rows, kt->small);
        kt->net.app_title = "KittenOS 2  Recovery";
        purr_bk_open_wifi(&kt->net);
        kt->screen = PURR_KT_NET;
        break;
    case H_SD:
        snprintf(kt->path, sizeof(kt->path), "/");
        fill_dir(kt);
        kt->screen = PURR_KT_SD;
        break;
    case H_LOG:
        kt->log_top = 0;
        kt->screen = PURR_KT_LOG;
        break;
    case H_SECURITY: need_gate(kt, PURR_KT_SECURITY); break;
    case H_WIPE: need_gate(kt, PURR_KT_WIPE); break;
    case H_REBOOT: kt->ops->reboot(kt->ctx); break;
    default: break;
    }
}

void purr_kitten_init(purr_kitten_t *kt, const purr_kitten_ops_t *ops, void *ctx, const purr_bk_ops_t *net_ops, void *net_ctx, const purr_bk_style_t *style,
                      int cols, int rows, int small)
{
    memset(kt, 0, sizeof(*kt));
    kt->ops = ops;
    kt->ctx = ctx;
    kt->style = style;
    kt->cols = cols;
    kt->rows = rows;
    kt->small = small;
    kt->net.ops = net_ops;
    kt->net.ctx = net_ctx;
    for (int i = 0; i < 10; i++) {
        kt->home_item[i] = k_items[i];
    }
    purr_tui_menu_init(&kt->home, kt->home_item, 10);
    kt->screen = PURR_KT_HOME;
}

/* ---- events ---- */

static void event_security(purr_kitten_t *kt, const purr_tui_event_t *ev)
{
    if (is_key(ev, PURR_TUI_K_ESC)) {
        go_home(kt);
        return;
    }
    if (kt->ops->hardened(kt->ctx)) {
        if (is_key(ev, PURR_TUI_K_ENTER)) {
            go_home(kt);
        }
        return;
    }
    if (purr_tui_menu_event(&kt->list, menu_rect(kt), pitch(kt), ev) == PURR_TUI_ACT_ACTIVATED) {
        if (kt->ops->dev_mode(kt->ctx)) {
            open_confirm(kt, PURR_KT_JOB_DEV_OFF);
        } else {
            open_confirm(kt, kt->list.sel == 0 ? PURR_KT_JOB_DEV_ON_WIPE : PURR_KT_JOB_DEV_ON_KEEP);
        }
    }
}

static void open_security(purr_kitten_t *kt)
{
    static const char *const on[2] = {"Turn on developer mode (wipes first)", "Turn on, keep my data"}, *const off[1] = {"Restore full security"};
    if (kt->ops->dev_mode(kt->ctx)) {
        purr_tui_menu_init(&kt->list, off, 1);
    } else {
        purr_tui_menu_init(&kt->list, on, 2);
    }
    kt->screen = PURR_KT_SECURITY;
}

/* A text field is taking the keys: backspace deletes there, and goes back everywhere else (the T-Deck has no Esc key). */
static int in_field(const purr_kitten_t *kt)
{
    return kt->screen == PURR_KT_GATE || kt->screen == PURR_KT_NET || (kt->screen == PURR_KT_WIPE && kt->gate_field == 0);   /* the Wi-Fi pages decide for themselves */
}

void purr_kitten_event(purr_kitten_t *kt, const purr_tui_event_t *ev)
{
    purr_tui_event_t back;
    if (ev->type == PURR_TUI_EV_KEY && ev->key == PURR_TUI_K_BACKSPACE && !in_field(kt)) {
        back = *ev;
        back.key = PURR_TUI_K_ESC;
        ev = &back;
    }
    switch (kt->screen) {
    case PURR_KT_HOME:
        if (purr_tui_menu_event(&kt->home, menu_rect(kt), pitch(kt), ev) == PURR_TUI_ACT_ACTIVATED) {
            home_choose(kt, kt->home.sel);
        }
        break;
    case PURR_KT_CONFIRM:
        if (is_key(ev, PURR_TUI_K_ESC)) {
            go_home(kt);
        } else if (purr_tui_buttons_event(&kt->btn, btn_x(kt), btn_y(kt), ev) == PURR_TUI_ACT_ACTIVATED) {
            if (kt->btn.focus == 1) {
                go_home(kt);
            } else {
                run_job(kt, kt->job);
            }
        }
        break;
    case PURR_KT_GATE:
        if (is_key(ev, PURR_TUI_K_TAB)) {
            kt->gate_field = !kt->gate_field;
            break;
        } else {
            purr_tui_rect_t d = dlg(kt);
            int act = kt->gate_field == 0 ? purr_tui_field_event(&kt->user, d.x + 2, d.y + 3, 20, ev)
                                          : purr_tui_field_event(&kt->pass, d.x + 2, d.y + 6, 20, ev);
            if (act == PURR_TUI_ACT_CANCEL) {
                go_home(kt);
            } else if (act == PURR_TUI_ACT_ACTIVATED) {
                if (kt->gate_field == 0) {
                    kt->gate_field = 1;
                } else if (kt->ops->check_admin(kt->ctx, kt->user_buf, kt->pass_buf) == 0) {
                    kt->pass_buf[0] = '\0';                      /* the password is not kept */
                    if (kt->after_gate == PURR_KT_WIPE) {
                        kt->confirm_buf[0] = '\0';
                        purr_tui_field_init(&kt->confirm, kt->confirm_buf, sizeof(kt->confirm_buf), 0);
                        static const char *const wipe[2] = {"Wipe", "Cancel"};
                        purr_tui_buttons_init(&kt->btn, wipe, 2);
                        kt->btn.focus = 1;
                        kt->gate_field = 0;
                        kt->screen = PURR_KT_WIPE;
                    } else {
                        open_security(kt);
                    }
                } else {
                    snprintf(kt->note, sizeof(kt->note), "Not an administrator.");
                    kt->pass_buf[0] = '\0';
                    purr_tui_field_init(&kt->pass, kt->pass_buf, sizeof(kt->pass_buf), 1);
                }
            }
        }
        break;
    case PURR_KT_VERSION:
        if (is_key(ev, PURR_TUI_K_ESC)) {
            go_home(kt);
        } else if (purr_tui_menu_event(&kt->list, menu_rect(kt), pitch(kt), ev) == PURR_TUI_ACT_ACTIVATED) {
            kt->ops->set_version(kt->ctx, kt->list.sel);
            go_home(kt);
        }
        break;
    case PURR_KT_SOURCE:
        if (is_key(ev, PURR_TUI_K_ESC)) {
            go_home(kt);
        } else if (purr_tui_menu_event(&kt->list, menu_rect(kt), pitch(kt), ev) == PURR_TUI_ACT_ACTIVATED) {
            kt->ops->set_source(kt->ctx, kt->list.sel);
            fill_source(kt);
        }
        break;
    case PURR_KT_NET:
        purr_bk_event(&kt->net, ev);
        if (kt->net.exited) {
            go_home(kt);
        }
        break;
    case PURR_KT_SD:
        if (is_key(ev, PURR_TUI_K_ESC) || kt->no_card) {
            if (is_key(ev, PURR_TUI_K_ESC) || is_key(ev, PURR_TUI_K_ENTER)) {
                go_home(kt);
            }
        } else if (purr_tui_menu_event(&kt->list, menu_rect(kt), pitch(kt), ev) == PURR_TUI_ACT_ACTIVATED) {
            int i = kt->list.sel;
            int up = strcmp(kt->path, "/") != 0 && i == 0;
            int di = strcmp(kt->path, "/") != 0 ? i - 1 : i;
            if (up) {
                char *slash = strrchr(kt->path, '/');
                if (slash == kt->path) {
                    kt->path[1] = '\0';
                } else {
                    *slash = '\0';
                }
                fill_dir(kt);
            } else if (di >= 0 && di < PURR_KT_MAX_DIR && kt->dir[di].is_dir) {
                size_t n = strlen(kt->path);
                snprintf(kt->path + n, sizeof(kt->path) - n, "%s%s", n > 1 ? "/" : "", kt->dir[di].name);
                fill_dir(kt);
            }
        }
        break;
    case PURR_KT_LOG:
        if (is_key(ev, PURR_TUI_K_ESC)) {
            go_home(kt);
        } else if (is_key(ev, PURR_TUI_K_UP) && kt->log_top > 0) {
            kt->log_top--;
        } else if (is_key(ev, PURR_TUI_K_DOWN)) {
            char line[48];
            if (kt->ops->log_line(kt->ctx, kt->log_top + 1, line, sizeof(line))) {
                kt->log_top++;
            }
        }
        break;
    case PURR_KT_SECURITY:
        event_security(kt, ev);
        break;
    case PURR_KT_WIPE: {
        purr_tui_rect_t d = dlg(kt);
        if (is_key(ev, PURR_TUI_K_TAB)) {
            kt->gate_field = !kt->gate_field;
        } else if (kt->gate_field == 0) {
            int act = purr_tui_field_event(&kt->confirm, d.x + 2, d.y + 6, 12, ev);
            if (act == PURR_TUI_ACT_ACTIVATED) {
                kt->gate_field = 1;
            } else if (act == PURR_TUI_ACT_CANCEL) {
                go_home(kt);
            }
        } else if (is_key(ev, PURR_TUI_K_ESC)) {
            go_home(kt);
        } else if (purr_tui_buttons_event(&kt->btn, d.x + 2, d.y + 8, ev) == PURR_TUI_ACT_ACTIVATED) {
            if (kt->btn.focus == 1) {
                go_home(kt);
            } else if (strcmp(kt->confirm_buf, "ERASE") != 0) {
                snprintf(kt->note, sizeof(kt->note), "Type ERASE first.");
                kt->gate_field = 0;
                kt->btn.focus = 1;                              /* back to Cancel: Enter alone never wipes */
            } else {
                run_job(kt, PURR_KT_JOB_WIPE);
            }
        }
        break;
    }
    case PURR_KT_RUN:
        break;
    case PURR_KT_DONE:
        if (is_key(ev, PURR_TUI_K_ENTER) || is_key(ev, PURR_TUI_K_ESC)) {
            if (kt->restarts) {
                kt->ops->reboot(kt->ctx);
            } else {
                go_home(kt);
            }
        }
        break;
    case PURR_KT_ERROR:
        if (is_key(ev, PURR_TUI_K_ENTER) || is_key(ev, PURR_TUI_K_ESC)) {
            go_home(kt);
        }
        break;
    }
}

void purr_kitten_tick(purr_kitten_t *kt, uint32_t dt_ms)
{
    if (kt->screen == PURR_KT_NET) {
        purr_bk_tick(&kt->net, dt_ms);
        return;
    }
    if (kt->screen == PURR_KT_DONE && kt->restarts) {
        if (kt->reboot_wait_ms <= (int)dt_ms) {
            kt->restarts = 0;
            kt->ops->reboot(kt->ctx);
        } else {
            kt->reboot_wait_ms -= (int)dt_ms;
        }
        return;
    }
    if (!kt->job_running) {
        return;
    }
    char msg[64] = "";
    int pm = -1;
    int r = kt->ops->job_poll(kt->ctx, kt->job, msg, sizeof(msg), &pm);
    if (msg[0] != '\0') {
        set_msg(kt, msg);
    }
    if (pm >= 0) {
        kt->per_mille = pm > 1000 ? 1000 : pm;
    }
    if (r < 0) {
        return;
    }
    kt->job_running = 0;
    if (r == 1) {
        char why[64];
        snprintf(why, sizeof(why), "%s", kt->msg);
        fail(kt, "That did not work", why);
        return;
    }
    kt->restarts = 1;                                             /* every one of these ends in a restart: the trust or the system changed */
    kt->reboot_wait_ms = 4000;
    set_msg(kt, "Done. Restarting...");
    kt->screen = PURR_KT_DONE;
}

/* ---- drawing ---- */

static void keys(const purr_kitten_t *kt, purr_tui_t *t, const char *a, const char *b)
{
    const purr_bk_style_t *st = kt->style;
    if (kt->small) {
        const char *k[2] = {"Next", "Pick"}, *l[2] = {" ", " "};
        purr_tui_keybar(t, t->rows - 1, st->key, st->keyhot, k, l, 2);
    } else {
        const char *k[4] = {"Enter", "Esc", "\x18\x19", "F1"}, *l[4] = {a, b, "Move", "Help"};
        purr_tui_keybar(t, t->rows - 1, st->key, st->keyhot, k, l, 4);
    }
}

static void list_draw(const purr_kitten_t *kt, purr_tui_t *t, const purr_tui_menu_t *m)
{
    purr_tui_rect_t r = menu_rect(kt);
    purr_tui_menu_draw(t, m, r, pitch(kt), look(kt));
    purr_tui_text(t, r.x + r.w - 3, r.y + (m->sel - m->top) * pitch(kt), "\x1A", kt->style->hot);
}

void purr_kitten_draw(const purr_kitten_t *kt, purr_tui_t *t)
{
    const purr_bk_style_t *st = kt->style;
    if (kt->screen == PURR_KT_NET) {
        purr_bk_draw(&kt->net, t);
        return;
    }
    purr_tui_clear(t, st->desk);
    purr_tui_fill(t, (purr_tui_rect_t){0, 0, t->cols, 1}, ' ', st->bar);
    purr_tui_text(t, 1, 0, "KittenOS 2  Recovery", st->bar);
    purr_tui_rect_t d = dlg(kt);
    int x = d.x + 2, y = d.y + 2;
    switch (kt->screen) {
    case PURR_KT_HOME: {
        purr_tui_dialog(t, d, "What do you want to do?", st->dlg, st->dlg_title);
        const char *why = kt->ops->reason(kt->ctx);
        if (why != NULL) {
            purr_tui_text_n(t, x, d.y + 1, why, d.w - 4, st->warn);
        }
        list_draw(kt, t, &kt->home);
        keys(kt, t, "Select", "Back");
        break;
    }
    case PURR_KT_CONFIRM: {
        purr_tui_dialog(t, d, "Are you sure?", st->dlg, st->dlg_title);
        const char *l1 = "Reinstall PURR OS.", *l2 = "Your files and accounts stay.";
        uint8_t a2 = st->dlg;
        switch (kt->job) {
        case PURR_KT_JOB_REPAIR: l1 = "Repair the part that is broken."; l2 = "Your files stay."; break;
        case PURR_KT_JOB_DEV_OFF: l1 = "Turn developer mode off."; l2 = "Full security comes back."; break;
        case PURR_KT_JOB_DEV_ON_WIPE: l1 = "Developer mode lets unsigned"; l2 = "code run. Your files are wiped."; a2 = st->warn; break;
        case PURR_KT_JOB_DEV_ON_KEEP: l1 = "Developer mode lets unsigned"; l2 = "code run. Your files stay."; a2 = st->warn; break;
        default: break;
        }
        purr_tui_text_n(t, x, y, l1, d.w - 4, st->dlg);
        purr_tui_text_n(t, x, y + 1, l2, d.w - 4, a2);
        purr_tui_buttons_draw(t, &kt->btn, btn_x(kt), btn_y(kt), look(kt));
        keys(kt, t, "Select", "Back");
        break;
    }
    case PURR_KT_GATE:
        purr_tui_dialog(t, d, "Administrator", st->dlg, st->dlg_title);
        purr_tui_text(t, x, d.y + 2, "Name", st->dlg);
        purr_tui_field_draw(t, &kt->user, x, d.y + 3, 20, kt->gate_field == 0, look(kt));
        purr_tui_text(t, x, d.y + 5, "Password", st->dlg);
        purr_tui_field_draw(t, &kt->pass, x, d.y + 6, 20, kt->gate_field == 1, look(kt));
        if (kt->note[0]) {
            purr_tui_text_n(t, x, d.y + 8, kt->note, d.w - 4, st->warn);
        }
        keys(kt, t, "Next", "Back");
        break;
    case PURR_KT_VERSION:
        purr_tui_dialog(t, d, "Version or channel", st->dlg, st->dlg_title);
        list_draw(kt, t, &kt->list);
        keys(kt, t, "Select", "Back");
        break;
    case PURR_KT_SOURCE:
        purr_tui_dialog(t, d, "Where from?", st->dlg, st->dlg_title);
        list_draw(kt, t, &kt->list);
        keys(kt, t, "Choose", "Back");
        break;
    case PURR_KT_SD:
        purr_tui_dialog(t, d, "SD card (read only)", st->dlg, st->dlg_title);
        if (kt->no_card) {
            purr_tui_text(t, x, y, "No SD card found.", st->warn);
        } else {
            purr_tui_text_n(t, d.x + 2, d.y + 1, kt->path, d.w - 4, st->dlg_title);
            list_draw(kt, t, &kt->list);
        }
        keys(kt, t, "Open", "Back");
        break;
    case PURR_KT_LOG: {
        purr_tui_dialog(t, d, "Log", st->dlg, st->dlg_title);
        int rows = d.h - 3;
        for (int i = 0; i < rows; i++) {
            char line[48];
            if (!kt->ops->log_line(kt->ctx, kt->log_top + i, line, sizeof(line))) {
                break;
            }
            purr_tui_text_n(t, d.x + 2, d.y + 1 + i, line, d.w - 4, st->dlg);
        }
        keys(kt, t, "Scroll", "Back");
        break;
    }
    case PURR_KT_SECURITY:
        purr_tui_dialog(t, d, "Security", st->dlg, st->dlg_title);
        if (kt->ops->hardened(kt->ctx)) {
            purr_tui_text(t, x, y, "This device is hardened.", st->dlg_title);
            purr_tui_text(t, x, y + 2, "Security cannot be weakened", st->dlg);
            purr_tui_text(t, x, y + 3, "here. Only a reflash changes it.", st->dlg);
        } else {
            purr_tui_text(t, d.x + 2, d.y + 1, kt->ops->dev_mode(kt->ctx) ? "Developer mode is ON." : "Full security is on.",
                          kt->ops->dev_mode(kt->ctx) ? st->warn : st->dlg_title);
            purr_tui_rect_t r = menu_rect(kt);
            r.y += 1;
            purr_tui_menu_draw(t, &kt->list, r, pitch(kt), look(kt));
        }
        keys(kt, t, "Select", "Back");
        break;
    case PURR_KT_WIPE:
        purr_tui_dialog(t, d, "Wipe everything?", st->dlg, st->dlg_title);
        purr_tui_text(t, x, d.y + 1, "This erases your files,", st->warn);
        purr_tui_text(t, x, d.y + 2, "accounts and settings for good.", st->warn);
        purr_tui_text(t, x, d.y + 4, "Type ERASE to go on:", st->dlg);
        purr_tui_field_draw(t, &kt->confirm, x, d.y + 6 - 1 + 1, 12, kt->gate_field == 0, look(kt));
        if (kt->note[0]) {
            purr_tui_text_n(t, x + 14, d.y + 6, kt->note, d.w - 18, st->warn);
        }
        purr_tui_buttons_draw(t, &kt->btn, x, d.y + 8, look(kt));
        keys(kt, t, "Select", "Back");
        break;
    case PURR_KT_RUN:
        purr_tui_dialog(t, d, kt->title, st->dlg, st->dlg_title);
        purr_tui_text_n(t, x, y, kt->msg, d.w - 4, st->dlg);
        if (kt->per_mille >= 0) {
            char n[16];
            int pct = kt->per_mille > 1000 ? 100 : kt->per_mille / 10;
            purr_tui_hbar(t, x, y + 3, d.w - 10, kt->per_mille, 1000, st->dlg_title);
            snprintf(n, sizeof(n), "%3d%%", pct);
            purr_tui_text(t, d.x + d.w - 7, y + 3, n, st->dlg_title);
        }
        purr_tui_text(t, x, y + 6, "Do not switch off.", st->warn);
        break;
    case PURR_KT_DONE:
        purr_tui_dialog(t, d, "Done", st->dlg, st->dlg_title);
        purr_tui_text_n(t, x, y, kt->msg, d.w - 4, st->dlg_title);
        keys(kt, t, "Continue", "Back");
        break;
    case PURR_KT_ERROR:
        purr_tui_dialog(t, d, "Something went wrong", st->dlg, st->dlg_title);
        purr_tui_text_n(t, x, y, kt->title, d.w - 4, st->warn);
        purr_tui_text_n(t, x, y + 2, kt->msg, d.w - 4, st->dlg);
        keys(kt, t, "Back", "Back");
        break;
    case PURR_KT_NET:
        break;
    }
}
