/* See purr_bk.h. */
#include "purr_bk.h"

#include <stdio.h>
#include <string.h>

#define A(fg, bg) PURR_TUI_ATTR(fg, bg)

const purr_bk_style_t purr_bk_style_dos = {
    A(PURR_TUI_LCYAN, PURR_TUI_BLUE), A(PURR_TUI_BLACK, PURR_TUI_LGREY), A(PURR_TUI_BLACK, PURR_TUI_LGREY), A(PURR_TUI_WHITE, PURR_TUI_LGREY),
    A(PURR_TUI_WHITE, PURR_TUI_BLACK), A(PURR_TUI_RED, PURR_TUI_LGREY), A(PURR_TUI_BLACK, PURR_TUI_CYAN), A(PURR_TUI_RED, PURR_TUI_CYAN)};
const purr_bk_style_t purr_bk_style_phosphor = {
    A(PURR_TUI_LGREY, PURR_TUI_BLACK), A(PURR_TUI_BLACK, PURR_TUI_LGREY), A(PURR_TUI_BLACK, PURR_TUI_LGREY), A(PURR_TUI_WHITE, PURR_TUI_LGREY),
    A(PURR_TUI_WHITE, PURR_TUI_BLACK), A(PURR_TUI_WHITE, PURR_TUI_BLACK), A(PURR_TUI_BLACK, PURR_TUI_LGREY), A(PURR_TUI_WHITE, PURR_TUI_LGREY)};
const purr_bk_style_t purr_bk_style_paper = {
    A(PURR_TUI_LGREY, PURR_TUI_BLACK), A(PURR_TUI_BLACK, PURR_TUI_LGREY), A(PURR_TUI_LGREY, PURR_TUI_BLACK), A(PURR_TUI_LGREY, PURR_TUI_BLACK),
    A(PURR_TUI_BLACK, PURR_TUI_LGREY), A(PURR_TUI_LGREY, PURR_TUI_BLACK), A(PURR_TUI_BLACK, PURR_TUI_LGREY), A(PURR_TUI_BLACK, PURR_TUI_LGREY)};

static const char *const k_home_full[5] = {"Restore over Wi-Fi", "Restore from the SD card", "Harden this device", "More control (KittenOS)", "Reboot"};
static const char *const k_home_wired[5] = {"Restore over the network", "Restore from the SD card", "Harden this device", "More control (KittenOS)", "Reboot"};
static const char *const k_home_small[5] = {"Wi-Fi restore", "SD card restore", "Harden", "KittenOS", "Reboot"};

#define HOME_WIFI 0
#define HOME_SD 1
#define HOME_HARDEN 2
#define HOME_KITTEN 3
#define HOME_REBOOT 4
#define HOME_WEAKEN 6                                            /* only when the system failed its check and the device is not hardened */
#define HOME_DEV 5                                               /* not in the fixed rows: added only when the system allows a dev server */

static const char *const k_dev_item[2] = {"Use a dev server", "Dev server"};

/* ---- geometry: the same for drawing and for events ---- */

static purr_tui_rect_t dlg_rect(const purr_bk_t *bk)
{
    return bk->small ? (purr_tui_rect_t){1, 2, bk->cols - 3, 17} : (purr_tui_rect_t){2, 1, bk->cols - 4, 12};
}

static int pitch_of(const purr_bk_t *bk) { return bk->small ? 2 : 1; }

static purr_tui_look_t look_of(const purr_bk_t *bk)
{
    return (purr_tui_look_t){bk->style->dlg, bk->style->hot, bk->style->dlg};
}

static purr_tui_rect_t home_rect(const purr_bk_t *bk)
{
    purr_tui_rect_t d = dlg_rect(bk);
    return (purr_tui_rect_t){d.x + 1, d.y + 4, d.w - 2, bk->small ? 12 : 6};
}

static purr_tui_rect_t list_rect(const purr_bk_t *bk)
{
    purr_tui_rect_t d = dlg_rect(bk);
    return (purr_tui_rect_t){d.x + 1, d.y + 1, d.w - 2, bk->small ? 12 : 5};
}

/* The version pages use a taller frame on the full layout: a header line, the list, two footer lines. */
static purr_tui_rect_t ver_rect(const purr_bk_t *bk)
{
    return bk->small ? dlg_rect(bk) : (purr_tui_rect_t){1, 1, bk->cols - 2, 13};
}

static purr_tui_rect_t ver_list_rect(const purr_bk_t *bk)
{
    purr_tui_rect_t d = ver_rect(bk);
    return (purr_tui_rect_t){d.x + 1, d.y + 3, d.w - 2, bk->small ? 12 : 6};
}

static int older_btn_y(const purr_bk_t *bk) { purr_tui_rect_t d = ver_rect(bk); return d.y + d.h - 3; }

static int btn_x(const purr_bk_t *bk) { return dlg_rect(bk).x + 2; }
static int btn_y(const purr_bk_t *bk) { purr_tui_rect_t d = dlg_rect(bk); return d.y + d.h - 3; }

/* The harden page has its own frame (a taller one on the full layout). */
static purr_tui_rect_t harden_rect(const purr_bk_t *bk)
{
    return bk->small ? dlg_rect(bk) : (purr_tui_rect_t){1, 1, bk->cols - 2, 13};
}

/* ---- state ---- */

static void set_msg(purr_bk_t *bk, const char *s)
{
    snprintf(bk->msg, sizeof(bk->msg), "%s", s != NULL ? s : "");
}

static void go_home(purr_bk_t *bk)
{
    if (bk->embedded) {
        bk->exited = 1;                                  /* KittenOS takes the screen back */
    }
    bk->screen = PURR_BK_HOME;
    bk->job_running = 0;
    bk->after_connect = 0;
    bk->lock_net = 0;
    bk->dev_net = 0;
    bk->note[0] = '\0';
}

static void run_page(purr_bk_t *bk, purr_bk_job_t job, const char *title, const char *first_msg)
{
    bk->job = job;
    bk->screen = PURR_BK_RUN;
    bk->job_running = 1;
    bk->per_mille = -1;
    snprintf(bk->title, sizeof(bk->title), "%s", title);
    set_msg(bk, first_msg);
}

static void fail(purr_bk_t *bk, const char *what, const char *why)
{
    snprintf(bk->title, sizeof(bk->title), "%s", what);           /* the headline, and below it the reason */
    set_msg(bk, why);
    bk->job_running = 0;
    bk->screen = PURR_BK_ERROR;
}

static int start(purr_bk_t *bk, purr_bk_job_t job, const char *a, const char *b, const char *title, const char *first_msg)
{
    if (bk->ops->job_start(bk->ctx, job, a, b) != 0) {
        fail(bk, "Could not start", "");
        return -1;
    }
    run_page(bk, job, title, first_msg);
    return 0;
}

static void open_sd(purr_bk_t *bk)
{
    static const char *const found[2] = {"Restore", "Back"}, *const none[2] = {"Retry", "Back"}, *const unsigned_only[1] = {"Back"};
    memset(&bk->sd, 0, sizeof(bk->sd));
    bk->ops->sd_status(bk->ctx, &bk->sd);
    if (bk->sd.found && !bk->sd.all_signed) {
        purr_tui_buttons_init(&bk->btn, unsigned_only, 1);
    } else {
        purr_tui_buttons_init(&bk->btn, bk->sd.found ? found : none, 2);
    }
    bk->screen = PURR_BK_SD;
}

static void open_harden(purr_bk_t *bk)
{
    static const char *const found[2] = {"Harden", "Cancel"}, *const none[3] = {"SD card", "Wi-Fi", "Back"}, *const already[1] = {"Back"};
    bk->lock = bk->ops->lock_status(bk->ctx);
    bk->note[0] = '\0';
    bk->confirm_buf[0] = '\0';
    purr_tui_field_init(&bk->confirm, bk->confirm_buf, sizeof(bk->confirm_buf), 0);
    bk->hfocus = 0;
    if (bk->lock == PURR_BK_LOCK_ALREADY) {
        purr_tui_buttons_init(&bk->btn, already, 1);
    } else if (bk->lock == PURR_BK_LOCK_FOUND) {
        purr_tui_buttons_init(&bk->btn, found, 2);
        bk->btn.focus = 1;                             /* Cancel is the default button: Enter alone never hardens */
    } else {
        purr_tui_buttons_init(&bk->btn, none, 3);
        bk->hfocus = 1;
    }
    bk->screen = PURR_BK_HARDEN;
}

static const char *signal_bars(int rssi)
{
    return rssi > -55 ? "\xFE\xFE\xFE\xFE" : rssi > -65 ? "\xFE\xFE\xFE" : rssi > -75 ? "\xFE\xFE" : "\xFE";
}

static void fill_wifi_list(purr_bk_t *bk)
{
    int w = bk->small ? 13 : 22;
    for (int i = 0; i < bk->n_ap; i++) {
        snprintf(bk->label[i], sizeof(bk->label[i]), "%-*.*s %s", w, w, bk->ap[i].ssid, signal_bars(bk->ap[i].rssi));
        bk->item[i] = bk->label[i];
    }
    purr_tui_menu_init(&bk->wifi, bk->item, bk->n_ap);
}

static void open_wifi_scan(purr_bk_t *bk)
{
    start(bk, PURR_BK_JOB_SCAN, NULL, NULL, "Wi-Fi", "Looking for networks");
    if (bk->screen == PURR_BK_RUN) {
        bk->screen = PURR_BK_SCANNING;
    }
}

static void open_weaken(purr_bk_t *bk)
{
    static const char *const b[2] = {"Weaken", "Cancel"}, *const narrow[2] = {"Yes", "No"};      /* 25 columns: the title asks the question */
    purr_tui_buttons_init(&bk->btn, bk->small ? narrow : b, 2);
    bk->btn.focus = 1;                                  /* Cancel is the default: Enter alone never weakens */
    bk->screen = PURR_BK_WEAKEN;
}

/* The network is up and the owner asked to restore it: offer the versions, or (no picker) restore the usual source at once. */
static void restore_net(purr_bk_t *bk, const char *first_msg)
{
    if (bk->ops->version_results != NULL && bk->ops->pick_version != NULL) {
        start(bk, PURR_BK_JOB_VERSIONS, NULL, NULL, "Versions", "Looking for versions");
    } else {
        start(bk, PURR_BK_JOB_RESTORE_NET, NULL, NULL, "Restoring", first_msg);
    }
}

static const char *installed_text(const purr_bk_t *bk)
{
    return bk->ops->installed_version != NULL ? bk->ops->installed_version(bk->ctx) : NULL;
}

static void open_versions(purr_bk_t *bk)
{
    int n = 0, legacy = 0;
    for (int i = 0; i < bk->n_ver; i++) {
        const purr_bk_ver_t *v = &bk->ver[i];
        if (v->legacy) {
            legacy = 1;
            continue;
        }
        snprintf(bk->ver_label[n], sizeof(bk->ver_label[n]), bk->small ? "%-7.11s %.11s" : "%-9.11s %.11s", v->name,
                 v->version[0] ? v->version : "none yet");
        bk->ver_map[n++] = i;
    }
    if (legacy) {
        snprintf(bk->ver_label[n], sizeof(bk->ver_label[n]), "%s", bk->small ? "Legacy" : "Legacy versions");
        bk->ver_map[n++] = -1;
    }
    snprintf(bk->ver_label[n], sizeof(bk->ver_label[n]), "Back");
    bk->ver_map[n++] = -2;
    for (int i = 0; i < n; i++) {
        bk->ver_item[i] = bk->ver_label[i];
    }
    purr_tui_menu_init(&bk->vm, bk->ver_item, n);
    bk->note[0] = '\0';
    bk->screen = PURR_BK_VERSIONS;
}

static void open_legacy(purr_bk_t *bk)
{
    int n = 0;
    for (int i = 0; i < bk->n_ver; i++) {
        if (bk->ver[i].legacy) {
            snprintf(bk->legacy_label[n], sizeof(bk->legacy_label[n]), "%s %.11s", bk->ver[i].name, bk->ver[i].version);
            bk->legacy_map[n++] = i;
        }
    }
    snprintf(bk->legacy_label[n], sizeof(bk->legacy_label[n]), "Back");
    bk->legacy_map[n++] = -2;
    for (int i = 0; i < n; i++) {
        bk->legacy_item[i] = bk->legacy_label[i];
    }
    purr_tui_menu_init(&bk->lm, bk->legacy_item, n);
    bk->screen = PURR_BK_LEGACY;
}

/* A version older than the installed one (or below the floor): say what it costs first. Cancel is the default, so Enter alone never goes back. */
static void open_older(purr_bk_t *bk, int idx, int code, purr_bk_screen_t from)
{
    static const char *const ok[1] = {"OK"};
    bk->pick = idx;
    bk->pick_code = code;
    bk->older_from = from;
    if (code == PURR_PICK_HARDENED) {
        purr_tui_buttons_init(&bk->btn, ok, 1);
    } else {
        snprintf(bk->older_install, sizeof(bk->older_install), "%s", bk->small ? "Yes" : code == PURR_PICK_WEAKEN ? "Weaken, install" : "Install");
        bk->older_btn[0] = bk->older_install;
        bk->older_btn[1] = bk->small ? "No" : "Cancel";
        purr_tui_buttons_init(&bk->btn, bk->older_btn, 2);
        bk->btn.focus = 1;
    }
    bk->screen = PURR_BK_OLDER;
}

static void choose_version(purr_bk_t *bk, int idx, purr_bk_screen_t from)
{
    if (bk->ver[idx].version[0] == '\0') {
        snprintf(bk->note, sizeof(bk->note), "%s", bk->small ? "Nothing there yet." : "Nothing published there yet.");
        return;
    }
    int r = bk->ops->pick_version(bk->ctx, idx);
    if (r == PURR_PICK_OK) {
        start(bk, PURR_BK_JOB_RESTORE_NET, NULL, NULL, "Restoring", "Reading KittenOS");
    } else if (r == PURR_PICK_OLDER || r == PURR_PICK_WEAKEN || r == PURR_PICK_HARDENED) {
        open_older(bk, idx, r, from);
    } else {
        fail(bk, "Could not use it", "Try another version.");
    }
}

static void home_choose(purr_bk_t *bk, int i)
{
    switch (i) {
    case HOME_WIFI:
        if (bk->ops->wired(bk->ctx)) {
            restore_net(bk, "Reading KittenOS");
        } else {
            bk->after_connect = 1;
            open_wifi_scan(bk);
        }
        break;
    case HOME_SD:
        open_sd(bk);
        break;
    case HOME_HARDEN:
        open_harden(bk);
        break;
    case HOME_WEAKEN:
        open_weaken(bk);
        break;
    case HOME_KITTEN:
        bk->ops->start_kitten(bk->ctx);
        break;
    case HOME_REBOOT:
        bk->ops->reboot(bk->ctx);
        break;
    case HOME_DEV:
        if (bk->ops->wired(bk->ctx)) {
            start(bk, PURR_BK_JOB_DEVSCAN, NULL, NULL, "Dev server", "Looking for a dev server");
        } else {
            bk->after_connect = 1;
            bk->dev_net = 1;
            open_wifi_scan(bk);
        }
        break;
    default:
        break;
    }
}

void purr_bk_init(purr_bk_t *bk, const purr_bk_ops_t *ops, void *ctx, const purr_bk_style_t *style, int cols, int rows, int small)
{
    memset(bk, 0, sizeof(*bk));
    bk->cols = cols;
    bk->rows = rows;
    bk->ops = ops;
    bk->ctx = ctx;
    bk->style = style;
    bk->small = small;
    const char *const *src = small ? k_home_small : (ops->wired(ctx) ? k_home_wired : k_home_full);
    int dev = ops->dev_allowed != NULL && ops->dev_allowed(ctx);
    int weaken = ops->check_failed != NULL && ops->check_failed(ctx) && ops->relax != NULL && ops->relax(ctx, 0) == 1;
    for (int i = 0; i < 5; i++) {
        if (i == HOME_HARDEN && dev) {                    /* the dev server sits above Harden */
            bk->home_id[bk->n_home] = HOME_DEV;
            bk->home_item[bk->n_home++] = k_dev_item[small ? 1 : 0];
        }
        if (i == HOME_HARDEN && weaken) {                  /* Weaken security sits above Harden too */
            bk->home_id[bk->n_home] = HOME_WEAKEN;
            bk->home_item[bk->n_home++] = small ? "Weaken" : "Weaken security";
        }
        bk->home_id[bk->n_home] = i;
        bk->home_item[bk->n_home++] = src[i];
    }
    purr_tui_menu_init(&bk->home, bk->home_item, bk->n_home);
    purr_tui_field_init(&bk->pass, bk->pass_buf, sizeof(bk->pass_buf), 1);
    purr_tui_field_init(&bk->confirm, bk->confirm_buf, sizeof(bk->confirm_buf), 0);
    bk->screen = PURR_BK_HOME;
}

/* ---- events ---- */

static int is_key(const purr_tui_event_t *ev, int k) { return ev->type == PURR_TUI_EV_KEY && ev->key == k; }

static void event_harden(purr_bk_t *bk, const purr_tui_event_t *ev)
{
    purr_tui_rect_t h = harden_rect(bk);
    int hx = h.x + 2;
    if (bk->lock == PURR_BK_LOCK_FOUND) {
        if (is_key(ev, PURR_TUI_K_TAB)) {
            bk->hfocus = !bk->hfocus;
            return;
        }
        if (bk->hfocus == 0) {
            int act = purr_tui_field_event(&bk->confirm, hx, h.y + 7, 12, ev);
            if (act == PURR_TUI_ACT_ACTIVATED) {
                bk->hfocus = 1;
            } else if (act == PURR_TUI_ACT_CANCEL) {
                go_home(bk);
            }
            return;
        }
        if (is_key(ev, PURR_TUI_K_ESC)) {
            go_home(bk);
            return;
        }
        if (purr_tui_buttons_event(&bk->btn, hx, h.y + 9, ev) == PURR_TUI_ACT_ACTIVATED) {
            if (bk->btn.focus == 1) {
                go_home(bk);
            } else if (strcmp(bk->confirm_buf, "HARDEN") != 0) {
                snprintf(bk->note, sizeof(bk->note), "Type HARDEN first.");
                bk->hfocus = 0;
                bk->btn.focus = 1;                              /* back to Cancel: Enter alone never hardens */
            } else {
                start(bk, PURR_BK_JOB_HARDEN, NULL, NULL, "Hardening", "Writing the lock block");
            }
        }
        return;
    }
    if (is_key(ev, PURR_TUI_K_ESC)) {
        go_home(bk);
        return;
    }
    if (purr_tui_buttons_event(&bk->btn, hx, h.y + (bk->lock == PURR_BK_LOCK_ALREADY ? 8 : 8), ev) == PURR_TUI_ACT_ACTIVATED) {
        if (bk->lock == PURR_BK_LOCK_ALREADY || bk->btn.focus == 2) {
            go_home(bk);
        } else if (bk->btn.focus == 0) {                        /* SD card: look again */
            open_harden(bk);
            if (bk->lock == PURR_BK_LOCK_NONE) {
                snprintf(bk->note, sizeof(bk->note), "Not on the SD card.");
            }
        } else if (bk->ops->wired(bk->ctx)) {                   /* Wi-Fi: fetch it */
            start(bk, PURR_BK_JOB_LOCK_FETCH, NULL, NULL, "Fetching", "Fetching the lock block");
        } else {
            bk->after_connect = 1;
            bk->lock_net = 1;
            open_wifi_scan(bk);
        }
    }
}

void purr_bk_open_wifi(purr_bk_t *bk)
{
    bk->embedded = 1;
    bk->exited = 0;
    bk->after_connect = 0;
    bk->lock_net = 0;
    open_wifi_scan(bk);
}

/* A text field is taking the keys: backspace deletes there, and goes back everywhere else (the T-Deck has no Esc key). */
static int in_field(const purr_bk_t *bk)
{
    return bk->screen == PURR_BK_PASSWORD || (bk->screen == PURR_BK_HARDEN && bk->lock == PURR_BK_LOCK_FOUND && bk->hfocus == 0);
}

void purr_bk_event(purr_bk_t *bk, const purr_tui_event_t *ev)
{
    purr_tui_event_t back;
    if (ev->type == PURR_TUI_EV_KEY && ev->key == PURR_TUI_K_BACKSPACE && !in_field(bk)) {
        back = *ev;
        back.key = PURR_TUI_K_ESC;
        ev = &back;
    }
    switch (bk->screen) {
    case PURR_BK_HOME:
        if (purr_tui_menu_event(&bk->home, home_rect(bk), pitch_of(bk), ev) == PURR_TUI_ACT_ACTIVATED) {
            home_choose(bk, bk->home_id[bk->home.sel]);
        }
        break;
    case PURR_BK_SCANNING:
        if (is_key(ev, PURR_TUI_K_ESC)) {
            go_home(bk);
        }
        break;
    case PURR_BK_WIFI:
        if (is_key(ev, PURR_TUI_K_ESC)) {
            go_home(bk);
        } else if (purr_tui_menu_event(&bk->wifi, list_rect(bk), pitch_of(bk), ev) == PURR_TUI_ACT_ACTIVATED) {
            bk->chosen = bk->wifi.sel;
            if (bk->ap[bk->chosen].secure) {
                bk->pass_buf[0] = '\0';
                purr_tui_field_init(&bk->pass, bk->pass_buf, sizeof(bk->pass_buf), 1);
                bk->screen = PURR_BK_PASSWORD;
            } else {
                start(bk, PURR_BK_JOB_CONNECT, bk->ap[bk->chosen].ssid, "", "Connecting", bk->ap[bk->chosen].ssid);
            }
        }
        break;
    case PURR_BK_PASSWORD: {
        int act = purr_tui_field_event(&bk->pass, btn_x(bk), list_rect(bk).y + 7, bk->small ? 16 : 28, ev);
        if (act == PURR_TUI_ACT_CANCEL) {
            bk->screen = PURR_BK_WIFI;
        } else if (act == PURR_TUI_ACT_ACTIVATED && bk->pass.len > 0) {
            start(bk, PURR_BK_JOB_CONNECT, bk->ap[bk->chosen].ssid, bk->pass_buf, "Connecting", bk->ap[bk->chosen].ssid);
        }
        break;
    }
    case PURR_BK_SD:
        if (is_key(ev, PURR_TUI_K_ESC)) {
            go_home(bk);
        } else if (purr_tui_buttons_event(&bk->btn, btn_x(bk), btn_y(bk), ev) == PURR_TUI_ACT_ACTIVATED) {
            int back = bk->btn.focus == bk->btn.n - 1;
            if (back) {
                go_home(bk);
            } else if (bk->sd.found) {
                start(bk, PURR_BK_JOB_RESTORE_SD, NULL, NULL, "Restoring", "Reading KittenOS from the card");
            } else {
                open_sd(bk);                                    /* Retry */
            }
        }
        break;
    case PURR_BK_HARDEN:
        event_harden(bk, ev);
        break;
    case PURR_BK_WEAKEN:
        if (is_key(ev, PURR_TUI_K_ESC)) {
            go_home(bk);
        } else if (purr_tui_buttons_event(&bk->btn, btn_x(bk), btn_y(bk) - 1, ev) == PURR_TUI_ACT_ACTIVATED) {
            if (bk->btn.focus == 1) {
                go_home(bk);
            } else {
                int r = bk->ops->relax != NULL ? bk->ops->relax(bk->ctx, 1) : -1;
                if (r == 0) {
                    bk->result_restart = 1;
                    bk->reboot_wait_ms = 3000;
                    set_msg(bk, "Security weakened. Restarting...");
                    bk->screen = PURR_BK_DONE;
                } else {
                    fail(bk, "Could not weaken", r == -2 ? "This device is hardened." : "Could not write the setting.");
                }
            }
        }
        break;
    case PURR_BK_SERVERS:
        if (is_key(ev, PURR_TUI_K_ESC)) {
            go_home(bk);
        } else if (purr_tui_menu_event(&bk->srv, list_rect(bk), pitch_of(bk), ev) == PURR_TUI_ACT_ACTIVATED) {
            int i = bk->srv.sel;
            if (bk->ops->use_server == NULL || bk->ops->use_server(bk->ctx, i) != 0) {
                fail(bk, "Could not use it", "The server was not saved.");
            } else {
                restore_net(bk, bk->server[i].name);
            }
        }
        break;
    case PURR_BK_VERSIONS:
        if (is_key(ev, PURR_TUI_K_ESC)) {
            go_home(bk);
        } else if (purr_tui_menu_event(&bk->vm, ver_list_rect(bk), pitch_of(bk), ev) == PURR_TUI_ACT_ACTIVATED) {
            int i = bk->ver_map[bk->vm.sel];
            if (i == -2) {
                go_home(bk);
            } else if (i == -1) {
                open_legacy(bk);
            } else {
                choose_version(bk, i, PURR_BK_VERSIONS);
            }
        }
        break;
    case PURR_BK_LEGACY:
        if (is_key(ev, PURR_TUI_K_ESC)) {
            open_versions(bk);
        } else if (purr_tui_menu_event(&bk->lm, ver_list_rect(bk), pitch_of(bk), ev) == PURR_TUI_ACT_ACTIVATED) {
            int i = bk->legacy_map[bk->lm.sel];
            if (i == -2) {
                open_versions(bk);
            } else {
                choose_version(bk, i, PURR_BK_LEGACY);
            }
        }
        break;
    case PURR_BK_OLDER:
        if (is_key(ev, PURR_TUI_K_ESC) ||
            (purr_tui_buttons_event(&bk->btn, btn_x(bk), older_btn_y(bk), ev) == PURR_TUI_ACT_ACTIVATED &&
             (bk->pick_code == PURR_PICK_HARDENED || bk->btn.focus == 1))) {
            if (bk->older_from == PURR_BK_LEGACY) {
                open_legacy(bk);
            } else {
                open_versions(bk);
            }
        } else if (bk->pick_code != PURR_PICK_HARDENED && is_key(ev, PURR_TUI_K_ENTER) && bk->btn.focus == 0) {
            if (bk->pick_code == PURR_PICK_WEAKEN) {
                int r = bk->ops->relax != NULL ? bk->ops->relax(bk->ctx, 1) : -1;
                if (r != 0 || (bk->pick_code = bk->ops->pick_version(bk->ctx, bk->pick)) < 0) {
                    fail(bk, "Could not weaken", r == -2 ? "This device is hardened." : "Could not write the setting.");
                    break;
                }
            }
            start(bk, PURR_BK_JOB_RESTORE_NET, NULL, NULL, "Restoring", "Reading KittenOS");
        }
        break;
    case PURR_BK_RUN:
        break;                                                   /* nothing to press while it works: the device must not be switched off */
    case PURR_BK_DONE:
        if (is_key(ev, PURR_TUI_K_ENTER) || is_key(ev, PURR_TUI_K_ESC)) {
            if (bk->result_restart) {
                bk->ops->reboot(bk->ctx);
            } else {
                go_home(bk);
            }
        }
        break;
    case PURR_BK_ERROR:
        if (is_key(ev, PURR_TUI_K_ENTER) || is_key(ev, PURR_TUI_K_ESC)) {
            go_home(bk);
        }
        break;
    }
}

/* ---- jobs ---- */

static void job_finished(purr_bk_t *bk, int failed)
{
    purr_bk_job_t j = bk->job;
    bk->job_running = 0;
    if (failed) {
        const char *what = j == PURR_BK_JOB_SCAN ? "Could not scan" : j == PURR_BK_JOB_CONNECT ? "Could not connect" : j == PURR_BK_JOB_HARDEN ? "Could not harden" :
                           j == PURR_BK_JOB_LOCK_FETCH ? "No lock block" : j == PURR_BK_JOB_DEVSCAN ? "No dev server" :
                           j == PURR_BK_JOB_VERSIONS ? "Could not check" : "Restore failed";
        char why[64];
        snprintf(why, sizeof(why), "%s", bk->msg);
        fail(bk, what, why);
        return;
    }
    switch (j) {
    case PURR_BK_JOB_SCAN:
        bk->n_ap = bk->ops->scan_results(bk->ctx, bk->ap, PURR_BK_MAX_AP);
        if (bk->n_ap <= 0) {
            fail(bk, "No networks found", "");
        } else {
            fill_wifi_list(bk);
            bk->screen = PURR_BK_WIFI;
        }
        break;
    case PURR_BK_JOB_CONNECT:
        if (bk->embedded) {
            set_msg(bk, "Connected.");
            bk->result_restart = 0;
            bk->screen = PURR_BK_DONE;
        } else if (bk->dev_net) {
            bk->dev_net = 0;
            start(bk, PURR_BK_JOB_DEVSCAN, NULL, NULL, "Dev server", "Looking for a dev server");
        } else if (bk->lock_net) {
            start(bk, PURR_BK_JOB_LOCK_FETCH, NULL, NULL, "Fetching", "Fetching the lock block");
        } else {
            restore_net(bk, "Reading KittenOS");
        }
        break;
    case PURR_BK_JOB_VERSIONS:
        bk->after_connect = 0;
        bk->n_ver = bk->ops->version_results(bk->ctx, bk->ver, PURR_BK_MAX_VER);
        if (bk->n_ver <= 0) {
            fail(bk, "No versions found", "Check the network.");
        } else {
            open_versions(bk);
        }
        break;
    case PURR_BK_JOB_DEVSCAN:
        bk->after_connect = 0;
        bk->n_srv = bk->ops->server_results != NULL ? bk->ops->server_results(bk->ctx, bk->server, PURR_BK_MAX_SRV) : 0;
        if (bk->n_srv <= 0) {
            fail(bk, "No dev server found", "Is it running on this network?");
        } else {
            for (int i = 0; i < bk->n_srv; i++) {
                snprintf(bk->srv_label[i], sizeof(bk->srv_label[i]), "%.*s", bk->small ? 22 : 30, bk->server[i].name);
                bk->srv_item[i] = bk->srv_label[i];
            }
            purr_tui_menu_init(&bk->srv, bk->srv_item, bk->n_srv);
            bk->screen = PURR_BK_SERVERS;
        }
        break;
    case PURR_BK_JOB_LOCK_FETCH:
        bk->lock_net = 0;
        bk->after_connect = 0;
        open_harden(bk);
        break;
    case PURR_BK_JOB_RESTORE_NET:
    case PURR_BK_JOB_RESTORE_SD:
        bk->result_restart = 1;
        bk->reboot_wait_ms = 4000;
        set_msg(bk, "Restored. Restarting...");
        bk->screen = PURR_BK_DONE;
        break;
    case PURR_BK_JOB_HARDEN:
        bk->result_restart = 0;
        set_msg(bk, "This device is hardened.");
        bk->screen = PURR_BK_DONE;
        break;
    }
}

void purr_bk_auto(purr_bk_t *bk)
{
    start(bk, PURR_BK_JOB_RESTORE_NET, NULL, NULL, "Updating", "Connecting to the saved network");
}

void purr_bk_tick(purr_bk_t *bk, uint32_t dt_ms)
{
    if (bk->screen == PURR_BK_DONE && bk->result_restart) {
        if (bk->reboot_wait_ms <= (int)dt_ms) {
            bk->result_restart = 0;
            bk->ops->reboot(bk->ctx);
        } else {
            bk->reboot_wait_ms -= (int)dt_ms;
        }
        return;
    }
    if (!bk->job_running) {
        return;
    }
    char msg[64] = "";
    int pm = -1;
    int r = bk->ops->job_poll(bk->ctx, bk->job, msg, sizeof(msg), &pm);
    if (msg[0] != '\0') {
        set_msg(bk, msg);
    }
    if (pm >= 0) {
        bk->per_mille = pm > 1000 ? 1000 : pm;
    }
    if (r >= 0) {
        job_finished(bk, r == 1);
    }
}

/* ---- drawing ---- */

static void frame(const purr_bk_t *bk, purr_tui_t *t)
{
    const purr_bk_style_t *st = bk->style;
    purr_tui_clear(t, st->desk);
    purr_tui_fill(t, (purr_tui_rect_t){0, 0, t->cols, 1}, ' ', st->bar);
    purr_tui_text(t, 1, 0, bk->app_title != NULL ? bk->app_title : "Broken Kitty", st->bar);
}

static void keys(const purr_bk_t *bk, purr_tui_t *t, const char *a, const char *b)
{
    const purr_bk_style_t *st = bk->style;
    if (bk->small) {
        const char *k[2] = {"Next", "Pick"}, *l[2] = {" ", " "};
        purr_tui_keybar(t, t->rows - 1, st->key, st->keyhot, k, l, 2);
    } else {
        const char *k[4] = {"Enter", "Esc", "\x18\x19", "F1"}, *l[4] = {a, b, "Move", "Help"};
        purr_tui_keybar(t, t->rows - 1, st->key, st->keyhot, k, l, 4);
    }
}

static void draw_menu_arrow(const purr_bk_t *bk, purr_tui_t *t, purr_tui_rect_t r, int sel)
{
    purr_tui_text(t, r.x + r.w - 3, r.y + sel * pitch_of(bk), "\x1A", bk->style->hot);
}

/* A message longer than the line goes on a second row, broken at a space: the dialog is 32 columns wide, and "Downloading KittenOS from your dev server" is not. */
static void text_wrapped(purr_tui_t *t, int x, int y, const char *s, int w, uint8_t attr)
{
    if ((int)strlen(s) <= w) {
        purr_tui_text_n(t, x, y, s, w, attr);
        return;
    }
    int cut = w;
    while (cut > 0 && s[cut] != ' ') {
        cut--;
    }
    if (cut == 0) {
        cut = w;
    }
    char line[64];
    snprintf(line, sizeof(line), "%.*s", cut, s);
    purr_tui_text_n(t, x, y, line, w, attr);
    s += cut;
    while (*s == ' ') {
        s++;
    }
    purr_tui_text_n(t, x, y + 1, s, w, attr);
}

void purr_bk_draw(const purr_bk_t *bk, purr_tui_t *t)
{
    const purr_bk_style_t *st = bk->style;
    purr_tui_look_t look = look_of(bk);
    frame(bk, t);
    purr_tui_rect_t d = dlg_rect(bk);
    int x = d.x + 2, y = d.y + 2;
    switch (bk->screen) {
    case PURR_BK_HOME: {
        purr_tui_dialog(t, d, "Restore PURR OS", st->dlg, st->dlg_title);
        const char *why = bk->ops->reason(bk->ctx);
        if (why != NULL) {
            purr_tui_text_n(t, x, y, why, d.w - 4, st->warn);
        }
        purr_tui_rect_t mr = home_rect(bk);
        purr_tui_menu_draw(t, &bk->home, mr, pitch_of(bk), look);
        draw_menu_arrow(bk, t, mr, bk->home.sel - bk->home.top);
        if (!bk->small) {
            purr_tui_text(t, x, d.y + 10, "Your files are kept.", st->dlg);
        }
        keys(bk, t, "Select", "Back");
        break;
    }
    case PURR_BK_SCANNING:
    case PURR_BK_RUN: {
        int run = bk->screen == PURR_BK_RUN;
        purr_tui_rect_t r = bk->small ? d : (purr_tui_rect_t){2, 2, t->cols - 4, 11};
        purr_tui_dialog(t, r, run ? bk->title : "Wi-Fi", st->dlg, st->dlg_title);
        text_wrapped(t, r.x + 2, r.y + 2, bk->msg, r.w - 4, st->dlg);
        if (run && bk->per_mille >= 0) {
            char n[16];
            int pct = bk->per_mille < 0 ? 0 : bk->per_mille > 1000 ? 100 : bk->per_mille / 10;
            purr_tui_hbar(t, r.x + 2, r.y + 5, r.w - 10, bk->per_mille, 1000, st->dlg_title);
            snprintf(n, sizeof(n), "%3d%%", pct);
            purr_tui_text(t, r.x + r.w - 7, r.y + 5, n, st->dlg_title);
        }
        if (run && (bk->job == PURR_BK_JOB_RESTORE_NET || bk->job == PURR_BK_JOB_RESTORE_SD)) {
            purr_tui_text(t, r.x + 2, r.y + 8, "Do not switch off.", st->warn);
        }
        if (!run) {
            keys(bk, t, "Select", "Back");
        }
        break;
    }
    case PURR_BK_WIFI: {
        purr_tui_dialog(t, d, "Wi-Fi", st->dlg, st->dlg_title);
        purr_tui_rect_t lr = list_rect(bk);
        purr_tui_menu_draw(t, &bk->wifi, lr, pitch_of(bk), look);
        draw_menu_arrow(bk, t, lr, bk->wifi.sel - bk->wifi.top);
        keys(bk, t, "Select", "Back");
        break;
    }
    case PURR_BK_SERVERS: {
        purr_tui_dialog(t, d, "Pick a dev server", st->dlg, st->dlg_title);
        purr_tui_rect_t lr = list_rect(bk);
        purr_tui_menu_draw(t, &bk->srv, lr, pitch_of(bk), look);
        draw_menu_arrow(bk, t, lr, bk->srv.sel - bk->srv.top);
        keys(bk, t, "Use it", "Back");
        break;
    }
    case PURR_BK_PASSWORD: {
        purr_tui_dialog(t, d, "Wi-Fi", st->dlg, st->dlg_title);
        purr_tui_text_n(t, x, d.y + 2, bk->ap[bk->chosen].ssid, d.w - 4, st->dlg);
        purr_tui_text(t, x, d.y + 6, "Password", st->dlg);
        purr_tui_field_draw(t, &bk->pass, x, list_rect(bk).y + 7, bk->small ? 16 : 28, 1, look);
        keys(bk, t, "Connect", "Back");
        break;
    }
    case PURR_BK_SD: {
        purr_tui_dialog(t, d, "From the SD card", st->dlg, st->dlg_title);
        if (bk->sd.found) {
            char line[40];
            snprintf(line, sizeof(line), bk->small ? "Card: %d MB" : "Card found: %d MB", bk->sd.card_mb);
            purr_tui_text(t, x, y++, line, st->dlg);
            y++;
            for (int i = 0; i < bk->sd.n; i++) {
                snprintf(line, sizeof(line), "\xFB %-9.9s %s", bk->sd.img[i].name, bk->sd.img[i].version);
                purr_tui_text_n(t, x, y++, line, d.w - 4, st->dlg);
            }
            y++;
            purr_tui_text(t, x, y, bk->sd.all_signed ? (bk->small ? "All signed." : "All signed by PURR.") : "Not signed by PURR.",
                          bk->sd.all_signed ? st->dlg_title : st->warn);
        } else {
            purr_tui_text(t, x, y++, bk->small ? "No card found." : "No SD card found.", st->warn);
            y++;
            purr_tui_text(t, x, y++, bk->small ? "Put in a card with" : "Put in a card that has the", st->dlg);
            purr_tui_text(t, x, y, bk->small ? "/purr-recovery" : "/purr-recovery folder.", st->dlg);
        }
        purr_tui_buttons_draw(t, &bk->btn, btn_x(bk), btn_y(bk), look);
        keys(bk, t, "Select", "Back");
        break;
    }
    case PURR_BK_HARDEN: {
        purr_tui_rect_t h = harden_rect(bk);
        purr_tui_dialog(t, h, "Harden this device", st->dlg, st->dlg_title);
        int hx = h.x + 2;
        if (bk->lock == PURR_BK_LOCK_ALREADY) {
            purr_tui_text(t, hx, h.y + 2, "Already hardened.", st->dlg);
            purr_tui_text(t, hx, h.y + 4, bk->small ? "Reflash to undo." : "Only a reflash undoes it.", st->dlg);
            purr_tui_buttons_draw(t, &bk->btn, hx, h.y + 8, look);
        } else if (bk->lock == PURR_BK_LOCK_FOUND) {
            purr_tui_text(t, hx, h.y + 1, "\xFB Lock block, signed by PURR", st->dlg);
            purr_tui_text(t, hx, h.y + 3, bk->small ? "Developer mode is" : "Developer mode is locked out for", st->warn);
            purr_tui_text(t, hx, h.y + 4, bk->small ? "locked for good." : "good. Only a reflash undoes it.", st->warn);
            purr_tui_text(t, hx, h.y + 6, "Type HARDEN to go on:", st->dlg);
            purr_tui_field_draw(t, &bk->confirm, hx, h.y + 7, 12, bk->hfocus == 0, look);
            if (bk->note[0]) {
                purr_tui_text_n(t, hx + 14, h.y + 7, bk->note, h.w - 18, st->warn);
            }
            purr_tui_buttons_draw(t, &bk->btn, hx, h.y + 9, look);
        } else {
            purr_tui_text(t, hx, h.y + 1, "No lock block found.", st->warn);
            purr_tui_text(t, hx, h.y + 3, "Put it on an SD card in", st->dlg);
            purr_tui_text(t, hx, h.y + 4, "/purr-recovery/lock.blk, or", st->dlg);
            purr_tui_text(t, hx, h.y + 5, "connect to Wi-Fi to fetch it.", st->dlg);
            if (bk->note[0]) {
                purr_tui_text_n(t, hx, h.y + 6, bk->note, h.w - 4, st->warn);
            }
            purr_tui_buttons_draw(t, &bk->btn, hx, h.y + 8, look);
        }
        keys(bk, t, "Select", "Back");
        break;
    }
    case PURR_BK_WEAKEN:
        purr_tui_dialog(t, d, "Weaken security?", st->dlg, st->dlg_title);
        purr_tui_text(t, x, d.y + 1, bk->small ? "Checks go down." : "The security checks go down so", st->warn);
        purr_tui_text(t, x, d.y + 2, bk->small ? "Risky." : "the system can start. It leaves", st->warn);
        purr_tui_text(t, x, d.y + 3, bk->small ? "Update soon." : "you open to risks: update soon.", st->warn);
        purr_tui_buttons_draw(t, &bk->btn, btn_x(bk), btn_y(bk) - 1, look);
        keys(bk, t, "Select", "Back");
        break;
    case PURR_BK_VERSIONS:
    case PURR_BK_LEGACY: {
        int legacy = bk->screen == PURR_BK_LEGACY;
        purr_tui_rect_t v = ver_rect(bk);
        purr_tui_dialog(t, v, legacy ? "Legacy versions" : "Which version?", st->dlg, st->dlg_title);
        char line[48];
        const char *now = installed_text(bk);
        snprintf(line, sizeof(line), now != NULL ? (bk->small ? "Now: %.11s" : "Installed now: %.11s") : "Nothing installed", now);
        purr_tui_text_n(t, v.x + 2, v.y + 1, line, v.w - 4, st->dlg);
        purr_tui_rect_t lr = ver_list_rect(bk);
        const purr_tui_menu_t *m = legacy ? &bk->lm : &bk->vm;
        purr_tui_menu_draw(t, m, lr, pitch_of(bk), look);
        draw_menu_arrow(bk, t, lr, m->sel - m->top);
        const char *foot = bk->note[0] ? bk->note : legacy ? (bk->small ? "Emergencies only." : "For emergencies only.")
                                                  : (bk->small ? "Stable is safest." : "Stable is the safe choice.");
        purr_tui_text_n(t, v.x + 2, bk->small ? v.y + 15 : v.y + 10, foot, v.w - 4, bk->note[0] ? st->warn : st->dlg);
        keys(bk, t, "Select", "Back");
        break;
    }
    case PURR_BK_OLDER: {
        purr_tui_rect_t v = ver_rect(bk);
        int hx = v.x + 2;
        const char *now = installed_text(bk);
        char line[48];
        purr_tui_dialog(t, v, "Older version", st->dlg, st->dlg_title);
        const char *was = now != NULL ? now : "this one";
        int y = v.y + 3;
        if (bk->small) {                                         /* the sentence takes two rows on 25 columns */
            snprintf(line, sizeof(line), "%.11s is OLDER", bk->ver[bk->pick].version);
            purr_tui_text_n(t, hx, v.y + 1, line, v.w - 4, st->warn);
            snprintf(line, sizeof(line), "than %.11s.", was);
            purr_tui_text_n(t, hx, v.y + 2, line, v.w - 4, st->warn);
            y = v.y + 4;
        } else {
            snprintf(line, sizeof(line), "%.11s is OLDER than %.11s.", bk->ver[bk->pick].version, was);
            purr_tui_text_n(t, hx, v.y + 1, line, v.w - 4, st->warn);
        }
        if (bk->pick_code == PURR_PICK_HARDENED) {
            purr_tui_text(t, hx, y, bk->small ? "Hardened device:" : "This device is hardened:", st->dlg);
            purr_tui_text(t, hx, y + 1, bk->small ? "no going back." : "it cannot go back.", st->dlg);
        } else if (bk->pick_code == PURR_PICK_WEAKEN) {
            purr_tui_text(t, hx, y, bk->small ? "Needs developer" : "It needs developer mode: the", st->warn);
            purr_tui_text(t, hx, y + 1, bk->small ? "mode. Risky." : "checks only warn from then on.", st->warn);
            purr_tui_text(t, hx, y + 2, bk->small ? "Files are kept." : "Your files are kept.", st->dlg);
        } else {
            purr_tui_text(t, hx, y, bk->small ? "Fixes may be" : "Older systems may lack fixes.", st->warn);
            purr_tui_text(t, hx, y + 1, bk->small ? "missing." : "Your files are kept.", bk->small ? st->warn : st->dlg);
        }
        if (bk->small && bk->pick_code != PURR_PICK_HARDENED) {
            purr_tui_text(t, hx, older_btn_y(bk) - 2, "Install it?", st->dlg);
        }
        purr_tui_buttons_draw(t, &bk->btn, btn_x(bk), older_btn_y(bk), look);
        keys(bk, t, "Select", "Back");
        break;
    }
    case PURR_BK_DONE:
        purr_tui_dialog(t, d, "Done", st->dlg, st->dlg_title);
        purr_tui_text_n(t, x, y, bk->msg, d.w - 4, st->dlg_title);
        keys(bk, t, "Continue", "Back");
        break;
    case PURR_BK_ERROR:
        purr_tui_dialog(t, d, "Something went wrong", st->dlg, st->dlg_title);
        purr_tui_text_n(t, x, y, bk->title, d.w - 4, st->warn);
        purr_tui_text_n(t, x, y + 2, bk->msg, d.w - 4, st->dlg);
        keys(bk, t, "Back", "Back");
        break;
    }
}
