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
#include "esp_timer.h"
#include "purr_shell_headers.h"

#include "purr_ipod.h"
#include "purr_ui_fonts.h"
#include "purr_link.h"
#include "purr_net.h"
#include "purr_px_pair.h"
#include "purr_rdclient.h"
#include "purr_rdview.h"
/* The pretend node of a VM answers view requests through this, set by the built-in shell's glue (purr_ipod_slot.c): a loadable shell has none. */
static int (*s_demo_view)(const uint8_t *frame, int n, int (*send)(void *sctx, const uint8_t *f, int len), void *sctx);
void ipod_set_demo_view(int (*fn)(const uint8_t *, int, int (*)(void *, const uint8_t *, int), void *)) { s_demo_view = fn; }
#include "purr_rdterm.h"
#include "purr_rsetup.h"
#include "purr_uidesc.h"
#include "purr_form.h"
#include "purr_ui_keys.h"
#include "purr_ui_forms.h"
#include "purr_vm.h"

#define TAG "ipod"

#define HDR_H     W10M_STATUS_H                 /* the shared sheets (Settings, windows) start below this: 22 px here (purr_theme_set_status_h) */
#define ROW_H     30                            /* the nano's row pitch (plan7.md, measured: about 30 px) */
#define STRIP_H   20
#define MAX_ROWS  24
#define ROW_NAME  40
#define ROLE_SETUP (1u << 5)                    /* PURR_PX_ROLE_SETUP (purr_prox.h): a device that asks to be set up */

#define C_INK     0x15171C
#define C_DIM     0x4A515D
#define C_LINE    0xE3E6EA
#define C_SILVER  0xD3D7DE
#define C_TEAL    0x176B5F
#define C_TEAL_HI 0x2E9C8F

typedef void (*show_fn)(void);
static void show_lock(void);
static void keys_tick(lv_timer_t *t);
static void show_unlock(void);
static void show_home(void);
static void show_srv_home(void);
static int s_srv_in;
static lv_obj_t *label(lv_obj_t *parent, const char *text, const lv_font_t *font, uint32_t color);

static lv_obj_t *s_hdr, *s_back, *s_title, *s_clock, *s_wifi, *s_body, *s_list, *s_prev, *s_prev_c, *s_toast;
static lv_obj_t *s_lock_icon, *s_batt_fill;
static int64_t s_ap_t0;                                  /* when the fetch of the screen on show was asked for (a log line says how long the app took) */
static lv_obj_t *s_glide;                                /* the chosen-row bar that slides from row to row (a child of the list, behind the rows) */
static lv_obj_t *s_rows[MAX_ROWS];
static char s_rowname[MAX_ROWS][ROW_NAME];
static lv_obj_t *s_ta_user, *s_ta_pass, *s_msg;
static lv_group_t *s_group;
static int s_nrows, s_signed_in, s_locked, s_busy;
static int s_extra;                             /* the pixels the two-line rows above add to the plain pitch (ROW_H) */
static const char *s_row_sub;                   /* set just before add_row_icon: a second line under the row's name (a two-line row) */
static int s_row_dot;                           /* ... and a blue dot at the left (unread) */
#define ROW2_H    51                            /* a two-line row (the nano's Podcasts and Videos lists) */
static int s_server;                            /* 1: the Server Tools look (teal), 0: iPod Video */
static lv_obj_t *s_primary;                    /* the filled button of a page (Sign in, Unlock): accent and white whether or not it has the focus */
static int s_list_w;                            /* the width of the current row list, kept here: LVGL has not laid a new object out yet when its width is read back */
static const ipod_nav_t *s_nav;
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
static void show_app_screen(void);
static lv_color_t s_app_acc;                                                    /* the colour of the app on screen: the user's choice for it, else what its description asks for */
static int s_app_acc_on;
static lv_color_t accent(void)                                                  /* the system accent (Settings > Colours); the server look is teal; an app's own colour while its screens are up */
{
    if (s_server) {
        return lv_color_hex(C_TEAL);
    }
    return s_app_acc_on && s_cur == show_app_screen ? s_app_acc : purr_theme_accent_color();
}
static lv_color_t accent_hi(void) { return s_server ? lv_color_hex(C_TEAL_HI) : lv_color_lighten(accent(), 90); }

static void grad(lv_obj_t *o, lv_color_t top, lv_color_t bottom)
{
    lv_obj_set_style_bg_color(o, top, 0);
    lv_obj_set_style_bg_grad_color(o, bottom, 0);
    lv_obj_set_style_bg_grad_dir(o, LV_GRAD_DIR_VER, 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
}

static void flat(lv_obj_t *o, lv_color_t c)
{
    lv_obj_set_style_bg_color(o, c, 0);
    lv_obj_set_style_bg_grad_dir(o, LV_GRAD_DIR_NONE, 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
}

static void say(const char *msg)
{
    if (s_msg != NULL) {
        lv_label_set_text(s_msg, msg);
    }
}

/* ---------------------------------------------------------------- navigation */

/* A sheet is in front of the shell's page: Settings, the Developer Portal, the task manager, an app's window. Back and Home deal with it first. */
static int sheet_open(void)
{
    return w10m_settings_is_open() || w10m_devportal_is_open() || w10m_tasks_is_open() || w10m_perm_is_open() || purr_catrt_ui_is_open();
}

static void sheet_back(void)
{
    if (w10m_perm_is_open()) {
        return;                                          /* the question is answered first */
    }
    if (w10m_tasks_is_open()) {
        w10m_tasks_close();
    } else if (w10m_settings_is_open()) {
        w10m_settings_back();
    } else if (w10m_devportal_is_open()) {
        w10m_devportal_back();
    } else {
        purr_catrt_ui_back();                            /* an app's window goes back, or closes */
    }
    if (s_nav != NULL) {
        s_nav->reset();
    }
}

static void sheets_home(void)
{
    if (s_nav != NULL) {
        s_nav->reset();
    }
    w10m_tasks_close();
    for (int i = 0; i < 4 && w10m_settings_is_open(); i++) {
        w10m_settings_back();
    }
    for (int i = 0; i < 4 && w10m_devportal_is_open(); i++) {
        w10m_devportal_back();
    }
    purr_catrt_home();                                   /* the app in front steps back; it is not closed */
}

static void show_app_screen(void);
static void ap_save(int depth);                          /* an app's screen is the same function for every screen of the app: its name and arguments are kept per history slot */
static void ap_restore(int depth);

static void go(show_fn f)
{
    if (s_cur != NULL && (s_cur != f || f == show_app_screen) && s_depth < 8) {
        if (s_cur == show_app_screen) {
            ap_save(s_depth);
        }
        s_stack[s_depth++] = s_cur;
    }
    s_cur = f;
    f();
}

static void back(void)
{
    if (sheet_open() && s_signed_in && !s_locked) {      /* a sheet is in front: Back is its Back */
        sheet_back();
        return;
    }
    if (s_busy || s_cur == show_lock) {                  /* nothing goes back out of the lock screen: only the password opens it */
        return;
    }
    if (s_depth > 0) {
        s_cur = s_stack[--s_depth];
        if (s_cur == show_app_screen) {
            ap_restore(s_depth);
        }
        s_cur();
    }
}

static void back_clicked(lv_event_t *e)
{
    (void)e;
    back();
}

/* Hold the corner: home (the draft's "Hold for home"). Not out of the lock screen, and nothing before the first sign-in. */
static void home_held(lv_event_t *e)
{
    (void)e;
    if (!s_signed_in || s_locked || s_busy || s_cur == show_lock) {
        return;
    }
    sheets_home();
    s_depth = 0;
    s_cur = NULL;
    if (s_server && s_srv_in) {
        go(show_srv_home);
    } else {
        go(show_home);
    }
}

/* LVGL sends an arrow key (and so a trackball roll) to the focused object and does nothing else with it: on the shell's own pages the arrows move the focus. */
static void arrow_cb(lv_event_t *e)
{
    uint32_t k = lv_event_get_key(e);
    if (k == LV_KEY_UP || k == LV_KEY_LEFT) {
        lv_group_focus_prev(s_group);
    } else if (k == LV_KEY_DOWN || k == LV_KEY_RIGHT) {
        lv_group_focus_next(s_group);
    }
}

/* The same for a text box, up and down only: left and right move the cursor. */
static void field_arrow_cb(lv_event_t *e)
{
    uint32_t k = lv_event_get_key(e);
    if (k == LV_KEY_UP) {
        lv_group_focus_prev(s_group);
    } else if (k == LV_KEY_DOWN) {
        lv_group_focus_next(s_group);
    }
}

static void key_cb(lv_event_t *e)
{
    uint32_t k = lv_event_get_key(e);
    if (k == LV_KEY_UP || k == LV_KEY_DOWN || k == LV_KEY_LEFT || k == LV_KEY_RIGHT) {
        arrow_cb(e);
        return;
    }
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

/* ---------------------------------------------------------------- shapes: the padlock, the battery, tiles, the server rack */

static lv_obj_t *box(lv_obj_t *parent, int x, int y, int w, int h, int radius, lv_color_t fill)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_set_size(o, w, h);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_style_radius(o, radius, 0);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_clear_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    flat(o, fill);
    return o;
}

/* A padlock of w x h in colour c: a rounded body with a keyhole and a shackle that is a half ring with two legs (the iOS 6 kind of lock, flat at header size). */
static lv_obj_t *padlock(lv_obj_t *parent, int w, int h, lv_color_t c)
{
    lv_obj_t *p = box(parent, 0, 0, w, h, 0, c);
    lv_obj_set_style_bg_opa(p, LV_OPA_TRANSP, 0);
    int d = w * 62 / 100, lw = w / 9 > 2 ? w / 9 : 2, top = h * 42 / 100;
    int legs = top - d / 2 + 1;
    lv_obj_t *a = lv_arc_create(p);                      /* the top half of a ring */
    lv_obj_set_size(a, d, d);
    lv_obj_set_pos(a, (w - d) / 2, 0);
    lv_obj_remove_style(a, NULL, LV_PART_KNOB);
    lv_obj_remove_flag(a, LV_OBJ_FLAG_CLICKABLE);
    lv_arc_set_bg_angles(a, 180, 360);
    lv_obj_set_style_arc_width(a, lw, LV_PART_MAIN);
    lv_obj_set_style_arc_color(a, c, LV_PART_MAIN);
    lv_obj_set_style_arc_width(a, 0, LV_PART_INDICATOR);
    box(p, (w - d) / 2, d / 2, lw, legs, 0, c);          /* the two legs of the shackle */
    box(p, (w + d) / 2 - lw, d / 2, lw, legs, 0, c);
    lv_obj_t *body = box(p, 0, top, w, h - top, w / 6 + 1, c);
    if (w >= 30) {                                       /* the big one: a lit body and a dark keyhole */
        grad(body, lv_color_lighten(c, 70), lv_color_darken(c, 40));
        lv_obj_set_style_border_width(body, 1, 0);
        lv_obj_set_style_border_color(body, lv_color_darken(c, 90), 0);
        lv_color_t k = lv_color_hex(0x0A1020);
        box(body, w / 2 - w / 11, (h - top) * 30 / 100, w / 5 + 1, w / 5 + 1, w, k);
        box(body, w / 2 - w / 28, (h - top) * 30 / 100 + w / 7, w / 14 + 2, (h - top) / 4, 1, k);
    }
    return p;
}

/* The battery: an outlined body (1 px border, rounded), the fill inside it with a 1 px gap, a nub. The fill is a child of the body, so it can never reach the outline. */
static void batt_anim_w(void *o, int32_t v) { lv_obj_set_width((lv_obj_t *)o, v); }
static void batt_anim_o(void *o, int32_t v) { lv_obj_set_style_bg_opa((lv_obj_t *)o, (lv_opa_t)v, 0); }

static lv_obj_t *battery_icon(lv_obj_t *parent)
{
    lv_obj_t *p = box(parent, 0, 0, 22, 11, 0, ink());
    lv_obj_set_style_bg_opa(p, LV_OPA_TRANSP, 0);
    lv_obj_t *body = box(p, 0, 0, 19, 11, 3, ink());
    lv_obj_set_style_bg_opa(body, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(body, 1, 0);
    lv_obj_set_style_border_color(body, ink(), 0);
    lv_obj_set_style_clip_corner(body, true, 0);
    s_batt_fill = box(body, 1, 1, 15, 7, 2, ink());          /* inside the border: the content area is 17 x 9 */
    box(p, 19, 3, 2, 5, 0, ink());
    return p;
}

/* The fill follows the percentage (never thinner than 2 px); while charging it sweeps from empty to the level, and under 15 % (not charging) it is red and pulses. */
static void battery_paint(int pct)
{
    static int s_mode = -1;                                   /* 0 plain, 1 charging, 2 low */
    if (s_batt_fill == NULL) {
        return;
    }
    int p = pct > 100 ? 100 : pct;
    int w = 15 * p / 100;
    if (w < 2) {
        w = 2;
    }
    int mode = purr_battery_charging() ? 1 : (p < 15 ? 2 : 0);
    if (mode != s_mode) {
        lv_anim_delete(s_batt_fill, batt_anim_w);
        lv_anim_delete(s_batt_fill, batt_anim_o);
        lv_obj_set_style_bg_opa(s_batt_fill, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(s_batt_fill, mode == 2 ? lv_color_hex(0xD03030) : ink(), 0);
        s_mode = mode;
        if (mode == 1) {
            lv_anim_t a;
            lv_anim_init(&a);
            lv_anim_set_var(&a, s_batt_fill);
            lv_anim_set_exec_cb(&a, batt_anim_w);
            lv_anim_set_values(&a, 2, w);
            lv_anim_set_duration(&a, 1400);
            lv_anim_set_repeat_count(&a, LV_ANIM_REPEAT_INFINITE);
            lv_anim_start(&a);
        } else if (mode == 2) {
            lv_anim_t a;
            lv_anim_init(&a);
            lv_anim_set_var(&a, s_batt_fill);
            lv_anim_set_exec_cb(&a, batt_anim_o);
            lv_anim_set_values(&a, LV_OPA_COVER, LV_OPA_20);
            lv_anim_set_duration(&a, 700);
            lv_anim_set_playback_duration(&a, 700);
            lv_anim_set_repeat_count(&a, LV_ANIM_REPEAT_INFINITE);
            lv_anim_start(&a);
        }
    }
    if (mode == 1) {                                          /* re-aim the sweep at the new level */
        lv_anim_t *cur = lv_anim_get(s_batt_fill, batt_anim_w);
        if (cur != NULL) {
            cur->end_value = w;
        }
    } else {
        lv_obj_set_width(s_batt_fill, w);
    }
}

static int ieq(const char *a, const char *b)
{
    for (; *a && *b; a++, b++) {
        char x = *a >= 'A' && *a <= 'Z' ? *a + 32 : *a, y = *b >= 'A' && *b <= 'Z' ? *b + 32 : *b;
        if (x != y) {
            return 0;
        }
    }
    return *a == *b;
}

static uint32_t tile_color(const char *name)
{
    static const struct { const char *n; uint32_t c; } known[] = {
        {"Notes", 0xF2B35A}, {"Calculator", 0x6B7A94}, {"Clock", 0x3C86EA}, {"Terminal", 0x176B5F}, {"Music", 0xB05021}, {"Images", 0x6B7A94},
        {"Video", 0x2F9E6B}, {"Store", 0x1B58C0}, {"Messages", 0x2F9E6B}, {"Files", 0xF2B35A}, {"Settings", 0x6B7A94}, {"Wi-Fi", 0x3C86EA}, {"Nodes", 0x176B5F},
        {"Apps", 0x6B7A94}, {"Lock", 0x4A515D},
    };
    for (size_t i = 0; i < sizeof(known) / sizeof(known[0]); i++) {
        if (ieq(known[i].n, name)) {
            return known[i].c;
        }
    }
    static const uint32_t pal[] = {0x1B58C0, 0x176B5F, 0xB05021, 0x7A3E9D, 0x6B7A94, 0x2F9E6B};
    uint32_t h = 0;
    for (const char *p = name; *p; p++) {
        h = h * 31 + (uint8_t)*p;
    }
    return pal[h % 6];
}

static const char *tile_glyph(const char *name)
{
    if (ieq(name, "Notes")) return LV_SYMBOL_EDIT;
    if (ieq(name, "Music")) return LV_SYMBOL_AUDIO;
    if (ieq(name, "Images")) return LV_SYMBOL_IMAGE;
    if (ieq(name, "Video")) return LV_SYMBOL_VIDEO;
    if (ieq(name, "Store")) return LV_SYMBOL_DOWNLOAD;
    if (ieq(name, "Messages")) return LV_SYMBOL_ENVELOPE;
    if (ieq(name, "Files")) return LV_SYMBOL_DIRECTORY;
    if (ieq(name, "Settings")) return LV_SYMBOL_SETTINGS;
    if (ieq(name, "Wi-Fi")) return LV_SYMBOL_WIFI;
    if (ieq(name, "Nodes")) return LV_SYMBOL_GPS;
    if (ieq(name, "Clock")) return LV_SYMBOL_REFRESH;
    if (ieq(name, "Apps")) return LV_SYMBOL_LIST;
    if (ieq(name, "Lock")) return LV_SYMBOL_POWER;
    return NULL;
}

/* The name of an app as a row shows it: the first letter in capitals (apps are named in lower case). */
static const char *shown(const char *name, char *buf, size_t cap)
{
    snprintf(buf, cap, "%s", name);
    if (buf[0] >= 'a' && buf[0] <= 'z') {
        buf[0] -= 32;
    }
    return buf;
}

/* ---- skeuomorphic app pictures (the iOS 6 kind): a glossy rounded square, a light from above, a dark rim, a small shadow under the big ones. Sizes are relative, so the same drawing serves the 19 px row icon and the 64 px preview. */

static lv_obj_t *rr(lv_obj_t *parent, int x, int y, int w, int h, int r, lv_color_t top, lv_color_t bottom)
{
    lv_obj_t *o = box(parent, x, y, w, h, r, top);
    grad(o, top, bottom);
    return o;
}

/* the gloss: a lighter cap over the top half of a tile, as every iOS 6 icon has */
static void gloss(lv_obj_t *t, int size)
{
    lv_obj_t *g = box(t, 1, 1, size - 2, size * 46 / 100, size / 4, lv_color_white());
    lv_obj_set_style_bg_opa(g, LV_OPA_30, 0);
    lv_obj_set_style_radius(g, size / 5 + 1, 0);
}

static void rim(lv_obj_t *t, lv_color_t c)
{
    lv_obj_set_style_border_width(t, 1, 0);
    lv_obj_set_style_border_color(t, lv_color_darken(c, 110), 0);
}

static void glyph_on(lv_obj_t *t, int size, const char *g, uint32_t color)
{
    const lv_font_t *f = size >= 56 ? &lv_font_montserrat_28 : (size >= 34 ? &lv_font_montserrat_20 : (size >= 20 ? &lv_font_montserrat_14 : &lv_font_montserrat_12));
    lv_obj_t *sh = label(t, g, f, 0x000000);             /* a one pixel shadow under the symbol */
    lv_obj_set_style_text_opa(sh, LV_OPA_40, 0);
    lv_obj_align(sh, LV_ALIGN_CENTER, 0, 1);
    lv_obj_t *l = label(t, g, f, color);
    lv_obj_center(l);
}

/* An app's picture. Notes, Calculator, Clock, Messages, Images, Terminal and Files are drawn; the rest are a glossy tile with a symbol or the first letter. */
static lv_obj_t *tile(lv_obj_t *parent, int size, const char *name)
{
    lv_color_t c = lv_color_hex(tile_color(name));
    lv_color_t hi = lv_color_lighten(c, 55), lo = lv_color_darken(c, 45);
    int r = size / 4 + 1;
    lv_obj_t *t;
    if (ieq(name, "Notes")) {                            /* a yellow pad: a brown binding, ruled lines */
        t = rr(parent, 0, 0, size, size, r, lv_color_hex(0xFFF3A8), lv_color_hex(0xF2D45A));
        rim(t, lv_color_hex(0xB8962E));
        lv_obj_t *bind = box(t, 0, 0, size, size * 22 / 100, r, lv_color_hex(0xA0642C));
        grad(bind, lv_color_hex(0xC0803F), lv_color_hex(0x8A5224));
        for (int i = 0; i < 3; i++) {
            box(t, size * 12 / 100, size * (40 + i * 18) / 100, size * 76 / 100, size >= 30 ? 2 : 1, 0, lv_color_hex(0xB5A24A));
        }
        gloss(t, size);
    } else if (ieq(name, "Calculator")) {                /* a dark body, a pale display, a grid of keys with an orange column */
        t = rr(parent, 0, 0, size, size, r, lv_color_hex(0x5A5F68), lv_color_hex(0x1C1F25));
        rim(t, lv_color_hex(0x101216));
        box(t, size * 12 / 100, size * 12 / 100, size * 76 / 100, size * 20 / 100, 2, lv_color_hex(0xA9C79C));
        int kw = size * 15 / 100, kh = size * 13 / 100;
        for (int row = 0; row < 3; row++) {
            for (int col = 0; col < 4; col++) {
                lv_obj_t *k = box(t, size * 12 / 100 + col * (size * 20 / 100), size * 40 / 100 + row * (size * 19 / 100), kw, kh, 2, col == 3 ? lv_color_hex(0xF28A1E) : lv_color_hex(0x8D929B));
                (void)k;
            }
        }
        gloss(t, size);
    } else if (ieq(name, "Clock")) {                     /* a white face on black, the hands at ten past ten */
        t = rr(parent, 0, 0, size, size, r, lv_color_hex(0x4A4D54), lv_color_hex(0x15171B));
        rim(t, lv_color_hex(0x0B0C0E));
        int d = size * 76 / 100, o = (size - d) / 2;
        lv_obj_t *face = rr(t, o, o, d, d, d, lv_color_white(), lv_color_hex(0xDADCE0));
        for (int k = 0; k < 4; k++) {
            int cx = d / 2, cy = d / 2, rr_ = d / 2 - 2;
            int x = k == 0 ? cx - 1 : (k == 2 ? cx - 1 : (k == 1 ? cx + rr_ - 3 : 1));
            int y = k == 1 ? cy - 1 : (k == 3 ? cy - 1 : (k == 0 ? 2 : cy + rr_ - 3));
            box(face, x, y, size >= 34 ? 3 : 2, size >= 34 ? 3 : 2, 1, lv_color_hex(0x30343B));
        }
        lv_obj_t *hh = box(face, d / 2 - 1, d / 2 - d * 30 / 100, size >= 34 ? 3 : 2, d * 30 / 100, 1, lv_color_hex(0x202328));
        lv_obj_t *mh = box(face, d / 2 - 1, d / 2 - d * 40 / 100, size >= 34 ? 2 : 1, d * 40 / 100, 1, lv_color_hex(0x202328));
        (void)hh;
        (void)mh;
        box(face, d / 2 - 2, d / 2 - 2, 4, 4, 2, lv_color_hex(0xD03020));
        gloss(t, size);
    } else if (ieq(name, "Messages")) {                  /* green, with a white speech bubble */
        t = rr(parent, 0, 0, size, size, r, lv_color_hex(0x7FE06B), lv_color_hex(0x1E9E27));
        rim(t, lv_color_hex(0x147018));
        lv_obj_t *bub = box(t, size * 14 / 100, size * 20 / 100, size * 72 / 100, size * 48 / 100, size * 18 / 100, lv_color_white());
        (void)bub;
        box(t, size * 24 / 100, size * 60 / 100, size * 14 / 100, size * 18 / 100, 1, lv_color_white());
        gloss(t, size);
    } else if (ieq(name, "Images")) {                    /* sky, a sun, a green hill */
        t = rr(parent, 0, 0, size, size, r, lv_color_hex(0x8EC8FF), lv_color_hex(0x3C86EA));
        rim(t, lv_color_hex(0x1F4E94));
        box(t, size * 62 / 100, size * 18 / 100, size * 20 / 100, size * 20 / 100, size, lv_color_hex(0xFFE46A));
        lv_obj_t *hill = box(t, -size * 10 / 100, size * 58 / 100, size * 80 / 100, size * 70 / 100, size, lv_color_hex(0x4CB04A));
        lv_obj_t *hill2 = box(t, size * 40 / 100, size * 66 / 100, size * 80 / 100, size * 70 / 100, size, lv_color_hex(0x2F8F3A));
        (void)hill;
        (void)hill2;
        lv_obj_set_style_clip_corner(t, true, 0);
        gloss(t, size);
    } else if (ieq(name, "Terminal")) {                  /* black glass with a green prompt */
        t = rr(parent, 0, 0, size, size, r, lv_color_hex(0x4A4F57), lv_color_hex(0x0B0C0E));
        rim(t, lv_color_hex(0x000000));
        lv_obj_t *l = label(t, ">_", size >= 34 ? &lv_font_montserrat_20 : &lv_font_montserrat_12, 0x5CF07A);
        lv_obj_center(l);
        gloss(t, size);
    } else if (ieq(name, "Files")) {                     /* a yellow folder */
        t = rr(parent, 0, 0, size, size, r, lv_color_hex(0x9AB6D8), lv_color_hex(0x4C6E9C));
        rim(t, lv_color_hex(0x2C4468));
        box(t, size * 14 / 100, size * 26 / 100, size * 34 / 100, size * 14 / 100, 2, lv_color_hex(0xE8B23A));
        lv_obj_t *f = rr(t, size * 12 / 100, size * 34 / 100, size * 76 / 100, size * 44 / 100, 3, lv_color_hex(0xFFD35A), lv_color_hex(0xE09A20));
        (void)f;
        gloss(t, size);
    } else {
        t = rr(parent, 0, 0, size, size, r, hi, lo);
        rim(t, c);
        const char *g = tile_glyph(name);
        char one[2] = {name[0] >= 'a' && name[0] <= 'z' ? (char)(name[0] - 32) : name[0], 0};
        glyph_on(t, size, g != NULL ? g : one, 0xFFFFFF);
        gloss(t, size);
    }
    if (size >= 34) {                                    /* a soft shadow under the big ones */
        lv_obj_set_style_shadow_width(t, size / 6, 0);
        lv_obj_set_style_shadow_offset_y(t, size / 18 + 1, 0);
        lv_obj_set_style_shadow_color(t, lv_color_hex(0x000000), 0);
        lv_obj_set_style_shadow_opa(t, LV_OPA_50, 0);
    }
    lv_obj_set_style_clip_corner(t, true, 0);
    return t;
}

/* The server rack of the draft: three bars with a light each. */
static lv_obj_t *server_icon(lv_obj_t *parent, int w)
{
    lv_obj_t *p = box(parent, 0, 0, w, w, 0, ink());
    lv_obj_set_style_bg_opa(p, LV_OPA_TRANSP, 0);
    int bh = w * 28 / 100;
    for (int i = 0; i < 3; i++) {
        lv_obj_t *b = box(p, 0, i * (bh + w / 14), w, bh, 2, lv_color_hex(C_TEAL));
        box(b, 2, bh / 2 - 1, 3, 3, 1, lv_color_white());
    }
    return p;
}

/* ---------------------------------------------------------------- the status strip */

/* The padlock in the strip is there only on the lock screen and the unlock page (owner, 2026-11-27): made when one of them opens, gone on every other page. */
static void strip_lock(int show)
{
    if (s_lock_icon != NULL) {
        lv_obj_delete(s_lock_icon);
        s_lock_icon = NULL;
    }
    if (show) {
        s_lock_icon = padlock(s_hdr, 11, 14, accent());
        lv_obj_align(s_lock_icon, LV_ALIGN_RIGHT_MID, -92, 0);
    }
}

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
    if (purr_battery_get(&pct, &mv) && pct >= 0) {
        battery_paint(pct);
    }
    purr_net_status_t ns;
    purr_net_status(&ns);
    lv_obj_set_style_text_color(s_wifi, strcmp(ns.ip, "0.0.0.0") != 0 ? ink() : lv_color_hex(0x9AA0AA), 0);
}

static void set_title(const char *t)
{
    int long_title = strlen(t) > 8;                     /* a long title is set smaller and the Wi-Fi mark steps aside, so nothing overlaps */
    lv_obj_set_style_text_font(s_title, IPOD_F_TITLE, 0);
    if (long_title) {
        lv_obj_add_flag(s_wifi, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_remove_flag(s_wifi, LV_OBJ_FLAG_HIDDEN);
    }
    lv_label_set_text(s_title, t);
    if (long_title) {
        lv_obj_align(s_title, LV_ALIGN_LEFT_MID, 36, 0);
    } else {
        lv_obj_align(s_title, LV_ALIGN_CENTER, 0, 0);
    }
    if (s_depth > 0 && s_cur != show_lock) {
        lv_obj_remove_flag(s_back, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(s_back, LV_OBJ_FLAG_HIDDEN);
    }
    strip_lock(s_cur == show_lock || s_cur == show_unlock);
}

static lv_obj_t *label(lv_obj_t *parent, const char *text, const lv_font_t *font, uint32_t color)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_label_set_text(l, text);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
    return l;
}

/* The strip of the drafts: a silver gradient, the back square at the left (a tap on it goes back), the title in the middle, the Wi-Fi, the time, the padlock and the battery at the right. */
static void build_strip(void)
{
    s_hdr = lv_obj_create(lv_layer_top());                    /* the strip stays above sheets and apps */
    lv_obj_remove_style_all(s_hdr);
    lv_obj_set_pos(s_hdr, 0, 0);
    grad(s_hdr, lv_color_hex(0xF6F7F9), lv_color_hex(0xB9BEC7));
    lv_obj_set_style_border_width(s_hdr, 1, 0);
    lv_obj_set_style_border_color(s_hdr, lv_color_hex(0x7F858F), 0);
    lv_obj_set_style_border_side(s_hdr, LV_BORDER_SIDE_BOTTOM, 0);
    lv_obj_clear_flag(s_hdr, LV_OBJ_FLAG_SCROLLABLE);
    s_back = lv_obj_create(s_hdr);                            /* the corner: tap it to go back */
    lv_obj_remove_style_all(s_back);
    lv_obj_set_size(s_back, 28, HDR_H - 1);
    lv_obj_set_pos(s_back, 0, 0);
    lv_obj_set_style_border_width(s_back, 1, 0);
    lv_obj_set_style_border_color(s_back, lv_color_hex(0x9AA0AA), 0);
    lv_obj_set_style_border_side(s_back, LV_BORDER_SIDE_RIGHT, 0);
    lv_obj_add_flag(s_back, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_ext_click_area(s_back, 6);
    lv_obj_add_event_cb(s_back, back_clicked, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(s_back, home_held, LV_EVENT_LONG_PRESSED, NULL);
    lv_obj_t *arrow = label(s_back, LV_SYMBOL_LEFT, &lv_font_montserrat_14, C_INK);
    lv_obj_center(arrow);
    s_title = label(s_hdr, "", IPOD_F_TITLE, C_INK);
    s_clock = label(s_hdr, "", IPOD_F_SMALL, C_INK);
    lv_obj_align(s_clock, LV_ALIGN_RIGHT_MID, -40, 0);
    s_wifi = label(s_hdr, LV_SYMBOL_WIFI, &lv_font_montserrat_12, C_INK);
    lv_obj_align(s_wifi, LV_ALIGN_RIGHT_MID, -74, 0);
    lv_obj_t *bat = battery_icon(s_hdr);
    lv_obj_align(bat, LV_ALIGN_RIGHT_MID, -8, 0);
}

/* ---------------------------------------------------------------- the page frame, rows, strips, the preview pane */

static void preview_show(const char *name);

/* A new page slides in (170 ms): from the right when it is deeper than the last one, from the left when going back. Only when the page is another one (a page that is redrawn for a change stays put). */
static void slide_x(void *o, int32_t v) { lv_obj_set_x((lv_obj_t *)o, v); }
static show_fn s_slid_cur;
static int s_slid_depth;

static void page_slide(int w)
{
    if (s_cur == s_slid_cur && s_depth == s_slid_depth) {
        return;
    }
    int back = s_depth < s_slid_depth;
    s_slid_cur = s_cur;
    s_slid_depth = s_depth;
    lv_anim_delete(s_body, slide_x);
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, s_body);
    lv_anim_set_exec_cb(&a, slide_x);
    lv_anim_set_values(&a, back ? -w / 3 : w, 0);
    lv_anim_set_duration(&a, 170);
    lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
    lv_anim_start(&a);
}

/* Starts a page: clears the body and the focus group, sets the title. list_w is the width of the row list (the whole width, or a part with a preview beside it). */
static void page_begin(const char *title, int list_w)
{
    int w = disp_w(), h = disp_h();
    lv_obj_set_size(s_hdr, w, HDR_H);
    lv_obj_set_size(s_body, w, h - HDR_H);
    lv_obj_set_pos(s_body, 0, HDR_H);
    lv_group_remove_all_objs(s_group);
    lv_indev_t *kb = purr_lvgl_keypad();
    if (kb != NULL && s_depth >= 0) {
        lv_indev_set_group(kb, s_group);                 /* the keys are the shell's again (an app brought to the front for a permission question takes them) */
    }
    lv_obj_clean(s_body);
    s_list = NULL;
    s_prev = s_prev_c = NULL;
    s_ta_user = s_ta_pass = s_msg = NULL;
    s_nrows = 0; s_extra = 0;
    s_primary = NULL;
    set_title(title);
    ESP_LOGI(TAG, "page: %s", title);                   /* the emulator tours wait for these lines */
    s_list_w = list_w;
    s_list = lv_obj_create(s_body);
    lv_obj_remove_style_all(s_list);
    lv_obj_set_size(s_list, list_w, h - HDR_H);
    lv_obj_set_pos(s_list, 0, 0);
    flat(s_list, lv_color_white());                       /* the lines between rows are the rows' own bottom border, so the sliding bar can pass behind them */
    lv_obj_set_scroll_dir(s_list, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(s_list, LV_SCROLLBAR_MODE_OFF);
    if (list_w < w) {                                    /* the preview pane: dark, the picture of the row that has the focus */
        s_prev = lv_obj_create(s_body);
        lv_obj_remove_style_all(s_prev);
        lv_obj_set_size(s_prev, w - list_w, h - HDR_H);
        lv_obj_set_pos(s_prev, list_w, 0);
        grad(s_prev, lv_color_hex(0x1E2B44), lv_color_hex(0x0A0F1A));
        lv_obj_set_style_border_width(s_prev, 1, 0);
        lv_obj_set_style_border_color(s_prev, lv_color_hex(0x7F858F), 0);
        lv_obj_set_style_border_side(s_prev, LV_BORDER_SIDE_LEFT, 0);
        lv_obj_remove_flag(s_prev, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_clear_flag(s_prev, LV_OBJ_FLAG_SCROLLABLE);
        s_prev_c = box(s_prev, 0, 0, w - list_w - 1, h - HDR_H, 0, ink());
        lv_obj_set_style_bg_opa(s_prev_c, LV_OPA_TRANSP, 0);
    }
    page_slide(w);
}

static void bar_style(lv_obj_t *o)                       /* the chosen row of an iPod list: a lighter upper half, a deeper lower half, a soft step at the middle (the two-stop gradient of this LVGL build cannot hold four stops) */
{
    lv_color_t a = accent();
    lv_obj_set_style_bg_color(o, lv_color_lighten(a, 70), 0);
    lv_obj_set_style_bg_grad_color(o, lv_color_darken(a, 25), 0);
    lv_obj_set_style_bg_grad_dir(o, LV_GRAD_DIR_VER, 0);
    lv_obj_set_style_bg_main_stop(o, 118, 0);
    lv_obj_set_style_bg_grad_stop(o, 138, 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
}

static void glide_y(void *o, int32_t v) { lv_obj_set_y((lv_obj_t *)o, v); }
static void glide_h(void *o, int32_t v) { lv_obj_set_height((lv_obj_t *)o, v); }
static void glide_gone(lv_event_t *e) { (void)e; s_glide = NULL; }

/* The bar moves to the row that has the focus (120 ms); the first time, or after the page was rebuilt, it just appears there. */
static void glide_to(lv_obj_t *row)
{
    lv_obj_update_layout(row);                           /* sizes and places are settled now (a new page has not been laid out yet) */
    int y = lv_obj_get_y(row), h = lv_obj_get_height(row) - 1;      /* the row's last pixel is its line */
    if (s_glide == NULL) {
        s_glide = lv_obj_create(s_list);
        lv_obj_remove_style_all(s_glide);
        lv_obj_remove_flag(s_glide, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_clear_flag(s_glide, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_event_cb(s_glide, glide_gone, LV_EVENT_DELETE, NULL);
        lv_obj_set_size(s_glide, s_list_w, h);
        lv_obj_set_pos(s_glide, 0, y);
        bar_style(s_glide);
        lv_obj_move_background(s_glide);                  /* behind every row */
        return;
    }
    lv_anim_delete(s_glide, glide_y);
    lv_anim_delete(s_glide, glide_h);
    lv_obj_set_width(s_glide, s_list_w);
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, s_glide);
    lv_anim_set_duration(&a, 120);
    lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
    lv_anim_set_exec_cb(&a, glide_y);
    lv_anim_set_values(&a, lv_obj_get_y(s_glide), y);
    lv_anim_start(&a);
    lv_anim_set_exec_cb(&a, glide_h);
    lv_anim_set_values(&a, lv_obj_get_height(s_glide), h);
    lv_anim_start(&a);
}

/* focused: 0 not chosen, 1 chosen (the row paints its own bar: a primary button), 2 chosen in a list (the sliding bar is behind it, the row itself is clear) */
static void row_paint(lv_obj_t *row, int focused)
{
    if (row == s_primary && focused != 2) {
        focused = 1;
    }
    if (focused == 2) {
        lv_obj_set_style_bg_opa(row, LV_OPA_TRANSP, 0);
    } else if (focused) {
        bar_style(row);
    } else {
        lv_obj_set_style_bg_opa(row, LV_OPA_TRANSP, 0);      /* the list is white; a sliding bar may be passing behind */
    }
    for (uint32_t i = 0; i < lv_obj_get_child_count(row); i++) {
        lv_obj_t *c = lv_obj_get_child(row, (int32_t)i);
        intptr_t tag = (intptr_t)lv_obj_get_user_data(c);
        if (tag == 4) {                                         /* the unread dot: the accent, white on the chosen row */
            lv_obj_set_style_bg_color(c, focused ? lv_color_white() : accent(), 0);
            continue;
        }
        /* 1: the value at the right (the accent colour, white on the chosen row), 2: the chevron (shown on the chosen row only) */
        if (tag == 2) {
            if (focused) {
                lv_obj_remove_flag(c, LV_OBJ_FLAG_HIDDEN);
            } else {
                lv_obj_add_flag(c, LV_OBJ_FLAG_HIDDEN);
            }
        }
        lv_obj_set_style_text_color(c, focused ? lv_color_white() : (tag == 1 ? accent() : (i == 0 ? ink() : lv_color_hex(C_DIM))), 0);
    }
}

static void row_focused(lv_event_t *e)
{
    lv_obj_t *row = lv_event_get_target(e);
    int on = lv_event_get_code(e) == LV_EVENT_FOCUSED;
    if (on && row != s_primary && lv_obj_get_parent(row) == s_list) {
        glide_to(row);
    }
    row_paint(row, on && row != s_primary && lv_obj_get_parent(row) == s_list ? 2 : on);
    if (on && s_prev_c != NULL) {
        for (int i = 0; i < s_nrows; i++) {
            if (s_rows[i] == row) {
                preview_show(s_rowname[i]);
                break;
            }
        }
    }
}

/* One row: [icon] label on the left, an optional value and a chevron on the right. cb gets the row as its target and arg as user data. icon: a name for tile(), or NULL; "server" draws the rack. */
static const lv_image_dsc_t *ap_pic_find(const char *id);   /* the pictures of the app on screen (below) */

static lv_obj_t *add_row_icon(const char *text, const char *icon, const char *value, int chevron, lv_event_cb_t cb, void *arg)
{
    if (s_nrows >= MAX_ROWS) {
        return NULL;
    }
    int w = s_list_w;
    const char *sub = s_row_sub != NULL && s_row_sub[0] != '\0' ? s_row_sub : NULL;
    int dot = s_row_dot;
    int rh = sub != NULL ? ROW2_H : ROW_H;
    s_row_sub = NULL;
    s_row_dot = 0;
    lv_obj_t *row = lv_obj_create(s_list);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, w, rh);
    lv_obj_set_style_border_width(row, 1, 0);
    lv_obj_set_style_border_side(row, LV_BORDER_SIDE_BOTTOM, 0);
    lv_obj_set_style_border_color(row, lv_color_hex(C_LINE), 0);
    lv_obj_set_pos(row, 0, (s_nrows * ROW_H + s_extra));
    s_extra += rh - ROW_H;
    lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(row, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_color(row, lv_color_darken(accent(), 20), LV_STATE_PRESSED);      /* a press darkens the row for the moment it lasts */
    lv_obj_set_style_bg_grad_dir(row, LV_GRAD_DIR_NONE, LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(row, LV_OPA_COVER, LV_STATE_PRESSED);
    int x = dot ? 16 : 10;
    int ty = sub != NULL ? -9 : 0;                                      /* a two-line row: the name above the middle, the second line below it */
    lv_obj_t *l = label(row, text, IPOD_F_ROW, C_INK);                 /* the label is child 0: row_paint colours it first */
    lv_label_set_long_mode(l, LV_LABEL_LONG_CLIP);
    if (icon != NULL) {
        const lv_image_dsc_t *pic = icon[0] == '@' ? ap_pic_find(icon + 1) : NULL;      /* "@id": a picture the app serves (an avatar), not a letter tile */
        lv_obj_t *ic;
        int ix = 8;
        if (pic != NULL) {
            ic = lv_image_create(row);
            lv_image_set_src(ic, pic);
            lv_image_set_scale(ic, (uint32_t)(256 * 19 / pic->header.h));
            ix = 8 - ((int)pic->header.w - 19) / 2;                 /* the scaled picture is centred on its full-size box */
        } else {
            ic = strcmp(icon, "server") == 0 ? server_icon(row, 15) : tile(row, 19, icon[0] == '@' ? icon + 1 : icon);
        }
        lv_obj_align(ic, LV_ALIGN_LEFT_MID, ix, 0);
        x = 34;
    }
    if (sub != NULL) {
        lv_obj_t *sl = label(row, sub, IPOD_F_VAL, C_DIM);
        lv_label_set_long_mode(sl, LV_LABEL_LONG_CLIP);
        lv_obj_set_width(sl, w - x - 22);
        lv_obj_align(sl, LV_ALIGN_LEFT_MID, x, 10);
    }
    if (dot) {
        lv_obj_t *d = box(row, 4, rh / 2 - 4, 8, 8, 4, accent());
        lv_obj_set_user_data(d, (void *)(intptr_t)4);
    }
    int vw = (value != NULL && value[0] != '\0') ? (int)strlen(value) * 6 + 10 : 0;
    if (vw > w * 62 / 100) {
        vw = w * 62 / 100;
    }
    lv_obj_set_width(l, w - x - 22 - vw);
    lv_obj_align(l, LV_ALIGN_LEFT_MID, x, ty);
    lv_obj_t *v = label(row, value != NULL ? value : "", IPOD_F_VAL, C_DIM);
    lv_obj_set_user_data(v, (void *)(intptr_t)1);
    lv_obj_align(v, LV_ALIGN_RIGHT_MID, chevron ? -22 : -10, 0);
    if (chevron) {
        lv_obj_t *c = label(row, LV_SYMBOL_RIGHT, &lv_font_montserrat_12, C_DIM);
        lv_obj_set_user_data(c, (void *)(intptr_t)2);
        lv_obj_align(c, LV_ALIGN_RIGHT_MID, -8, 0);
    }
    row_paint(row, 0);
    lv_obj_add_event_cb(row, row_focused, LV_EVENT_FOCUSED, NULL);
    lv_obj_add_event_cb(row, row_focused, LV_EVENT_DEFOCUSED, NULL);
    lv_obj_add_event_cb(row, key_cb, LV_EVENT_KEY, NULL);
    if (cb != NULL) {
        lv_obj_add_event_cb(row, cb, LV_EVENT_CLICKED, arg);
    }
    lv_group_add_obj(s_group, row);
    snprintf(s_rowname[s_nrows], ROW_NAME, "%s", text);
    s_rows[s_nrows++] = row;
    return row;
}

static lv_obj_t *add_row(const char *text, const char *value, int chevron, lv_event_cb_t cb, void *arg)
{
    return add_row_icon(text, NULL, value, chevron, cb, arg);
}

/* A silver strip that names the group of rows below it, with a word at the right. Not focusable. */
static void add_strip2(const char *text, const char *right)
{
    if (s_nrows >= MAX_ROWS) {
        return;
    }
    int w = s_list_w;
    lv_obj_t *row = lv_obj_create(s_list);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, w, STRIP_H);
    lv_obj_set_pos(row, 0, (s_nrows * ROW_H + s_extra) + (ROW_H - STRIP_H) / 2);
    grad(row, lv_color_hex(0xF6F7F9), lv_color_hex(0xDDE1E8));
    lv_obj_set_style_border_width(row, 1, 0);
    lv_obj_set_style_border_color(row, lv_color_hex(0x9AA0AA), 0);
    lv_obj_set_style_border_side(row, LV_BORDER_SIDE_TOP | LV_BORDER_SIDE_BOTTOM, 0);
    lv_obj_remove_flag(row, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_t *l = label(row, text, IPOD_F_TITLE, C_INK);
    lv_obj_align(l, LV_ALIGN_LEFT_MID, 10, 0);
    if (right != NULL) {
        lv_obj_t *r = label(row, right, IPOD_F_VAL, C_DIM);
        lv_obj_align(r, LV_ALIGN_RIGHT_MID, -10, 0);
    }
    s_rowname[s_nrows][0] = '\0';
    s_rows[s_nrows++] = row;
}

static void add_strip(const char *text) { add_strip2(text, NULL); }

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
    lv_obj_set_style_max_width(s_toast, disp_w() - 8, 0);                /* a long message wraps: it used to run off both edges */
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

void ipod_set_nav(const ipod_nav_t *nav) { s_nav = nav; }
int ipod_signed_in(void) { return s_signed_in; }
int ipod_modal(void) { return s_locked; }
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
    lv_obj_set_style_radius(ta, 5, 0);
    lv_obj_set_style_text_font(ta, &lv_font_montserrat_14, 0);
    lv_obj_set_style_bg_color(ta, lv_color_hex(0xF3F5F7), 0);
    lv_obj_set_style_bg_opa(ta, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(ta, 2, 0);
    lv_obj_set_style_border_color(ta, lv_color_hex(0x7F858F), 0);
    lv_obj_set_style_border_color(ta, accent(), LV_STATE_FOCUSED);              /* the focused field takes the accent, as in the drafts */
    lv_obj_set_style_text_color(ta, ink(), 0);
    lv_obj_set_style_text_color(ta, lv_color_hex(0x7F858F), LV_PART_TEXTAREA_PLACEHOLDER);
    lv_obj_set_style_pad_top(ta, 4, 0);
    lv_obj_set_style_pad_bottom(ta, 4, 0);
    lv_obj_set_style_pad_left(ta, 9, 0);
    lv_obj_set_scrollbar_mode(ta, LV_SCROLLBAR_MODE_OFF);
    lv_obj_set_size(ta, disp_w() * 70 / 100, 28);
    lv_obj_add_event_cb(ta, field_arrow_cb, LV_EVENT_KEY, NULL);
    return ta;
}

/* The buttons sit under the fields as ordinary rows (the first one filled), so the same focus and tap rules apply to them. */
static void signin_rows(int y0, lv_event_cb_t sign_cb, const char *first)
{
    int w = disp_w();
    lv_obj_t *holder = lv_obj_create(s_body);
    lv_obj_remove_style_all(holder);
    lv_obj_set_size(holder, w, disp_h() - HDR_H - y0);
    lv_obj_set_pos(holder, 0, y0);
    flat(holder, lv_color_white());
    s_list = holder;
    s_list_w = w;
    s_nrows = 0; s_extra = 0;
    lv_obj_t *r = add_row(first, NULL, 0, sign_cb, NULL);
    if (r != NULL) {
        lv_obj_t *l = lv_obj_get_child(r, 0);                      /* the draft centres the label of the filled button */
        lv_obj_set_width(l, w);
        lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_align(l, LV_ALIGN_LEFT_MID, 0, 0);
        s_primary = r;
        row_paint(r, 1);
    }
}

/* The account picture: a disc in the accent with a head and shoulders. */
static void avatar(lv_obj_t *parent, int size)
{
    lv_obj_t *d = box(parent, 0, 0, size, size, size, accent());
    lv_obj_set_style_clip_corner(d, true, 0);
    box(d, size * 30 / 100, size * 17 / 100, size * 40 / 100, size * 40 / 100, size, lv_color_white());
    box(d, size * 13 / 100, size * 64 / 100, size * 74 / 100, size * 60 / 100, size, lv_color_white());
    lv_obj_align(d, LV_ALIGN_TOP_MID, 0, 6);
}

static void show_signin(void)
{
    s_locked = 0;
    page_begin(s_server ? "Server sign-in" : "Sign in", disp_w());
    lv_obj_add_flag(s_list, LV_OBJ_FLAG_HIDDEN);
    avatar(s_body, 40);
    s_ta_user = field(s_body, "User name", 0);
    lv_obj_align(s_ta_user, LV_ALIGN_TOP_MID, 0, 54);
    s_ta_pass = field(s_body, "Password", 1);
    lv_obj_align(s_ta_pass, LV_ALIGN_TOP_MID, 0, 86);
    s_msg = label(s_body, "", &lv_font_montserrat_12, 0xB05021);
    lv_label_set_long_mode(s_msg, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(s_msg, disp_w() - 40);
    lv_obj_set_style_text_align(s_msg, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(s_msg, LV_ALIGN_TOP_MID, 0, 117);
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
    signin_rows(disp_h() - HDR_H - 3 * ROW_H, sign_clicked, "Sign in");
    char last[20] = "";
    purr_link_peer_t p[4];
    if (purr_link_present() && purr_link_paired(p, 4) > 0) {
        snprintf(last, sizeof(last), "%.16s", p[0].name);
    }
    add_row_icon("Connect to a server", "server", last, 1, servers_clicked, NULL);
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
    if (memcmp(peer->id, "\xDE\x0D\xDE\x0D\xDE\x0D\xDE\x0D", 8) == 0) {         /* the pretend server of a VM (is_demo below) */
        return 1;
    }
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
        s_nrows = 0; s_extra = 0;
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

/* A pretend server for a virtual device (a VM has no ESP-NOW radio): "PURR-DEMO", account admin / password. It answers the shell frames the way a node does, so the Server Tools pages can be seen and
 * tried in the emulator. Only offered when purr_vm_info() says this is a VM; a real device never lists it. */
static const uint8_t k_demo_id[8] = {0xDE, 0x0D, 0xDE, 0x0D, 0xDE, 0x0D, 0xDE, 0x0D};
static uint8_t s_demo_q[12][PURR_RDT_MAX_TEXT + 4];
static int s_demo_len[12], s_demo_n, s_demo_h;

static int is_demo(const uint8_t id[8]) { return memcmp(id, k_demo_id, 8) == 0; }

static void demo_push(const uint8_t *m, int n)
{
    if (n > 0 && s_demo_n < 12) {
        memcpy(s_demo_q[s_demo_n], m, (size_t)n);
        s_demo_len[s_demo_n++] = n;
    }
}

static void demo_text(const char *t)
{
    uint8_t f[PURR_RDT_MAX_TEXT + 4];
    demo_push(f, purr_rdt_text_put(PURR_RDT_OUT, t, f, sizeof(f)));
}

static int demo_view_frame(void *sctx, const uint8_t *f, int n)
{
    (void)sctx;
    demo_push(f, n);
    return 0;
}

static int demo_send(const uint8_t *d, size_t n)
{
    uint8_t f[PURR_RDT_MAX_TEXT + 4];
    char user[PURR_RDT_MAX_NAME + 1], pass[72], line[PURR_RDT_MAX_TEXT + 1];
    s_demo_n = s_demo_h = 0;
    if (n >= 3 && d[0] == PURR_RDV_REQ) {                /* the pretend node serves the apps running on this device, to try the remote painting in a VM */
        if (s_demo_view != NULL) {
            s_demo_view(d, (int)n, demo_view_frame, NULL);
        }
        return 0;
    }
    if (purr_rdt_login_get(d, (int)n, user, sizeof(user), pass, sizeof(pass)) == 0) {
        int ok = strcmp(user, "admin") == 0 && strcmp(pass, "password") == 0;
        demo_push(f, purr_rdt_result_put(ok, ok ? "welcome" : "The user name or password is incorrect.", f, sizeof(f)));
    } else if (purr_rdt_text_get(PURR_RDT_LINE, d, (int)n, line, sizeof(line)) == 0) {
        if (strcmp(line, "node") == 0) {
            demo_text("PURR OS node PURR-DEMO\n");
            demo_text("up 2:14:07\n");
            demo_text("memory: 96 KB free, largest block 52 KB\n");
            demo_text("set up: yes\n");
            demo_text("meshtastic: off\n");
        } else if (strncmp(line, "echo ", 5) == 0) {
            demo_text(line + 5);
        } else {
            demo_text("unknown command\n");
        }
        demo_push(f, purr_rdt_done_put(0, f, sizeof(f)));
    }
    memset(pass, 0, sizeof(pass));
    return 0;
}

static uint32_t rs_now(void *c) { (void)c; return esp_log_timestamp(); }
static void rs_sleep(void *c, uint32_t ms) { (void)c; vTaskDelay(pdMS_TO_TICKS(ms)); }
static int rs_send(void *c, const uint8_t id[8], uint8_t ch, const uint8_t *d, size_t n) { (void)c; return is_demo(id) ? (ch == PURR_PX_CH_TERMINAL ? demo_send(d, n) : 0) : purr_link_send(id, ch, d, n); }
static int rs_recv(void *c, const uint8_t id[8], uint8_t *ch, uint8_t *b, size_t cap)
{
    (void)c;
    if (is_demo(id)) {
        if (s_demo_h >= s_demo_n) {
            return 0;
        }
        int n = s_demo_len[s_demo_h];
        memcpy(b, s_demo_q[s_demo_h++], (size_t)(n < (int)cap ? n : (int)cap));
        *ch = PURR_PX_CH_TERMINAL;
        return n;
    }
    return purr_link_recv(id, ch, b, cap);
}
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

static void show_srv_login(void);
static void *srv_login_cb(void *arg)
{
    (void)arg;
    go(show_srv_login);
    return NULL;
}

static uint8_t s_srv_id_c[8];
static char s_srv_name_c[20];
static uint8_t s_srv_via_c;

static void connect_task(void *arg)
{
    connect_job_t *j = arg;
    s_worker = 1;
    if (connect_peer(&j->peer)) {
        memcpy(s_srv_id_c, j->peer.id, 8);
        snprintf(s_srv_name_c, sizeof(s_srv_name_c), "%.16s", j->peer.name);
        s_srv_via_c = j->peer.via;
        ESP_LOGI(TAG, "connected to %s", j->peer.name);
        purr_ui_service_run(srv_login_cb, NULL, NULL);
    } else {
        snprintf(s_notice.l1, sizeof(s_notice.l1), "Connect to a server");
        snprintf(s_notice.l2, sizeof(s_notice.l2), "Could not connect to %.16s. Move closer and try again.", j->peer.name);
        purr_ui_service_run(server_ready_cb, NULL, NULL);
    }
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

/* What a heard device is reached by, for the right-hand word of its row. */
static const char *via_text(const purr_link_peer_t *p)
{
    if (!p->online) {
        return "not heard";
    }
    if (p->via == PURR_LINK_VIA_UDP) {
        return "Wi-Fi";
    }
    return p->close ? "ESP-NOW, close" : "ESP-NOW";
}

static void notice_here(const char *title, const char *text)
{
    snprintf(s_notice.l1, sizeof(s_notice.l1), "%s", title);
    snprintf(s_notice.l2, sizeof(s_notice.l2), "%s", text);
    go(show_notice);
}

static void enter_clicked(lv_event_t *e)
{
    (void)e;
    notice_here("Enter an address", "Connecting by address needs the Wi-Fi server login, which is not built yet.");
}

static void fill_peers(int setup);
static void again_clicked(lv_event_t *e)
{
    (void)e;
    fill_peers(s_cur == show_setup);
    focus_first();
}

/* Fills the list from what the link hears. Setup mode lists the devices that ask to be set up; the server picker lists paired ones first (Last connected), then what is nearby. */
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
    s_nrows = 0; s_extra = 0;
    s_primary = NULL;
    int np = 0;
    if (!setup && purr_vm_info()->present) {              /* a VM has no radio: the pretend server stands in, so the pages can be tried */
        memset(&s_peers[np], 0, sizeof(s_peers[np]));
        memcpy(s_peers[np].id, "\xDE\x0D\xDE\x0D\xDE\x0D\xDE\x0D", 8);
        snprintf(s_peers[np].name, sizeof(s_peers[np].name), "PURR-DEMO");
        s_peers[np].online = 1;
        s_peers[np].via = PURR_LINK_VIA_UDP;
        add_strip("Last connected");
        add_row("PURR-DEMO", "Wi-Fi", 1, peer_clicked, &s_peers[np]);
        np++;
    }
    if (!purr_link_present()) {
        add_strip("Starting the link...");
    } else {
        purr_link_peer_t all[16], paired[8];
        int n = purr_link_nearby(all, 16), pn = setup ? 0 : purr_link_paired(paired, 8);
        if (n > 16) n = 16;
        if (pn > 8) pn = 8;
        if (!setup) {
            add_strip("Last connected");
            for (int i = 0; i < pn && np < MAX_ROWS - 6; i++) {
                s_peers[np] = paired[i];
                add_row(paired[i].name, via_text(&paired[i]), 1, peer_clicked, &s_peers[np]);
                np++;
            }
            if (pn == 0) {
                add_strip("None yet");
            }
            add_strip2("Nearby", "searching");
        } else {
            add_strip2("Waiting to be set up", "searching");
        }
        int found = 0;
        for (int i = 0; i < n && np < MAX_ROWS - 4; i++) {
            int is_setup = (all[i].roles & ROLE_SETUP) != 0;
            if (!all[i].online || is_setup != setup || (!setup && all[i].paired)) {
                continue;
            }
            s_peers[np] = all[i];
            add_row(all[i].name, via_text(&all[i]), 1, peer_clicked, &s_peers[np]);
            np++;
            found++;
        }
        (void)found;
    }
    if (!setup) {
        add_row("Enter an address...", NULL, 1, enter_clicked, NULL);
    }
    add_row("Search again", NULL, 0, again_clicked, NULL);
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

/* ---------------------------------------------------------------- apps: the list the home screen, the preview and the Apps page share */

static void *ap_open_cb(void *arg);
static char s_ap_app[PURR_APP_NAME_LEN];                 /* the app whose description is on screen */
static int s_ap_remote;                                  /* 1: it is an app of the node of Server Tools, painted over the session (below) */

static void open_task(void *arg)
{
    char *name = arg;
    char line[PURR_APP_NAME_LEN + 8], out[160];
    int running = purr_catrt_slot_of(name) >= 0;
    snprintf(line, sizeof(line), "%s %s", running ? "focus" : "open", name);
    out[0] = '\0';
    if (purr_catrt_dispatch(line, out, sizeof(out)) != 0) {
        ipod_banner_post(out[0] ? out : "could not start", 1);
    } else {
        for (int i = 0; i < 20 && !purr_catrt_serves_views(name); i++) {
            vTaskDelay(pdMS_TO_TICKS(100));                /* a v3 app is up a moment after the open */
        }
        if (purr_catrt_serves_views(name)) {                /* it draws nothing: the shell paints its description */
            snprintf(line, sizeof(line), "focus %s", name);
            purr_catrt_dispatch(line, out, sizeof(out));    /* in front, so that it may ask the user for a permission (a background app cannot) */
            snprintf(s_ap_app, sizeof(s_ap_app), "%s", name);
            s_ap_remote = 0;
            purr_ui_service_run(ap_open_cb, NULL, NULL);
        }
    }
    free(name);
    vTaskDelete(NULL);
}

static void open_app(const char *name)
{
    char *copy = malloc(PURR_APP_NAME_LEN);
    if (copy == NULL) {
        return;
    }
    snprintf(copy, PURR_APP_NAME_LEN, "%s", name);
    if (xTaskCreatePinnedToCore(open_task, "ipod-open", 4096, copy, 4, NULL, tskNO_AFFINITY) != pdPASS) {
        free(copy);
    }
}

static void app_clicked(lv_event_t *e) { open_app(lv_event_get_user_data(e)); }

static char s_app_names[MAX_ROWS][PURR_APP_NAME_LEN];
static uint8_t s_app_dev[MAX_ROWS];
static char s_app_ver[MAX_ROWS][PURR_VERSION_LEN];
static int s_app_n;

static int has_app(const char *name)
{
    for (int i = 0; i < s_app_n; i++) {
        if (strcmp(s_app_names[i], name) == 0 || (strlen(name) == strlen(s_app_names[i]) && (s_app_names[i][0] | 32) == (name[0] | 32) && strcmp(s_app_names[i] + 1, name + 1) == 0)) {
            return 1;
        }
    }
    return 0;
}

/* The installed apps this user may start, without the services (names ending in "svc") that have no screen. */
static void apps_scan(void)
{
    s_app_n = 0;
    purr_app_registry_t *reg = calloc(1, sizeof(*reg));
    if (reg == NULL) {
        return;
    }
    if (purr_login_current()->name[0] != '\0') {
        purr_apps_scan_current_user(reg);
    }
    for (int i = 0; i < reg->count && s_app_n < MAX_ROWS; i++) {
        const purr_app_entry_t *a = &reg->apps[i];
        size_t nl = strlen(a->name);
        if (!a->chip_ok || !(a->verified || purr_security_unsigned_apps_allowed()) || strcmp(a->name, "Settings") == 0 || (nl > 3 && strcmp(a->name + nl - 3, "svc") == 0)) {
            continue;
        }
        snprintf(s_app_names[s_app_n], sizeof(s_app_names[0]), "%s", a->name);
        s_app_dev[s_app_n] = !a->verified;
        snprintf(s_app_ver[s_app_n], sizeof(s_app_ver[0]), "%s", a->version);
        s_app_n++;
    }
    free(reg);
}

static void show_srv_home(void);
static void srv_preview(void);

/* The side panel: the picture of the row that has the focus, its name and two lines about it (what it holds, or what it does). */
static void panel_text(const char *title, const char *l1, const char *l2)
{
    int pw = disp_w() - s_list_w - 1;
    lv_obj_t *t = label(s_prev_c, title, &lv_font_montserrat_14, 0xFFFFFF);
    lv_label_set_long_mode(t, LV_LABEL_LONG_CLIP);
    lv_obj_set_width(t, pw - 12);
    lv_obj_set_style_text_align(t, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_pos(t, 6, 88);
    int y = 108;
    const char *lines[2] = {l1, l2};
    for (int i = 0; i < 2; i++) {
        if (lines[i] == NULL || lines[i][0] == '\0') {
            continue;
        }
        lv_obj_t *l = label(s_prev_c, lines[i], &lv_font_montserrat_12, 0xB8C4DA);
        lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
        lv_obj_set_width(l, pw - 12);
        lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_set_pos(l, 6, y);
        y += 32;
    }
}

static void preview_show(const char *name)
{
    if (s_server && s_cur == show_srv_home) {            /* the server home shows the node's gauges whichever row has the focus */
        srv_preview();
        return;
    }
    if (s_prev_c == NULL || name == NULL || name[0] == '\0') {
        return;
    }
    lv_obj_clean(s_prev_c);
    int pw = disp_w() - s_list_w - 1;
    char l1[48] = "", l2[48] = "";
    if (ieq(name, "Apps")) {                              /* the first apps, as a grid of their pictures */
        int t = 32, g = 6, n = s_app_n < 4 ? s_app_n : 4, cols = n > 1 ? 2 : 1, rows = (n + 1) / 2;
        int x0 = (pw - (cols * t + (cols - 1) * g)) / 2, y0 = 12 + (66 - (rows * t + (rows - 1) * g)) / 2;
        for (int i = 0; i < n; i++) {
            lv_obj_t *tl = tile(s_prev_c, t, s_app_names[i]);
            lv_obj_set_pos(tl, x0 + (i % 2) * (t + g), y0 + (i / 2) * (t + g));
        }
        snprintf(l1, sizeof(l1), "%d installed", s_app_n);
        for (int i = 0; i < s_app_n && i < 3; i++) {
            char nm[PURR_APP_NAME_LEN];
            size_t k = strlen(l2);
            snprintf(l2 + k, sizeof(l2) - k, "%s%s", k ? ", " : "", shown(s_app_names[i], nm, sizeof(nm)));
        }
    } else {
        lv_obj_t *tl = tile(s_prev_c, 56, name);
        lv_obj_set_pos(tl, (pw - 56) / 2, 14);
        if (ieq(name, "Wi-Fi")) {
            purr_net_status_t ns;
            purr_net_status(&ns);
            int up = strcmp(ns.ip, "0.0.0.0") != 0;
            snprintf(l1, sizeof(l1), "%s", up ? ns.ssid : "Not connected");
            snprintf(l2, sizeof(l2), "%s", up ? ns.ip : "");
        } else if (ieq(name, "Settings")) {
            snprintf(l1, sizeof(l1), "Theme: iPod Video");
            snprintf(l2, sizeof(l2), "Accent: %s", purr_theme_accent_at(purr_theme_accent())->name);
        } else if (ieq(name, "Lock")) {
            snprintf(l1, sizeof(l1), "Locks the screen");
            snprintf(l2, sizeof(l2), "Your password opens it");
        } else if (ieq(name, "Developer Portal")) {
            snprintf(l1, sizeof(l1), "Developer mode is on");
        } else {
            for (int i = 0; i < s_app_n; i++) {
                if (ieq(s_app_names[i], name)) {
                    snprintf(l1, sizeof(l1), "Version %s", s_app_ver[i]);
                    snprintf(l2, sizeof(l2), "Opens the app");
                    break;
                }
            }
        }
    }
    panel_text(name, l1, l2);
}

static void show_apps(void)
{
    poll_stop();
    page_begin("Apps", disp_w());
    apps_scan();
    for (int i = 0; i < s_app_n; i++) {
        char nm[PURR_APP_NAME_LEN];
        add_row_icon(shown(s_app_names[i], nm, sizeof(nm)), s_app_names[i], s_app_dev[i] ? "DEV" : NULL, 1, app_clicked, s_app_names[i]);
    }
    if (s_nrows == 0) {
        add_strip("No apps installed yet");
    }
    focus_first();
}

/* ---------------------------------------------------------------- settings, theme, colours (the drafts Full 5 and Full 8) */

static void sys_settings_clicked(lv_event_t *e) { (void)e; w10m_settings_open(); }
static void wifi_settings_clicked(lv_event_t *e) { (void)e; w10m_settings_open_page("wifi"); }       /* the same call an app makes through the settings catcall */
static void show_theme(void);
static void show_colours(void);
static void theme_clicked(lv_event_t *e) { (void)e; go(show_theme); }
static void colours_clicked(lv_event_t *e) { (void)e; go(show_colours); }


/* ---------------------------------------------------------------- form screens (plan1.md D5): a `form` description painted from purr_form rows; the system's Network page is the first */

static purr_uid_t s_fm_d;
static purr_form_t s_fm;
static purr_form_row_t *s_fm_rows;                       /* PSRAM: PURR_FORM_MAX_ROWS rows are about 8 KB */

static void show_net_form(void);

static int fm_open(void)
{
    purr_keys_t *keys = purr_ui_keys();
    if (keys == NULL) {
        return -1;
    }
    if (s_fm_rows == NULL) {
        s_fm_rows = heap_caps_calloc(PURR_FORM_MAX_ROWS, sizeof(*s_fm_rows), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (s_fm_rows == NULL) {
            return -1;
        }
    }
    if (purr_uid_open(&s_fm_d, s_ui_forms, sizeof(s_ui_forms)) != PURR_UID_OK) {
        return -1;
    }
    return purr_form_open(&s_fm, &s_fm_d, "home", keys, purr_ui_keys_system(), NULL);
}

static void fm_action(const char *name)
{
    if (strcmp(name, "wifi_networks") == 0) {
        w10m_settings_open_page("wifi");                  /* joining a network keeps its existing page for now */
    }
}

static void fm_clicked(lv_event_t *e)
{
    int el = (int)(intptr_t)lv_event_get_user_data(e);
    purr_form_act_t a;
    memset(&a, 0, sizeof(a));
    int r = purr_form_activate(&s_fm, el, &a);
    if (r == PURR_FORM_CHANGED) {
        show_net_form();                                  /* the rows again, with the new values */
    } else if (r == PURR_FORM_ACTION) {
        fm_action(a.target);
    } else if (r == PURR_FORM_DENIED) {
        notice_here("Not allowed", "This setting cannot be changed now.");
    }
}

static void fm_switch(lv_obj_t *row, int on, int enabled)
{
    lv_obj_t *sw = lv_switch_create(row);
    lv_obj_set_size(sw, 46, 22);
    lv_obj_remove_flag(sw, LV_OBJ_FLAG_CLICKABLE);       /* the row takes the tap */
    if (on) {
        lv_obj_add_state(sw, LV_STATE_CHECKED);
    }
    if (!enabled) {
        lv_obj_set_style_opa(sw, LV_OPA_50, 0);
    }
    lv_obj_set_style_bg_color(sw, lv_color_hex(0xBFC5CE), 0);
    lv_obj_set_style_bg_color(sw, accent(), LV_PART_INDICATOR | LV_STATE_CHECKED);
    lv_obj_align(sw, LV_ALIGN_RIGHT_MID, -8, 0);
}

static void fm_paint(void)
{
    lv_obj_clean(s_list);
    lv_group_remove_all_objs(s_group);
    s_nrows = 0; s_extra = 0;
    int n = purr_form_rows(&s_fm, s_fm_rows, PURR_FORM_MAX_ROWS);
    for (int i = 0; i < n; i++) {
        const purr_form_row_t *r = &s_fm_rows[i];
        void *arg = (void *)(intptr_t)r->element;
        switch (r->kind) {
        case PURR_UID_EL_SECTION:
            add_strip(r->label);
            break;
        case PURR_UID_EL_TOGGLE: {
            lv_obj_t *row = add_row(r->label, NULL, 0, fm_clicked, arg);
            if (row != NULL) {
                fm_switch(row, r->on, r->enabled);
            }
            break;
        }
        default:
            add_row(r->label, r->value, r->chevron, r->focusable ? fm_clicked : NULL, arg);
            break;
        }
    }
    focus_first();
}

static void show_net_form(void)
{
    poll_stop();
    if (fm_open() != 0) {
        page_begin("Network", disp_w());
        add_strip("This page could not open");
        return;
    }
    char title[PURR_FORM_TEXT];
    snprintf(title, sizeof(title), "%s", s_fm.screen.title != NULL ? s_fm.screen.title : "Network");
    page_begin(title, disp_w());
    fm_paint();
}

static void net_form_clicked(lv_event_t *e) { (void)e; go(show_net_form); }

static void show_settings(void)
{
    poll_stop();
    page_begin("Settings", disp_w());
    add_row("Theme", s_server ? "Server Tools" : "iPod Video", 1, theme_clicked, NULL);
    add_row("Colours", NULL, 1, colours_clicked, NULL);
    add_row("System settings", NULL, 1, sys_settings_clicked, NULL);
    focus_first();
}

static void settings_clicked(lv_event_t *e) { (void)e; go(show_settings); }

/* Accent swatches: a row of discs, the chosen one ringed. A tap (or Enter) sets the system accent: every screen, Settings and the apps' windows included, follows it. */
static const char *const k_swatch[] = {"Cobalt", "Teal", "Orange", "Violet", "Magenta", "Steel", "Green", "Crimson"};

static void swatch_clicked(lv_event_t *e)
{
    purr_theme_set_accent((int)(intptr_t)lv_event_get_user_data(e));
    s_cur();                                             /* the page is drawn again in the new accent */
}

static void add_swatches(void)
{
    int w = s_list_w, n = (int)(sizeof(k_swatch) / sizeof(k_swatch[0])), d = 24;
    lv_obj_t *row = lv_obj_create(s_list);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, w, ROW_H + 8);
    lv_obj_set_pos(row, 0, (s_nrows * ROW_H + s_extra));
    flat(row, lv_color_white());
    lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);
    int gap = (w - n * d) / (n + 1), x = gap;
    for (int k = 0; k < n; k++) {
        for (int i = 0; i < purr_theme_accent_count(); i++) {
            if (strcmp(purr_theme_accent_at(i)->name, k_swatch[k]) != 0) {
                continue;
            }
            lv_obj_t *s = box(row, x, 7, d, d, d, lv_color_hex(purr_theme_accent_at(i)->color));
            if (i == purr_theme_accent()) {
                lv_obj_set_style_border_width(s, 2, 0);
                lv_obj_set_style_border_color(s, ink(), 0);
                lv_obj_set_style_outline_width(s, 2, 0);
                lv_obj_set_style_outline_color(s, lv_color_white(), 0);
            }
            lv_obj_add_flag(s, LV_OBJ_FLAG_CLICKABLE);
            lv_obj_add_event_cb(s, swatch_clicked, LV_EVENT_CLICKED, (void *)(intptr_t)i);
            lv_obj_add_event_cb(s, key_cb, LV_EVENT_KEY, NULL);
            lv_group_add_obj(s_group, s);
            break;
        }
        x += d + gap;
    }
    s_rows[s_nrows] = row;
    s_rowname[s_nrows][0] = '\0';
    s_nrows += 2;                                        /* the row is a little taller than one */
}

static void other_theme_clicked(lv_event_t *e)
{
    (void)e;
    notice_here("Theme", "Other themes are installed from the Store, one package each, and applied per device.");
}

static void show_theme(void)
{
    poll_stop();
    page_begin("Theme", disp_w());
    add_row("iPod Video", LV_SYMBOL_OK, 0, NULL, NULL);
    add_row("iPod Video Mini", "small screens", 0, other_theme_clicked, NULL);
    add_row("Server Tools", "server accounts", 0, other_theme_clicked, NULL);
    add_strip("Accent colour");
    add_swatches();
    add_row("Colours", NULL, 1, colours_clicked, NULL);
    add_row("Get more themes", NULL, 1, other_theme_clicked, NULL);
    focus_first();
}

static void appcolour_key(const char *app, char *key, size_t cap);

static void reset_colours_clicked(lv_event_t *e)
{
    (void)e;
    apps_scan();
    for (int i = 0; i < s_app_n; i++) {                  /* the colours chosen for single apps go too */
        char key[64];
        appcolour_key(s_app_names[i], key, sizeof(key));
        purr_settings_kv_set(key, "");
    }
    for (int i = 0; i < purr_theme_accent_count(); i++) {
        if (strcmp(purr_theme_accent_at(i)->name, "Cobalt") == 0) {
            purr_theme_set_accent(i);
        }
    }
    s_cur();
}

/* ---- colours: a free colour for the whole system, and one per app ---- */

static char s_colour_app[PURR_APP_NAME_LEN];             /* "": the palette sets the system colour; else the colour of this app */
static int s_colour_link = -1;                       /* the messaging link whose colour the palette page is picking, or -1 */

static void appcolour_key(const char *app, char *key, size_t cap) { snprintf(key, cap, "ui.appcolour.%s", app); }

static int appcolour_get(const char *app, uint32_t *rgb)
{
    char key[64], v[12] = "";
    appcolour_key(app, key, sizeof(key));
    if (purr_settings_kv_get(key, v, sizeof(v)) != 0 || v[0] == '\0') {
        return 0;
    }
    *rgb = (uint32_t)strtoul(v, NULL, 16) & 0xFFFFFF;
    return 1;
}

static void app_accent_set(int screen_flags)             /* on the UI task, before the page is made */
{
    uint32_t rgb;
    s_app_acc_on = 0;
    if (appcolour_get(s_ap_app, &rgb)) {
        s_app_acc = lv_color_hex(rgb);
        s_app_acc_on = 1;
    } else if (screen_flags > 0 && screen_flags <= 20) {   /* the description asked for one of the named accents (uidesc `accent = "Teal"`) */
        const purr_accent_t *a = purr_theme_accent_at(screen_flags - 1);
        if (a != NULL) {
            s_app_acc = lv_color_hex(a->color);
            s_app_acc_on = 1;
        }
    }
}

static void palette_clicked(lv_event_t *e)
{
    uint32_t rgb = (uint32_t)(uintptr_t)lv_event_get_user_data(e);
    if (s_colour_link >= 0) {
        purr_theme_set_link_color(s_colour_link, rgb);
    } else if (s_colour_app[0] != '\0') {
        char key[64], v[12];
        appcolour_key(s_colour_app, key, sizeof(key));
        snprintf(v, sizeof(v), "%06X", (unsigned)rgb);
        purr_settings_kv_set(key, v);
    } else {
        purr_theme_set_custom(rgb);
    }
    s_cur();
}

static void palette_row(const uint32_t *cols, int n, uint32_t chosen, int has_chosen)
{
    int w = s_list_w, d = 24;
    lv_obj_t *row = lv_obj_create(s_list);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, w, ROW_H + 8);
    lv_obj_set_pos(row, 0, (s_nrows * ROW_H + s_extra));
    flat(row, lv_color_white());
    lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);
    int gap = (w - n * d) / (n + 1), x = gap;
    for (int k = 0; k < n; k++, x += d + gap) {
        lv_obj_t *sw = box(row, x, 7, d, d, d, lv_color_hex(cols[k]));
        if (has_chosen && cols[k] == chosen) {
            lv_obj_set_style_border_width(sw, 2, 0);
            lv_obj_set_style_border_color(sw, ink(), 0);
            lv_obj_set_style_outline_width(sw, 2, 0);
            lv_obj_set_style_outline_color(sw, lv_color_white(), 0);
        }
        lv_obj_add_flag(sw, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(sw, palette_clicked, LV_EVENT_CLICKED, (void *)(uintptr_t)cols[k]);
        lv_obj_add_event_cb(sw, key_cb, LV_EVENT_KEY, NULL);
        lv_group_add_obj(s_group, sw);
    }
    s_rows[s_nrows] = row;
    s_rowname[s_nrows][0] = '\0';
    s_nrows += 2;
}

static void use_system_clicked(lv_event_t *e)
{
    (void)e;
    char key[64];
    appcolour_key(s_colour_app, key, sizeof(key));
    purr_settings_kv_set(key, "");
    back();
}

static void show_custom_colour(void)
{
    poll_stop();
    char nm[PURR_APP_NAME_LEN];
    page_begin(s_colour_link >= 0 ? purr_theme_link_name(s_colour_link) : (s_colour_app[0] ? shown(s_colour_app, nm, sizeof(nm)) : "Custom colour"), disp_w());
    uint32_t have = 0;
    int has = s_colour_link >= 0 ? 1 : (s_colour_app[0] ? appcolour_get(s_colour_app, &have) : purr_theme_accent() == purr_theme_accent_count() - 1);
    if (s_colour_link >= 0) {
        have = purr_theme_link_rgb(s_colour_link);
    }
    if (s_colour_link < 0 && !s_colour_app[0] && has) {
        have = purr_theme_accent_at(purr_theme_accent_count() - 1)->color;
    }
    static const struct { uint8_t s, v; } k_tone[3] = {{45, 100}, {90, 85}, {100, 60}};
    add_strip(s_colour_link >= 0 ? "Pick a colour for these messages" : (s_colour_app[0] ? "Pick a colour for this app" : "Pick any colour"));
    for (int t = 0; t < 3; t++) {
        uint32_t cols[8];
        for (int h = 0; h < 8; h++) {
            cols[h] = lv_color_to_u32(lv_color_hsv_to_rgb((uint16_t)(h * 45), k_tone[t].s, k_tone[t].v)) & 0xFFFFFF;
        }
        palette_row(cols, 8, have, has);
    }
    uint32_t greys[8];
    for (int g = 0; g < 8; g++) {
        uint8_t l = (uint8_t)(g * 255 / 7);
        greys[g] = ((uint32_t)l << 16) | ((uint32_t)l << 8) | l;
    }
    palette_row(greys, 8, have, has);
    if (s_colour_app[0] && s_colour_link < 0) {
        add_row("Use the system accent", NULL, 0, use_system_clicked, NULL);
    }
    focus_first();
}

static void custom_colour_clicked(lv_event_t *e)
{
    (void)e;
    s_colour_app[0] = '\0';
    s_colour_link = -1;
    go(show_custom_colour);
}

static void show_msgcolours(void);
static void msgcolours_clicked(lv_event_t *e) { (void)e; go(show_msgcolours); }
static void link_colour_clicked(lv_event_t *e)
{
    s_colour_app[0] = '\0';
    s_colour_link = (int)(intptr_t)lv_event_get_user_data(e);
    go(show_custom_colour);
}

/* The colour of a sent message is the colour of the link it travels on; each can be changed here. */
static void show_msgcolours(void)
{
    poll_stop();
    s_colour_link = -1;
    page_begin("Message colours", disp_w());
    add_strip("A sent message takes its link's colour");
    for (int i = 0; i < purr_theme_link_count(); i++) {
        char hex[12];
        snprintf(hex, sizeof(hex), "#%06X", (unsigned)purr_theme_link_rgb(i));
        lv_obj_t *r = add_row(purr_theme_link_name(i), hex, 1, link_colour_clicked, (void *)(intptr_t)i);
        (void)r;
    }
    focus_first();
}

static void app_colour_clicked(lv_event_t *e)
{
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    if (i < 0 || i >= s_app_n) {
        return;
    }
    snprintf(s_colour_app, sizeof(s_colour_app), "%s", s_app_names[i]);
    s_colour_link = -1;
    go(show_custom_colour);
}

static void show_colours(void)
{
    poll_stop();
    page_begin("Colours", disp_w());
    add_strip("System accent: everything uses it");
    add_swatches();
    add_row("Custom colour", purr_theme_accent() == purr_theme_accent_count() - 1 ? "in use" : NULL, 1, custom_colour_clicked, NULL);
    add_strip("Per app");
    apps_scan();
    for (int i = 0; i < s_app_n && i < 6; i++) {
        char nm[PURR_APP_NAME_LEN];
        uint32_t own;
        add_row(shown(s_app_names[i], nm, sizeof(nm)), appcolour_get(s_app_names[i], &own) ? "Its own colour" : "System accent", 1, app_colour_clicked, (void *)(intptr_t)i);
    }
    add_row("Message colours", NULL, 1, msgcolours_clicked, NULL);
    add_row("Reset all colours", NULL, 0, reset_colours_clicked, NULL);
    focus_first();
}

/* ---------------------------------------------------------------- home */

static void apps_clicked(lv_event_t *e) { (void)e; go(show_apps); }
static void lock_clicked(lv_event_t *e) { (void)e; go(show_lock); }
static void devportal_clicked(lv_event_t *e) { (void)e; w10m_devportal_open(); }
static void named_app_clicked(lv_event_t *e) { open_app(lv_event_get_user_data(e)); }

static void show_home(void)
{
    poll_stop();
    hold_end();
    s_locked = 0;
    page_begin(s_server ? "Server Tools" : "PURR OS", disp_w() * 52 / 100);
    apps_scan();
    add_row("Apps", NULL, 1, apps_clicked, NULL);
    static const char *const k_named[] = {"Messages", "Store"};            /* the apps of the draft's home list, when they are installed */
    static const char *const k_app[] = {"messages", "store"};
    for (int i = 0; i < 2; i++) {
        if (has_app(k_app[i])) {
            add_row(k_named[i], NULL, 1, named_app_clicked, (void *)k_app[i]);
        }
    }
    add_row("Wi-Fi", NULL, 1, net_form_clicked, NULL);
    add_row("Settings", NULL, 1, settings_clicked, NULL);
    if (purr_security_dev_active()) {
        add_row("Developer Portal", NULL, 1, devportal_clicked, NULL);
    }
    add_row("Lock", NULL, 0, lock_clicked, NULL);
    focus_first();
}

/* ---------------------------------------------------------------- the lock screen: the analog clock, the time, the date; the unlock page with the padlock */

static const int16_t k_sin60[60] = {0, 105, 208, 309, 407, 500, 588, 669, 743, 809, 866, 914, 951, 978, 995, 1000, 995, 978, 951, 914, 866, 809, 743, 669, 588, 500, 407, 309, 208, 105,
                                    0, -105, -208, -309, -407, -500, -588, -669, -743, -809, -866, -914, -951, -978, -995, -1000, -995, -978, -951, -914, -866, -809, -743, -669, -588, -500, -407, -309, -208, -105};
#define CLK 100                                          /* the clock face is this many pixels across */
static lv_obj_t *s_hand[2], *s_lock_time, *s_lock_date;
static lv_point_precise_t s_hp[2][2], s_tp[12][2];

static void hand_set(int i, int len, int idx)
{
    int c = CLK / 2;
    s_hp[i][0].x = c;
    s_hp[i][0].y = c;
    s_hp[i][1].x = c + len * k_sin60[idx % 60] / 1000;
    s_hp[i][1].y = c - len * k_sin60[(idx + 15) % 60] / 1000;
    lv_line_set_points(s_hand[i], s_hp[i], 2);
}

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
    strftime(b, sizeof(b), "%A, %d %B", &tm);
    lv_label_set_text(s_lock_date, b);
    hand_set(0, 24, (tm.tm_hour % 12) * 5 + tm.tm_min / 12);
    hand_set(1, 38, tm.tm_min);
}

static void lock_any(lv_event_t *e)
{
    (void)e;
    go(show_unlock);
}

static void hint_bar(const char *text)
{
    lv_obj_t *bar = box(s_body, 0, disp_h() - HDR_H - ROW_H, disp_w(), ROW_H, 0, lv_color_white());
    lv_obj_set_style_border_width(bar, 1, 0);
    lv_obj_set_style_border_color(bar, lv_color_hex(C_LINE), 0);
    lv_obj_set_style_border_side(bar, LV_BORDER_SIDE_TOP, 0);
    lv_obj_t *l = label(bar, text, &lv_font_montserrat_12, C_DIM);
    lv_obj_center(l);
}

static lv_obj_t *line_obj(lv_obj_t *parent, int width, lv_color_t c)
{
    lv_obj_t *l = lv_line_create(parent);
    lv_obj_set_style_line_width(l, width, 0);
    lv_obj_set_style_line_color(l, c, 0);
    lv_obj_set_style_line_rounded(l, true, 0);
    return l;
}

static void show_lock(void)
{
    poll_stop();
    s_locked = 1;
    lv_obj_move_foreground(s_body);                      /* above any open sheet (Settings, an app window): they stay behind the lock */
    page_begin("PURR OS", disp_w());
    lv_obj_add_flag(s_list, LV_OBJ_FLAG_HIDDEN);
    lv_obj_t *clk = box(s_body, (disp_w() - CLK) / 2, 8, CLK, CLK, 0, lv_color_white());
    lv_obj_set_style_bg_opa(clk, LV_OPA_TRANSP, 0);
    lv_obj_t *face = box(clk, 0, 0, CLK, CLK, CLK, lv_color_hex(0xF3F5F7));
    lv_obj_set_style_border_width(face, 2, 0);
    lv_obj_set_style_border_color(face, lv_color_hex(0x7F858F), 0);
    for (int k = 0; k < 12; k++) {                       /* the twelve ticks; 12, 3, 6 and 9 are longer and thicker */
        int idx = k * 5, major = (k % 3) == 0, c = CLK / 2, r1 = 46, r0 = major ? 37 : 41;
        s_tp[k][0].x = c + r0 * k_sin60[idx] / 1000;
        s_tp[k][0].y = c - r0 * k_sin60[(idx + 15) % 60] / 1000;
        s_tp[k][1].x = c + r1 * k_sin60[idx] / 1000;
        s_tp[k][1].y = c - r1 * k_sin60[(idx + 15) % 60] / 1000;
        lv_obj_t *t = line_obj(clk, major ? 3 : 1, ink());
        lv_line_set_points(t, s_tp[k], 2);
    }
    s_hand[0] = line_obj(clk, 4, ink());
    s_hand[1] = line_obj(clk, 3, ink());
    box(clk, CLK / 2 - 3, CLK / 2 - 3, 6, 6, 3, accent());
    s_lock_time = label(s_body, "", &lv_font_montserrat_28, C_INK);
    lv_obj_align(s_lock_time, LV_ALIGN_TOP_MID, 0, 114);
    s_lock_date = label(s_body, "", &lv_font_montserrat_14, C_DIM);
    lv_obj_align(s_lock_date, LV_ALIGN_TOP_MID, 0, 150);
    hint_bar("Click the trackball or press Enter to unlock");
    lv_obj_t *catch_all = box(s_body, 0, 0, disp_w(), disp_h() - HDR_H, 0, lv_color_white());   /* the whole page unlocks on a tap or Enter */
    lv_obj_set_style_bg_opa(catch_all, LV_OPA_TRANSP, 0);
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
    page_begin("Screen Lock", disp_w());
    lv_obj_add_flag(s_list, LV_OBJ_FLAG_HIDDEN);
    lv_obj_t *pl = padlock(s_body, 54, 64, accent());
    lv_obj_set_pos(pl, 22, 26);
    s_ta_user = NULL;
    s_ta_pass = field(s_body, "Password", 1);
    lv_obj_set_size(s_ta_pass, disp_w() - 22 - 54 - 22 - 16, 38);
    lv_obj_set_pos(s_ta_pass, 22 + 54 + 22, 38);
    lv_obj_add_event_cb(s_ta_pass, pass_ready_unlock, LV_EVENT_READY, NULL);
    lv_obj_add_event_cb(s_ta_pass, key_cb, LV_EVENT_KEY, NULL);
    lv_group_add_obj(s_group, s_ta_pass);
    lv_group_focus_obj(s_ta_pass);
    lv_obj_t *p = label(s_body, "Enter password", &lv_font_montserrat_16, C_INK);
    lv_obj_align(p, LV_ALIGN_TOP_MID, 0, 110);
    s_msg = label(s_body, "", &lv_font_montserrat_12, 0xB05021);
    lv_obj_align(s_msg, LV_ALIGN_TOP_MID, 0, 136);
    hint_bar("Press Enter to unlock");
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

static void srv_cancel_back(lv_event_t *e);
static char s_srv_out[900];

/* ---------------------------------------------------------------- app screens: an app that serves views (ABI v3) is painted from its description (purr_uidesc.h, plan6.md) */

#define AP_MAX 16
#define AP_REC 200
#define AP_PROFILE "ipod"

/* An app of another device (a node, a T-Deck) is painted the same way: the description and the records come over the Server Tools session (purr_rdview.h) instead of from the
 * local app runtime. s_ap_remote says which; the four functions below are the only places that differ. */
static purr_rdc_t s_rdc;                                 /* the Server Tools session (defined with them, below) */
static uint8_t *s_ap_blob;                               /* the remote app's description (PSRAM), fetched once when it is opened */
static size_t s_ap_blob_len;
static SemaphoreHandle_t s_rv_mu;

static void rv_lock(void)
{
    if (s_rv_mu == NULL) {
        s_rv_mu = xSemaphoreCreateMutex();
    }
    xSemaphoreTake(s_rv_mu, portMAX_DELAY);
}

static void rv_unlock(void) { xSemaphoreGive(s_rv_mu); }

static int ap_v_count(const char *view, const char *args)
{
    if (!s_ap_remote) {
        return purr_catrt_view_count(s_ap_app, view, args);
    }
    rv_lock();
    int rc = purr_rdv_count(&s_rdc, s_ap_app, view, args);
    rv_unlock();
    return rc;
}

static int ap_v_row(const char *view, const char *args, int i, char *out, size_t cap)    /* the length of the record (> 0), or <= 0 */
{
    if (!s_ap_remote) {
        return purr_catrt_view_row(s_ap_app, view, args, i, out, cap);
    }
    rv_lock();
    int rc = purr_rdv_row(&s_rdc, s_ap_app, view, args, i, out, cap);
    rv_unlock();
    return rc == 0 ? (int)strlen(out) : -1;
}

static int ap_v_action(const char *action, const char *args, char *out, size_t cap)
{
    if (!s_ap_remote) {
        return purr_catrt_view_action(s_ap_app, action, args, out, cap);
    }
    rv_lock();
    int rc = purr_rdv_action(&s_rdc, s_ap_app, action, args, out, cap);
    rv_unlock();
    return rc;
}

static int ap_v_image(const char *id, uint16_t *px, uint32_t cap, int *w, int *h)
{
    if (!s_ap_remote) {
        return purr_catrt_view_image(s_ap_app, id, px, cap, w, h);
    }
    rv_lock();
    int rc = purr_rdv_image(&s_rdc, s_ap_app, id, px, cap, w, h);
    rv_unlock();
    return rc;
}

/* The pictures of the app on screen, in PSRAM, by id: fetched when a list is fetched, shown by add_row_icon. At most 32 x 32 pixels each. */
#define AP_PICS 16
typedef struct {
    char id[24];
    uint16_t *px;
    lv_image_dsc_t dsc;
} ap_pic_t;
static ap_pic_t s_ap_pic[AP_PICS];
static int s_ap_npic;

static const lv_image_dsc_t *ap_pic_find(const char *id)
{
    for (int i = 0; i < s_ap_npic; i++) {
        if (strcmp(s_ap_pic[i].id, id) == 0) {
            return &s_ap_pic[i].dsc;
        }
    }
    return NULL;
}

static void ap_pic_clear(void)
{
    for (int i = 0; i < s_ap_npic; i++) {
        free(s_ap_pic[i].px);
    }
    s_ap_npic = 0;
}

static void ap_pic_fetch(const char *id)                 /* on a task */
{
    if (ap_pic_find(id) != NULL || s_ap_npic >= AP_PICS) {
        return;
    }
    uint16_t *px = heap_caps_malloc(1024 * 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    int w = 0, h = 0;
    if (px == NULL) {
        return;
    }
    if (ap_v_image(id, px, 1024, &w, &h) != 0 || w <= 0 || h <= 0) {
        free(px);
        return;
    }
    ap_pic_t *p = &s_ap_pic[s_ap_npic];
    memset(p, 0, sizeof(*p));
    snprintf(p->id, sizeof(p->id), "%s", id);
    p->px = px;
    p->dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
    p->dsc.header.cf = LV_COLOR_FORMAT_RGB565;
    p->dsc.header.w = (uint32_t)w;
    p->dsc.header.h = (uint32_t)h;
    p->dsc.header.stride = (uint32_t)w * 2;
    p->dsc.data_size = (uint32_t)w * (uint32_t)h * 2;
    p->dsc.data = (const uint8_t *)px;
    s_ap_npic++;                                         /* published last: the UI task only looks at entries below the count */
}

static const uint8_t *ap_v_desc(uint32_t *len)
{
    if (!s_ap_remote) {
        return purr_catrt_ui_desc(s_ap_app, AP_PROFILE, len);
    }
    *len = (uint32_t)s_ap_blob_len;
    return s_ap_blob;
}

static char s_ap_screen[24];
static char s_ap_args[96];                               /* "name=value&name=value": what the screen was opened with */
static char s_ap_rec[AP_MAX][AP_REC];
static int s_ap_n, s_ap_gen;
static volatile int s_ap_dirty;                          /* the app said a view changed: the screen asks again at the next tick */
static lv_obj_t *s_ap_ta;
static char s_ap_link[8][100];                            /* the taps of the link rows of the screen on show */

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
    const char *rec;                                     /* the record of a row, or NULL */
} ap_ctx_t;

static int ap_field(void *ctx, const char *name, char *out, size_t cap)
{
    const ap_ctx_t *c = ctx;
    if (c->rec != NULL && line_get(c->rec, '\n', name, out, cap) == 0) {
        return 0;
    }
    return line_get(s_ap_args, '&', name, out, cap);     /* then what the screen was opened with: {thread} in a title */
}

static int ap_screen_of(purr_uid_t *d, purr_uid_screen_t *s)
{
    uint32_t len = 0;
    const uint8_t *blob = ap_v_desc(&len);
    int o = blob != NULL ? (int)purr_uid_open(d, blob, len) : -99;
    int f = o == PURR_UID_OK ? (int)purr_uid_find(d, s_ap_screen, s) : -99;
    if (f < 0) {
        ESP_LOGW(TAG, "app screen '%s' of %s (%s): description %p len %u open %d find %d", s_ap_screen, s_ap_app, s_ap_remote ? "remote" : "local", (const void *)blob, (unsigned)len, o, f);
    }
    return f >= 0 ? 0 : -1;
}

static void show_app_screen(void);

static char s_ap_stk_screen[8][24], s_ap_stk_args[8][96];
static char s_ap_prev_screen[24], s_ap_prev_args[96];    /* what was on show when ap_open_screen replaced it: that is what the history keeps */
static int s_ap_prev_valid;

static void ap_save(int depth)
{
    if (depth >= 0 && depth < 8) {
        snprintf(s_ap_stk_screen[depth], sizeof(s_ap_stk_screen[0]), "%s", s_ap_prev_valid ? s_ap_prev_screen : s_ap_screen);
        snprintf(s_ap_stk_args[depth], sizeof(s_ap_stk_args[0]), "%s", s_ap_prev_valid ? s_ap_prev_args : s_ap_args);
    }
    s_ap_prev_valid = 0;
}

static void ap_restore(int depth)
{
    if (depth >= 0 && depth < 8 && s_ap_stk_screen[depth][0] != '\0') {
        snprintf(s_ap_screen, sizeof(s_ap_screen), "%s", s_ap_stk_screen[depth]);
        snprintf(s_ap_args, sizeof(s_ap_args), "%s", s_ap_stk_args[depth]);
    }
}

static void ap_open_screen(const char *screen, const char *args)
{
    snprintf(s_ap_prev_screen, sizeof(s_ap_prev_screen), "%s", s_ap_screen);
    snprintf(s_ap_prev_args, sizeof(s_ap_prev_args), "%s", s_ap_args);
    s_ap_prev_valid = 1;
    snprintf(s_ap_screen, sizeof(s_ap_screen), "%s", screen);
    snprintf(s_ap_args, sizeof(s_ap_args), "%s", args != NULL ? args : "");
    go(show_app_screen);
}

/* --- running an action of the app, on a task: the app answers on its own task and may take a moment --- */

typedef struct {
    char action[24];
    char args[128];
    int back_after;
} ap_act_t;

static void *ap_act_done(void *arg)
{
    ap_act_t *a = arg;
    ipod_banner(s_srv_out[0] ? s_srv_out : "done", 0);
    s_busy = 0;                                          /* before Back: it refuses to leave a page while something is busy */
    if (a->back_after) {
        back();
    }
    free(a);
    return NULL;
}

static void ap_act_task(void *arg)
{
    ap_act_t *a = arg;
    char out[48];
    int rc = ap_v_action(a->action, a->args, out, sizeof(out));
    ESP_LOGI(TAG, "app action %s -> %d '%s'", a->action, rc, out);
    snprintf(s_srv_out, sizeof(s_srv_out), "%s", out[0] ? out : (rc == 0 ? "done" : "the app did not do it"));
    purr_ui_service_run(ap_act_done, a, NULL);
    vTaskDelete(NULL);
}

static void ap_run_action(const char *action, const char *args, int back_after)
{
    ESP_LOGI(TAG, "app action %s (%s) busy=%d", action, args, s_busy);
    if (s_busy) {
        return;
    }
    ap_act_t *a = calloc(1, sizeof(*a));
    if (a == NULL) {
        return;
    }
    snprintf(a->action, sizeof(a->action), "%s", action);
    snprintf(a->args, sizeof(a->args), "%s", args);
    a->back_after = back_after;
    s_busy = 1;
    if (xTaskCreatePinnedToCore(ap_act_task, "ipod-act", 4096, a, 4, NULL, tskNO_AFFINITY) != pdPASS) {
        s_busy = 0;
        free(a);
    }
}

/* --- list and detail screens: the rows come from the app --- */

static void ap_row_clicked(lv_event_t *e)
{
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    purr_uid_t d;
    purr_uid_screen_t s;
    if (i < 0 || i >= s_ap_n || ap_screen_of(&d, &s) != 0 || s.tap == NULL) {
        return;
    }
    ap_ctx_t c = {s_ap_rec[i]};
    char tap[160], target[24], args[96];
    purr_uid_expand(s.tap, ap_field, &c, tap, sizeof(tap));
    int k = purr_uid_tap(tap, target, sizeof(target), args, sizeof(args));
    if (k == PURR_UID_TAP_OPEN) {
        ap_open_screen(target, args);
    } else if (k == PURR_UID_TAP_ACTION) {
        ap_run_action(target, args, 0);
    }
}

static void ap_link_clicked(lv_event_t *e)
{
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    ap_ctx_t c = {s_ap_n > 0 ? s_ap_rec[0] : NULL};      /* a detail screen's links may use the fields of its one record */
    char tap[120], target[24], args[96];
    if (i < 0 || i >= 8) {
        return;
    }
    purr_uid_expand(s_ap_link[i], ap_field, &c, tap, sizeof(tap));
    int k = purr_uid_tap(tap, target, sizeof(target), args, sizeof(args));
    if (k == PURR_UID_TAP_OPEN) {
        ap_open_screen(target, args);
    } else if (k == PURR_UID_TAP_ACTION) {
        ap_run_action(target, args, 0);
    }
}


/* A "chat" screen (PURR_UID_CHAT): the rows of its view as bubbles, the iPod look's glossy ones, coloured by the link (the user's colours, theme.link.*). A sent bubble is at the right in
 * the link's colour, a received one at the left in grey; a small time shows when it changes; "Delivered" under the last sent one. */
static void ap_paint_chat(const purr_uid_screen_t *s)
{
    int w = s_list_w;
    int y = (s_nrows * ROW_H + s_extra) + 6;
    int last_mine = -1;
    char prev_when[16] = "";
    for (int i = 0; i < s_ap_n; i++) {
        ap_ctx_t c = {s_ap_rec[i]};
        char mine[8];
        purr_uid_expand(s->row_badge, ap_field, &c, mine, sizeof(mine));
        if (mine[0] == '1') {
            last_mine = i;
        }
    }
    for (int i = 0; i < s_ap_n; i++) {
        ap_ctx_t c = {s_ap_rec[i]};
        char text[96], mine[8], link[24], when[16], state[20];
        purr_uid_expand(s->row_title, ap_field, &c, text, sizeof(text));
        purr_uid_expand(s->row_badge, ap_field, &c, mine, sizeof(mine));
        purr_uid_expand(s->row_sub, ap_field, &c, link, sizeof(link));
        purr_uid_expand(s->row_value, ap_field, &c, when, sizeof(when));
        state[0] = '\0';
        line_get(s_ap_rec[i], '\n', "state", state, sizeof(state));
        int out = mine[0] == '1';
        if (when[0] != '\0' && strcmp(when, prev_when) != 0) {
            lv_obj_t *tl = label(s_list, when, IPOD_F_SMALL, 0x8A9099);
            lv_obj_set_pos(tl, (w - (int)strlen(when) * 5) / 2, y);
            y += 14;
            snprintf(prev_when, sizeof(prev_when), "%s", when);
        }
        lv_obj_t *b = purr_theme_bubble(s_list, text, out, purr_theme_link_color(link), w * 76 / 100);
        lv_obj_update_layout(b);                          /* the size is read back below: LVGL has not laid the new object out yet */
        lv_obj_set_pos(b, out ? w - lv_obj_get_width(b) - 14 : 14, y);
        y += lv_obj_get_height(b) + 8;
        if (i == last_mine && state[0] != '\0') {
            lv_obj_t *sl = label(s_list, state, IPOD_F_SMALL, 0x8A9099);
            lv_obj_set_pos(sl, w - (int)strlen(state) * 5 - 16, y - 5);
            y += 10;
        }
    }
    lv_obj_t *pad = lv_obj_create(s_list);                  /* room under the last bubble so it can scroll clear of the edge */
    lv_obj_remove_style_all(pad);
    lv_obj_set_size(pad, 1, 6);
    lv_obj_set_pos(pad, 0, y);
}

static void *ap_render_cb(void *arg)
{
    int gen = (int)(intptr_t)arg;
    purr_uid_t d;
    purr_uid_screen_t s;
    if (gen != s_ap_gen || s_cur != show_app_screen || ap_screen_of(&d, &s) != 0) {
        return NULL;
    }
    ESP_LOGI(TAG, "app screen rows ready in %d ms", (int)((esp_timer_get_time() - s_ap_t0) / 1000));
    lv_obj_clean(s_list);
    lv_group_remove_all_objs(s_group);
    s_nrows = 0; s_extra = 0;
    if (s.links != NULL) {                                /* "Label|tap;Label|tap": rows above the list (New message, Write) */
        const char *p = s.links;
        for (int k = 0; k < 8 && *p; k++) {
            const char *semi = strchr(p, ';');
            size_t ll = semi != NULL ? (size_t)(semi - p) : strlen(p);
            const char *bar = memchr(p, '|', ll);
            if (bar != NULL) {
                char label[32];
                snprintf(label, sizeof(label), "%.*s", (int)((size_t)(bar - p) < sizeof(label) - 1 ? (size_t)(bar - p) : sizeof(label) - 1), p);
                snprintf(s_ap_link[k], sizeof(s_ap_link[k]), "%.*s", (int)((ll - (size_t)(bar - p) - 1) < sizeof(s_ap_link[k]) - 1 ? (ll - (size_t)(bar - p) - 1) : sizeof(s_ap_link[k]) - 1), bar + 1);
                add_row(label, NULL, 1, ap_link_clicked, (void *)(intptr_t)k);
            }
            if (semi == NULL) {
                break;
            }
            p = semi + 1;
        }
    }
    int links = s_nrows;
    if (s.kind == PURR_UID_CHAT && s_ap_n > 0) {
        ap_paint_chat(&s);
        focus_first();
        return NULL;
    }
    for (int i = 0; i < s_ap_n; i++) {
        ap_ctx_t c = {s_ap_rec[i]};
        char title[64], value[40], badge[12], icon[32];
        if (s.kind == PURR_UID_DETAIL) {                  /* a record, field by field */
            for (const char *p = s_ap_rec[i]; *p;) {
                const char *nl = strchr(p, '\n');
                size_t ll = nl != NULL ? (size_t)(nl - p) : strlen(p);
                const char *eq = memchr(p, '=', ll);
                if (eq != NULL && !(eq - p == 2 && strncmp(p, "id", 2) == 0)) {
                    snprintf(title, sizeof(title), "%.*s", (int)(eq - p < (long)sizeof(title) - 1 ? eq - p : (long)sizeof(title) - 1), p);
                    snprintf(value, sizeof(value), "%.*s", (int)((ll - (size_t)(eq - p) - 1) < sizeof(value) - 1 ? (ll - (size_t)(eq - p) - 1) : sizeof(value) - 1), eq + 1);
                    if (title[0] >= 'a' && title[0] <= 'z') {
                        title[0] -= 32;
                    }
                    add_row(title, value, 0, NULL, NULL);
                }
                if (nl == NULL) {
                    break;
                }
                p = nl + 1;
            }
            continue;
        }
        purr_uid_expand(s.row_title, ap_field, &c, title, sizeof(title));
        purr_uid_expand(s.row_value, ap_field, &c, value, sizeof(value));
        purr_uid_expand(s.row_badge, ap_field, &c, badge, sizeof(badge));
        purr_uid_expand(s.row_icon, ap_field, &c, icon, sizeof(icon));
        char sub[64];
        purr_uid_expand(s.row_sub, ap_field, &c, sub, sizeof(sub));
        int unread = badge[0] != '\0' && strcmp(badge, "0") != 0;
        s_row_sub = sub;
        s_row_dot = sub[0] != '\0' && unread;                    /* two-line rows show an unread dot where a plain row shows the count */
        lv_obj_t *row = add_row_icon(title, icon[0] != '\0' ? icon : NULL, unread && sub[0] == '\0' ? badge : value, s.tap != NULL, ap_row_clicked, (void *)(intptr_t)i);
        (void)row;
    }
    if (s_nrows == links) {
        add_strip(s.hint != NULL && s.hint[0] != '\0' ? s.hint : "Nothing here yet");   /* a screen may say what an empty list means (hint) */
    }
    focus_first();
    return NULL;
}

typedef struct {
    int gen;
    char view[24];
    char args[96];
    char icon[40];                                       /* the screen's row icon template: a row whose icon is "@id" has a picture to fetch */
} ap_fetch_t;

static void ap_fetch_task(void *arg)
{
    ap_fetch_t *f = arg;
    int n = ap_v_count(f->view, f->args);
    s_ap_n = 0;
    for (int i = 0; i < n && i < AP_MAX; i++) {
        if (ap_v_row(f->view, f->args, i, s_ap_rec[s_ap_n], AP_REC) > 0) {
            s_ap_n++;
        }
    }
    if (f->icon[0] != '\0') {
        for (int i = 0; i < s_ap_n; i++) {
            ap_ctx_t c = {s_ap_rec[i]};
            char icon[32];
            purr_uid_expand(f->icon, ap_field, &c, icon, sizeof(icon));
            if (icon[0] == '@' && icon[1] != '\0') {
                ap_pic_fetch(icon + 1);
            }
        }
    }
    purr_ui_service_run(ap_render_cb, (void *)(intptr_t)f->gen, NULL);
    free(f);
    vTaskDelete(NULL);
}

static void ap_fetch(const purr_uid_screen_t *s)
{
    s_ap_t0 = esp_timer_get_time();
    ap_fetch_t *f = calloc(1, sizeof(*f));
    if (f == NULL) {
        return;
    }
    f->gen = ++s_ap_gen;
    snprintf(f->view, sizeof(f->view), "%.*s", (int)strcspn(s->source, "?"), s->source);
    snprintf(f->args, sizeof(f->args), "%s", s_ap_args);
    snprintf(f->icon, sizeof(f->icon), "%s", s->row_icon != NULL ? s->row_icon : "");
    if (xTaskCreatePinnedToCore(ap_fetch_task, "ipod-view", 5120, f, 4, NULL, tskNO_AFFINITY) != pdPASS) {
        free(f);
    }
}

static volatile int s_gen_busy;
static int s_gen_last = -1;

static void gen_task(void *arg)
{
    (void)arg;
    int saved = s_ap_remote;
    rv_lock();
    int g = saved ? purr_rdv_gen(&s_rdc, s_ap_app) : -1;
    rv_unlock();
    if (g >= 0 && g != s_gen_last) {
        s_gen_last = g;
        s_ap_dirty = 1;                                       /* it moved: the rows are fetched again by the next tick of the UI */
    }
    s_gen_busy = 0;
    vTaskDelete(NULL);
}

static void gen_poll(void)
{
    if (s_gen_busy) {
        return;
    }
    s_gen_busy = 1;
    if (xTaskCreatePinnedToCore(gen_task, "ipod-gen", 3072, NULL, 3, NULL, tskNO_AFFINITY) != pdPASS) {
        s_gen_busy = 0;
    }
}

static void ap_poll_cb(lv_timer_t *t)
{
    (void)t;
    purr_uid_t d;
    purr_uid_screen_t s;
    static int remote_ticks;
    if (s_ap_remote && s_cur == show_app_screen && ++remote_ticks >= 3) {
        remote_ticks = 0;
        gen_poll();                                           /* a remote app cannot push a change: its counter is asked for every three seconds */
    }
    if (s_cur == show_app_screen && s_ap_dirty && ap_screen_of(&d, &s) == 0 && s.kind != PURR_UID_COMPOSE) {
        s_ap_dirty = 0;
        ap_fetch(&s);
    }
}

static void on_view_changed(const char *app, const char *view)
{
    (void)view;
    if (strcmp(app, s_ap_app) == 0) {
        s_ap_dirty = 1;                                   /* only a flag: this is the app's task, and the UI task may be waiting for it */
    }
}

/* --- a compose screen: a text, a send --- */

static void ap_send_clicked(lv_event_t *e)
{
    (void)e;
    purr_uid_t d;
    purr_uid_screen_t s;
    if (s_ap_ta == NULL || ap_screen_of(&d, &s) != 0 || s.send == NULL) {
        return;
    }
    char text[96], args[160];
    snprintf(text, sizeof(text), "%s", lv_textarea_get_text(s_ap_ta));
    for (char *p = text; *p; p++) {
        if (*p == '&' || *p == '=') {
            *p = ' ';                                     /* the args are "name=value&name=value": keep a typed & or = from changing them */
        }
    }
    if (text[0] == '\0') {
        return;
    }
    snprintf(args, sizeof(args), "%s%stext=%s", s_ap_args, s_ap_args[0] ? "&" : "", text);
    ap_run_action(s.send, args, 1);
}

static void ap_send_ready(lv_event_t *e) { ap_send_clicked(e); }

static void show_app_screen(void)
{
    poll_stop();
    purr_uid_t d;
    purr_uid_screen_t s;
    ap_ctx_t none = {NULL};
    if (ap_screen_of(&d, &s) != 0) {
        page_begin("App", disp_w());
        add_strip("This app has no screen to show");
        return;
    }
    app_accent_set(s.flags);                              /* the user's colour for this app, else the screen's own, else the system accent */
    char title[48];
    purr_uid_expand(s.title, ap_field, &none, title, sizeof(title));
    page_begin(title, disp_w());
    s_ap_dirty = 0;
    s_ap_ta = NULL;
    if (s.kind == PURR_UID_COMPOSE) {
        lv_obj_add_flag(s_list, LV_OBJ_FLAG_HIDDEN);
        s_ap_ta = field(s_body, s.hint != NULL ? s.hint : "", 0);
        lv_obj_set_size(s_ap_ta, disp_w() - 24, 30);
        lv_obj_align(s_ap_ta, LV_ALIGN_TOP_MID, 0, 18);
        lv_obj_add_event_cb(s_ap_ta, ap_send_ready, LV_EVENT_READY, NULL);
        lv_obj_add_event_cb(s_ap_ta, key_cb, LV_EVENT_KEY, NULL);
        lv_group_add_obj(s_group, s_ap_ta);
        lv_group_focus_obj(s_ap_ta);
        signin_rows(disp_h() - HDR_H - 2 * ROW_H, ap_send_clicked, "Send");
        add_row("Cancel", NULL, 0, srv_cancel_back, NULL);
        return;
    }
    add_strip("Loading...");
    ap_fetch(&s);
    s_poll = lv_timer_create(ap_poll_cb, 1000, NULL);
}

/* Opens an app that serves views: its home screen. Called on the UI task. */
static void *ap_open_cb(void *arg)
{
    (void)arg;
    ap_pic_clear();
    s_ap_dirty = 0;
    ap_open_screen("home", "");
    return NULL;
}

/* ---------------------------------------------------------------- Server Tools (the drafts S1 to S5): a node that is paired and connected is managed from here, through its shell on the link */

static uint8_t s_srv_id[8];
static char s_srv_name[20];
static uint8_t s_srv_via;
                                                         /* s_srv_in (declared at the top): signed in to the node */
static volatile int s_srv_busy;
static char s_term[1500];                                /* the terminal's scrollback */
static int s_srv_free_kb = -1, s_srv_block_kb = -1;      /* read from `node` for the gauges */
static const purr_rdc_link_t s_rdc_link = {rs_now, rs_sleep, rs_send, rs_recv};

static void show_srv_login(void);
static void show_srv_switch(void);
static void srv_apps_clicked(lv_event_t *e);
static void srv_node_page_clicked(lv_event_t *e);
static void show_srv_home(void);
static void show_srv_overview(void);
static void show_srv_term(void);
static void show_srv_link(void);
static void show_srv_power(void);

static void srv_collect(void *o, const char *t)
{
    (void)o;
    size_t n = strlen(s_srv_out);
    if (n + strlen(t) + 2 < sizeof(s_srv_out)) {
        memcpy(s_srv_out + n, t, strlen(t) + 1);
        s_srv_out[n + strlen(t)] = '\n';
        s_srv_out[n + strlen(t) + 1] = '\0';
    }
}

/* `node` says "memory: 96 KB free, largest block 48 KB": the two numbers feed the gauges. */
static void srv_parse_node(void)
{
    s_srv_free_kb = s_srv_block_kb = -1;
    const char *p = s_srv_out;
    while (*p) {
        if (strncmp(p, "memory: ", 8) == 0) {
            int a = 0, b = 0;
            const char *q = p + 8;
            while (*q >= '0' && *q <= '9') a = a * 10 + (*q++ - '0');
            const char *blk = strstr(q, "block ");
            if (blk != NULL) {
                blk += 6;
                while (*blk >= '0' && *blk <= '9') b = b * 10 + (*blk++ - '0');
            }
            s_srv_free_kb = a;
            s_srv_block_kb = b;
        }
        const char *nl = strchr(p, '\n');
        if (nl == NULL) {
            break;
        }
        p = nl + 1;
    }
}

typedef struct {
    char line[PURR_RDT_MAX_TEXT + 1];
    void *(*done)(void *);
} srv_job_t;

static void srv_task(void *arg)
{
    srv_job_t *j = arg;
    s_srv_out[0] = '\0';
    int rc = purr_rdc_run(&s_rdc, j->line, srv_collect, NULL);
    if (rc <= -1000) {
        snprintf(s_srv_out, sizeof(s_srv_out), "No answer from %s.\n", s_srv_name);
    }
    purr_ui_service_run(j->done, NULL, NULL);
    s_srv_busy = 0;
    free(j);
    vTaskDelete(NULL);
}

/* Runs a command on the node on a task and calls done on the UI task with s_srv_out filled. */
static void srv_async(const char *line, void *(*done)(void *))
{
    if (s_srv_busy) {
        return;
    }
    srv_job_t *j = calloc(1, sizeof(*j));
    if (j == NULL) {
        return;
    }
    snprintf(j->line, sizeof(j->line), "%s", line);
    j->done = done;
    s_srv_busy = 1;
    if (xTaskCreatePinnedToCore(srv_task, "ipod-srv", 6144, j, 4, NULL, tskNO_AFFINITY) != pdPASS) {
        s_srv_busy = 0;
        free(j);
    }
}

static void srv_pop_notice(void)                         /* the "working" notice was only a stop on the way: Back must not return to it */
{
    if (s_cur == show_notice && s_depth > 0) {
        s_cur = s_stack[--s_depth];
    }
}

/* --- sign-in to the node (the sign-in page with the server look) --- */

static void *srv_login_done(void *arg)
{
    (void)arg;
    s_busy = 0;
    if (s_srv_in) {
        s_depth = 0;
        s_cur = NULL;
        go(show_srv_switch);
    } else {
        say(s_srv_out[0] != '\0' ? s_srv_out : "No answer from the node.");
        if (s_ta_pass != NULL) {
            lv_textarea_set_text(s_ta_pass, "");
        }
    }
    return NULL;
}

typedef struct {
    char user[PURR_RDT_MAX_NAME + 1];
    char pass[72];
} srv_login_job_t;

static void srv_login_task(void *arg)
{
    srv_login_job_t *j = arg;
    char msg[96];
    int r = purr_rdc_login(&s_rdc, j->user, j->pass, msg, sizeof(msg));
    memset(j->pass, 0, sizeof(j->pass));
    s_srv_in = r == 0;
    snprintf(s_srv_out, sizeof(s_srv_out), "%s", r == 0 ? "" : (r > 0 ? msg : "No answer from the node."));
    purr_ui_service_run(srv_login_done, NULL, NULL);
    free(j);
    vTaskDelete(NULL);
}

static void srv_submit(void)
{
    if (s_busy || s_ta_pass == NULL || s_ta_user == NULL) {
        return;
    }
    const char *u = lv_textarea_get_text(s_ta_user);
    if (u[0] == '\0') {
        lv_group_focus_obj(s_ta_user);
        return;
    }
    srv_login_job_t *j = calloc(1, sizeof(*j));
    if (j == NULL) {
        return;
    }
    snprintf(j->user, sizeof(j->user), "%s", u);
    snprintf(j->pass, sizeof(j->pass), "%s", lv_textarea_get_text(s_ta_pass));
    s_busy = 1;
    say("Signing in...");
    if (xTaskCreatePinnedToCore(srv_login_task, "ipod-srvlogin", 6144, j, 4, NULL, tskNO_AFFINITY) != pdPASS) {
        s_busy = 0;
        free(j);
    }
}

static void srv_sign_clicked(lv_event_t *e) { (void)e; srv_submit(); }
static void srv_pass_ready(lv_event_t *e) { (void)e; srv_submit(); }
static void srv_cancel_clicked(lv_event_t *e) { (void)e; s_server = 0; back(); }

static void show_srv_login(void)
{
    s_server = 1;
    memcpy(s_srv_id, s_srv_id_c, 8);
    memcpy(s_rdc.peer, s_srv_id_c, 8);
    s_rdc.link = &s_rdc_link;
    s_rdc.ctx = NULL;
    snprintf(s_srv_name, sizeof(s_srv_name), "%s", s_srv_name_c);
    s_srv_via = s_srv_via_c;
    s_term[0] = '\0';
    page_begin("Server sign-in", disp_w());
    lv_obj_add_flag(s_list, LV_OBJ_FLAG_HIDDEN);
    avatar(s_body, 40);
    s_ta_user = field(s_body, "User name on the server", 0);
    lv_obj_align(s_ta_user, LV_ALIGN_TOP_MID, 0, 54);
    s_ta_pass = field(s_body, "Password", 1);
    lv_obj_align(s_ta_pass, LV_ALIGN_TOP_MID, 0, 86);
    s_msg = label(s_body, "", &lv_font_montserrat_12, 0xB05021);
    lv_label_set_long_mode(s_msg, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(s_msg, disp_w() - 40);
    lv_obj_set_style_text_align(s_msg, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(s_msg, LV_ALIGN_TOP_MID, 0, 117);
    lv_obj_add_event_cb(s_ta_user, user_ready, LV_EVENT_READY, NULL);
    lv_obj_add_event_cb(s_ta_pass, srv_pass_ready, LV_EVENT_READY, NULL);
    lv_group_add_obj(s_group, s_ta_user);
    lv_group_add_obj(s_group, s_ta_pass);
    signin_rows(disp_h() - HDR_H - 2 * ROW_H, srv_sign_clicked, "Sign in");
    add_row("Cancel", NULL, 0, srv_cancel_clicked, NULL);
    lv_group_focus_obj(s_ta_user);
}

/* --- S1: opening Server Tools --- */

static lv_obj_t *s_srv_bar;
static lv_timer_t *s_srv_tm;
static int s_srv_prog;

static void *srv_switch_done(void *arg)
{
    (void)arg;
    srv_parse_node();
    s_srv_prog = 100;
    return NULL;
}

static void srv_switch_tick(lv_timer_t *t)
{
    (void)t;
    if (s_cur != show_srv_switch) {
        return;
    }
    if (s_srv_prog < 90) {
        s_srv_prog += 6;
    }
    if (s_srv_bar != NULL) {
        lv_obj_set_width(s_srv_bar, (disp_w() * 56 / 100) * s_srv_prog / 100);
    }
    if (s_srv_prog >= 100) {
        poll_stop();
        s_depth = 0;
        s_cur = NULL;
        go(show_srv_home);
    }
}

static void show_srv_switch(void)
{
    poll_stop();
    page_begin("Signing in", disp_w());
    lv_obj_add_flag(s_list, LV_OBJ_FLAG_HIDDEN);
    lv_obj_t *ic = server_icon(s_body, 60);
    lv_obj_align(ic, LV_ALIGN_TOP_MID, 0, 24);
    lv_obj_t *l1 = label(s_body, "Opening Server Tools", &lv_font_montserrat_16, C_INK);
    lv_obj_align(l1, LV_ALIGN_TOP_MID, 0, 100);
    char sub[48];
    snprintf(sub, sizeof(sub), "%.16s, as the node's administrator", s_srv_name);
    lv_obj_t *l2 = label(s_body, sub, &lv_font_montserrat_12, C_DIM);
    lv_obj_align(l2, LV_ALIGN_TOP_MID, 0, 124);
    int bw = disp_w() * 56 / 100;
    lv_obj_t *track = box(s_body, (disp_w() - bw) / 2, 152, bw, 10, 5, lv_color_hex(0xEEF0F3));
    lv_obj_set_style_border_width(track, 1, 0);
    lv_obj_set_style_border_color(track, lv_color_hex(0x7F858F), 0);
    lv_obj_set_style_clip_corner(track, true, 0);
    s_srv_bar = box(track, 0, 0, 1, 10, 0, accent());
    grad(s_srv_bar, accent_hi(), accent());
    s_srv_prog = 0;
    srv_async("node", srv_switch_done);                  /* the first look at the node: its name, memory and state, for the gauges */
    s_poll = lv_timer_create(srv_switch_tick, 120, NULL);
}

/* --- S2: home --- */

static void srv_ring(lv_obj_t *parent, int x, int y, int d, int pct, const char *text, lv_color_t c)
{
    lv_obj_t *a = lv_arc_create(parent);
    lv_obj_set_size(a, d, d);
    lv_obj_set_pos(a, x, y);
    lv_obj_remove_style(a, NULL, LV_PART_KNOB);
    lv_obj_remove_flag(a, LV_OBJ_FLAG_CLICKABLE);
    lv_arc_set_rotation(a, 270);
    lv_arc_set_bg_angles(a, 0, 360);
    lv_arc_set_angles(a, 0, pct <= 0 ? 0 : (pct >= 100 ? 360 : pct * 360 / 100));
    lv_obj_set_style_arc_width(a, 7, LV_PART_MAIN);
    lv_obj_set_style_arc_color(a, lv_color_hex(0x24463F), LV_PART_MAIN);
    lv_obj_set_style_arc_width(a, 7, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(a, c, LV_PART_INDICATOR);
    lv_obj_set_style_arc_rounded(a, true, LV_PART_INDICATOR);
    lv_obj_t *l = label(parent, text, &lv_font_montserrat_14, 0xFFFFFF);
    lv_obj_set_pos(l, x + d / 2 - 14, y + d / 2 - 8);
    lv_obj_set_width(l, 30);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
}

/* The preview pane of the server home: the node's memory, as the two rings of the draft (free memory, and the largest free block, against what an S3 without PSRAM has). */
static void srv_preview(void)
{
    if (s_prev_c == NULL) {
        return;
    }
    lv_obj_clean(s_prev_c);
    int pw = disp_w() - s_list_w - 1, d = 58, g = 12, x0 = (pw - (2 * d + g)) / 2, y0 = (disp_h() - HDR_H - d) / 2 - 8;
    char a[12] = "--", b[12] = "--";
    int pa = 0, pb = 0;
    if (s_srv_free_kb >= 0) {
        pa = s_srv_free_kb * 100 / 180;
        pb = s_srv_block_kb * 100 / 180;
        snprintf(a, sizeof(a), "%d", s_srv_free_kb);
        snprintf(b, sizeof(b), "%d", s_srv_block_kb);
    }
    srv_ring(s_prev_c, x0, y0, d, pa, a, lv_color_hex(0x7FE0C9));
    srv_ring(s_prev_c, x0 + d + g, y0, d, pb, b, lv_color_hex(0xF2B35A));
    lv_obj_t *l1 = label(s_prev_c, "free KB", &lv_font_montserrat_12, 0xC9D3E6);
    lv_obj_set_pos(l1, x0 + 4, y0 + d + 6);
    lv_obj_t *l2 = label(s_prev_c, "block KB", &lv_font_montserrat_12, 0xC9D3E6);
    lv_obj_set_pos(l2, x0 + d + g + 2, y0 + d + 6);
}

static void *srv_page_done(void *arg)
{
    srv_pop_notice();
    go((show_fn)arg);
    return NULL;
}

static void *srv_overview_done(void *arg)
{
    (void)arg;
    srv_parse_node();
    srv_pop_notice();
    go(show_srv_overview);
    return NULL;
}

static void srv_overview_clicked(lv_event_t *e)
{
    (void)e;
    snprintf(s_notice.l1, sizeof(s_notice.l1), "Overview");
    snprintf(s_notice.l2, sizeof(s_notice.l2), "Asking %.16s...", s_srv_name);
    go(show_notice);
    srv_async("node", srv_overview_done);
}

/* --- Apps: what the node serves, painted from the descriptions it sends --- */

static char s_rapps[6][PURR_APP_NAME_LEN];
static uint8_t s_rapps_inst[6];                          /* 1: installed there but not running: asking to open it starts it (and tells whether it serves views) */
static int s_rapps_n;

static char s_rapp_screen[24];                           /* the screen to open first ("" is the app's home) */

static void *rapp_open_cb(void *arg)
{
    (void)arg;
    ap_pic_clear();
    s_ap_dirty = 0;
    ap_open_screen(s_rapp_screen[0] ? s_rapp_screen : "home", "");
    return NULL;
}

static void rapp_open_task(void *arg)
{
    char *name = arg + 0;
    int start = name[PURR_APP_NAME_LEN - 1];             /* the last byte of the copy says whether it has to be started first */
    name[PURR_APP_NAME_LEN - 1] = '\0';
    if (start) {
        rv_lock();
        int orc = purr_rdv_open(&s_rdc, name);
        rv_unlock();
        if (orc != 0) {
            snprintf(s_srv_out, sizeof(s_srv_out), orc == -3 ? "%s draws its own screen: open it on that device" : "%s could not be started there", name);
            ipod_banner_post(s_srv_out, 1);
            s_srv_busy = 0;
            free(name);
            vTaskDelete(NULL);
        }
    }
    uint8_t *blob = heap_caps_malloc(PURR_RDV_MAX_REPLY, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    size_t n = 0;
    int rc = -1;
    if (blob != NULL) {
        rv_lock();
        rc = purr_rdv_desc(&s_rdc, name, AP_PROFILE, blob, PURR_RDV_MAX_REPLY, &n);
        rv_unlock();
    }
    if (rc != 0 || n == 0) {
        free(blob);
        snprintf(s_srv_out, sizeof(s_srv_out), "%s did not send a screen to paint (%d).", name, rc);
        ipod_banner_post(s_srv_out, 1);
    } else {
        free(s_ap_blob);
        s_ap_blob = blob;
        s_ap_blob_len = n;
        snprintf(s_ap_app, sizeof(s_ap_app), "%s", name);
        s_ap_remote = 1;
        s_gen_last = -1;                                     /* the first counter seen is only noted, then it is a change when it moves */
        purr_ui_service_run(rapp_open_cb, NULL, NULL);
    }
    s_srv_busy = 0;
    free(name);
    vTaskDelete(NULL);
}

static void rapp_clicked(lv_event_t *e)
{
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    if (s_srv_busy || i < 0 || i >= s_rapps_n) {
        return;
    }
    s_rapp_screen[0] = '\0';
    char *copy = malloc(PURR_APP_NAME_LEN);
    if (copy == NULL) {
        return;
    }
    snprintf(copy, PURR_APP_NAME_LEN, "%s", s_rapps[i]);
    copy[PURR_APP_NAME_LEN - 1] = (char)s_rapps_inst[i];
    s_srv_busy = 1;
    if (xTaskCreatePinnedToCore(rapp_open_task, "ipod-rapp", 4096, copy, 4, NULL, tskNO_AFFINITY) != pdPASS) {
        s_srv_busy = 0;
        free(copy);
    }
}

static void show_srv_apps(void)
{
    poll_stop();
    page_begin("Apps", disp_w());
    if (s_rapps_n == 0) {
        add_strip("This node serves no apps yet");
    }
    for (int i = 0; i < s_rapps_n; i++) {
        add_row(s_rapps[i], NULL, 1, rapp_clicked, (void *)(intptr_t)i);
    }
    focus_first();
}

static void *srv_apps_done(void *arg)
{
    (void)arg;
    s_rapps_n = 0;
    char *p = s_srv_out;
    while (*p && s_rapps_n < 6) {
        char *nl = strchr(p, '\n');
        size_t n = nl != NULL ? (size_t)(nl - p) : strlen(p);
        int inst = n > 0 && p[0] == '?';
        if (n > (size_t)inst && n - (size_t)inst < PURR_APP_NAME_LEN - 1) {
            s_rapps_inst[s_rapps_n] = (uint8_t)inst;
            snprintf(s_rapps[s_rapps_n++], PURR_APP_NAME_LEN, "%.*s", (int)(n - (size_t)inst), p + inst);
        }
        if (nl == NULL) {
            break;
        }
        p = nl + 1;
    }
    srv_pop_notice();
    go(show_srv_apps);
    return NULL;
}

static void srv_apps_task(void *arg)
{
    (void)arg;
    s_srv_out[0] = '\0';
    rv_lock();
    int rc = purr_rdv_apps(&s_rdc, s_srv_out, sizeof(s_srv_out));
    rv_unlock();
    if (rc != 0) {
        s_srv_out[0] = '\0';                                   /* nothing: the page says so */
    }
    purr_ui_service_run(srv_apps_done, NULL, NULL);
    s_srv_busy = 0;
    vTaskDelete(NULL);
}

/* A page of the node itself (Services, Logs, Accounts, Updates): the node's own app "node", opened at that screen. */
static void srv_node_page_clicked(lv_event_t *e)
{
    const char *screen = lv_event_get_user_data(e);
    if (s_srv_busy || screen == NULL) {
        return;
    }
    char *copy = malloc(PURR_APP_NAME_LEN);
    if (copy == NULL) {
        return;
    }
    snprintf(copy, PURR_APP_NAME_LEN, "node");
    copy[PURR_APP_NAME_LEN - 1] = 0;
    snprintf(s_rapp_screen, sizeof(s_rapp_screen), "%s", screen);
    s_srv_busy = 1;
    if (xTaskCreatePinnedToCore(rapp_open_task, "ipod-rapp", 4096, copy, 4, NULL, tskNO_AFFINITY) != pdPASS) {
        s_srv_busy = 0;
        free(copy);
    }
}

static void srv_apps_clicked(lv_event_t *e)
{
    (void)e;
    if (s_srv_busy) {
        return;
    }
    snprintf(s_notice.l1, sizeof(s_notice.l1), "Apps");
    snprintf(s_notice.l2, sizeof(s_notice.l2), "Asking %.16s...", s_srv_name);
    go(show_notice);
    s_srv_busy = 1;
    if (xTaskCreatePinnedToCore(srv_apps_task, "ipod-apps", 4096, NULL, 4, NULL, tskNO_AFFINITY) != pdPASS) {
        s_srv_busy = 0;
    }
}

static void srv_term_clicked(lv_event_t *e) { (void)e; go(show_srv_term); }
static void srv_link_clicked(lv_event_t *e) { (void)e; go(show_srv_link); }
static void srv_power_clicked(lv_event_t *e) { (void)e; go(show_srv_power); }
static void srv_later_clicked(lv_event_t *e)
{
    (void)e;
    notice_here("Not on the node yet", "This page needs commands the node does not have yet (services, logs, accounts, updates): they come with the node's next release.");
}

static void srv_disconnect_clicked(lv_event_t *e)
{
    (void)e;
    s_ap_remote = 0;
    purr_rdc_close(&s_rdc);
    s_srv_in = 0;
    s_server = 0;
    s_depth = 0;
    s_cur = NULL;
    go(show_signin);
}

static void show_srv_home(void)
{
    poll_stop();
    s_server = 1;
    page_begin(s_srv_name[0] ? s_srv_name : "Server Tools", disp_w() * 52 / 100);
    add_row("Overview", NULL, 1, srv_overview_clicked, NULL);
    add_row("Terminal", NULL, 1, srv_term_clicked, NULL);
    add_row("Apps", NULL, 1, srv_apps_clicked, NULL);
    add_row("Services", NULL, 1, srv_node_page_clicked, (void *)"services");     /* pages of the node itself, painted from its own description (purr_node_views.c) */
    add_row("Logs", NULL, 1, srv_node_page_clicked, (void *)"logs");
    add_row("Accounts", NULL, 1, srv_node_page_clicked, (void *)"accounts");
    add_row("Updates", NULL, 1, srv_node_page_clicked, (void *)"updates");
    add_row("Link", NULL, 1, srv_link_clicked, NULL);
    add_row("Power", NULL, 1, srv_power_clicked, NULL);
    add_row("Disconnect", NULL, 0, srv_disconnect_clicked, NULL);
    srv_preview();
    focus_first();
}

/* --- Overview: the lines of `node` as rows --- */

static void show_srv_overview(void)
{
    poll_stop();
    page_begin("Overview", disp_w());
    char *p = s_srv_out;
    while (*p) {
        char *nl = strchr(p, '\n');
        size_t n = nl != NULL ? (size_t)(nl - p) : strlen(p);
        char line[96];
        snprintf(line, sizeof(line), "%.*s", (int)(n < sizeof(line) - 1 ? n : sizeof(line) - 1), p);
        char *colon = strstr(line, ": ");
        if (colon != NULL) {
            *colon = '\0';
            add_row(line, colon + 2, 0, NULL, NULL);
        } else if (line[0] != '\0') {
            add_strip(line);
        }
        if (nl == NULL) {
            break;
        }
        p = nl + 1;
    }
    if (s_nrows == 0) {
        add_strip("Nothing came back");
    }
    focus_first();
}

/* --- Terminal: a line to type, the output above it --- */

static lv_obj_t *s_term_label, *s_term_ta;

static void term_append(const char *t)
{
    size_t n = strlen(s_term), k = strlen(t);
    if (n + k + 2 >= sizeof(s_term)) {                   /* the oldest lines fall off */
        size_t drop = n + k + 2 - sizeof(s_term) + 300;
        const char *nl = strchr(s_term + drop, '\n');
        size_t start = nl != NULL ? (size_t)(nl - s_term) + 1 : drop;
        memmove(s_term, s_term + start, n - start + 1);
        n = strlen(s_term);
    }
    memcpy(s_term + n, t, k);
    s_term[n + k] = '\n';
    s_term[n + k + 1] = '\0';
}

static void term_show(void)
{
    if (s_term_label != NULL) {
        lv_label_set_text(s_term_label, s_term);
        lv_obj_scroll_to(lv_obj_get_parent(s_term_label), 0, 100000, LV_ANIM_OFF);
    }
}

static void *term_done(void *arg)
{
    (void)arg;
    char *p = s_srv_out;
    while (*p) {
        char *nl = strchr(p, '\n');
        if (nl != NULL) {
            *nl = '\0';
        }
        term_append(p);
        if (nl == NULL) {
            break;
        }
        p = nl + 1;
    }
    s_busy = 0;
    if (s_cur == show_srv_term) {
        term_show();
    }
    return NULL;
}

static void term_ready(lv_event_t *e)
{
    (void)e;
    if (s_srv_busy || s_term_ta == NULL) {
        return;
    }
    char line[PURR_RDT_MAX_TEXT + 1];
    snprintf(line, sizeof(line), "%s", lv_textarea_get_text(s_term_ta));
    if (line[0] == '\0') {
        return;
    }
    char shown[PURR_RDT_MAX_TEXT + 4];
    snprintf(shown, sizeof(shown), "$ %s", line);
    term_append(shown);
    lv_textarea_set_text(s_term_ta, "");
    term_show();
    s_busy = 1;
    srv_async(line, term_done);
}

static void show_srv_term(void)
{
    poll_stop();
    page_begin("Terminal", disp_w());
    lv_obj_add_flag(s_list, LV_OBJ_FLAG_HIDDEN);
    if (s_term[0] == '\0') {
        snprintf(s_term, sizeof(s_term), "%s\nType a command and press Enter.\n", s_srv_name);
    }
    lv_obj_t *scroll = box(s_body, 0, 0, disp_w(), disp_h() - HDR_H - 34, 0, lv_color_hex(0xF3F5F7));
    lv_obj_add_flag(scroll, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(scroll, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(scroll, LV_SCROLLBAR_MODE_OFF);
    s_term_label = label(scroll, s_term, &lv_font_montserrat_12, C_INK);
    lv_label_set_long_mode(s_term_label, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(s_term_label, disp_w() - 16);
    lv_obj_set_pos(s_term_label, 8, 4);
    s_term_ta = field(s_body, "$", 0);
    lv_textarea_set_max_length(s_term_ta, PURR_RDT_MAX_TEXT);
    lv_obj_set_size(s_term_ta, disp_w() - 12, 28);
    lv_obj_set_pos(s_term_ta, 6, disp_h() - HDR_H - 31);
    lv_obj_add_event_cb(s_term_ta, term_ready, LV_EVENT_READY, NULL);
    lv_obj_add_event_cb(s_term_ta, key_cb, LV_EVENT_KEY, NULL);
    lv_group_add_obj(s_group, s_term_ta);
    lv_group_focus_obj(s_term_ta);
    term_show();
}

/* --- Link: what this transport allows (S4) --- */

static void show_srv_link(void)
{
    poll_stop();
    page_begin("Link", disp_w());
    int wifi = s_srv_via == PURR_LINK_VIA_UDP;
    add_row("Wi-Fi", wifi ? LV_SYMBOL_OK " in use" : "available", 0, NULL, NULL);
    add_row("ESP-NOW", !wifi ? LV_SYMBOL_OK " in use" : "available", 0, NULL, NULL);
    add_row("LoRa (Meshtastic)", "off", 0, NULL, NULL);
    add_strip("This link allows");
    add_row("Terminal and commands", LV_SYMBOL_OK, 0, NULL, NULL);
    add_row("Live status", LV_SYMBOL_OK, 0, NULL, NULL);
    add_row("Updates and files", wifi ? LV_SYMBOL_OK : "-", 0, NULL, NULL);
    add_row("Remote display", wifi ? LV_SYMBOL_OK : "limited", 0, NULL, NULL);
    focus_first();
}

/* --- Power: restart, with a question first (S5) --- */

static void *restart_done(void *arg)
{
    (void)arg;
    notice_here("Restart", "The node is restarting. The link drops for about eight seconds.");
    return NULL;
}

static void restart_clicked(lv_event_t *e)
{
    (void)e;
    srv_async("reboot", restart_done);
}

static void srv_cancel_back(lv_event_t *e) { (void)e; back(); }

static void show_srv_power(void)
{
    poll_stop();
    page_begin("Restart", disp_w());
    lv_obj_add_flag(s_list, LV_OBJ_FLAG_HIDDEN);
    char q[48];
    snprintf(q, sizeof(q), "Restart %.16s?", s_srv_name);
    lv_obj_t *l1 = label(s_body, q, &lv_font_montserrat_16, C_INK);
    lv_obj_align(l1, LV_ALIGN_TOP_MID, 0, 40);
    lv_obj_t *l2 = label(s_body, "The link drops for about 8 seconds.", &lv_font_montserrat_12, C_DIM);
    lv_obj_align(l2, LV_ALIGN_TOP_MID, 0, 70);
    signin_rows(disp_h() - HDR_H - 2 * ROW_H, restart_clicked, "Restart");
    add_row("Cancel", NULL, 0, srv_cancel_back, NULL);
    focus_first();
}

/* ---------------------------------------------------------------- building the shell */

static void *build_cb(void *arg)
{
    (void)arg;
    purr_theme_set_wheel_look(1);                       /* the shared screens (Settings, the portal, the task manager, every app window) in white, silver and the accent: the iPod's look */
    purr_theme_set_status_h(22);                        /* the strip of the drafts is 22 px: sheets start below it */
    for (int i = 0; i < purr_theme_accent_count(); i++) {
        if (strcmp(purr_theme_accent_at(i)->name, "Cobalt") == 0) {
            purr_theme_set_accent(i);                   /* the default blue; a saved choice (purr_theme_init) overrides it */
            break;
        }
    }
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

    build_strip();
    lv_timer_create(clock_tick, 5000, NULL);

    s_toast = label(lv_layer_top(), "", &lv_font_montserrat_12, 0xFFFFFF);
    lv_obj_set_style_bg_opa(s_toast, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_left(s_toast, 6, 0);
    lv_obj_set_style_pad_right(s_toast, 6, 0);
    lv_obj_set_style_pad_top(s_toast, 3, 0);
    lv_obj_set_style_pad_bottom(s_toast, 3, 0);
    lv_obj_set_style_text_align(s_toast, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(s_toast, LV_ALIGN_BOTTOM_MID, 0, -4);
    lv_obj_add_flag(s_toast, LV_OBJ_FLAG_HIDDEN);

    w10m_settings_build();
    w10m_devportal_build();
    if (s_nav != NULL) {
        s_nav->init();                                   /* the ring and the arrows for the sheets */
    }
    lv_timer_create(keys_tick, 300, NULL);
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

/* Every key passes here before it is delivered (purr_lvgl_set_key_hook). A permission question takes what it needs; with a sheet in front (Settings, the portal, the task manager, an app's window)
 * the d-pad layer walks its controls (arrows, Enter) and Esc and Home are its Back and Home; everything else is the shell's own pages, which LVGL's focus group drives. */
static int key_hook(uint32_t key)
{
    if (w10m_perm_key(key)) {
        return 1;
    }
    if (!s_signed_in || s_locked || !sheet_open()) {
        return 0;
    }
    if (s_nav != NULL && s_nav->key(key)) {
        return 1;
    }
    if (key == LV_KEY_ESC) {
        sheet_back();
        return 1;
    }
    if (key == LV_KEY_HOME) {
        home_held(NULL);
        return 1;
    }
    return 0;
}

/* A sheet that closes gives the keyboard back to nobody (Settings sets the group to NULL on its way out): while none is open the shell's own pages have the keys. */
static void keys_tick(lv_timer_t *t)
{
    (void)t;
    lv_indev_t *kb = purr_lvgl_keypad();
    if (kb != NULL && s_signed_in && !sheet_open()) {
        lv_indev_set_group(kb, s_group);
    }
}

/* W A S D are the d-pad, E is Enter (A) and Q is Esc (B): the same keys a trackball or a gamepad gives, so every screen can be driven from the keyboard and tested in the emulator. A letter is left
 * alone while a text box has the focus (the one the ring is on in a sheet, the focused one on the shell's pages): then it is typed. */
static int typing_now(void)
{
    if (sheet_open()) {
        return s_nav != NULL && s_nav->on_text != NULL && s_nav->on_text();
    }
    lv_indev_t *kb = purr_lvgl_keypad();
    lv_group_t *g = kb != NULL ? lv_indev_get_group(kb) : NULL;
    lv_obj_t *f = g != NULL ? lv_group_get_focused(g) : NULL;
    return f != NULL && lv_obj_check_type(f, &lv_textarea_class);
}

static uint32_t key_map(uint32_t k)
{
    if (k != 'w' && k != 'a' && k != 's' && k != 'd' && k != 'e' && k != 'q') {
        return k;
    }
    if (typing_now()) {
        return k;
    }
    return k == 'w' ? LV_KEY_UP : k == 's' ? LV_KEY_DOWN : k == 'a' ? LV_KEY_LEFT : k == 'd' ? LV_KEY_RIGHT : k == 'e' ? LV_KEY_ENTER : LV_KEY_ESC;
}

static void trackball_hold(void)
{
    home_held(NULL);                                     /* holding the trackball's button is Home */
}

esp_err_t purr_ipod_start(void)
{
    purr_ui_keys_boot();                                  /* Wi-Fi saved as off stays off */
    purr_lvgl_set_key_hook(key_hook);
    purr_lvgl_set_key_map(key_map);
    purr_lvgl_set_trackball_hold(trackball_hold, 600);
    purr_lvgl_set_scroll_handler(purr_catrt_ui_scroll);
    purr_catrt_set_view_listener(on_view_changed);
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
        if (s_nav != NULL) {
            s_nav->layout();
        }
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
    if (s_cur == show_apps || s_cur == show_home) {      /* the list of apps changed: the page that shows it is drawn again */
        s_cur();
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
