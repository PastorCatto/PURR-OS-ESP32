/*
 * purr_ui_studio.c - PURR Studio's screens, after the approved mock-up (2026-12-25): home, System image, the passphrase question, Building and Done; and an Apps list
 * in the same style (not in the mock-up), as are the Boot menu and Bootloader parts and the second passphrase question. Sizes are in dp. The model is read and changed only with the Studio's lock held.
 */
#include "purr_ui_studio.h"

#include <stdio.h>
#include <string.h>

#include "login.h"
#include "purr_lvgl.h"
#include "purr_settings.h"
#include "purr_studio.h"
#include "purr_sysupdate.h"
#include "purr_ui_core.h"
#include "purr_ui_metrics.h"
#include "purr_ui_theme.h"
#include "purr_holo_priv.h"

#define ACCENT  0x33B5E5
#define WHITE   0xF2F2F2
#define DIM     0xA0A0A0
#define LINE    0x2E2E2E
#define BUTTON  0x3A3A3A
#define PRIMARY 0x1F6F8F
#define SURFACE 0x161616
#define GREEN   0x99CC00
#define RED     0xCC4444
#define AMBER   0xFFBB33

#define LOG_MAX 12

enum { PG_HOME, PG_SYSTEM, PG_APPS, PG_JOB };
enum { DLG_NONE, DLG_SIGN_DEV, DLG_SIGN_SYSTEM, DLG_SIGN_APP, DLG_VERSION };   /* a system: the developer key's question, then the boot key's */

static lv_obj_t *s_sheet, *s_head, *s_head_title, *s_arrow, *s_body;
static lv_obj_t *s_dlg_shade, *s_dlg, *s_dlg_input;
static lv_group_t *s_group;
static lv_timer_t *s_timer;
static int s_open, s_page, s_dlg_kind, s_auto_done;
static unsigned s_rev;
static int s_conn = -1, s_near_n = -1;
/* System image page: the choices */
static int s_board;                                 /* 0..2 in k_boards */
static unsigned s_parts = 1u << PURR_ST_KERNEL;     /* bit n: purr_st_part_name(n) */
static char s_dev_pass[PURR_ST_PASS];              /* the developer key's passphrase while the boot key's is asked; wiped when a question closes */
static char s_version[16];
static char s_app[24];                              /* the app the passphrase question is for */
/* Building / Done page */
static lv_obj_t *s_job_title, *s_job_sub, *s_job_bar, *s_job_log, *s_job_line[LOG_MAX];
static int s_job_done_look = -1;
static purr_link_peer_t s_near[6];

static const char *const k_boards[] = {"tdeck_plus", "heltec_v3", "waveshare154"};
/* The parts each of them has. The Heltec's image has no boot menu, Broken Kitty or KittenOS (tools/hw/make_heltec_image.sh). */
#define ALL_PARTS ((1u << PURR_ST_PARTS) - 1)
static const unsigned k_board_parts[] = {ALL_PARTS, 1u << PURR_ST_KERNEL | 1u << PURR_ST_DRIVERS | 1u << PURR_ST_BOOTLOADER, ALL_PARTS};
static const char *const k_part_key[PURR_ST_PARTS] = {"boot and developer keys", "boot key", "boot key", "developer key", "boot key, keeps its own version",
                                                      "built only, flash it over USB"};

static void show_page(int page);

/* The parts a build takes: the chosen ones the board has. */
static unsigned chosen_parts(void)
{
    return s_parts & k_board_parts[s_board];
}

static int D(int v) { return purr_ui_dp(v); }
static const lv_font_t *F(int sp) { return purr_ui_font(sp); }  /* the system's fonts round up: the mock-up's 17 and 13 are asked for as 16 and 12 */

int w10m_studio_allowed(void)
{
    return purr_login_current()->name[0] != '\0' && (purr_login_is_root() || purr_login_current()->role == PURR_ROLE_USER_ADMIN);
}

/* ---------------------------------------------------------------- pieces (the mock-up's) */

static lv_obj_t *box(lv_obj_t *p)
{
    lv_obj_t *o = lv_obj_create(p);
    lv_obj_remove_style_all(o);
    lv_obj_clear_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(o, LV_OBJ_FLAG_EVENT_BUBBLE);
    lv_obj_clear_flag(o, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_size(o, LV_PCT(100), LV_SIZE_CONTENT);
    return o;
}

static void fill(lv_obj_t *o, uint32_t c)
{
    lv_obj_set_style_bg_color(o, lv_color_hex(c), 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
}

static lv_obj_t *label(lv_obj_t *p, const char *t, int sp, uint32_t c)
{
    lv_obj_t *l = lv_label_create(p);
    lv_obj_set_style_text_font(l, F(sp), 0);
    lv_obj_set_style_text_color(l, lv_color_hex(c), 0);
    lv_label_set_text(l, t);
    return l;
}

static lv_obj_t *wrap(lv_obj_t *p, const char *t, int sp, uint32_t c)
{
    lv_obj_t *l = label(p, t, sp, c);
    lv_obj_set_width(l, LV_PCT(100));
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    return l;
}

static void gap(lv_obj_t *p, int h) { lv_obj_set_height(box(p), h); }

static void column(lv_obj_t *o, int pad_row)
{
    lv_obj_set_flex_flow(o, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(o, pad_row, 0);
}

static void underline(lv_obj_t *o, uint32_t c, int w)
{
    lv_obj_set_style_border_side(o, LV_BORDER_SIDE_BOTTOM, 0);
    lv_obj_set_style_border_width(o, w, 0);
    lv_obj_set_style_border_color(o, lv_color_hex(c), 0);
}

static void clickable(lv_obj_t *o, lv_event_cb_t cb, void *ud)
{
    lv_obj_add_flag(o, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_color(o, lv_color_hex(ACCENT), LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(o, LV_OPA_30, LV_STATE_PRESSED);
    lv_obj_add_event_cb(o, cb, LV_EVENT_CLICKED, ud);
}

static void section(lv_obj_t *p, const char *t)
{
    gap(p, D(9));
    lv_obj_t *s = box(p);
    lv_obj_set_style_pad_bottom(s, D(4), 0);
    underline(s, ACCENT, D(1));
    label(s, t, 12, ACCENT);
}

static lv_obj_t *row(lv_obj_t *p, const char *title, const char *sub, int chevron, lv_event_cb_t cb, void *ud)
{
    lv_obj_t *r = box(p);
    lv_obj_set_style_pad_ver(r, D(5), 0);
    underline(r, LINE, D(1));
    lv_obj_t *col = box(r);
    lv_obj_set_width(col, LV_PCT(chevron ? 92 : 100));
    column(col, D(2));
    wrap(col, title, 16, WHITE);
    if (sub != NULL) {
        wrap(col, sub, 12, DIM);
    }
    if (chevron) {
        lv_obj_align(label(r, LV_SYMBOL_RIGHT, 14, DIM), LV_ALIGN_RIGHT_MID, 0, 0);
    }
    if (cb != NULL) {
        clickable(r, cb, ud);
    }
    return r;
}

/* A radio button or checkbox line; on < 0: one that cannot be chosen, greyed. */
static void pick(lv_obj_t *p, const char *t, const char *sub, int on, int radio, lv_event_cb_t cb, void *ud)
{
    lv_obj_t *r = box(p);
    lv_obj_set_style_pad_ver(r, D(5), 0);
    lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(r, D(14), 0);
    lv_obj_t *m = box(r);
    lv_obj_set_size(m, D(20), D(20));
    lv_obj_set_style_border_width(m, D(2), 0);
    lv_obj_set_style_border_color(m, lv_color_hex(on > 0 ? ACCENT : on < 0 ? LINE : DIM), 0);
    lv_obj_set_style_radius(m, radio ? LV_RADIUS_CIRCLE : D(2), 0);
    if (on > 0 && radio) {
        lv_obj_t *dot = box(m);
        lv_obj_set_size(dot, D(10), D(10));
        fill(dot, ACCENT);
        lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, 0);
        lv_obj_center(dot);
    } else if (on > 0) {
        fill(m, ACCENT);
        lv_obj_center(label(m, LV_SYMBOL_OK, 12, 0x000000));
    }
    lv_obj_t *col = box(r);
    lv_obj_set_width(col, LV_SIZE_CONTENT);
    column(col, D(1));
    label(col, t, 16, on < 0 ? DIM : WHITE);
    if (sub != NULL) {
        label(col, sub, 12, DIM);
    }
    if (cb != NULL) {
        clickable(r, cb, ud);
    }
}

static lv_obj_t *button(lv_obj_t *p, const char *t, int primary, int width_pct, lv_event_cb_t cb, void *ud)
{
    lv_obj_t *b = box(p);
    lv_obj_set_width(b, LV_PCT(width_pct));
    lv_obj_set_height(b, D(46));
    fill(b, primary ? PRIMARY : BUTTON);
    lv_obj_set_style_radius(b, D(2), 0);
    lv_obj_center(label(b, t, 16, primary >= 0 ? WHITE : DIM));
    if (cb != NULL) {
        lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_style_bg_color(b, lv_color_hex(ACCENT), LV_STATE_PRESSED);
        lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, ud);
    }
    return b;
}

static void not_yet(lv_event_t *e) { w10m_banner((const char *)lv_event_get_user_data(e), 0); }

/* The computer's name as the screens say it: what the helper told, else the paired name. */
static const char *keys_folder(const purr_st_view_t *v) { return v->keys_dir[0] != '\0' ? v->keys_dir : "signing_keys"; }

static void computer_name(const purr_st_view_t *v, char out[24])
{
    char paired[17];
    purr_studio_computer(paired);
    snprintf(out, 24, "%s", v->computer[0] != '\0' ? v->computer : (paired[0] != '\0' ? paired : "the computer"));
}

/* ---------------------------------------------------------------- the passphrase question */

static void wipe_input(void)
{
    if (s_dlg_input != NULL) {
        char *t = (char *)lv_textarea_get_text(s_dlg_input);     /* the textarea's own copy, overwritten before it is let go */
        if (t != NULL) {
            purr_st_wipe(t, strlen(t));
        }
        lv_textarea_set_text(s_dlg_input, "");
    }
}

static void dlg_close(void)
{
    purr_st_wipe(s_dev_pass, sizeof(s_dev_pass));
    if (s_dlg_shade == NULL) {
        return;
    }
    wipe_input();
    lv_indev_t *kb = purr_lvgl_keypad();
    if (kb != NULL) {
        lv_indev_set_group(kb, NULL);
    }
    lv_obj_delete(s_dlg_shade);
    s_dlg_shade = s_dlg = s_dlg_input = NULL;
    s_dlg_kind = DLG_NONE;
}

static void cancel_cb(lv_event_t *e)
{
    (void)e;
    dlg_close();
}

/* Starts a system's or an app's build with the passphrases given; then the Building page. A refusal keeps the open question, to type again. */
static void start_build(int kind, const char *boot_pass, const char *dev_pass)
{
    int ok = 0;
    purr_studio_lock();
    purr_st_app_t *a = purr_studio_app();
    char why[160] = "";
    if (a != NULL) {
        ok = (kind == DLG_SIGN_APP ? purr_st_app_build_app(a, s_app, dev_pass)
                                   : purr_st_app_build_system(a, k_boards[s_board], chosen_parts(), s_version, boot_pass, dev_pass)) == 0;
        snprintf(why, sizeof(why), "%s", a->view.error);
    }
    purr_studio_unlock();
    if (!ok) {
        w10m_banner(why[0] != '\0' ? why : "It could not start.", 1);
        if (a != NULL && why[0] != '\0') {
            return;
        }
    }
    dlg_close();
    show_page(PG_JOB);
}

static void ask_sign(int kind);

static void confirm_cb(lv_event_t *e)
{
    (void)e;
    if (s_dlg_input == NULL) {
        return;
    }
    char text[PURR_ST_PASS], dev[PURR_ST_PASS];
    snprintf(text, sizeof(text), "%s", lv_textarea_get_text(s_dlg_input));
    int kind = s_dlg_kind;
    if (kind == DLG_VERSION) {
        if (text[0] != '\0') {
            snprintf(s_version, sizeof(s_version), "%.15s", text);
        }
        dlg_close();
        show_page(PG_SYSTEM);
    } else if (kind == DLG_SIGN_DEV && (chosen_parts() & PURR_ST_BOOT_PARTS) != 0) {
        if (text[0] == '\0') {
            w10m_banner("Type the passphrase of the developer key.", 1);
        } else {
            ask_sign(DLG_SIGN_SYSTEM);              /* the next question; it replaces this one, then keeps what was typed here */
            if (s_dlg_kind == DLG_SIGN_SYSTEM) {
                memcpy(s_dev_pass, text, sizeof(text));
            }
        }
    } else if (kind == DLG_SIGN_DEV || kind == DLG_SIGN_APP) {       /* the developer's key is all that is needed */
        start_build(kind, NULL, text);
    } else {
        memcpy(dev, s_dev_pass, sizeof(dev));
        start_build(kind, text, dev);
        purr_st_wipe(dev, sizeof(dev));
    }
    purr_st_wipe(text, sizeof(text));
}

static void dialog(int kind, const char *title, const char *line, const char *note, const char *hint, const char *ok_text, int secret, const char *value)
{
    dlg_close();
    s_dlg_kind = kind;
    s_dlg_shade = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(s_dlg_shade);
    lv_obj_clear_flag(s_dlg_shade, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(s_dlg_shade, LV_OBJ_FLAG_CLICKABLE);            /* nothing under it can be touched */
    lv_obj_set_size(s_dlg_shade, w10m_disp_w(), w10m_disp_h());
    fill(s_dlg_shade, 0x000000);
    lv_obj_set_style_bg_opa(s_dlg_shade, LV_OPA_70, 0);
    s_dlg = box(s_dlg_shade);
    lv_obj_set_width(s_dlg, w10m_disp_w() - D(32));
    fill(s_dlg, 0x1E1E1E);
    lv_obj_set_style_radius(s_dlg, D(2), 0);
    lv_obj_set_style_pad_all(s_dlg, D(16), 0);
    column(s_dlg, D(10));
    wrap(s_dlg, title, 19, ACCENT);
    if (line != NULL) {
        wrap(s_dlg, line, 14, WHITE);
    }
    if (note != NULL) {
        wrap(s_dlg, note, 12, DIM);
    }
    s_dlg_input = lv_textarea_create(s_dlg);
    lv_obj_remove_style_all(s_dlg_input);
    lv_textarea_set_one_line(s_dlg_input, true);
    lv_obj_set_width(s_dlg_input, LV_PCT(100));
    lv_obj_set_height(s_dlg_input, D(44));
    lv_obj_set_style_pad_top(s_dlg_input, D(10), 0);
    lv_obj_set_style_text_font(s_dlg_input, F(18), 0);
    lv_obj_set_style_text_color(s_dlg_input, lv_color_hex(WHITE), 0);
    underline(s_dlg_input, ACCENT, D(2));
    lv_obj_set_style_border_width(s_dlg_input, D(2), LV_PART_CURSOR);
    lv_obj_set_style_border_color(s_dlg_input, lv_color_hex(ACCENT), LV_PART_CURSOR);
    lv_obj_set_style_border_side(s_dlg_input, LV_BORDER_SIDE_LEFT, LV_PART_CURSOR);
    lv_textarea_set_max_length(s_dlg_input, secret ? PURR_ST_PASS - 1 : 15);
    if (secret) {
        lv_textarea_set_password_mode(s_dlg_input, true);
        lv_textarea_set_password_show_time(s_dlg_input, 0);        /* never shown, not even the last letter */
    } else if (value != NULL) {
        lv_textarea_set_text(s_dlg_input, value);
    }
    lv_obj_add_event_cb(s_dlg_input, confirm_cb, LV_EVENT_READY, NULL);       /* Enter on the keyboard */
    lv_group_add_obj(s_group, s_dlg_input);
    lv_group_focus_obj(s_dlg_input);
    lv_indev_t *kb = purr_lvgl_keypad();
    if (kb != NULL) {
        lv_indev_set_group(kb, s_group);
    }
    if (hint != NULL) {
        wrap(s_dlg, hint, 12, DIM);
    }
    lv_obj_t *br = box(s_dlg);
    lv_obj_set_flex_flow(br, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(br, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    button(br, "Cancel", 0, 48, cancel_cb, NULL);
    button(br, ok_text, 1, 48, confirm_cb, NULL);
    lv_obj_center(s_dlg);
}

/* A passphrase question (DLG_SIGN_*) for its role's key; says so instead if the computer has none. A system with both keys asks the developer's first. */
static void ask_sign(int kind)
{
    const char *role = kind == DLG_SIGN_SYSTEM ? "boot" : "developer";
    unsigned parts = chosen_parts();
    int two = kind != DLG_SIGN_APP && (parts & PURR_ST_DEV_PARTS) != 0 && (parts & PURR_ST_BOOT_PARTS) != 0;
    char title[64], line[128], host[24];
    purr_studio_lock();
    purr_st_app_t *a = purr_studio_app();
    const purr_st_key_t *k = a != NULL ? purr_st_app_key(a, role) : NULL;
    int ready = a != NULL && a->view.ready, busy = a != NULL && purr_st_app_busy(a);
    if (k != NULL) {
        computer_name(&a->view, host);
        const char *which = !two ? "" : kind == DLG_SIGN_DEV ? " (1 of 2)" : " (2 of 2)";
        snprintf(line, sizeof(line), "Key id %d%s,%c%s/%s.key on %s.", k->id, which, two ? '\n' : ' ', keys_folder(&a->view), k->name, host);
    }
    purr_studio_unlock();
    if (!ready || busy || k == NULL) {
        w10m_banner(!ready ? "The computer is not connected." : busy ? "Something is still running." : "The computer has no such key.", 1);
        return;
    }
    snprintf(title, sizeof(title), "Sign with your %s key", role);
    dialog(kind, title, line, "Used for this build only. Studio does not keep the passphrase.", "Type on your PC keyboard.",
           two && kind == DLG_SIGN_DEV ? "Next" : "Sign", 1, NULL);
}

/* ---------------------------------------------------------------- the pages */

static void head(const char *title, int back)
{
    lv_label_set_text(s_head_title, title);
    if (back) {
        lv_obj_remove_flag(s_arrow, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(s_arrow, LV_OBJ_FLAG_HIDDEN);
    }
    lv_obj_align(s_head_title, LV_ALIGN_LEFT_MID, back ? D(40) : D(16), 0);
}

static void pull_cb(lv_event_t *e)
{
    (void)e;
    purr_studio_lock();
    purr_st_app_t *a = purr_studio_app();
    char why[160] = "";
    if (a != NULL && purr_st_app_pull(a) != 0) {
        snprintf(why, sizeof(why), "%s", a->view.error);
    }
    purr_studio_unlock();
    if (why[0] != '\0') {
        w10m_banner(why, 1);
    }
}

static void goto_cb(lv_event_t *e) { show_page((int)(intptr_t)lv_event_get_user_data(e)); }

static void pair_cb(lv_event_t *e)
{
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    if (i >= 0 && i < s_near_n && purr_studio_pair(s_near[i].id) != 0) {
        w10m_banner("Could not ask that computer to pair.", 1);
    }
}

/* The flow as the screens read it: a copy without either passphrase. */
static void copy_flow(purr_st_flow_t *out, const purr_st_flow_t *in)
{
    *out = *in;
    purr_st_wipe(out->pass, sizeof(out->pass));
    purr_st_wipe(out->dev_pass, sizeof(out->dev_pass));
}

static void card(lv_obj_t *p, const char *name, const char *state, uint32_t state_color, const char *l1, const char *l2)
{
    lv_obj_t *c = box(p);
    fill(c, SURFACE);
    lv_obj_set_style_pad_all(c, D(12), 0);
    column(c, D(3));
    lv_obj_t *h = box(c);
    lv_obj_t *n = label(h, name, 18, WHITE);
    lv_obj_align(n, LV_ALIGN_LEFT_MID, 0, 0);
    lv_obj_align(label(h, state, 12, state_color), LV_ALIGN_RIGHT_MID, 0, 0);
    wrap(c, l1, 12, DIM);
    if (l2 != NULL) {
        wrap(c, l2, 12, DIM);
    }
}

static void home(void)
{
    head("PURR Studio", 0);
    gap(s_body, D(4));
    purr_studio_lock();
    purr_st_app_t *a = purr_studio_app();
    static purr_st_view_t v;                        /* a copy, so the lock is not held while drawing */
    static purr_st_flow_t f;
    if (a != NULL) {
        v = a->view;
        copy_flow(&f, &a->flow);
    } else {
        memset(&v, 0, sizeof(v));
        memset(&f, 0, sizeof(f));
    }
    purr_studio_unlock();
    int conn = purr_studio_conn();
    char host[24], line[160];
    computer_name(&v, host);
    if (conn == PURR_STUDIO_UNPAIRED || conn == PURR_STUDIO_NO_LINK) {
        card(s_body, "No computer yet", "Not paired", AMBER,
             conn == PURR_STUDIO_NO_LINK ? "The pairing driver is not loaded." : "On your computer, run: purrstrap studio vm",
             conn == PURR_STUDIO_NO_LINK ? NULL : "Then choose it below and compare the six digits.");
        if (conn == PURR_STUDIO_UNPAIRED) {
            section(s_body, "NEARBY COMPUTERS");
            s_near_n = purr_link_nearby(s_near, (int)(sizeof(s_near) / sizeof(s_near[0])));
            int shown = 0;
            for (int i = 0; i < s_near_n; i++) {
                if (!s_near[i].paired) {
                    row(s_body, s_near[i].name, "Pair with this computer", 1, pair_cb, (void *)(intptr_t)i);
                    shown++;
                }
            }
            if (shown == 0) {
                row(s_body, "Looking...", "The computer appears once studio pair is waiting", 0, NULL, NULL);
            }
        }
        return;
    }
    int up = conn == PURR_STUDIO_CONNECTED && v.ready;
    if (up && v.have_status) {
        char state[48];
        if (v.behind > 0) {
            snprintf(state, sizeof(state), "%d new to pull", v.behind);
        } else if (v.changed > 0) {
            snprintf(state, sizeof(state), "%d files changed", v.changed);
        } else {
            snprintf(state, sizeof(state), "up to date");
        }
        snprintf(line, sizeof(line), "Source: %s at %s, %s", v.branch, v.commit, state);
    } else {
        snprintf(line, sizeof(line), "%s", up ? "Reading the source..." : "On your computer, run: purrstrap studio vm");
    }
    char l1[48];
    snprintf(l1, sizeof(l1), "%s helper, paired", strcmp(v.host, "darwin") == 0 ? "macOS" : strncmp(v.host, "win", 3) == 0 ? "Windows" : "Linux");
    card(s_body, host, up ? "Connected" : conn == PURR_STUDIO_CONNECTING ? "Connecting" : "Not connected", up ? GREEN : conn == PURR_STUDIO_CONNECTING ? AMBER : RED,
         l1, line);

    section(s_body, "SOURCE");
    row(s_body, "Pull the latest source", v.pulled[0] != '\0' ? v.pulled : "Fast-forward only", 1, pull_cb, NULL);
    section(s_body, "BUILD");
    if (f.kind != PURR_ST_FLOW_NONE && f.kind != PURR_ST_FLOW_PULL) {
        char t[80];
        snprintf(t, sizeof(t), "%s", f.phase >= PURR_ST_DONE_OK ? "Last build" : "Building now");
        row(s_body, t, f.title, 1, goto_cb, (void *)(intptr_t)PG_JOB);
    }
    row(s_body, "System image", "T-Deck Plus, Heltec V3, Waveshare 1.54", 1, goto_cb, (void *)(intptr_t)PG_SYSTEM);
    if (v.n_apps > 0) {
        snprintf(line, sizeof(line), "Build, sign and publish: %d apps in Apps", v.n_apps);
    } else {
        snprintf(line, sizeof(line), "Build, sign and publish");
    }
    row(s_body, "Apps", line, 1, goto_cb, (void *)(intptr_t)PG_APPS);
    row(s_body, "Update this Studio", "From the studio channel", 1, not_yet, (void *)"Not yet: there is no studio channel.");
    section(s_body, "DEVICES");
    row(s_body, "T-Deck Plus", "Developer session: screen, apps, files, logs", 1, not_yet, (void *)"Not yet: the developer session is the next step.");
    section(s_body, "KEYS");
    snprintf(line, sizeof(line), "%s on %s", keys_folder(&v), host);
    row(s_body, line, "Passphrase asked every build, never kept", 0, NULL, NULL);
}

static void board_cb(lv_event_t *e)
{
    s_board = (int)(intptr_t)lv_event_get_user_data(e);
    show_page(PG_SYSTEM);
}

static void part_cb(lv_event_t *e)
{
    s_parts ^= 1u << (int)(intptr_t)lv_event_get_user_data(e);
    show_page(PG_SYSTEM);
}

static void version_cb(lv_event_t *e)
{
    (void)e;
    dialog(DLG_VERSION, "Version", "Like 1.3.0. Published to the dev server.", NULL, "Type on your PC keyboard.", "Set", 0, s_version);
}

static void build_cb(lv_event_t *e)
{
    (void)e;
    unsigned parts = chosen_parts();
    if (parts == 0) {
        w10m_banner("Choose at least one part.", 1);
    } else if (parts & PURR_ST_DEV_PARTS) {
        ask_sign(DLG_SIGN_DEV);
    } else if (parts & PURR_ST_BOOT_PARTS) {
        ask_sign(DLG_SIGN_SYSTEM);
    } else {
        start_build(DLG_SIGN_SYSTEM, NULL, NULL);          /* the bootloader alone: nothing is signed */
    }
}

static void system_page(void)
{
    head("System image", 1);
    char host[24], sub[80];
    purr_studio_lock();
    purr_st_app_t *a = purr_studio_app();
    static purr_st_view_t v;
    if (a != NULL) {
        v = a->view;
    }
    purr_studio_unlock();
    computer_name(&v, host);
    section(s_body, "BOARD");
    for (int i = 0; i < 3; i++) {
        pick(s_body, purr_st_board_name(k_boards[i]), NULL, s_board == i, 1, board_cb, (void *)(intptr_t)i);
    }
    section(s_body, "PARTS");
    for (int i = 0; i < PURR_ST_PARTS; i++) {
        int none = !((k_board_parts[s_board] >> i) & 1);
        pick(s_body, purr_st_part_name(i), none ? "this board has none" : k_part_key[i], none ? -1 : (int)((s_parts >> i) & 1), 0, none ? NULL : part_cb,
             (void *)(intptr_t)i);
    }
    section(s_body, "OPTIONS");
    char t[32];
    snprintf(t, sizeof(t), "Version %s", s_version);
    snprintf(sub, sizeof(sub), "Publish to the dev server on %s", host);
    row(s_body, t, sub, 1, version_cb, NULL);
    gap(s_body, D(14));
    button(s_body, "Build", 1, 100, build_cb, NULL);
    gap(s_body, D(14));
}

static void app_cb(lv_event_t *e)
{
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    purr_studio_lock();
    purr_st_app_t *a = purr_studio_app();
    if (a != NULL && i < a->view.n_apps) {
        snprintf(s_app, sizeof(s_app), "%s", a->view.apps[i]);
    }
    purr_studio_unlock();
    ask_sign(DLG_SIGN_APP);
}

static void apps_page(void)
{
    head("Apps", 1);
    purr_studio_lock();
    purr_st_app_t *a = purr_studio_app();
    static purr_st_view_t v;
    if (a != NULL) {
        v = a->view;
    }
    purr_studio_unlock();
    section(s_body, "APPS IN THE SOURCE");
    if (v.n_apps == 0) {
        row(s_body, "None yet", "Connect to the computer to list its apps", 0, NULL, NULL);
    }
    for (int i = 0; i < v.n_apps; i++) {
        row(s_body, v.apps[i], "Build, sign and publish", 1, app_cb, (void *)(intptr_t)i);
    }
    gap(s_body, D(14));
}

static void cancel_build_cb(lv_event_t *e)
{
    (void)e;
    purr_studio_lock();
    if (purr_studio_app() != NULL) {
        purr_st_app_cancel(purr_studio_app());
    }
    purr_studio_unlock();
}

static void back_home_cb(lv_event_t *e)
{
    (void)e;
    show_page(PG_HOME);
}

/* The Building / Done page's words, bar and log, without building it again. */
static void job_refresh(void)
{
    static purr_st_flow_t f;
    static char lines[LOG_MAX][PURR_ST_LINE];
    int n = 0, done_now = 0, total = 0, count = 0;
    purr_studio_lock();
    purr_st_app_t *a = purr_studio_app();
    if (a != NULL) {
        copy_flow(&f, &a->flow);
        done_now = a->view.prog_done;
        total = a->view.prog_total;
        count = a->view.count;
        int want = f.phase >= PURR_ST_DONE_OK ? 8 : LOG_MAX;
        n = count < want ? count : want;
        for (int i = 0; i < n; i++) {
            snprintf(lines[i], PURR_ST_LINE, "%s", purr_st_line(&a->view, count - n + i));
        }
    } else {
        memset(&f, 0, sizeof(f));
    }
    purr_studio_unlock();
    int done = f.phase >= PURR_ST_DONE_OK;
    if (done != s_job_done_look) {
        show_page(PG_JOB);                          /* the buttons and the title change */
        return;
    }
    lv_label_set_text(s_job_title, f.title);
    char sub[160];
    uint32_t c = DIM;
    int pct = total > 0 ? 100 * done_now / total : 0;
    if (done) {
        snprintf(sub, sizeof(sub), "%s", f.outcome);
        c = f.phase == PURR_ST_DONE_OK ? GREEN : f.phase == PURR_ST_DONE_FAILED ? RED : DIM;
        pct = 100;
    } else if (f.phase == PURR_ST_BUILDING) {
        if (total > 0) {
            snprintf(sub, sizeof(sub), "Compiling %d of %d files", done_now, total);
        } else {
            snprintf(sub, sizeof(sub), "Building %s...", f.kind == PURR_ST_FLOW_SYSTEM ? purr_st_part_name(f.part) : f.app);
        }
    } else if (f.phase == PURR_ST_SIGNING) {
        snprintf(sub, sizeof(sub), "Signing with key id %d...", f.key_id);
    } else if (f.phase == PURR_ST_PUBLISHING) {
        if (f.kind == PURR_ST_FLOW_SYSTEM && f.part == PURR_ST_DRIVERS) {
            snprintf(sub, sizeof(sub), "Publishing the drivers and system modules...");
        } else {
            snprintf(sub, sizeof(sub), f.kind == PURR_ST_FLOW_SYSTEM ? "Signing %s with key id %d and publishing..." : "Publishing to the dev server...",
                     purr_st_part_name(f.part), f.key_id);
        }
    } else {
        snprintf(sub, sizeof(sub), "Working...");
    }
    lv_label_set_text(s_job_sub, sub);
    lv_obj_set_style_text_color(s_job_sub, lv_color_hex(c), 0);
    lv_bar_set_value(s_job_bar, pct, LV_ANIM_OFF);
    lv_obj_set_style_bg_color(s_job_bar, lv_color_hex(!done ? ACCENT : f.phase == PURR_ST_DONE_OK ? GREEN : f.phase == PURR_ST_DONE_FAILED ? RED : BUTTON),
                              LV_PART_INDICATOR);
    for (int i = 0; i < LOG_MAX; i++) {
        lv_label_set_text(s_job_line[i], i < n ? lines[i] : "");
        lv_obj_set_style_text_color(s_job_line[i], lv_color_hex(done ? WHITE : DIM), 0);
    }
}

static void job_page(void)
{
    static purr_st_flow_t f;
    purr_studio_lock();
    if (purr_studio_app() != NULL) {
        copy_flow(&f, &purr_studio_app()->flow);
    }
    purr_studio_unlock();
    int done = f.phase >= PURR_ST_DONE_OK;
    s_job_done_look = done;
    head(!done ? "Building" : f.phase == PURR_ST_DONE_OK ? "Done" : f.phase == PURR_ST_DONE_FAILED ? "Failed" : "Cancelled", 1);
    gap(s_body, D(10));
    s_job_title = wrap(s_body, "", 16, WHITE);
    s_job_sub = wrap(s_body, "", 14, DIM);
    gap(s_body, D(10));
    s_job_bar = lv_bar_create(s_body);
    lv_obj_remove_style_all(s_job_bar);
    lv_obj_set_size(s_job_bar, LV_PCT(100), D(6));
    fill(s_job_bar, LINE);
    lv_obj_set_style_bg_opa(s_job_bar, LV_OPA_COVER, LV_PART_INDICATOR);
    lv_bar_set_range(s_job_bar, 0, 100);
    gap(s_body, D(14));
    s_job_log = box(s_body);
    lv_obj_set_height(s_job_log, done ? D(230) : D(290));
    fill(s_job_log, SURFACE);
    lv_obj_set_style_pad_all(s_job_log, D(10), 0);
    column(s_job_log, D(4));
    for (int i = 0; i < LOG_MAX; i++) {
        s_job_line[i] = label(s_job_log, "", 12, DIM);
        lv_obj_set_width(s_job_line[i], LV_PCT(100));
        lv_label_set_long_mode(s_job_line[i], LV_LABEL_LONG_CLIP);
        lv_obj_set_height(s_job_line[i], F(12)->line_height);
    }
    gap(s_body, D(14));
    if (done) {
        if (f.kind == PURR_ST_FLOW_SYSTEM && f.phase == PURR_ST_DONE_OK && (f.parts & ~(1u << PURR_ST_BOOTLOADER)) != 0) {
            char t[64];
            snprintf(t, sizeof(t), "Install on %s", purr_st_board_name(f.board));
            button(s_body, t, -1, 100, not_yet, (void *)"Not yet: use Settings > Updates on the device.");
            gap(s_body, D(8));
        }
        button(s_body, "Back to Studio", 0, 100, back_home_cb, NULL);
    } else {
        button(s_body, "Cancel build", 0, 100, cancel_build_cb, NULL);
    }
    job_refresh();
}

static void show_page(int page)
{
    if (s_body == NULL) {
        return;
    }
    int scroll = page == s_page ? lv_obj_get_scroll_y(s_body) : 0;
    s_page = page;
    s_job_title = s_job_sub = s_job_bar = s_job_log = NULL;
    lv_obj_clean(s_body);
    if (page == PG_HOME) {
        home();
    } else if (page == PG_SYSTEM) {
        system_page();
    } else if (page == PG_APPS) {
        apps_page();
    } else {
        job_page();
    }
    lv_obj_update_layout(s_body);
    lv_obj_scroll_to_y(s_body, scroll, LV_ANIM_OFF);
}

/* ---------------------------------------------------------------- the app */

static void tick(lv_timer_t *t)
{
    (void)t;
    int signed_in = purr_login_current()->name[0] != '\0';
    if (!signed_in) {
        s_auto_done = 0;
        if (s_open) {
            w10m_studio_close();
        }
        return;
    }
    if (!s_auto_done && !hl_lock_is_on() && w10m_studio_allowed()) {
        s_auto_done = 1;                            /* once per sign-in: Studio is what this device is for */
        w10m_studio_open();
        return;
    }
    if (!s_open) {
        return;
    }
    if (s_dlg_shade != NULL && hl_lock_is_on()) {
        dlg_close();                                /* a locked screen keeps no question, and nothing typed into it */
    }
    unsigned rev = 0;
    purr_studio_lock();
    if (purr_studio_app() != NULL) {
        rev = purr_studio_app()->view.rev;
    }
    purr_studio_unlock();
    int conn = purr_studio_conn(), nearby = s_near_n;
    if (conn == PURR_STUDIO_UNPAIRED && s_page == PG_HOME) {
        static purr_link_peer_t now_near[6];
        nearby = purr_link_nearby(now_near, 6);
    }
    if (rev == s_rev && conn == s_conn && nearby == s_near_n) {
        return;
    }
    s_rev = rev;
    s_conn = conn;
    if (s_page == PG_JOB) {
        job_refresh();
    } else if (s_dlg_shade == NULL) {
        show_page(s_page);
    }
}

static void back_clicked(lv_event_t *e)
{
    (void)e;
    w10m_studio_back();
}

void w10m_studio_back(void)
{
    if (!s_open) {
        return;
    }
    if (s_dlg_shade != NULL) {
        dlg_close();
    } else if (s_page != PG_HOME) {
        show_page(PG_HOME);
    } else {
        w10m_studio_close();
    }
}

void w10m_studio_open(void)
{
    if (s_sheet == NULL || !w10m_studio_allowed()) {
        return;
    }
    purr_studio_start();
    if (s_version[0] == '\0') {
        char kernel[16] = "", kitten[16] = "";
        purr_sysupdate_versions(kernel, kitten);
        int dots = 0;
        for (const char *p = kernel; *p != '\0'; p++) {
            dots += *p == '.';
        }
        snprintf(s_version, sizeof(s_version), "%.11s%s", kernel[0] != '\0' && kernel[0] != '?' ? kernel : "1.3.0", dots == 1 ? ".0" : "");
    }
    s_open = 1;
    s_conn = -1;
    lv_obj_remove_flag(s_sheet, LV_OBJ_FLAG_HIDDEN);
    show_page(PG_HOME);
}

void w10m_studio_close(void)
{
    dlg_close();
    s_open = 0;
    if (s_sheet != NULL) {
        lv_obj_add_flag(s_sheet, LV_OBJ_FLAG_HIDDEN);
    }
}

int w10m_studio_is_open(void) { return s_open; }

void w10m_studio_layout(void)
{
    if (s_sheet == NULL) {
        return;
    }
    int w = w10m_disp_w() - W10M_NAV_W, h = w10m_disp_h() - W10M_STATUS_H - W10M_NAV_H, hh = D(52);
    lv_obj_set_size(s_sheet, w, h);
    lv_obj_set_pos(s_sheet, 0, W10M_STATUS_H);
    lv_obj_set_size(s_head, w, hh);
    lv_obj_set_pos(s_body, 0, hh);
    lv_obj_set_size(s_body, w, h - hh);
    if (s_open) {
        show_page(s_page);
    }
}

void w10m_studio_build(void)
{
    s_group = lv_group_create();
    s_sheet = lv_obj_create(lv_screen_active());
    lv_obj_remove_style_all(s_sheet);
    fill(s_sheet, 0x000000);
    lv_obj_clear_flag(s_sheet, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(s_sheet, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(s_sheet, LV_OBJ_FLAG_HIDDEN);

    s_head = lv_obj_create(s_sheet);
    lv_obj_remove_style_all(s_head);
    lv_obj_clear_flag(s_head, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(s_head, LV_OBJ_FLAG_CLICKABLE);
    fill(s_head, 0x111111);
    underline(s_head, ACCENT, D(2));
    lv_obj_add_event_cb(s_head, back_clicked, LV_EVENT_CLICKED, NULL);
    s_arrow = label(s_head, LV_SYMBOL_LEFT, 16, WHITE);
    lv_obj_align(s_arrow, LV_ALIGN_LEFT_MID, D(12), 0);
    s_head_title = label(s_head, "PURR Studio", 20, WHITE);

    s_body = lv_obj_create(s_sheet);
    lv_obj_remove_style_all(s_body);
    lv_obj_set_flex_flow(s_body, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_hor(s_body, D(16), 0);
    lv_obj_set_style_pad_top(s_body, D(8), 0);
    lv_obj_set_scrollbar_mode(s_body, LV_SCROLLBAR_MODE_OFF);
    lv_obj_set_scroll_dir(s_body, LV_DIR_VER);
    w10m_studio_layout();
    s_timer = lv_timer_create(tick, 250, NULL);
}
