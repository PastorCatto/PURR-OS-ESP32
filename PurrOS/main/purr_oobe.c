/* purr_oobe.c - see purr_oobe.h. */
#include "purr_brand.h"
#include "purr_oobe.h"

#include <stdio.h>
#include <string.h>

#include "lvgl.h"

#include "purr_clock.h"
#include "purr_reason.h"
#include "purr_settings.h"
#include "purr_ui_theme.h"
#include "purr_ui_widgets.h"
#include "purr_ui_metrics.h"

#define MAX_AP 8
#define HEAD_H PURR_PX(24)          /* part 2 only: a line for the install that runs in the background */
#define BAR_H  PURR_PX(40)
#define DROID_HEAD_H PURR_PX(22)    /* the Froyo skin: a title bar on every page ("Wi-Fi", "2 of 5"), grey like the shell's, and a grey bottom bar with two equal buttons */
#define DROID_BAR_H  PURR_PX(34)

static int droid(void) { return purr_theme_skin() == PURR_SKIN_ANDROID; }
static int head_px(void) { return droid() ? DROID_HEAD_H : HEAD_H; }
static int bar_px(void) { return droid() ? DROID_BAR_H : BAR_H; }
static const lv_font_t *head_font(void) { return droid() ? PURR_FONT(14) : PURR_FONT(20); }

typedef enum { PG_WRONG, PG_DEVSERVER, PG_LEGAL, PG_WIFI, PG_RESTORING, PG_COLOUR, PG_ACCOUNT, PG_TIME, PG_DONE, PG_FINISHING, PG_WELCOME, PG_INSTALL, PG_APPS, PG_LOOK } page_t;

/* The last page is only reached from a failed restore ("Use a recovery computer"); the normal flow ends on the restore. */
static const page_t k_loader[] = {PG_WRONG, PG_WIFI, PG_RESTORING, PG_DEVSERVER};
/* When the bootloader allowed a dev server (its DEV_RECOVERY flag), one extra page comes after Wi-Fi and before the install. */
static const page_t k_loader_dev[] = {PG_WRONG, PG_WIFI, PG_DEVSERVER, PG_RESTORING};
static const page_t k_loader_setup[] = {PG_WRONG, PG_WIFI};
static const page_t k_loader_setup_dev[] = {PG_WRONG, PG_WIFI, PG_DEVSERVER};
static const page_t k_finishing[] = {PG_FINISHING};
static const page_t k_first[] = {PG_COLOUR, PG_LEGAL, PG_ACCOUNT, PG_TIME, PG_DONE};
/* The built-in shell's first run (owner, 2026-12-21: six pages at most): Welcome, Wi-Fi, the licence (which doubles as the connection test), the account, the look and the
 * time on one page, and Done. The install starts when Next leaves the licence page and runs behind the pages (the line in the title bar and the thin bar). */
static const page_t k_first_droid[] = {PG_WELCOME, PG_WIFI, PG_LEGAL, PG_ACCOUNT, PG_LOOK, PG_DONE};
/* The ready-to-go image: everything is already on the device, so there is no install page and the network is optional. The apps come first (they are what is planted once the
 * account exists), then the account, the network if wanted, the clock. */
static const page_t k_first_preloaded[] = {PG_COLOUR, PG_APPS, PG_LEGAL, PG_ACCOUNT, PG_WIFI, PG_TIME, PG_DONE};
static const page_t k_first_droid_preloaded[] = {PG_WELCOME, PG_APPS, PG_LEGAL, PG_ACCOUNT, PG_LOOK, PG_DONE};     /* no Wi-Fi page: everything is on the device, and Settings has the network */
static int s_preloaded;                                          /* the image carries apps: the lists above */

static const purr_oobe_ops_t *s_ops;
static const page_t *s_pages;
static int s_npages, s_idx, s_part;
static page_t s_dyn[12];                                        /* the page list with the Wi-Fi page put in, see detour_insert() */
static int s_detour;

static lv_obj_t *s_sheet, *s_head, *s_body, *s_bar, *s_back, *s_next, *s_next_label;
static lv_obj_t *s_title_lbl, *s_cnt_lbl;               /* the Froyo skin's title bar: the page name, and "2 of 5" (hidden while the install line uses that room) */
static lv_obj_t *s_legal_btns;                            /* the legal page's "Try again" and "Check Wi-Fi", shown when the connection test failed */
static lv_obj_t *s_bg_label, *s_bg_bar;                  /* the background install, above the bottom bar */
static lv_obj_t *s_strip_lbl, *s_strip_bar;              /* the loader's and the finishing page's strip: a status line and a thin bar up top */
static lv_obj_t *s_status;                               /* the page's one-line result */
static lv_group_t *s_group;
static lv_timer_t *s_timer;
static int s_job_active = -1;                            /* purr_oobe_job_t being polled, or -1 */

/* What the user chose, for the summary and for the next steps. */
static char s_ssid[33], s_account[32];
static int s_connected, s_account_ok, s_restoring_done;
static purr_oobe_ap_t s_ap[MAX_AP];
static int s_nap;
static lv_obj_t *s_ta_name, *s_ta_pass, *s_ta_confirm, *s_ta_wifi_pass;
static lv_obj_t *s_relay_btn;
static lv_obj_t *s_progress, *s_stage, *s_wifi_connect, *s_legal_label, *s_srv_list;
#define MAX_SRV 4
static purr_oobe_server_t s_srv[MAX_SRV];
static int s_nsrv, s_srv_sel = -1;

static void show_page(int idx);

static void set_status(const char *text, int good)
{
    if (s_status == NULL) {
        return;
    }
    lv_label_set_text(s_status, text);
    lv_obj_set_style_text_color(s_status, good ? purr_theme_accent_color() : lv_color_hex(0xFFB900), 0);
}

static void make_status(void)
{
    s_status = lv_label_create(s_body);
    lv_label_set_text(s_status, "");
    lv_label_set_long_mode(s_status, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(s_status, LV_PCT(100));
    lv_obj_set_style_text_font(s_status, PURR_FONT(12), 0);
}

static void set_next(const char *text, int enabled)
{
    lv_label_set_text(s_next_label, text);
    if (enabled) {
        lv_obj_remove_state(s_next, LV_STATE_DISABLED);
    } else {
        lv_obj_add_state(s_next, LV_STATE_DISABLED);
    }
}

static void next_clicked(lv_event_t *e);
static void back_clicked(lv_event_t *e);

/* ---------------------------------------------------------------- jobs */

static void job_start(purr_oobe_job_t kind, const char *a, const char *b)
{
    if (s_ops->job_start(kind, a, b) == 0) {
        s_job_active = (int)kind;
    } else {
        set_status("Could not start that.", 0);
    }
}

static void wifi_list_build(void);
static void srv_list_build(void);

/* "n of N" in the Froyo title bar, unless the install's status line is using that corner. */
static void cnt_refresh(void)
{
    if (s_cnt_lbl == NULL) {
        return;
    }
    int busy = (s_bg_label != NULL && !lv_obj_has_flag(s_bg_label, LV_OBJ_FLAG_HIDDEN)) || (s_strip_lbl != NULL && !lv_obj_has_flag(s_strip_lbl, LV_OBJ_FLAG_HIDDEN));
    if (busy || s_npages < 2) {
        lv_obj_add_flag(s_cnt_lbl, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_label_set_text_fmt(s_cnt_lbl, "%d of %d", s_idx + 1, s_npages);
        lv_obj_remove_flag(s_cnt_lbl, LV_OBJ_FLAG_HIDDEN);
    }
}

/* The Froyo title bar's page name. */
static const char *page_name(page_t p)
{
    switch (p) {
    case PG_WRONG:
        return s_ops != NULL && s_ops->reasons != NULL && purr_reason_is_first_run(s_ops->reasons()) ? "Welcome" : "Recovery";
    case PG_WELCOME:   return "Welcome";
    case PG_INSTALL:   return "Installing";
    case PG_DEVSERVER: return "Developer server";
    case PG_LEGAL:     return "Legal and credits";
    case PG_WIFI:      return "Wi-Fi";
    case PG_RESTORING: return "Installing";
    case PG_COLOUR:    return "Colour";
    case PG_ACCOUNT:   return "Add an account";
    case PG_TIME:      return "Date and time";
    case PG_DONE:      return "All set";
    case PG_FINISHING: return "Almost there";
    case PG_APPS:      return "Apps";
    case PG_LOOK:      return "Look and time";
    }
    return "";
}

/* The Back and Next buttons: two equal ones across the grey bar in the Froyo skin; the Windows-style sizes otherwise. */
static void place_buttons(int first)
{
    int w = lv_display_get_horizontal_resolution(NULL);
    if (droid()) {
        int bw = first ? w - PURR_PX(12) : (w - PURR_PX(18)) / 2;
        lv_obj_set_size(s_next, bw, PURR_PX(26));
        lv_obj_align(s_next, first ? LV_ALIGN_CENTER : LV_ALIGN_RIGHT_MID, first ? 0 : PURR_PX(-6), 0);
        lv_obj_set_size(s_back, bw, PURR_PX(26));
        lv_obj_align(s_back, LV_ALIGN_LEFT_MID, PURR_PX(6), 0);
        return;
    }
    lv_obj_set_width(s_next, first ? PURR_PX(200) : PURR_PX(110));
    lv_obj_align(s_next, first ? LV_ALIGN_CENTER : LV_ALIGN_RIGHT_MID, first ? 0 : PURR_PX(-10), 0);
}

/* The strip (the same look as part 2's background-install line): 24 px with the status on the right and a 3 px bar on its lower edge.
 * On while the loader restores or the system finishes; off on every other page of those parts, which get the room back. */
static void strip_set(int on)
{
    if (s_strip_lbl == NULL) {
        return;
    }
    int h = lv_display_get_vertical_resolution(NULL);
    if (on) {
        lv_obj_remove_flag(s_strip_lbl, LV_OBJ_FLAG_HIDDEN);
        lv_obj_remove_flag(s_strip_bar, LV_OBJ_FLAG_HIDDEN);
        lv_obj_remove_local_style_prop(s_strip_lbl, LV_STYLE_TEXT_COLOR, 0);      /* a failure turned it amber */
        lv_label_set_text(s_strip_lbl, "Starting...");
        lv_bar_set_value(s_strip_bar, 0, LV_ANIM_OFF);
    } else {
        lv_obj_add_flag(s_strip_lbl, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_strip_bar, LV_OBJ_FLAG_HIDDEN);
    }
    int top = (on || droid()) ? head_px() : 0;                  /* the Froyo skin keeps its title bar on every page */
    lv_obj_align(s_body, LV_ALIGN_TOP_LEFT, 0, top);
    lv_obj_set_height(s_body, h - top - bar_px());
    cnt_refresh();
}

/* The background install could not get online (ops->need_wifi): the Wi-Fi page goes in at `at`, once, and the pages from there on move up. */
/* A Wi-Fi page already on this page or still to come is where the person gets to it: no second one. */
static int wifi_page_ahead(void)
{
    for (int i = s_idx; i < s_npages; i++) {
        if (s_pages[i] == PG_WIFI) {
            return 1;
        }
    }
    return 0;
}

static int detour_wanted(void)
{
    return !s_detour && !wifi_page_ahead() && s_ops->need_wifi != NULL && s_ops->need_wifi() &&
           (s_part == PURR_OOBE_PART_FIRSTBOOT || s_part == PURR_OOBE_PART_FINISHING) && s_npages < (int)(sizeof(s_dyn) / sizeof(s_dyn[0])) - 1;
}

static void detour_insert(int at)
{
    for (int i = 0; i < at; i++) {
        s_dyn[i] = s_pages[i];
    }
    s_dyn[at] = PG_WIFI;
    for (int i = at; i < s_npages; i++) {
        s_dyn[i + 1] = s_pages[i];
    }
    s_pages = s_dyn;
    s_npages++;
    s_detour = 1;
}

/* The page after this one; the Wi-Fi page first when the install is waiting for a network. */
static void go_next(void)
{
    if (detour_wanted()) {
        detour_insert(s_idx + 1);
    }
    show_page(s_idx + 1);
}

static void install_refresh(int p, const char *msg);

static void bg_update_part(void)
{
    char msg[48] = "";
    int p = s_ops->background != NULL ? s_ops->background(msg, sizeof(msg)) : -1;
    if (s_pages[s_idx] == PG_FINISHING && s_progress != NULL) {
        if (p == -2 && detour_wanted()) {                       /* no network for it: ask for one, then it carries on */
            detour_insert(0);
            show_page(0);
            return;
        }
        if (p == -2) {                                          /* it failed: say so and stop; power cycling tries again */
            lv_label_set_text(s_stage, msg[0] ? msg : "The install did not finish. Power it off and on to try again.");
            lv_obj_set_style_text_color(s_stage, lv_color_hex(0xFFB900), 0);
        } else if (p == -1 || p >= 1000) {
            if (!s_restoring_done) {
                s_restoring_done = 1;
                lv_bar_set_value(s_progress, 1000, LV_ANIM_OFF);
                lv_label_set_text(s_stage, "Restarting...");
                s_ops->finish();
            }
        } else {
            lv_bar_set_value(s_progress, p, LV_ANIM_OFF);
            lv_label_set_text(s_stage, msg[0] ? msg : "Installing...");
        }
        return;
    }
    if (s_bg_label == NULL) {
        return;
    }
    if (s_pages[s_idx] == PG_DONE) {                            /* Finish waits only for an install that is still running */
        set_next("Finish", p == -1 || p == -2 || p >= 1000);
    }
    if (p == -2) {                                              /* it failed: say so, in amber, and let them carry on */
        lv_obj_remove_flag(s_bg_label, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_bg_bar, LV_OBJ_FLAG_HIDDEN);
        lv_label_set_text(s_bg_label, msg[0] ? msg : "The install did not finish");
        lv_obj_set_style_text_color(s_bg_label, lv_color_hex(0xFFB900), 0);
        lv_obj_align(s_bg_label, LV_ALIGN_RIGHT_MID, PURR_PX(-10), 0);
        return;
    }
    if (p < 0) {
        lv_obj_add_flag(s_bg_label, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_bg_bar, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    lv_obj_remove_flag(s_bg_label, LV_OBJ_FLAG_HIDDEN);
    lv_obj_remove_flag(s_bg_bar, LV_OBJ_FLAG_HIDDEN);
    lv_label_set_text_fmt(s_bg_label, "%s", msg[0] ? msg : (p >= 1000 ? "System installed" : "Still installing the system..."));
    lv_obj_align(s_bg_label, LV_ALIGN_RIGHT_MID, PURR_PX(-10), 0);
    lv_bar_set_value(s_bg_bar, p, LV_ANIM_OFF);
}

/* The "2 of 5" in the Froyo title bar gives way to the install line whenever that shows, and comes back when it hides: so it is settled after every update,
 * not only when the page changes. */
static void bg_update(void)
{
    bg_update_part();
    cnt_refresh();
}

static void tick_cb(lv_timer_t *t)
{
    (void)t;
    bg_update();
    if (s_job_active < 0) {
        return;
    }
    char msg[64] = "";
    int per = -1;
    int r = s_ops->job_poll((purr_oobe_job_t)s_job_active, msg, sizeof(msg), &per);
    if (r < 0) {
        if (s_job_active == PURR_OOBE_JOB_RESTORE && s_progress != NULL && per >= 0) {
            lv_bar_set_value(s_progress, per, LV_ANIM_OFF);
            if (msg[0]) {
                lv_label_set_text(s_stage, msg);
            }
        }
        return;
    }
    purr_oobe_job_t kind = (purr_oobe_job_t)s_job_active;
    s_job_active = -1;
    switch (kind) {
    case PURR_OOBE_JOB_DEVSCAN:
        s_nsrv = s_ops->server_results != NULL ? s_ops->server_results(s_srv, MAX_SRV) : 0;
        if (s_pages[s_idx] == PG_DEVSERVER) {
            srv_list_build();
        }
        break;
    case PURR_OOBE_JOB_DEVVERIFY:
        if (s_pages[s_idx] == PG_DEVSERVER) {
            set_status(msg[0] ? msg : (r == 0 ? "Verified." : "That didn't check out."), r == 0);
            set_next("Use it", r == 0);
        }
        break;
    case PURR_OOBE_JOB_SCAN:
        s_nap = s_ops->scan_results(s_ap, MAX_AP);
        if (s_pages[s_idx] == PG_WIFI) {
            wifi_list_build();
        }
        break;
    case PURR_OOBE_JOB_CONNECT:
        if (r == 0) {
            s_connected = 1;
            set_status("Connected!", 1);
            set_next("Next", 1);
        } else {
            set_status(msg[0] ? msg : "Couldn't connect. Check the password and try again.", 0);
        }
        break;
    case PURR_OOBE_JOB_ACCOUNT:
        if (r == 0) {
            s_account_ok = 1;
            go_next();
        } else {
            set_status(msg[0] ? msg : "We couldn't create the account.", 0);
            set_next("Next", 1);
        }
        break;
    case PURR_OOBE_JOB_LEGAL:
        if (s_pages[s_idx] == PG_LEGAL && s_legal_label != NULL) {
            const char *text = r == 0 && s_ops->legal != NULL ? s_ops->legal() : NULL;
            while (text != NULL && text[0] == '#') {          /* lines starting with # are notes for whoever edits the file */
                const char *nl = strchr(text, '\n');
                text = nl != NULL ? nl + 1 : text + strlen(text);
            }
            if (text != NULL && text[0]) {
                lv_label_set_text(s_legal_label, text);
            } else if (droid()) {                               /* the legal page is the connection test: say what it means before the install starts on it */
                lv_label_set_text_fmt(s_legal_label, "We couldn't load this, so we might not be able to connect.%s%s\nCheck your Wi-Fi, or carry on: the install will try again.",
                                      msg[0] ? "\n" : "", msg);
                lv_obj_set_style_text_color(s_legal_label, lv_color_hex(0xFFB900), 0);
                if (s_legal_btns != NULL) {
                    lv_obj_remove_flag(s_legal_btns, LV_OBJ_FLAG_HIDDEN);
                }
            } else {
                lv_label_set_text(s_legal_label, "We couldn't load the legal text. You can read it in Settings once you are set up.");
            }
        }
        break;
    case PURR_OOBE_JOB_RESTORE:
        if (r == 0) {
            s_restoring_done = 1;
            lv_bar_set_value(s_progress, 1000, LV_ANIM_OFF);
            lv_label_set_text(s_stage, "Restarting...");
            s_ops->finish();
        } else {
            lv_label_set_text(s_stage, msg[0] ? msg : "That didn't work. Power it off and on to try again.");
            lv_obj_set_style_text_color(s_stage, lv_color_hex(0xFFB900), 0);
            if (s_relay_btn != NULL) {
                lv_obj_remove_flag(s_relay_btn, LV_OBJ_FLAG_HIDDEN);       /* the server could not be reached: another route */
            }
        }
        break;
    }
}

/* ---------------------------------------------------------------- the pages */

/* One line up top, then why. The reasons come from the bootloader's hand-off (PURR_RR_*, purr_reason.h). */
static void page_wrong(void)
{
    uint16_t reasons = s_ops->reasons != NULL ? s_ops->reasons() : 0;
    if (purr_reason_is_first_run(reasons)) {                    /* nothing was ever installed: not a failure, a first run */
        lv_obj_t *g = lv_label_create(s_body);
        lv_label_set_text(g, "Hi there, first time?");
        lv_label_set_long_mode(g, LV_LABEL_LONG_WRAP);
        lv_obj_set_width(g, LV_PCT(100));
        lv_obj_set_style_text_font(g, head_font(), 0);
        purr_theme_apply(g, PURR_TH_TEXT);
        purr_ui_text(s_body, "This is a network install.");
        purr_ui_space(s_body, 6);
        purr_ui_dim(s_body, "Looks like this is the first time it has been run. We'll hop on Wi-Fi and grab " PURR_BRAND_PRODUCT " for you.");
        set_next("OK", 1);
        return;
    }
    lv_obj_t *h = lv_label_create(s_body);
    lv_label_set_text(h, "Uh-oh, something went wrong.");
    lv_label_set_long_mode(h, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(h, LV_PCT(100));
    lv_obj_set_style_text_font(h, head_font(), 0);
    purr_theme_apply(h, PURR_TH_TEXT);
    purr_ui_text(s_body, "We need to recover this device.");
    purr_ui_space(s_body, 6);
    const char *lines[PURR_RR_COUNT];
    int n = purr_reason_lines(reasons, lines, PURR_RR_COUNT);
    if (n == 0) {
        purr_ui_dim(s_body, "The device could not start the way it should.");
    }
    for (int i = 0; i < n; i++) {
        char buf[96];
        snprintf(buf, sizeof(buf), "- %s", lines[i]);
        purr_ui_dim(s_body, buf);
    }
    set_next("OK", 1);
}

static void legal_retry_cb(lv_event_t *e)
{
    (void)e;
    if (s_legal_label != NULL) {
        lv_label_set_text(s_legal_label, "Just a sec...");
        lv_obj_remove_local_style_prop(s_legal_label, LV_STYLE_TEXT_COLOR, 0);
        purr_theme_apply(s_legal_label, PURR_TH_DIM);
    }
    if (s_legal_btns != NULL) {
        lv_obj_add_flag(s_legal_btns, LV_OBJ_FLAG_HIDDEN);
    }
    job_start(PURR_OOBE_JOB_LEGAL, NULL, NULL);
}

static void goto_page(page_t pg);

static void legal_wifi_cb(lv_event_t *e)
{
    (void)e;
    goto_page(PG_WIFI);
}

static void page_legal(void)
{
    if (!droid()) {
        purr_ui_title(s_body, "The legal stuff & cool people");
    }
    s_legal_label = lv_label_create(s_body);
    lv_label_set_text(s_legal_label, "Just a sec...");
    lv_label_set_long_mode(s_legal_label, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(s_legal_label, LV_PCT(100));
    lv_obj_set_style_text_font(s_legal_label, PURR_FONT(12), 0);
    purr_theme_apply(s_legal_label, PURR_TH_DIM);
    s_legal_btns = lv_obj_create(s_body);                       /* hidden until the text fails to load: what to do about it */
    lv_obj_remove_style_all(s_legal_btns);
    lv_obj_set_size(s_legal_btns, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(s_legal_btns, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_gap(s_legal_btns, PURR_PX(6), 0);
    lv_obj_t *b1 = purr_ui_button(s_legal_btns, "Try again", legal_retry_cb, NULL);
    lv_obj_set_width(b1, LV_PCT(48));
    lv_obj_t *b2 = purr_ui_button(s_legal_btns, "Check Wi-Fi", legal_wifi_cb, NULL);
    lv_obj_set_width(b2, LV_PCT(48));
    lv_obj_add_flag(s_legal_btns, LV_OBJ_FLAG_HIDDEN);
    set_next("Continue", 1);
    job_start(PURR_OOBE_JOB_LEGAL, NULL, NULL);
}

static void ap_clicked(lv_event_t *e)
{
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    if (i < 0 || i >= s_nap) {
        return;
    }
    snprintf(s_ssid, sizeof(s_ssid), "%s", s_ap[i].ssid);
    const char *rem = s_ops->remembered_ssid ? s_ops->remembered_ssid() : NULL;
    if (rem != NULL && strcmp(rem, s_ssid) == 0) {              /* a remembered network needs no password */
        set_status("Connecting...", 1);
        job_start(PURR_OOBE_JOB_CONNECT, s_ssid, "");
        return;
    }
    lv_textarea_set_text(s_ta_wifi_pass, "");
    lv_obj_remove_flag(s_ta_wifi_pass, LV_OBJ_FLAG_HIDDEN);
    lv_obj_remove_flag(s_wifi_connect, LV_OBJ_FLAG_HIDDEN);
    lv_label_set_text_fmt(s_status, "%s: type the password, then Connect.", s_ssid);
    lv_obj_set_style_text_color(s_status, purr_theme_accent_color(), 0);
}

static void wifi_connect_cb(lv_event_t *e)
{
    (void)e;
    if (s_ssid[0] == '\0') {
        set_status("Pick a network first.", 0);
        return;
    }
    set_status("Connecting...", 1);
    job_start(PURR_OOBE_JOB_CONNECT, s_ssid, lv_textarea_get_text(s_ta_wifi_pass));
}

static lv_obj_t *s_ap_list;

static void wifi_list_build(void)
{
    lv_obj_clean(s_ap_list);
    if (s_nap <= 0) {
        purr_ui_dim(s_ap_list, "No networks found. Move a little closer, then go Back and try again.");
        return;
    }
    const char *rem = s_ops->remembered_ssid ? s_ops->remembered_ssid() : NULL;
    for (int i = 0; i < s_nap; i++) {
        char sub[48];
        snprintf(sub, sizeof(sub), "%s%s%d dBm", (rem && strcmp(rem, s_ap[i].ssid) == 0) ? "remembered   " : "",
                 s_ap[i].secure ? "secured   " : "open   ", s_ap[i].rssi);
        purr_ui_row(s_ap_list, s_ap[i].ssid, sub, 1, ap_clicked, (void *)(intptr_t)i);
    }
}

static void page_wifi(void)
{
    if (droid() && s_part == PURR_OOBE_PART_FIRSTBOOT && s_ops->background != NULL) {
        int q = s_ops->background(NULL, 0);
        if (q >= 0 && q < 1000) {                               /* the install is downloading: a scan for networks would interrupt it */
            purr_ui_dim(s_body, "You're online. The install is using the connection, so choosing another network waits until it has finished. You can change it in Settings.");
            set_next("Next", 1);
            return;
        }
    }
    if (!droid()) {                                             /* the Froyo title bar already says Wi-Fi: the networks start right under it */
        purr_ui_title(s_body, "Let's get you connected");
    }
    int offline = s_detour || (s_ops->need_wifi != NULL && s_ops->need_wifi());
    purr_ui_dim(s_body, s_preloaded ? "Everything is already on this device, so you can skip this. Connect to get app updates and the time from the network."
                                 : offline ? "The rest of the system couldn't be downloaded. Pick your network and it will carry on."
                                           : "Pick your network and " PURR_BRAND_PRODUCT " will be ready for you.");
    s_connected = 0;
    set_next(s_preloaded ? "Skip" : "Next", s_preloaded);      /* a ready-to-go device works without a network: it can be left for later (Settings) */
    if (s_ops->wired != NULL && s_ops->wired()) {
        purr_ui_dim(s_body, "You're on a wired network. Waiting for an address...");
        make_status();
        job_start(PURR_OOBE_JOB_CONNECT, "", "");
        return;
    }
    s_ap_list = lv_obj_create(s_body);
    lv_obj_remove_style_all(s_ap_list);
    lv_obj_set_width(s_ap_list, LV_PCT(100));
    lv_obj_set_height(s_ap_list, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(s_ap_list, LV_FLEX_FLOW_COLUMN);
    purr_ui_dim(s_ap_list, "Looking for networks...");
    s_ta_wifi_pass = purr_ui_input(s_body, s_group, "Password", 1);
    lv_obj_add_flag(s_ta_wifi_pass, LV_OBJ_FLAG_HIDDEN);
    s_wifi_connect = purr_ui_button(s_body, "Connect", wifi_connect_cb, NULL);
    lv_obj_set_width(s_wifi_connect, LV_PCT(100));
    lv_obj_add_flag(s_wifi_connect, LV_OBJ_FLAG_HIDDEN);
    make_status();
    s_nap = 0;
    s_ssid[0] = '\0';
    job_start(PURR_OOBE_JOB_SCAN, NULL, NULL);
}

/* A bar in the theme's accent on a dim track. */
static void style_bar(lv_obj_t *bar)
{
    lv_obj_set_style_bg_color(bar, lv_color_hex(0x3A3A3A), 0);
    lv_obj_set_style_bg_color(bar, purr_theme_accent_color(), LV_PART_INDICATOR);
}

/* ---- the dev server page (only when the bootloader's DEV_RECOVERY flag allowed it) */

static void srv_clicked(lv_event_t *e)
{
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    if (i < 0 || i >= s_nsrv) {
        return;
    }
    s_srv_sel = i;
    set_status("Checking it...", 1);
    set_next("Use it", 0);
    job_start(PURR_OOBE_JOB_DEVVERIFY, s_srv[i].base, NULL);
}

static void srv_list_build(void)
{
    lv_obj_clean(s_srv_list);
    if (s_nsrv <= 0) {
        purr_ui_dim(s_srv_list, "Nothing found. Is broken-kitten-recovery running on a computer on this network? You can try the internet instead.");
        return;
    }
    for (int i = 0; i < s_nsrv; i++) {
        char sub[120];
        snprintf(sub, sizeof(sub), "%s   %s", s_srv[i].base, strncmp(s_srv[i].id, "relay-", 6) == 0 ? "recovery computer" : "dev server");
        purr_ui_row(s_srv_list, s_srv[i].name, sub, 1, srv_clicked, (void *)(intptr_t)i);
    }
}

static void show_page(int idx);
static void goto_page(page_t pg)
{
    for (int i = 0; i < s_npages; i++) {
        if (s_pages[i] == pg) {
            show_page(i);
            return;
        }
    }
}

static void internet_cb(lv_event_t *e)
{
    (void)e;
    if (s_ops->use_server != NULL) {
        s_ops->use_server(NULL);
    }
    goto_page(PG_RESTORING);
}

static void page_devserver(void)
{
    if (s_ops->dev_recovery != NULL && s_ops->dev_recovery()) {
        purr_ui_title(s_body, "Use your dev server?");
        purr_ui_dim(s_body, "Developer mode is on, so we can grab " PURR_BRAND_PRODUCT " from a server on your network instead of the internet.");
    } else {
        purr_ui_title(s_body, "Use a recovery computer?");
        purr_ui_dim(s_body, "A computer on this network running broken-kitten-recovery can send " PURR_BRAND_PRODUCT " to this device. Pick it only if it is yours.");
    }
    s_srv_list = lv_obj_create(s_body);
    lv_obj_remove_style_all(s_srv_list);
    lv_obj_set_width(s_srv_list, LV_PCT(100));
    lv_obj_set_height(s_srv_list, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(s_srv_list, LV_FLEX_FLOW_COLUMN);
    purr_ui_dim(s_srv_list, "Looking for servers...");
    make_status();
    lv_obj_t *b = purr_ui_button(s_body, "Use the internet instead", internet_cb, NULL);
    lv_obj_set_width(b, LV_PCT(100));
    purr_ui_dim(s_body, "It still has to be signed by the boot key before anything is installed.");
    s_nsrv = 0;
    s_srv_sel = -1;
    set_next("Use it", 0);
    job_start(PURR_OOBE_JOB_DEVSCAN, NULL, NULL);
}

static void relay_cb(lv_event_t *e)
{
    (void)e;
    goto_page(PG_DEVSERVER);
}

static void page_restoring(void)
{
    strip_set(1);
    s_stage = s_strip_lbl;
    s_progress = s_strip_bar;
    purr_ui_title(s_body, "Okay, getting this sorted out.");
    purr_ui_dim(s_body, "This takes a few minutes. Keep it charged or plugged in.");
    s_relay_btn = purr_ui_button(s_body, "Use a recovery computer", relay_cb, NULL);
    lv_obj_set_width(s_relay_btn, LV_PCT(100));
    lv_obj_add_flag(s_relay_btn, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_next, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_back, LV_OBJ_FLAG_HIDDEN);
    s_restoring_done = 0;
    job_start(PURR_OOBE_JOB_RESTORE, NULL, NULL);           /* KittenOS and what it needs to restart; it does the rest */
}

/* The reinstall carries on after the restore (an existing account, so no setup): the same look as the restore page, so it reads as a
 * system finishing its work and not as the recovery menu. The install itself is the background job; restarts into PURR OS when it ends. */
static void page_finishing(void)
{
    strip_set(1);
    s_stage = s_strip_lbl;
    s_progress = s_strip_bar;
    purr_ui_title(s_body, "Just a few more minutes");
    purr_ui_dim(s_body, "Your files are safe. " PURR_BRAND_PRODUCT " starts by itself when this is done. Keep it charged or plugged in.");
    lv_obj_add_flag(s_next, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_back, LV_OBJ_FLAG_HIDDEN);
    s_restoring_done = 0;
}

/* ---- part 2: the Froyo skin's Welcome and Installing pages */

static void page_welcome(void)
{
    purr_ui_title(s_body, "Welcome to " PURR_BRAND_PRODUCT);
    purr_ui_dim(s_body, "A few quick steps and this device is ready. You can change all of it later in Settings.");
    purr_ui_space(s_body, 4);
    purr_ui_row(s_body, "Language", "English (United States)", 1, NULL, NULL);
}

#define INSTALL_STEPS 5
static int s_install_failed;                            /* the Back button is Retry while the install is stopped */
static lv_obj_t *s_chk[INSTALL_STEPS];
static const char *const k_install_steps[INSTALL_STEPS] = {
    "Installing the kernel", "Installing the modules", "Installing the pictures", "Checking the bootloader", "System installed",
};

/* p as ops->background gives it: -1 nothing running (it is finished), 0..999 working, 1000 done, -2 it failed. The step is told from the progress the install
 * job reports: the kernel up to 500, the modules to 800, the pictures to 960, the bootloader check to 1000. */
static void install_refresh(int p, const char *msg)
{
    int done = p == -1 || p >= 1000;
    int step = p < 0 ? INSTALL_STEPS - 1 : p < 500 ? 0 : p < 800 ? 1 : p < 960 ? 2 : p < 1000 ? 3 : INSTALL_STEPS - 1;
    if (s_progress != NULL) {
        lv_bar_set_value(s_progress, done ? 1000 : (p < 0 ? 0 : p), LV_ANIM_OFF);
    }
    for (int i = 0; i < INSTALL_STEPS; i++) {
        if (s_chk[i] == NULL) {
            continue;
        }
        char line[48];
        int ok = done || (p != -2 && i < step);
        snprintf(line, sizeof(line), "%s %s%s", ok ? LV_SYMBOL_OK : (i == step && p != -2 ? LV_SYMBOL_RIGHT : "  "), k_install_steps[i],
                 !ok && i == step && p != -2 ? "..." : "");
        lv_label_set_text(s_chk[i], line);
        purr_theme_apply(s_chk[i], ok ? PURR_TH_DIM : (i == step && p != -2 ? PURR_TH_TEXT : PURR_TH_DIM));
    }
    if (p == -2) {                                              /* it failed: say what, and offer to try again, or to carry on without */
        set_status(msg != NULL && msg[0] ? msg : "The install did not finish. You can add the rest later from Settings.", 0);
        if (s_ops->retry != NULL) {
            purr_ui_button_text(s_back, "Retry");
            lv_obj_remove_state(s_back, LV_STATE_DISABLED);
            s_install_failed = 1;
        }
        set_next("Skip", 1);
        return;
    }
    set_next("Next", done);
}

static void page_install(void)
{
    purr_ui_dim(s_body, "This can take a few minutes. Keep the handset charged.");
    s_progress = lv_bar_create(s_body);
    lv_bar_set_range(s_progress, 0, 1000);
    lv_obj_set_size(s_progress, LV_PCT(100), PURR_PX(12));
    style_bar(s_progress);
    purr_ui_space(s_body, 4);
    for (int i = 0; i < INSTALL_STEPS; i++) {
        s_chk[i] = purr_ui_text(s_body, "");
    }
    make_status();
    if (s_ops->start_install != NULL) {
        s_ops->start_install();                                 /* held back until now: the connection was tested on the legal page */
    }
    lv_obj_add_state(s_back, LV_STATE_DISABLED);                /* nothing to go back to while it installs */
    set_next("Next", 0);
    install_refresh(s_ops->background != NULL ? s_ops->background(NULL, 0) : -1, NULL);
}

/* ---- part 2 */

/* The apps the image carries: a switch each, all on. Nothing is installed here; the account does not exist yet. The choice is the ops' (apps_choose) and is acted on in the background once it does. */
#define MAX_APPS_SHOWN 12
static purr_oobe_app_t s_apps[MAX_APPS_SHOWN];
static lv_obj_t *s_app_sw[MAX_APPS_SHOWN];
static int s_napps;

static void app_switch_cb(lv_event_t *e)
{
    lv_obj_t *t = lv_event_get_target_obj(e);
    for (int i = 0; i < s_napps; i++) {
        if (s_app_sw[i] == t) {
            int on = lv_obj_has_state(t, LV_STATE_CHECKED) ? 1 : 0;
            s_apps[i].selected = on;
            if (s_ops->apps_choose != NULL) {
                s_ops->apps_choose(i, on);
            }
        }
    }
}

static void page_apps(void)
{
    purr_ui_title(s_body, "Pick your apps");
    purr_ui_dim(s_body, "These are already on this device. Choose the ones you want; the others stay out of the way, and you can add them later from Settings.");
    s_napps = s_ops->apps_list != NULL ? s_ops->apps_list(s_apps, MAX_APPS_SHOWN) : 0;
    for (int i = 0; i < s_napps; i++) {
        char t[64];
        snprintf(t, sizeof(t), "%.31s  %.11s", s_apps[i].name, s_apps[i].version);
        s_app_sw[i] = purr_ui_switch(s_body, t, s_apps[i].selected, app_switch_cb);
    }
    if (s_napps == 0) {
        purr_ui_dim(s_body, "There are no apps to choose from.");
    }
    set_next("Next", 1);
}

static int name_ok(const char *n)
{
    size_t len = strlen(n);
    if (len == 0 || len > 31 || strcmp(n, "root") == 0) {
        return 0;
    }
    for (size_t i = 0; i < len; i++) {
        char c = n[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_')) {
            return 0;
        }
    }
    return 1;
}

static void account_check_cb(lv_event_t *e)
{
    (void)e;
    const char *n = lv_textarea_get_text(s_ta_name), *p = lv_textarea_get_text(s_ta_pass),
               *c = lv_textarea_get_text(s_ta_confirm);
    if (n[0] && !name_ok(n)) {
        set_status("Names can use letters, digits, - and _.", 0);
    } else if (p[0] && c[0] && strcmp(p, c) != 0) {
        set_status("The passwords don't match yet.", 0);
    } else if (name_ok(n) && p[0] && strcmp(p, c) == 0) {
        set_status("Looks good.", 1);
    } else {
        set_status("", 1);
    }
    set_next("Next", name_ok(n) && p[0] && strcmp(p, c) == 0);
}

/* Whether a paired administrator may sign in from elsewhere (purr_admin.c). Only setup can switch it on. */
static void remote_admin_cb(lv_event_t *e)
{
    const char *v = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED) ? "1" : "0";
    purr_settings_kv_set("remote.admin", v);
    purr_settings_kv_set("remote.admin.setup", v);
}

static void page_account(void)
{
    purr_ui_title(s_body, "Let's set up your account");
    s_ta_name = purr_ui_input(s_body, s_group, "User name", 0);
    s_ta_pass = purr_ui_input(s_body, s_group, "Password", 1);
    s_ta_confirm = purr_ui_input(s_body, s_group, "Confirm password", 1);
    lv_obj_add_event_cb(s_ta_name, account_check_cb, LV_EVENT_VALUE_CHANGED, NULL);
    lv_obj_add_event_cb(s_ta_pass, account_check_cb, LV_EVENT_VALUE_CHANGED, NULL);
    lv_obj_add_event_cb(s_ta_confirm, account_check_cb, LV_EVENT_VALUE_CHANGED, NULL);
    make_status();
    purr_ui_dim(s_body, "You'll be the administrator, so you can add people and change security settings.");
    purr_ui_space(s_body, 6);
    purr_ui_switch(s_body, "Allow remote sign-in", purr_settings_kv_int("remote.admin", 0), remote_admin_cb);
    purr_ui_dim(s_body, "A paired administrator can sign you out after a 30 second warning and use this device from elsewhere. "
                        "You can turn this off later in Security.");
    set_next("Next", 0);
}

static void zone_cb(lv_event_t *e)
{
    char name[48];
    lv_dropdown_get_selected_str(lv_event_get_target(e), name, sizeof(name));
    const purr_setting_t *s = purr_settings_find("time.zone");
    char err[48];
    if (s != NULL) {
        s->set(name, err, sizeof(err));
    }
}

static void ntp_cb(lv_event_t *e)
{
    purr_clock_set_ntp_enabled(lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED) ? 1 : 0);
}

static void clock_cb(lv_event_t *e)
{
    purr_settings_kv_set("time.clock24", lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED) ? "1" : "0");
}

static void swatch_cb(lv_event_t *e)
{
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    purr_theme_set_accent(i);
}

static void mode_cb(lv_event_t *e)
{
    purr_theme_set_dark(lv_dropdown_get_selected(lv_event_get_target(e)) == 0);
}

/* The time controls (the Time page, and the second half of the Look and time page). */
static void time_controls(int with_ntp)
{
    if (with_ntp) {
        purr_ui_switch(s_body, "Set the time from the network", purr_clock_ntp_enabled(), ntp_cb);
        purr_ui_space(s_body, 4);
    }
    purr_ui_text(s_body, "Time zone");
    char names[400] = "";
    for (int i = 0; i < purr_settings_zone_count(); i++) {
        size_t used = strlen(names);
        snprintf(names + used, sizeof(names) - used, "%s%s", i ? "\n" : "", purr_settings_zone_name(i));
    }
    char cur[48] = "UTC";
    purr_settings_kv_get("time.zone", cur, sizeof(cur));
    int sel = 0;
    for (int i = 0; i < purr_settings_zone_count(); i++) {
        if (strcasecmp(cur, purr_settings_zone_name(i)) == 0) {
            sel = i;
        }
    }
    purr_ui_dropdown(s_body, names, sel, 200, zone_cb);
    purr_ui_space(s_body, 4);
    purr_ui_switch(s_body, "24-hour clock", purr_settings_kv_int("time.clock24", 1), clock_cb);
}

static void page_time(void)
{
    if (!droid()) {                                             /* the Froyo title bar already says it */
        purr_ui_title(s_body, "Date and time");
    }
    time_controls(droid());
    if (!droid()) {
        purr_ui_dim(s_body, "No stress, you can change these in Settings any time.");
    }
}

/* The colour controls: the accent swatches and the mode (the Colour page, and the first half of the Look and time page). */
static void colour_controls(void)
{
    lv_obj_t *grid = lv_obj_create(s_body);
    lv_obj_remove_style_all(grid);
    lv_obj_set_width(grid, LV_PCT(100));
    lv_obj_set_height(grid, LV_SIZE_CONTENT);
    lv_obj_clear_flag(grid, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(grid, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_style_pad_gap(grid, PURR_PX(4), 0);
    for (int i = 0; i < purr_theme_accent_count(); i++) {
        lv_obj_t *sw = lv_obj_create(grid);
        lv_obj_remove_style_all(sw);
        lv_obj_set_size(sw, PURR_PX(28), PURR_PX(22));
        lv_obj_set_style_bg_color(sw, lv_color_hex(purr_theme_accent_at(i)->color), 0);
        lv_obj_set_style_bg_opa(sw, LV_OPA_COVER, 0);
        lv_obj_add_flag(sw, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_clear_flag(sw, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_event_cb(sw, swatch_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);
    }
    purr_ui_space(s_body, 2);
    purr_ui_text(s_body, "Mode");
    purr_ui_dropdown(s_body, "Dark\nLight", purr_theme_dark() ? 0 : 1, 120, mode_cb);
}

static void page_colour(void)
{
    purr_ui_title(s_body, "Pick a colour you like");
    colour_controls();
}

static void dark_cb(lv_event_t *e)
{
    purr_theme_set_dark(lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED) ? 1 : 0);
}

/* One page for the look and the time (the built-in shell's first run). It has to fit without scrolling: one row of accents (the rest are in Settings, under
 * Personalization), the dark mode as a switch, the time zone and the 24-hour clock. */
static void page_look(void)
{
    lv_obj_t *grid = lv_obj_create(s_body);
    lv_obj_remove_style_all(grid);
    lv_obj_set_width(grid, LV_PCT(100));
    lv_obj_set_height(grid, LV_SIZE_CONTENT);
    lv_obj_clear_flag(grid, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(grid, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_style_pad_gap(grid, PURR_PX(4), 0);
    int n = purr_theme_accent_count() < 9 ? purr_theme_accent_count() : 9;
    for (int i = 0; i < n; i++) {
        lv_obj_t *sw = lv_obj_create(grid);
        lv_obj_remove_style_all(sw);
        lv_obj_set_size(sw, PURR_PX(28), PURR_PX(22));
        lv_obj_set_style_bg_color(sw, lv_color_hex(purr_theme_accent_at(i)->color), 0);
        lv_obj_set_style_bg_opa(sw, LV_OPA_COVER, 0);
        lv_obj_add_flag(sw, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_clear_flag(sw, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_event_cb(sw, swatch_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);
    }
    purr_ui_switch(s_body, "Dark mode", purr_theme_dark(), dark_cb);
    time_controls(0);
}

static void page_done(void)
{
    purr_ui_title(s_body, "Your " PURR_BRAND_PRODUCT " device is ready");
    if (droid() && s_part == PURR_OOBE_PART_FIRSTBOOT) {
        purr_ui_dim(s_body, "Sign in with the account you just made. Wi-Fi, apps and the rest are in Settings.");
        purr_ui_space(s_body, 4);
        purr_ui_row(s_body, "Apps from the Store", "Open the Store to add more", 1, NULL, NULL);
        set_next("Finish", 0);
        bg_update();
        return;
    }
    char line[64];
    snprintf(line, sizeof(line), "Account:  %s", s_account[0] ? s_account : "-");
    purr_ui_text(s_body, line);
    char zone[48] = "";
    purr_settings_kv_get("time.zone", zone, sizeof(zone));
    snprintf(line, sizeof(line), "Time zone:  %s", zone[0] ? zone : "UTC");
    purr_ui_text(s_body, line);
    snprintf(line, sizeof(line), "Look:  %s, %s", purr_theme_accent_at(purr_theme_accent())->name,
             purr_theme_dark() ? "dark" : "light");
    purr_ui_text(s_body, line);
    purr_ui_space(s_body, 4);
    purr_ui_dim(s_body, "Finish restarts into " PURR_BRAND_PRODUCT ", and then you can sign in.");
    set_next("Finish", 0);
    bg_update();
}

/* ---------------------------------------------------------------- the frame */

static void show_page(int idx)
{
    if (idx < 0 || idx >= s_npages) {
        if (idx >= s_npages) {
            s_ops->finish();
        }
        return;
    }
    s_idx = idx;
    s_job_active = -1;
    s_status = NULL;
    s_progress = s_stage = s_legal_label = s_srv_list = s_relay_btn = s_legal_btns = NULL;
    strip_set(0);                                               /* a page that wants the strip turns it back on */
    lv_obj_clean(s_body);
    lv_group_remove_all_objs(s_group);
    lv_obj_remove_flag(s_next, LV_OBJ_FLAG_HIDDEN);
    lv_obj_remove_flag(s_back, LV_OBJ_FLAG_HIDDEN);
    lv_obj_remove_state(s_back, LV_STATE_DISABLED);
    purr_ui_button_text(s_back, "Back");
    s_install_failed = 0;
    if (idx == 0) {
        lv_obj_add_flag(s_back, LV_OBJ_FLAG_HIDDEN);            /* the only button on the first page: centred */
    }
    place_buttons(idx == 0);
    if (s_title_lbl != NULL) {
        lv_label_set_text(s_title_lbl, page_name(s_pages[idx]));
    }
    cnt_refresh();
    set_next("Next", 1);
    lv_obj_scroll_to_y(s_body, 0, LV_ANIM_OFF);
    switch (s_pages[idx]) {
    case PG_WRONG:     page_wrong(); break;
    case PG_DEVSERVER: page_devserver(); break;
    case PG_LEGAL:     page_legal(); break;
    case PG_WIFI:      page_wifi(); break;
    case PG_RESTORING: page_restoring(); break;
    case PG_ACCOUNT:   page_account(); break;
    case PG_TIME:      page_time(); break;
    case PG_COLOUR:    page_colour(); break;
    case PG_DONE:      page_done(); break;
    case PG_FINISHING: page_finishing(); break;
    case PG_WELCOME:   page_welcome(); break;
    case PG_INSTALL:   page_install(); break;
    case PG_APPS:      page_apps(); break;
    case PG_LOOK:      page_look(); break;
    }
}

static void next_clicked(lv_event_t *e)
{
    (void)e;
    if (s_pages[s_idx] == PG_ACCOUNT) {                          /* creating the account takes a moment (hashing) */
        snprintf(s_account, sizeof(s_account), "%s", lv_textarea_get_text(s_ta_name));
        set_status("Creating your account...", 1);
        set_next("Next", 0);
        job_start(PURR_OOBE_JOB_ACCOUNT, s_account, lv_textarea_get_text(s_ta_pass));
        return;
    }
    if (s_pages[s_idx] == PG_DONE) {
        if (detour_wanted()) {                                   /* the install never got online: the network first, then Finish */
            detour_insert(s_idx);
            show_page(s_idx);
            return;
        }
        s_ops->finish();
        return;
    }
    if (s_pages[s_idx] == PG_DEVSERVER) {                        /* the owner confirmed this server: from here on, pull from it */
        if (s_srv_sel >= 0 && s_srv_sel < s_nsrv && s_ops->use_server != NULL) {
            s_ops->use_server(&s_srv[s_srv_sel]);
        }
        goto_page(PG_RESTORING);
        return;
    }
    if (s_pages[s_idx] == PG_LEGAL && droid() && s_part == PURR_OOBE_PART_FIRSTBOOT && s_ops->start_install != NULL) {
        s_ops->start_install();                                  /* the install carries on behind the pages (a no-op when it has started) */
    }
    go_next();
}

static void back_clicked(lv_event_t *e)
{
    (void)e;
    if (s_pages[s_idx] == PG_INSTALL) {                          /* the Installing page has no Back: its button is Retry once the install has stopped */
        if (s_install_failed && s_ops->retry != NULL) {
            s_install_failed = 0;
            s_ops->retry();
            purr_ui_button_text(s_back, "Back");
            lv_obj_add_state(s_back, LV_STATE_DISABLED);
            set_status("", 1);
            set_next("Next", 0);
        }
        return;
    }
    show_page(s_idx - 1);
}

void purr_oobe_start(int part, const purr_oobe_ops_t *ops, int start_page)
{
    s_ops = ops;
    s_part = part;
    s_detour = 0;
    s_preloaded = 0;
    int dev = (part == PURR_OOBE_PART_LOADER || part == PURR_OOBE_PART_LOADER_SETUP) && ops->dev_recovery != NULL && ops->dev_recovery();
    if (part == PURR_OOBE_PART_FINISHING) {
        s_pages = k_finishing;
        s_npages = 1;
    } else if (part == PURR_OOBE_PART_LOADER_SETUP) {
        s_pages = dev ? k_loader_setup_dev : k_loader_setup;
        s_npages = dev ? 3 : 2;
    } else if (part == PURR_OOBE_PART_FIRSTBOOT && ops->apps_list != NULL && ops->apps_list(s_apps, MAX_APPS_SHOWN) > 0) {
        s_preloaded = 1;                                        /* a ready-to-go image: its own page lists */
        s_pages = droid() ? k_first_droid_preloaded : k_first_preloaded;
        s_npages = droid() ? (int)(sizeof(k_first_droid_preloaded) / sizeof(k_first_droid_preloaded[0])) : (int)(sizeof(k_first_preloaded) / sizeof(k_first_preloaded[0]));
    } else {
    s_pages = part == PURR_OOBE_PART_LOADER ? (dev ? k_loader_dev : k_loader) : (droid() ? k_first_droid : k_first);
    s_npages = part == PURR_OOBE_PART_LOADER ? (dev ? (int)(sizeof(k_loader_dev) / sizeof(k_loader_dev[0]))
                                                    : (int)(sizeof(k_loader) / sizeof(k_loader[0])))
                                             : (droid() ? (int)(sizeof(k_first_droid) / sizeof(k_first_droid[0])) : (int)(sizeof(k_first) / sizeof(k_first[0])));
    }
    int w = lv_display_get_horizontal_resolution(NULL), h = lv_display_get_vertical_resolution(NULL);

    s_group = lv_group_create();
    if (s_ops->use_keypad != NULL) {
        s_ops->use_keypad(s_group);
    }
    s_sheet = lv_obj_create(lv_screen_active());
    lv_obj_remove_style_all(s_sheet);
    purr_theme_apply(s_sheet, PURR_TH_SHEET);
    lv_obj_set_size(s_sheet, w, h);
    lv_obj_clear_flag(s_sheet, LV_OBJ_FLAG_SCROLLABLE);

    int head_h = droid() ? DROID_HEAD_H : part == PURR_OOBE_PART_FIRSTBOOT ? HEAD_H : 0;       /* the Windows-style part 2 has a header for the background install; the Froyo skin has a title bar on every page */
    s_head = lv_obj_create(s_sheet);
    lv_obj_remove_style_all(s_head);
    lv_obj_set_size(s_head, w, head_h > 0 ? head_h : 1);
    lv_obj_clear_flag(s_head, LV_OBJ_FLAG_SCROLLABLE);
    s_title_lbl = s_cnt_lbl = NULL;
    if (droid()) {
        purr_theme_apply(s_head, PURR_TH_TITLE_BAR);
        s_title_lbl = lv_label_create(s_head);
        lv_obj_set_style_text_font(s_title_lbl, PURR_FONT(14), 0);
        lv_obj_set_style_text_color(s_title_lbl, lv_color_white(), 0);
        lv_obj_align(s_title_lbl, LV_ALIGN_LEFT_MID, PURR_PX(8), 0);
        s_cnt_lbl = lv_label_create(s_head);
        lv_obj_set_style_text_font(s_cnt_lbl, PURR_FONT(12), 0);
        lv_obj_set_style_text_color(s_cnt_lbl, lv_color_hex(0xBBBBBB), 0);
        lv_obj_align(s_cnt_lbl, LV_ALIGN_RIGHT_MID, PURR_PX(-8), 0);
    }

    s_bar = lv_obj_create(s_sheet);
    lv_obj_remove_style_all(s_bar);
    lv_obj_set_size(s_bar, w, bar_px());
    lv_obj_align(s_bar, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_obj_clear_flag(s_bar, LV_OBJ_FLAG_SCROLLABLE);
    if (droid()) {
        purr_theme_apply(s_bar, PURR_TH_TITLE_BAR);              /* the same grey as the title bar: Back and Next sit on it like Froyo's setup wizard */
    }
    s_back = purr_ui_button(s_bar, "Back", back_clicked, NULL);
    lv_obj_set_size(s_back, PURR_PX(78), PURR_PX(28));
    lv_obj_align(s_back, LV_ALIGN_LEFT_MID, PURR_PX(10), 0);
    s_next = purr_ui_button(s_bar, "Next", next_clicked, NULL);
    lv_obj_set_size(s_next, PURR_PX(110), PURR_PX(28));
    lv_obj_align(s_next, LV_ALIGN_RIGHT_MID, PURR_PX(-10), 0);
    if (!droid()) {
        purr_theme_apply(s_next, PURR_TH_ACCENT_BG);             /* the Froyo skin keeps the plain grey bevel; its Next is told apart by being on the right */
    }
    s_next_label = lv_obj_get_child(s_next, 0);

    /* The install that carries on in the background: a line of text in the header and a thin bar under it. */
    s_bg_label = lv_label_create(s_head);
    lv_obj_set_style_text_font(s_bg_label, PURR_FONT(12), 0);
    purr_theme_apply(s_bg_label, PURR_TH_DIM);
    s_bg_bar = lv_bar_create(s_sheet);
    lv_obj_set_size(s_bg_bar, w, PURR_PX(3));
    lv_bar_set_range(s_bg_bar, 0, 1000);
    style_bar(s_bg_bar);
    lv_obj_align(s_bg_bar, LV_ALIGN_TOP_LEFT, 0, head_px() - PURR_PX(2));
    lv_obj_add_flag(s_bg_label, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_bg_bar, LV_OBJ_FLAG_HIDDEN);

    s_strip_lbl = s_strip_bar = NULL;
    if (part != PURR_OOBE_PART_FIRSTBOOT) {                     /* part 2 has its own header line above; the others borrow the same look */
        s_strip_lbl = lv_label_create(s_sheet);
        lv_obj_set_style_text_font(s_strip_lbl, PURR_FONT(12), 0);
        purr_theme_apply(s_strip_lbl, PURR_TH_DIM);
        lv_label_set_long_mode(s_strip_lbl, LV_LABEL_LONG_SCROLL_CIRCULAR);
        lv_obj_set_width(s_strip_lbl, w - PURR_PX(20));
        lv_obj_set_style_text_align(s_strip_lbl, LV_TEXT_ALIGN_RIGHT, 0);
        lv_obj_align(s_strip_lbl, LV_ALIGN_TOP_LEFT, PURR_PX(10), PURR_PX(5));
        s_strip_bar = lv_bar_create(s_sheet);
        lv_obj_set_size(s_strip_bar, w, PURR_PX(3));
        lv_bar_set_range(s_strip_bar, 0, 1000);
        style_bar(s_strip_bar);
        lv_obj_align(s_strip_bar, LV_ALIGN_TOP_LEFT, 0, head_px() - PURR_PX(2));
        lv_obj_add_flag(s_strip_lbl, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_strip_bar, LV_OBJ_FLAG_HIDDEN);
    }

    s_body = lv_obj_create(s_sheet);
    lv_obj_remove_style_all(s_body);
    lv_obj_set_size(s_body, w, h - head_h - bar_px());
    lv_obj_align(s_body, LV_ALIGN_TOP_LEFT, 0, head_h);
    lv_obj_set_flex_flow(s_body, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(s_body, droid() ? PURR_PX(3) : PURR_PX(4), 0);
    lv_obj_set_style_pad_hor(s_body, droid() ? PURR_PX(8) : PURR_PX(12), 0);
    lv_obj_set_style_pad_top(s_body, droid() ? PURR_PX(6) : PURR_PX(10), 0);
    lv_obj_set_scrollbar_mode(s_body, LV_SCROLLBAR_MODE_OFF);
    lv_obj_set_scroll_dir(s_body, LV_DIR_VER);

    if (s_timer == NULL) {
        s_timer = lv_timer_create(tick_cb, 100, NULL);
    }
    if (start_page < 0) {                                       /* -1: straight to the install (an unattended recovery) */
        goto_page(PG_RESTORING);
        return;
    }
    show_page(start_page < s_npages ? start_page : 0);
}

int purr_oobe_page_count(int part)
{
    return part == PURR_OOBE_PART_LOADER ? (int)(sizeof(k_loader) / sizeof(k_loader[0]))
                                         : (int)(sizeof(k_first) / sizeof(k_first[0]));
}
