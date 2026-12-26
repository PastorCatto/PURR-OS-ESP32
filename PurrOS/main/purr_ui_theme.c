/*
 * purr_ui_theme.c - the theme (purr_ui_theme.h, plan7.md).
 */
#include "purr_brand.h"
#include "purr_ui_theme.h"
#include "purr_ui_fonts.h"

#include "sdkconfig.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "esp_log.h"
#include "esp_timer.h"
#include "themes/lv_theme_private.h"

#include "commands.h"
#include "purr_fs.h"
#include "purr_settings.h"
#include "purr_ui_service.h"
#include "purr_ui_metrics.h"

static const char *TAG = "w10m-theme";

static purr_accent_t s_accents[] = {
    {"Lime", 0xA4C400}, {"Green", 0x60A917}, {"Emerald", 0x00BA00}, {"Teal", 0x00ABA9},
    {"Cyan", 0x1BA1E2}, {"Cobalt", 0x0050EF}, {"Indigo", 0x6A00FF}, {"Violet", 0xAA00FF},
    {"Pink", 0xF472D0}, {"Magenta", 0xD80073}, {"Crimson", 0xA20025}, {"Red", 0xE51400},
    {"Orange", 0xFA6800}, {"Amber", 0xF0A30A}, {"Yellow", 0xE3C800}, {"Brown", 0x825A2C},
    {"Olive", 0x6D8764}, {"Steel", 0x647687}, {"Mauve", 0x76608A}, {"Taupe", 0x87794E},
    {"Custom", 0x0050EF},                                /* the last one is the user's own colour (purr_theme_set_custom); the others are fixed. purrstrap's accent names for a screen (lib/uidesc.py) are the twenty before it */
};
#define N_ACCENTS ((int)(sizeof(s_accents) / sizeof(s_accents[0])))

/* ---------------------------------------------------------------- the settings */

#define ACCENT_AMBER 13                                 /* index in s_accents; the Froyo orange highlight is closest to it */
static int s_android = 1;                               /* the skin: the built-in shell is the Android style one; purr_shell_select() changes it when a loaded shell says otherwise */
#define SKIN_ANDROID (s_android)
static int s_holo;                                      /* the 4.4 (Holo) look over the Android skin (the built-in 4.4-style shell, purr_holo*.c): blue accent, flat controls, no bevels */
static int s_wheel;                                     /* the Click Wheel look (the iPod-style shell), layered on the Type look: the same layout, a white, silver and accent palette (purr_theme_set_wheel_look)  */
static int s_type;                                      /* the Type look (the Playtime shell): paper, ink and the accent, square, outlined. A look over the W10M roles, not a third skin: every layout test in the shared screens keeps seeing W10M */

static int s_accent = ACCENT_AMBER;                     /* Amber in the Android skin, which is the default; Cobalt unless the flavor says otherwise in the Windows skin (purr_theme_set_skin) */
static int s_dark = 1;
static int s_transparency = 0;          /* solid by default: see-through sheets cost a blend per pixel */
static int s_tile_opa = 255;
static void (*s_on_change)(void);

/* ---------------------------------------------------------------- colours */

static lv_color_t c_accent(void) { return lv_color_hex(s_accents[s_accent].color); }
static lv_color_t c_sheet(void)   { if (s_wheel) return lv_color_hex(s_dark ? 0x1A1D22 : 0xE4E7ED); if (s_type) return lv_color_hex(s_dark ? 0x14120F : 0xF4F1EA); if (s_holo) return lv_color_hex(s_dark ? 0x000000 : 0xF3F3F3); return lv_color_hex(SKIN_ANDROID ? (s_dark ? 0x000000 : 0xFFFFFF) : (s_dark ? 0x1A1A1A : 0xF2F2F2)); }
static lv_color_t c_surface(void) { if (s_wheel) return lv_color_hex(s_dark ? 0x2B2F36 : 0xE9EDF3); if (s_type) return lv_color_hex(s_dark ? 0x26231E : 0xE7E2D5); if (s_holo) return lv_color_hex(s_dark ? 0x1A1A1A : 0xFFFFFF); return lv_color_hex(SKIN_ANDROID ? (s_dark ? 0x1E1E1E : 0xE6E6E6) : (s_dark ? 0x2B2B2B : 0xDDDDDD)); }
static lv_color_t c_hi(void)      { if (s_wheel) return lv_color_hex(s_dark ? 0x3C4048 : 0xD9DFE9); if (s_type) return lv_color_hex(s_dark ? 0x3F3B33 : 0xCFC9BA); if (s_holo) return lv_color_hex(s_dark ? 0x333333 : 0xCCCCCC); return lv_color_hex(SKIN_ANDROID ? (s_dark ? 0x3A3A3A : 0xBDBDBD) : (s_dark ? 0x404040 : 0xC4C4C4)); }
static lv_color_t c_text(void)    { if (s_wheel) return lv_color_hex(s_dark ? 0xF2F4F7 : 0x15171C); if (s_type) return lv_color_hex(s_dark ? 0xF4F1EA : 0x14120F); return lv_color_hex(s_dark ? 0xFFFFFF : 0x000000); }
static lv_color_t c_dim(void)     { if (s_wheel) return lv_color_hex(s_dark ? 0xB0B6C0 : 0x5B616C); if (s_type) return lv_color_hex(s_dark ? 0xB5B0A3 : 0x6B675C); if (s_holo) return lv_color_hex(s_dark ? 0xBEBEBE : 0x5A5A5A); return lv_color_hex(SKIN_ANDROID ? (s_dark ? 0xAAAAAA : 0x555555) : (s_dark ? 0xB0B0B0 : 0x606060)); }
static lv_color_t c_row_pr(void)  { if (s_type) return lv_color_hex(s_accents[s_accent].color); return lv_color_hex(s_dark ? 0x333333 : 0xD0D0D0); }

/* Black or white, whichever reads on the accent (Lime and Yellow are light). In the Type look: ink or paper, the one with the higher contrast ratio (the same rule as
 * the shell's tp_on_accent(), which sdk/tests/test_type_shell.py checks for every colour in the picker). */
static float lum2(uint32_t c)
{
    float r = ((c >> 16) & 0xFF) / 255.0f, g = ((c >> 8) & 0xFF) / 255.0f, b = (c & 0xFF) / 255.0f;
    return 0.2126f * r * r + 0.7152f * g * g + 0.0722f * b * b;
}

static float contrast2(float x, float y)
{
    return x > y ? (x + 0.05f) / (y + 0.05f) : (y + 0.05f) / (x + 0.05f);
}

static lv_color_t c_on_accent(void)
{
    if (s_wheel) {
        float a = lum2(s_accents[s_accent].color);
        return contrast2(a, lum2(0x15171C)) >= contrast2(a, lum2(0xFFFFFF)) ? lv_color_hex(0x15171C) : lv_color_white();
    }
    if (s_type) {
        float a = lum2(s_accents[s_accent].color);
        return contrast2(a, lum2(0x14120F)) >= contrast2(a, lum2(0xF4F1EA)) ? lv_color_hex(0x14120F) : lv_color_hex(0xF4F1EA);
    }
    uint32_t c = s_accents[s_accent].color;
    uint32_t lum = (299 * ((c >> 16) & 0xFF) + 587 * ((c >> 8) & 0xFF) + 114 * (c & 0xFF)) / 1000;
    return lum > 150 ? lv_color_black() : lv_color_white();
}

lv_color_t purr_theme_accent_color(void) { return c_accent(); }
int purr_theme_type_look(void) { return s_type; }
int purr_theme_wheel_look(void) { return s_wheel; }

/* The hairline under a list row in the Type look (the other looks draw their rows without one, or through the row role). */
void purr_theme_row_divider(lv_obj_t *obj)
{
    if (s_wheel) {                                      /* the iPod's hairline between rows */
        lv_obj_set_style_border_side(obj, LV_BORDER_SIDE_BOTTOM, 0);
        lv_obj_set_style_border_width(obj, PURR_PX(1), 0);
        lv_obj_set_style_border_color(obj, lv_color_hex(s_dark ? 0x3C4048 : 0xDADDE2), 0);
    } else if (s_type) {
        lv_obj_set_style_border_side(obj, LV_BORDER_SIDE_BOTTOM, 0);
        lv_obj_set_style_border_width(obj, PURR_PX(1), 0);
        lv_obj_set_style_border_color(obj, c_dim(), 0);
        lv_obj_set_style_border_opa(obj, LV_OPA_50, 0);
    }
}

/* Text that warns: amber on a dark sheet, a darker amber on paper (the Type look), where 0xFFB900 would not read. */
lv_color_t purr_theme_warn_color(void) { return lv_color_hex(s_type && !s_dark ? 0x9A5B00 : 0xFFB900); }
lv_color_t purr_theme_text_color(void) { return c_text(); }
lv_color_t purr_theme_dim_color(void) { return c_dim(); }
lv_color_t purr_theme_surface_color(void) { return c_surface(); }

int purr_theme_accent_count(void) { return N_ACCENTS; }
const purr_accent_t *purr_theme_accent_at(int i) { return (i >= 0 && i < N_ACCENTS) ? &s_accents[i] : NULL; }
int purr_theme_accent(void) { return s_accent; }
int purr_theme_dark(void) { return s_dark; }
int purr_theme_transparency(void) { return s_transparency; }
int purr_theme_tile_opacity(void) { return s_tile_opa; }

/* ---------------------------------------------------------------- the styles */

static lv_style_t s_st[PURR_TH_COUNT];
static lv_style_t s_tile_pr, s_accent_pr;
static lv_style_t s_row_div;                    /* Android skin: the divider under a list row */
/* standard widgets */
static lv_style_t s_btn, s_btn_pr;
static lv_style_t s_sw, s_sw_ind, s_sw_knob;
static lv_style_t s_sl, s_sl_ind, s_sl_knob;
static lv_style_t s_dd, s_dd_list, s_dd_sel;
static lv_style_t s_ta, s_ta_focus;
static lv_theme_t s_theme;
static int s_ready;

static void fill_styles_w10m(void)
{
    lv_color_t acc = c_accent();

    lv_style_set_bg_color(&s_st[PURR_TH_SHEET], c_sheet());
    lv_style_set_bg_opa(&s_st[PURR_TH_SHEET], s_transparency ? LV_OPA_90 : LV_OPA_COVER);

    lv_style_set_bg_color(&s_st[PURR_TH_STRIP], lv_color_black());
    lv_style_set_bg_opa(&s_st[PURR_TH_STRIP], s_transparency ? LV_OPA_50 : LV_OPA_COVER);

    lv_style_set_bg_color(&s_st[PURR_TH_TILE], acc);
    lv_style_set_bg_opa(&s_st[PURR_TH_TILE], (lv_opa_t)s_tile_opa);
    lv_style_set_bg_color(&s_tile_pr, lv_color_darken(acc, LV_OPA_20));
    lv_style_set_bg_opa(&s_tile_pr, (lv_opa_t)s_tile_opa);

    lv_style_set_bg_color(&s_st[PURR_TH_ACCENT_BG], acc);
    lv_style_set_bg_opa(&s_st[PURR_TH_ACCENT_BG], LV_OPA_COVER);
    lv_style_set_bg_color(&s_accent_pr, lv_color_darken(acc, LV_OPA_20));

    lv_style_set_text_color(&s_st[PURR_TH_ACCENT_TEXT], acc);

    lv_style_set_border_side(&s_st[PURR_TH_ACCENT_BORDER], LV_BORDER_SIDE_LEFT);
    lv_style_set_border_width(&s_st[PURR_TH_ACCENT_BORDER], 3);
    lv_style_set_border_color(&s_st[PURR_TH_ACCENT_BORDER], acc);

    lv_style_set_text_color(&s_st[PURR_TH_TEXT], c_text());
    lv_style_set_text_color(&s_st[PURR_TH_DIM], c_dim());

    lv_style_set_bg_color(&s_st[PURR_TH_SURFACE], c_surface());
    lv_style_set_bg_opa(&s_st[PURR_TH_SURFACE], LV_OPA_COVER);

    lv_style_set_bg_color(&s_st[PURR_TH_ROW_PRESSED], c_row_pr());
    lv_style_set_bg_opa(&s_st[PURR_TH_ROW_PRESSED], LV_OPA_COVER);

    lv_style_set_image_recolor(&s_st[PURR_TH_ICON], acc);
    lv_style_set_image_recolor_opa(&s_st[PURR_TH_ICON], LV_OPA_COVER);

    /* button: flat, square, accent */
    lv_style_set_bg_color(&s_btn, acc);
    lv_style_set_bg_opa(&s_btn, LV_OPA_COVER);
    lv_style_set_text_color(&s_btn, c_on_accent());
    lv_style_set_radius(&s_btn, 0);
    lv_style_set_shadow_width(&s_btn, 0);
    lv_style_set_outline_width(&s_btn, 0);
    lv_style_set_border_width(&s_btn, 0);
    lv_style_set_bg_color(&s_btn_pr, lv_color_darken(acc, LV_OPA_20));

    /* switch: a square track, filled with the accent when on */
    lv_style_set_bg_color(&s_sw, c_hi());
    lv_style_set_bg_opa(&s_sw, LV_OPA_COVER);
    lv_style_set_radius(&s_sw, 0);
    lv_style_set_border_width(&s_sw, 0);
    lv_style_set_bg_color(&s_sw_ind, acc);
    lv_style_set_bg_opa(&s_sw_ind, LV_OPA_COVER);
    lv_style_set_radius(&s_sw_ind, 0);
    lv_style_set_bg_color(&s_sw_knob, c_text());
    lv_style_set_bg_opa(&s_sw_knob, LV_OPA_COVER);
    lv_style_set_radius(&s_sw_knob, 0);

    /* slider */
    lv_style_set_bg_color(&s_sl, c_hi());
    lv_style_set_bg_opa(&s_sl, LV_OPA_COVER);
    lv_style_set_radius(&s_sl, 0);
    lv_style_set_bg_color(&s_sl_ind, acc);
    lv_style_set_bg_opa(&s_sl_ind, LV_OPA_COVER);
    lv_style_set_radius(&s_sl_ind, 0);
    lv_style_set_bg_color(&s_sl_knob, acc);
    lv_style_set_bg_opa(&s_sl_knob, LV_OPA_COVER);
    lv_style_set_radius(&s_sl_knob, 0);

    /* dropdown and its list */
    lv_style_set_bg_color(&s_dd, c_surface());
    lv_style_set_bg_opa(&s_dd, LV_OPA_COVER);
    lv_style_set_text_color(&s_dd, c_text());
    lv_style_set_radius(&s_dd, 0);
    lv_style_set_border_width(&s_dd, 2);
    lv_style_set_border_color(&s_dd, c_dim());
    lv_style_set_bg_color(&s_dd_list, c_surface());
    lv_style_set_bg_opa(&s_dd_list, LV_OPA_COVER);
    lv_style_set_text_color(&s_dd_list, c_text());
    lv_style_set_radius(&s_dd_list, 0);
    lv_style_set_border_width(&s_dd_list, 2);
    lv_style_set_border_color(&s_dd_list, c_dim());
    lv_style_set_bg_color(&s_dd_sel, acc);
    lv_style_set_bg_opa(&s_dd_sel, LV_OPA_COVER);
    lv_style_set_text_color(&s_dd_sel, c_on_accent());

    /* text area */
    lv_style_set_bg_color(&s_ta, c_surface());
    lv_style_set_bg_opa(&s_ta, LV_OPA_COVER);
    lv_style_set_text_color(&s_ta, c_text());
    lv_style_set_radius(&s_ta, 0);
    lv_style_set_border_width(&s_ta, 2);
    lv_style_set_border_color(&s_ta, c_dim());
    lv_style_set_border_color(&s_ta_focus, acc);
}

/* The Android 2.2 look: grey bevelled buttons with 5 px corners, black list rows with a grey divider, orange (the accent)
 * when pressed or selected, a gradient title bar and status strip. Gradients are two-stop and only on small objects; there
 * are no shadows and no translucency by default (UI/SHELL-OPTIMIZATION.md). Same roles as the W10M skin. */
static void fill_styles_android(void)
{
    lv_color_t acc = c_accent();
    lv_color_t acc_hi = lv_color_lighten(acc, LV_OPA_30);
    lv_color_t acc_lo = lv_color_darken(acc, LV_OPA_30);
    lv_color_t grey_hi = lv_color_hex(0xECECEC), grey_lo = lv_color_hex(0xB2B2B2), edge = lv_color_hex(0x555555);

    lv_style_set_bg_color(&s_st[PURR_TH_SHEET], c_sheet());
    lv_style_set_bg_opa(&s_st[PURR_TH_SHEET], s_transparency ? LV_OPA_90 : LV_OPA_COVER);

    lv_style_set_bg_color(&s_st[PURR_TH_STRIP], lv_color_hex(0x2E2E2E));
    lv_style_set_bg_grad_color(&s_st[PURR_TH_STRIP], lv_color_hex(0x0C0C0C));
    lv_style_set_bg_grad_dir(&s_st[PURR_TH_STRIP], LV_GRAD_DIR_VER);
    lv_style_set_bg_opa(&s_st[PURR_TH_STRIP], s_transparency ? LV_OPA_80 : LV_OPA_COVER);

    lv_style_set_bg_color(&s_st[PURR_TH_TILE], acc);                        /* the Android shell has no tiles; kept so the role is defined */
    lv_style_set_bg_opa(&s_st[PURR_TH_TILE], (lv_opa_t)s_tile_opa);
    lv_style_set_bg_color(&s_tile_pr, acc_lo);
    lv_style_set_bg_opa(&s_tile_pr, (lv_opa_t)s_tile_opa);

    lv_style_set_bg_color(&s_st[PURR_TH_ACCENT_BG], acc_hi);
    lv_style_set_bg_grad_color(&s_st[PURR_TH_ACCENT_BG], acc);
    lv_style_set_bg_grad_dir(&s_st[PURR_TH_ACCENT_BG], LV_GRAD_DIR_VER);
    lv_style_set_bg_opa(&s_st[PURR_TH_ACCENT_BG], LV_OPA_COVER);
    lv_style_set_bg_color(&s_accent_pr, acc_lo);
    lv_style_set_bg_grad_color(&s_accent_pr, acc_lo);

    lv_style_set_text_color(&s_st[PURR_TH_ACCENT_TEXT], acc);

    lv_style_set_border_side(&s_st[PURR_TH_ACCENT_BORDER], LV_BORDER_SIDE_FULL);
    lv_style_set_border_width(&s_st[PURR_TH_ACCENT_BORDER], 1);
    lv_style_set_border_color(&s_st[PURR_TH_ACCENT_BORDER], acc);

    lv_style_set_text_color(&s_st[PURR_TH_TEXT], c_text());
    lv_style_set_text_color(&s_st[PURR_TH_DIM], c_dim());

    lv_style_set_bg_color(&s_st[PURR_TH_SURFACE], c_surface());
    lv_style_set_bg_opa(&s_st[PURR_TH_SURFACE], LV_OPA_COVER);
    lv_style_set_border_width(&s_st[PURR_TH_SURFACE], 1);
    lv_style_set_border_color(&s_st[PURR_TH_SURFACE], c_hi());
    lv_style_set_radius(&s_st[PURR_TH_SURFACE], 4);

    lv_style_set_bg_color(&s_st[PURR_TH_ROW_PRESSED], acc_lo);              /* orange under the finger (pressed state only) */
    lv_style_set_bg_opa(&s_st[PURR_TH_ROW_PRESSED], LV_OPA_COVER);

    lv_style_set_border_side(&s_row_div, LV_BORDER_SIDE_BOTTOM);            /* the divider between list rows */
    lv_style_set_border_width(&s_row_div, 1);
    lv_style_set_border_color(&s_row_div, c_hi());

    lv_style_set_image_recolor(&s_st[PURR_TH_ICON], c_text());
    lv_style_set_image_recolor_opa(&s_st[PURR_TH_ICON], LV_OPA_COVER);

    lv_style_set_bg_color(&s_st[PURR_TH_TITLE_BAR], lv_color_hex(0x5B5B5B));
    lv_style_set_bg_grad_color(&s_st[PURR_TH_TITLE_BAR], lv_color_hex(0x2A2A2A));
    lv_style_set_bg_grad_dir(&s_st[PURR_TH_TITLE_BAR], LV_GRAD_DIR_VER);
    lv_style_set_bg_opa(&s_st[PURR_TH_TITLE_BAR], LV_OPA_COVER);
    lv_style_set_border_side(&s_st[PURR_TH_TITLE_BAR], LV_BORDER_SIDE_BOTTOM);
    lv_style_set_border_width(&s_st[PURR_TH_TITLE_BAR], 1);
    lv_style_set_border_color(&s_st[PURR_TH_TITLE_BAR], lv_color_black());

    /* button: light grey bevel, dark text, orange when pressed */
    lv_style_set_bg_color(&s_btn, grey_hi);
    lv_style_set_bg_grad_color(&s_btn, grey_lo);
    lv_style_set_bg_grad_dir(&s_btn, LV_GRAD_DIR_VER);
    lv_style_set_bg_opa(&s_btn, LV_OPA_COVER);
    lv_style_set_text_color(&s_btn, lv_color_black());
    lv_style_set_radius(&s_btn, 5);
    lv_style_set_shadow_width(&s_btn, 0);
    lv_style_set_outline_width(&s_btn, 0);
    lv_style_set_border_width(&s_btn, 1);
    lv_style_set_border_color(&s_btn, edge);
    lv_style_set_bg_color(&s_btn_pr, acc_hi);
    lv_style_set_bg_grad_color(&s_btn_pr, acc);
    lv_style_set_border_color(&s_btn_pr, acc_lo);

    /* switch: a small rounded track, the accent when on, a grey knob */
    lv_style_set_bg_color(&s_sw, c_hi());
    lv_style_set_bg_opa(&s_sw, LV_OPA_COVER);
    lv_style_set_radius(&s_sw, 4);
    lv_style_set_border_width(&s_sw, 1);
    lv_style_set_border_color(&s_sw, edge);
    lv_style_set_bg_color(&s_sw_ind, acc);
    lv_style_set_bg_opa(&s_sw_ind, LV_OPA_COVER);
    lv_style_set_radius(&s_sw_ind, 4);
    lv_style_set_bg_color(&s_sw_knob, grey_hi);
    lv_style_set_bg_grad_color(&s_sw_knob, grey_lo);
    lv_style_set_bg_grad_dir(&s_sw_knob, LV_GRAD_DIR_VER);
    lv_style_set_bg_opa(&s_sw_knob, LV_OPA_COVER);
    lv_style_set_radius(&s_sw_knob, 3);

    /* slider: a dark groove, the accent filled, a grey handle */
    lv_style_set_bg_color(&s_sl, c_hi());
    lv_style_set_bg_opa(&s_sl, LV_OPA_COVER);
    lv_style_set_radius(&s_sl, 3);
    lv_style_set_bg_color(&s_sl_ind, acc);
    lv_style_set_bg_opa(&s_sl_ind, LV_OPA_COVER);
    lv_style_set_radius(&s_sl_ind, 3);
    lv_style_set_bg_color(&s_sl_knob, grey_hi);
    lv_style_set_bg_grad_color(&s_sl_knob, grey_lo);
    lv_style_set_bg_grad_dir(&s_sl_knob, LV_GRAD_DIR_VER);
    lv_style_set_bg_opa(&s_sl_knob, LV_OPA_COVER);
    lv_style_set_radius(&s_sl_knob, 5);
    lv_style_set_border_width(&s_sl_knob, 1);
    lv_style_set_border_color(&s_sl_knob, edge);

    /* dropdown (the Froyo spinner): the button look; its list is black with the orange selection */
    lv_style_set_bg_color(&s_dd, grey_hi);
    lv_style_set_bg_grad_color(&s_dd, grey_lo);
    lv_style_set_bg_grad_dir(&s_dd, LV_GRAD_DIR_VER);
    lv_style_set_bg_opa(&s_dd, LV_OPA_COVER);
    lv_style_set_text_color(&s_dd, lv_color_black());
    lv_style_set_radius(&s_dd, 5);
    lv_style_set_border_width(&s_dd, 1);
    lv_style_set_border_color(&s_dd, edge);
    lv_style_set_bg_color(&s_dd_list, c_surface());
    lv_style_set_bg_opa(&s_dd_list, LV_OPA_COVER);
    lv_style_set_text_color(&s_dd_list, c_text());
    lv_style_set_radius(&s_dd_list, 4);
    lv_style_set_border_width(&s_dd_list, 1);
    lv_style_set_border_color(&s_dd_list, c_hi());
    lv_style_set_bg_color(&s_dd_sel, acc);
    lv_style_set_bg_opa(&s_dd_sel, LV_OPA_COVER);
    lv_style_set_text_color(&s_dd_sel, c_on_accent());

    /* text area (the Froyo text field): a white box with dark text, an accent border when it has the keyboard */
    lv_style_set_bg_color(&s_ta, lv_color_white());
    lv_style_set_bg_opa(&s_ta, LV_OPA_COVER);
    lv_style_set_text_color(&s_ta, lv_color_black());
    lv_style_set_radius(&s_ta, 3);
    lv_style_set_border_width(&s_ta, 2);
    lv_style_set_border_color(&s_ta, lv_color_hex(0x808080));
    lv_style_set_border_color(&s_ta_focus, acc);
}

/* The 4.4 (Holo) look: the Android roles with the flat Holo painting (UI/holo-444-spec.md): the action bar is black with a 2 dp blue rule, buttons are flat
 * dark (#404040-ish) squares with a 2 dp radius, a pressed or selected row is the Holo blue at low alpha, the switch is a blue track, a slider a thin blue line
 * with a round handle. Numbers are in pixels at 0.75 px per dp (the T-Deck Plus at 1x); the shell scales nothing here, the roles are small enough for every scale. */
static void fill_styles_holo(void)
{
    fill_styles_android();
    lv_color_t acc = c_accent();
    lv_color_t btn = lv_color_hex(s_dark ? 0x404040 : 0xDADADA);
    lv_color_t edge = lv_color_hex(s_dark ? 0x4D4D4D : 0xB0B0B0);

    lv_style_set_bg_color(&s_st[PURR_TH_STRIP], lv_color_black());
    lv_style_set_bg_grad_dir(&s_st[PURR_TH_STRIP], LV_GRAD_DIR_NONE);

    lv_style_set_bg_color(&s_st[PURR_TH_TITLE_BAR], lv_color_hex(s_dark ? 0x101010 : 0xF3F3F3));
    lv_style_set_bg_grad_dir(&s_st[PURR_TH_TITLE_BAR], LV_GRAD_DIR_NONE);
    lv_style_set_border_width(&s_st[PURR_TH_TITLE_BAR], 2);
    lv_style_set_border_color(&s_st[PURR_TH_TITLE_BAR], acc);

    lv_style_set_bg_color(&s_st[PURR_TH_ROW_PRESSED], lv_color_mix(acc, lv_color_black(), 90));
    lv_style_set_radius(&s_st[PURR_TH_SURFACE], 2);

    lv_style_set_bg_grad_dir(&s_btn, LV_GRAD_DIR_NONE);
    lv_style_set_bg_color(&s_btn, btn);
    lv_style_set_text_color(&s_btn, c_text());
    lv_style_set_radius(&s_btn, 2);
    lv_style_set_border_width(&s_btn, 1);
    lv_style_set_border_color(&s_btn, edge);
    lv_style_set_bg_grad_dir(&s_btn_pr, LV_GRAD_DIR_NONE);
    lv_style_set_bg_color(&s_btn_pr, acc);
    lv_style_set_border_color(&s_btn_pr, acc);

    lv_style_set_bg_color(&s_sw, lv_color_hex(s_dark ? 0x4D4D4D : 0xB8B8B8));
    lv_style_set_radius(&s_sw, 2);
    lv_style_set_border_width(&s_sw, 0);
    lv_style_set_radius(&s_sw_ind, 2);
    lv_style_set_bg_grad_dir(&s_sw_knob, LV_GRAD_DIR_NONE);
    lv_style_set_bg_color(&s_sw_knob, lv_color_hex(s_dark ? 0xCCCCCC : 0xFFFFFF));
    lv_style_set_radius(&s_sw_knob, 2);

    lv_style_set_bg_grad_dir(&s_sl_knob, LV_GRAD_DIR_NONE);
    lv_style_set_bg_color(&s_sl_knob, acc);
    lv_style_set_radius(&s_sl_knob, LV_RADIUS_CIRCLE);
    lv_style_set_border_width(&s_sl_knob, 0);
    lv_style_set_radius(&s_sl, 1);
    lv_style_set_radius(&s_sl_ind, 1);

    lv_style_set_bg_grad_dir(&s_dd, LV_GRAD_DIR_NONE);
    lv_style_set_bg_color(&s_dd, btn);
    lv_style_set_text_color(&s_dd, c_text());
    lv_style_set_radius(&s_dd, 2);
    lv_style_set_border_color(&s_dd, edge);
    lv_style_set_bg_color(&s_ta, lv_color_hex(s_dark ? 0x1A1A1A : 0xFFFFFF));
    lv_style_set_text_color(&s_ta, c_text());
    lv_style_set_radius(&s_ta, 0);
    lv_style_set_border_width(&s_ta, 1);
    lv_style_set_border_color(&s_ta, edge);
}

/* The Type look: the flat, square W10M roles in paper, ink and the accent (the colour functions above), with the outlines the Type shell draws everywhere: an ink
 * border on every control, the accent when pressed, an ink title bar with an accent rule. The highlight a d-pad moves is the shell's own ring (purr_tp_nav.c), so
 * no widget needs a focus style here. */
static void fill_styles_type(void)
{
    fill_styles_w10m();
    lv_color_t ink = s_wheel ? lv_color_hex(s_dark ? 0xF2F4F7 : 0x15171C) : lv_color_hex(s_dark ? 0xF4F1EA : 0x14120F);
    lv_color_t acc = c_accent();

    lv_style_set_bg_color(&s_st[PURR_TH_STRIP], s_wheel ? lv_color_hex(0xC8CCD3) : lv_color_hex(0x14120F));

    lv_style_set_bg_color(&s_st[PURR_TH_TITLE_BAR], s_wheel ? lv_color_hex(0xF7F8FA) : lv_color_hex(0x14120F));
    lv_style_set_bg_opa(&s_st[PURR_TH_TITLE_BAR], LV_OPA_COVER);
    if (s_wheel) {                                      /* the Click Wheel's silver bar: a light top fading to a darker bottom, a grey edge */
        lv_style_set_bg_grad_color(&s_st[PURR_TH_TITLE_BAR], lv_color_hex(0xC8CCD3));
        lv_style_set_bg_grad_dir(&s_st[PURR_TH_TITLE_BAR], LV_GRAD_DIR_VER);
    }
    lv_style_set_border_side(&s_st[PURR_TH_TITLE_BAR], LV_BORDER_SIDE_BOTTOM);
    lv_style_set_border_width(&s_st[PURR_TH_TITLE_BAR], 2);
    lv_style_set_border_color(&s_st[PURR_TH_TITLE_BAR], s_wheel ? lv_color_hex(0x8A909B) : acc);

    lv_style_set_border_side(&s_st[PURR_TH_SURFACE], LV_BORDER_SIDE_FULL);
    lv_style_set_border_width(&s_st[PURR_TH_SURFACE], 1);
    lv_style_set_border_color(&s_st[PURR_TH_SURFACE], ink);

    lv_style_set_border_width(&s_btn, 2);
    lv_style_set_border_color(&s_btn, s_wheel ? lv_color_hex(0x15171C) : lv_color_hex(0x14120F));

    lv_style_set_border_width(&s_sw, 2);
    lv_style_set_border_color(&s_sw, ink);
    lv_style_set_border_width(&s_sl_knob, 2);
    lv_style_set_border_color(&s_sl_knob, ink);

    lv_style_set_border_color(&s_dd, ink);
    lv_style_set_border_color(&s_dd_list, ink);
    lv_style_set_border_color(&s_ta, ink);
    lv_style_set_bg_color(&s_ta, s_dark ? c_surface() : (s_wheel ? lv_color_white() : lv_color_hex(0xFBF9F4)));
}

/* The iPod look: the Type layout's roles repainted in white, silver and the accent (the colour functions above), then the iPod's own touches: rounded, glossy, one hairline,
 * no heavy outlines. A look is a table entry (s_looks below); this is the one the iPod Video shell and the Click Wheel shell run. */
static void fill_styles_ipod(void)
{
    fill_styles_type();
    lv_color_t acc = c_accent();
    {
        lv_color_t hi = lv_color_lighten(acc, 70), lo = lv_color_darken(acc, 25);
        lv_style_set_radius(&s_btn, 6);
        lv_style_set_border_width(&s_btn, 1);
        lv_style_set_border_color(&s_btn, lv_color_darken(acc, 60));
        lv_style_set_bg_color(&s_btn, hi);
        lv_style_set_bg_grad_color(&s_btn, lo);
        lv_style_set_bg_grad_dir(&s_btn, LV_GRAD_DIR_VER);
        lv_style_set_bg_main_stop(&s_btn, 118);
        lv_style_set_bg_grad_stop(&s_btn, 138);
        lv_style_set_text_color(&s_btn, lv_color_white());
        lv_style_set_bg_color(&s_btn_pr, lv_color_darken(acc, 40));
        lv_style_set_bg_grad_color(&s_btn_pr, lv_color_darken(acc, 60));

        lv_style_set_radius(&s_sw, LV_RADIUS_CIRCLE);
        lv_style_set_border_width(&s_sw, 1);
        lv_style_set_border_color(&s_sw, lv_color_hex(0x9AA0AA));
        lv_style_set_radius(&s_sw_ind, LV_RADIUS_CIRCLE);
        lv_style_set_radius(&s_sw_knob, LV_RADIUS_CIRCLE);
        lv_style_set_bg_color(&s_sw_knob, lv_color_white());
        lv_style_set_border_width(&s_sw_knob, 1);
        lv_style_set_border_color(&s_sw_knob, lv_color_hex(0x9AA0AA));
        lv_style_set_radius(&s_sl, LV_RADIUS_CIRCLE);
        lv_style_set_radius(&s_sl_ind, LV_RADIUS_CIRCLE);
        lv_style_set_radius(&s_sl_knob, LV_RADIUS_CIRCLE);
        lv_style_set_bg_color(&s_sl_knob, lv_color_white());
        lv_style_set_border_width(&s_sl_knob, 1);
        lv_style_set_border_color(&s_sl_knob, lv_color_hex(0x9AA0AA));

        lv_style_set_radius(&s_dd, 5);
        lv_style_set_border_width(&s_dd, 1);
        lv_style_set_border_color(&s_dd, lv_color_hex(0x9AA0AA));
        lv_style_set_radius(&s_dd_list, 5);
        lv_style_set_border_width(&s_dd_list, 1);
        lv_style_set_border_color(&s_dd_list, lv_color_hex(0x9AA0AA));
        lv_style_set_radius(&s_ta, 5);
        lv_style_set_border_width(&s_ta, 1);
        lv_style_set_border_color(&s_ta, lv_color_hex(0x9AA0AA));

        lv_style_set_bg_color(&s_st[PURR_TH_ROW_PRESSED], lv_color_mix(lv_color_white(), acc, 190));   /* a row under the finger: a light tint of the accent, the text stays dark */
        lv_style_set_border_width(&s_st[PURR_TH_SURFACE], 1);
        lv_style_set_border_color(&s_st[PURR_TH_SURFACE], lv_color_hex(0xC9CED7));
    }
}

typedef struct {
    const char *id;
    const char *name;
    void (*fill)(void);
} look_t;

static const look_t s_looks[PURR_LOOK_COUNT] = {
    {"w10m", "Windows 10 Mobile", fill_styles_w10m},
    {"android", "Android 2.2", fill_styles_android},
    {"type", "Type", fill_styles_type},
    {"ipod", "iPod", fill_styles_ipod},
    {"holo", "Holo (4.4)", fill_styles_holo},
};

purr_look_t purr_theme_look(void) { return SKIN_ANDROID ? (s_holo ? PURR_LOOK_HOLO : PURR_LOOK_ANDROID) : (s_wheel ? PURR_LOOK_IPOD : (s_type ? PURR_LOOK_TYPE : PURR_LOOK_W10M)); }
const char *purr_theme_look_name(purr_look_t look) { return look >= 0 && look < PURR_LOOK_COUNT ? s_looks[look].name : ""; }

static void fill_styles(void)
{
    s_looks[purr_theme_look()].fill();
}

static int s_look_user;                                 /* 0: the shell's own look; else the user's choice + 1 */
static purr_look_t s_shell_look = PURR_LOOK_W10M;       /* what the shell asked for (set_wheel_look, set_type_look) */

static void look_flags(purr_look_t look)                /* the flags every painter reads; Android is the skin and never changes here */
{
    s_wheel = look == PURR_LOOK_IPOD;
    s_type = look == PURR_LOOK_IPOD || look == PURR_LOOK_TYPE;
    if (look == PURR_LOOK_IPOD || look == PURR_LOOK_TYPE) {
        s_dark = 0;
    }
}

void purr_theme_set_wheel_look(int on)
{
    s_wheel = on != 0;
    s_shell_look = s_wheel ? PURR_LOOK_IPOD : s_shell_look;
    if (s_wheel) {
        s_type = 1;                                     /* the Type layout (rows, rules, outlines) in the Click Wheel's palette */
        s_dark = 0;
    }
}

void purr_theme_set_type_look(int on)
{
    s_type = on != 0;
    s_wheel = 0;
    s_shell_look = s_type ? PURR_LOOK_TYPE : s_shell_look;
    if (s_type) {
        s_dark = 0;                                     /* paper by default; a saved choice (load_file in purr_theme_init) overrides it */
    }
}

static int s_status_h;                                  /* 0: the skin's own (18, 19 in Android); a shell with a taller strip sets it */
int purr_theme_status_h(void) { return s_status_h > 0 ? s_status_h : (s_android ? 19 : 18); }
void purr_theme_set_status_h(int px) { s_status_h = px; }

static int s_nav_h = -1, s_nav_w;                       /* the key bar: -1 = the skin's own (28 in the Android skin, 0 otherwise); the 4.4-style shell sets the bar's height at the bottom or its width at the side */
int purr_theme_nav_h(void) { return s_nav_h >= 0 ? s_nav_h : (s_android ? 28 : 0); }
int purr_theme_nav_w(void) { return s_nav_w; }
void purr_theme_set_nav(int bottom_h, int side_w) { s_nav_h = bottom_h; s_nav_w = side_w; }

purr_skin_t purr_theme_skin(void) { return SKIN_ANDROID ? PURR_SKIN_ANDROID : PURR_SKIN_W10M; }

void purr_theme_set_skin(purr_skin_t skin)
{
    s_android = skin == PURR_SKIN_ANDROID;
    s_holo = 0;
    s_nav_h = -1;
    s_nav_w = 0;
    s_accent = s_android ? ACCENT_AMBER : PURR_BRAND_ACCENT_INDEX;             /* the default accent of the skin; a saved choice (load_file in purr_theme_init) overrides it */
}

void purr_theme_title_bar(lv_obj_t *head, lv_obj_t *arrow, lv_obj_t *title)
{
    purr_theme_apply(head, PURR_TH_TITLE_BAR);
    if (s_wheel) {
        lv_obj_set_style_text_color(title, lv_color_hex(0x15171C), 0);      /* the bar is silver: dark text, no spacing */
        lv_obj_set_style_text_color(arrow, lv_color_hex(0x15171C), 0);
    } else if (s_type) {
        lv_obj_set_style_text_letter_space(title, PURR_PX(2), 0);                    /* the titles are set in capitals, spaced */
        lv_obj_set_style_text_color(title, lv_color_hex(0xF4F1EA), 0);      /* the bar is ink in both bases */
        lv_obj_set_style_text_color(arrow, lv_color_hex(0xF4F1EA), 0);
    }
    if (SKIN_ANDROID) {
        lv_obj_add_flag(arrow, LV_OBJ_FLAG_HIDDEN);     /* Back is a key; tapping the bar still goes back */
        lv_obj_align(title, LV_ALIGN_LEFT_MID, PURR_PX(8), 0);
        lv_obj_set_style_text_color(title, s_holo ? c_text() : lv_color_white(), 0);    /* the bar is dark grey in both the dark and the light base (Holo: black or light, with the text to match) */
    }
}

int purr_theme_holo(void) { return s_holo; }
void purr_theme_set_holo_look(int on)
{
    s_holo = on != 0;
    if (s_holo) {
        s_accents[N_ACCENTS - 1].color = 0x33B5E5;       /* the Holo blue, as the default accent (the user's own colour or a saved choice still wins: load_file in purr_theme_init) */
        s_accent = N_ACCENTS - 1;
    }
}

lv_color_t purr_theme_button_text_color(void) { return SKIN_ANDROID ? (s_holo ? c_text() : lv_color_black()) : (s_type ? c_on_accent() : lv_color_white()); }

void purr_theme_apply(lv_obj_t *obj, purr_th_style_t which)
{
    switch (which) {
    case PURR_TH_BUTTON:
        if (SKIN_ANDROID) {
            lv_obj_add_style(obj, &s_btn, 0);
            lv_obj_add_style(obj, &s_btn_pr, LV_STATE_PRESSED);
        } else {
            purr_theme_apply(obj, PURR_TH_ACCENT_BG);
        }
        return;
    case PURR_TH_LIST_ROW:
        if (SKIN_ANDROID) {
            purr_theme_apply(obj, PURR_TH_ROW_PRESSED);     /* the pressed fill and the divider */
        } else {
            purr_theme_apply(obj, PURR_TH_SURFACE);
            if (!s_type) {                                  /* the Type look outlines the row instead of an edge in the accent */
                purr_theme_apply(obj, PURR_TH_ACCENT_BORDER);
            }
            purr_theme_apply(obj, PURR_TH_ROW_PRESSED);
        }
        return;
    default:
        break;
    }
    lv_obj_add_style(obj, &s_st[which], 0);
    if (which == PURR_TH_TILE) {
        lv_obj_add_style(obj, &s_tile_pr, LV_STATE_PRESSED);
    } else if (which == PURR_TH_ACCENT_BG) {
        lv_obj_add_style(obj, &s_accent_pr, LV_STATE_PRESSED);
    } else if (which == PURR_TH_ROW_PRESSED) {
        /* the style is for the pressed state only */
        lv_obj_remove_style(obj, &s_st[which], 0);
        lv_obj_add_style(obj, &s_st[which], LV_STATE_PRESSED);
        if (SKIN_ANDROID) {
            lv_obj_add_style(obj, &s_row_div, 0);
        }
    }
}

/* The layer under every widget, the shell's and apps': standard widgets come out W10M. */
static void theme_apply_cb(lv_theme_t *th, lv_obj_t *obj)
{
    (void)th;
    if (lv_obj_check_type(obj, &lv_button_class)) {
        lv_obj_add_style(obj, &s_btn, 0);
        lv_obj_add_style(obj, &s_btn_pr, LV_STATE_PRESSED);
    } else if (lv_obj_check_type(obj, &lv_switch_class)) {
        lv_obj_add_style(obj, &s_sw, 0);
        lv_obj_add_style(obj, &s_sw_ind, LV_PART_INDICATOR | LV_STATE_CHECKED);
        lv_obj_add_style(obj, &s_sw_knob, LV_PART_KNOB);
    } else if (lv_obj_check_type(obj, &lv_slider_class)) {
        lv_obj_add_style(obj, &s_sl, 0);
        lv_obj_add_style(obj, &s_sl_ind, LV_PART_INDICATOR);
        lv_obj_add_style(obj, &s_sl_knob, LV_PART_KNOB);
    } else if (lv_obj_check_type(obj, &lv_dropdown_class)) {
        lv_obj_add_style(obj, &s_dd, 0);
    } else if (lv_obj_check_type(obj, &lv_dropdownlist_class)) {
        lv_obj_add_style(obj, &s_dd_list, 0);
        lv_obj_add_style(obj, &s_dd_sel, LV_PART_SELECTED | LV_STATE_CHECKED);
    } else if (lv_obj_check_type(obj, &lv_textarea_class)) {
        lv_obj_add_style(obj, &s_ta, 0);
        lv_obj_add_style(obj, &s_ta_focus, LV_STATE_FOCUSED);
    }
}


/* ---------------------------------------------------------------- messaging link colours */

static struct {
    const char *name;
    uint32_t rgb;
} s_link[5] = {{"Meshtastic", 0x3FB232}, {"Reticulum", 0x8A4FD0}, {"Wi-Fi and local", 0x2B86E0}, {"Other links", 0xE8921F}, {"MeshCore", 0x2B86E0}};
#define LINKS 5   /* new ones go at the end: a saved theme names them by number */

int purr_theme_link_count(void) { return LINKS; }
const char *purr_theme_link_name(int i) { return i >= 0 && i < LINKS ? s_link[i].name : ""; }
uint32_t purr_theme_link_rgb(int i) { return i >= 0 && i < LINKS ? s_link[i].rgb : 0x808080; }

/* The deeper shade of a network's colour, for the body of a sent bubble under white text. The three standard colours have their approved shades; any other is darkened. */
static uint32_t link_shade(uint32_t rgb)
{
    if (rgb == 0x3FB232) return 0x2F8A27;
    if (rgb == 0x2B86E0) return 0x1F6FBA;
    if (rgb == 0x8A4FD0) return 0x6E3DAE;
    uint32_t r = (rgb >> 16 & 255) * 78 / 100, g = (rgb >> 8 & 255) * 78 / 100, b = (rgb & 255) * 78 / 100;
    return r << 16 | g << 8 | b;
}

static int link_index(const char *service)
{
    char low[24];
    size_t n = 0;
    for (; service != NULL && service[n] != '\0' && n + 1 < sizeof(low); n++) {
        low[n] = (char)((service[n] >= 'A' && service[n] <= 'Z') ? service[n] + 32 : service[n]);
    }
    low[n] = '\0';
    if (strstr(low, "meshcore") != NULL) return 4;
    if (strstr(low, "mesh") != NULL) return 0;
    if (strstr(low, "ret") != NULL) return 1;
    if (strstr(low, "wifi") != NULL || strstr(low, "lan") != NULL || strstr(low, "tcp") != NULL || strstr(low, "local") != NULL || strstr(low, "ip") != NULL) return 2;
    return 3;
}

uint32_t purr_theme_link_color(const char *service) { return s_link[link_index(service)].rgb; }

/* ---------------------------------------------------------------- saving */

#define SYS_FILE "/etc/theme.conf"

typedef struct {
    char *buf;
    uint32_t cap, len;
} rd_t;

static int rd_cb(void *ctx, const void *data, uint32_t len)
{
    rd_t *r = ctx;
    if (r->len + len > r->cap) {
        len = r->cap - r->len;
    }
    memcpy(r->buf + r->len, data, len);
    r->len += len;
    return 0;
}

static void parse(char *text)
{
    for (char *line = strtok(text, "\r\n"); line != NULL; line = strtok(NULL, "\r\n")) {
        char *eq = strchr(line, '=');
        if (eq == NULL) {
            continue;
        }
        *eq = '\0';
        const char *k = line, *v = eq + 1;
        if (strcmp(k, "custom") == 0) {
            s_accents[N_ACCENTS - 1].color = (uint32_t)strtoul(v, NULL, 16) & 0xFFFFFF;
        } else if (strcmp(k, "accent") == 0) {
            for (int i = 0; i < N_ACCENTS; i++) {
                if (strcasecmp(v, s_accents[i].name) == 0) {
                    s_accent = i;
                }
            }
        } else if (strcmp(k, "look") == 0) {
            for (int i = 0; i < PURR_LOOK_COUNT; i++) {
                if (i != PURR_LOOK_ANDROID && i != PURR_LOOK_HOLO && strcmp(v, s_looks[i].id) == 0 && !SKIN_ANDROID) {
                    s_look_user = i + 1;
                    look_flags((purr_look_t)i);
                }
            }
        } else if (strncmp(k, "link", 4) == 0 && k[4] >= '0' && k[4] < '0' + LINKS && k[5] == '\0') {
            s_link[k[4] - '0'].rgb = (uint32_t)strtoul(v, NULL, 16) & 0xFFFFFF;
        } else if (strcmp(k, "base") == 0) {
            s_dark = strcmp(v, "light") != 0;
        } else if (strcmp(k, "transparency") == 0) {
            s_transparency = atoi(v) != 0;
        } else if (strcmp(k, "tile_opacity") == 0) {
            int n = atoi(v);
            s_tile_opa = n < 0 ? 0 : (n > 255 ? 255 : n);
        }
    }
}

static void load_file(const char *path)
{
    purr_fs_t *fs = purr_login_fs();
    if (fs == NULL || !purr_fs_mounted(fs)) {
        return;
    }
    char buf[320];
    rd_t r = {buf, sizeof(buf) - 1, 0};
    if (purr_fs_read(fs, path, rd_cb, &r) < 0) {
        return;                         /* no file: the defaults stand */
    }
    buf[r.len] = '\0';
    parse(buf);
}

static char s_user[32];

static void write_file(const char *path, const char *text)
{
    purr_fs_t *fs = purr_login_fs();
    if (fs == NULL || !purr_fs_mounted(fs)) {
        return;
    }
    for (size_t i = 1; path[i] != '\0'; i++) {
        if (path[i] == '/') {
            char dir[96];
            if (i >= sizeof(dir)) {
                return;
            }
            memcpy(dir, path, i);
            dir[i] = '\0';
            purr_fs_mkdir(fs, dir);     /* an existing directory is just an ignored error */
        }
    }
    if (purr_fs_write(fs, path, text, (uint32_t)strlen(text)) < 0) {
        ESP_LOGW(TAG, "could not save %s", path);
    }
}

static void save(void)
{
    int64_t began = esp_timer_get_time();
    char text[320];
    int n = snprintf(text, sizeof(text), "custom=%06X\naccent=%s\nbase=%s\ntransparency=%d\ntile_opacity=%d\n",
                     (unsigned)s_accents[N_ACCENTS - 1].color, s_accents[s_accent].name, s_dark ? "dark" : "light", s_transparency, s_tile_opa);
    if (s_look_user > 0) {
        n += snprintf(text + n, sizeof(text) - (size_t)n, "look=%s\n", s_looks[s_look_user - 1].id);
    }
    for (int i = 0; i < LINKS; i++) {
        n += snprintf(text + n, sizeof(text) - (size_t)n, "link%d=%06X\n", i, (unsigned)s_link[i].rgb);
    }
    write_file(SYS_FILE, text);         /* the sign-in screen reads this one */
    if (s_user[0] != '\0') {
        char path[80];
        snprintf(path, sizeof(path), "/home/%s/.config/theme.conf", s_user);
        write_file(path, text);
    }
    /* the flash is shared with every task: a slow write here can stall the app manager too */
    ESP_LOGI(TAG, "settings saved in %d ms", (int)((esp_timer_get_time() - began) / 1000));
}

/* ---------------------------------------------------------------- changing */

static void changed(void)
{
    fill_styles();
    lv_obj_report_style_change(NULL);   /* every object re-evaluates its styles */
    if (s_on_change != NULL) {
        s_on_change();
    }
}

void purr_theme_set_accent(int i)
{
    if (i >= 0 && i < N_ACCENTS && i != s_accent) {
        s_accent = i;
        changed();
        save();
    }
}


int purr_theme_set_look(purr_look_t look)
{
    if (SKIN_ANDROID || look == PURR_LOOK_ANDROID || look == PURR_LOOK_HOLO || look < 0 || look >= PURR_LOOK_COUNT) {
        return -1;
    }
    s_look_user = (int)look + 1;
    look_flags(look);
    changed();
    save();
    return 0;
}

static void look_auto(void)                              /* back to the look the shell runs */
{
    s_look_user = 0;
    look_flags(s_shell_look);
    changed();
    save();
}

int purr_theme_set_link_color(int i, uint32_t rgb)
{
    if (i < 0 || i >= LINKS) {
        return -1;
    }
    s_link[i].rgb = rgb & 0xFFFFFF;
    changed();
    save();
    return 0;
}

/* A message bubble: see purr_ui_theme.h. The iPod look draws the glossy rounded one with a tail; every other look a flat rounded one. */
lv_obj_t *purr_theme_bubble(lv_obj_t *parent, const char *text, int mine, uint32_t rgb, int max_w)
{
    return purr_theme_bubble_at(parent, text, NULL, mine, rgb, max_w);
}

/* The same bubble with the time inside it, small, at the bottom right (AOSP Messaging puts the date line in the message block). Only the Holo look shows it; the others ignore it. */
lv_obj_t *purr_theme_bubble_at(lv_obj_t *parent, const char *text, const char *when, int mine, uint32_t rgb, int max_w)
{
    int ipod = purr_theme_look() == PURR_LOOK_IPOD;
    const lv_font_t *font = IPOD_F_BODY;
    lv_point_t sz, tsz = {0, 0};
    lv_text_get_size(&sz, text, font, 0, 0, max_w > 40 ? max_w - 20 : 20, LV_TEXT_FLAG_NONE);
    int tm = purr_theme_holo() && when != NULL && when[0] != '\0';
    if (tm) {
        lv_text_get_size(&tsz, when, PURR_FONT(12), 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    }
    int bw = (tsz.x > sz.x ? tsz.x : sz.x) + 20, bh = sz.y + 12 + (tm ? 14 : 0);
    lv_color_t c = lv_color_hex(rgb);
    lv_color_t top = mine ? lv_color_mix(lv_color_white(), c, 110) : lv_color_hex(0xFFFFFF);
    int holo = purr_theme_holo();                        /* 4.4: flat, square-ish, no outline; light blue for what I sent, dark grey for what I received (approximated, not copied from a 9-patch) */
    lv_color_t bot = holo ? (mine ? lv_color_hex(rgb ? link_shade(rgb) : 0x0099CC) : lv_color_hex(0x3A3A3A)) : (mine ? c : lv_color_hex(0xDADDE3));

    lv_obj_t *box = lv_obj_create(parent);
    lv_obj_remove_style_all(box);
    lv_obj_set_size(box, bw, bh);
    lv_obj_clear_flag(box, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(box, LV_OBJ_FLAG_OVERFLOW_VISIBLE);
    if (ipod) {                                          /* the tail: a small square turned 45 degrees at the bottom corner, drawn first so the bubble covers its inner half */
        lv_obj_t *tail = lv_obj_create(box);
        lv_obj_remove_style_all(tail);
        lv_obj_set_size(tail, PURR_PX(9), PURR_PX(9));
        lv_obj_set_style_bg_color(tail, bot, 0);
        lv_obj_set_style_bg_opa(tail, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(tail, PURR_PX(2), 0);
        lv_obj_set_style_transform_pivot_x(tail, PURR_PX(4), 0);
        lv_obj_set_style_transform_pivot_y(tail, PURR_PX(4), 0);
        lv_obj_set_style_transform_rotation(tail, mine ? 450 : -450, 0);
        lv_obj_set_pos(tail, mine ? bw - PURR_PX(7) : PURR_PX(-2), bh - PURR_PX(12));
    }
    lv_obj_t *body = lv_obj_create(box);
    lv_obj_remove_style_all(body);
    lv_obj_set_size(body, bw, bh);
    lv_obj_clear_flag(body, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_radius(body, ipod ? PURR_PX(13) : (holo ? PURR_PX(3) : PURR_PX(8)), 0);
    lv_obj_set_style_bg_color(body, ipod ? top : bot, 0);
    if (ipod) {
        lv_obj_set_style_bg_grad_color(body, bot, 0);
        lv_obj_set_style_bg_grad_dir(body, LV_GRAD_DIR_VER, 0);
    }
    lv_obj_set_style_bg_opa(body, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(body, holo ? 0 : PURR_PX(1), 0);
    lv_obj_set_style_border_color(body, mine ? lv_color_darken(c, 60) : lv_color_hex(0xAEB3BC), 0);
    lv_obj_t *l = lv_label_create(body);
    lv_label_set_text(l, text);
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(l, sz.x + PURR_PX(2));
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, (mine || holo) ? lv_color_white() : lv_color_hex(0x1A1A1A), 0);
    lv_obj_align(l, LV_ALIGN_TOP_LEFT, PURR_PX(9), PURR_PX(5));
    if (tm) {
        lv_obj_t *tl = lv_label_create(body);
        lv_label_set_text(tl, when);
        lv_obj_set_style_text_font(tl, PURR_FONT(12), 0);
        lv_obj_set_style_text_color(tl, lv_color_white(), 0);
        lv_obj_set_style_text_opa(tl, LV_OPA_70, 0);
        lv_obj_align(tl, LV_ALIGN_BOTTOM_RIGHT, PURR_PX(-9), PURR_PX(-3));
    }
    if (ipod) {                                          /* the gloss: a lighter band over the top half */
        lv_obj_t *g = lv_obj_create(body);
        lv_obj_remove_style_all(g);
        lv_obj_set_size(g, bw - PURR_PX(8), bh / 2 - PURR_PX(1));
        lv_obj_set_pos(g, PURR_PX(3), PURR_PX(1));
        lv_obj_set_style_radius(g, PURR_PX(11), 0);
        lv_obj_set_style_bg_color(g, lv_color_white(), 0);
        lv_obj_set_style_bg_opa(g, mine ? LV_OPA_20 : LV_OPA_30, 0);
        lv_obj_clear_flag(g, LV_OBJ_FLAG_CLICKABLE);
    }
    return box;
}

/* The user's own colour: sets it, makes it the accent and saves it. */
void purr_theme_set_custom(uint32_t rgb)
{
    s_accents[N_ACCENTS - 1].color = rgb & 0xFFFFFF;
    s_accent = N_ACCENTS - 1;
    changed();
    save();
}

void purr_theme_set_dark(int dark)
{
    dark = dark != 0;
    if (dark != s_dark) {
        s_dark = dark;
        changed();
        save();
    }
}

void purr_theme_set_transparency(int on)
{
    on = on != 0;
    if (on != s_transparency) {
        s_transparency = on;
        changed();
        save();
    }
}

void purr_theme_set_tile_opacity(int opa)
{
    opa = opa < 0 ? 0 : (opa > 255 ? 255 : opa);
    if (opa != s_tile_opa) {
        s_tile_opa = opa;
        changed();
        save();
    }
}

void purr_theme_on_change(void (*cb)(void)) { s_on_change = cb; }

void purr_theme_load_user(const char *name)
{
    if (name == NULL || name[0] == '\0') {
        return;
    }
    snprintf(s_user, sizeof(s_user), "%s", name);
    char path[80];
    snprintf(path, sizeof(path), "/home/%s/.config/theme.conf", name);
    load_file(path);
    if (s_ready) {
        changed();
    }
}

/* ---------------------------------------------------------------- the same settings, by key
 *
 * `settings set theme.accent Red` from the shell, a script or the serial console does exactly what the
 * Settings app does. The setters touch LVGL, so each one hops onto the UI task. */

typedef struct {
    int what;
    char value[24];
    int rc;
    char err[64];
} th_job_t;

static void *th_set_cb(void *arg)
{
    th_job_t *j = arg;
    j->rc = 0;
    switch (j->what) {
    case 0: {                           /* accent, by name, or any colour as #RRGGBB */
        if (j->value[0] == '#' && strlen(j->value) == 7) {
            purr_theme_set_custom((uint32_t)strtoul(j->value + 1, NULL, 16));
            break;
        }
        int found = -1;
        for (int i = 0; i < N_ACCENTS; i++) {
            if (strcasecmp(j->value, s_accents[i].name) == 0) {
                found = i;
            }
        }
        if (found < 0) {
            snprintf(j->err, sizeof(j->err), "unknown colour");
            j->rc = -1;
        } else {
            purr_theme_set_accent(found);
        }
        break;
    }
    case 1:
        if (strcasecmp(j->value, "dark") == 0) purr_theme_set_dark(1);
        else if (strcasecmp(j->value, "light") == 0) purr_theme_set_dark(0);
        else { snprintf(j->err, sizeof(j->err), "expected dark or light"); j->rc = -1; }
        break;
    case 2: {
        int b;
        if (purr_settings_parse_bool(j->value, &b) != 0) { snprintf(j->err, sizeof(j->err), "expected on or off"); j->rc = -1; }
        else purr_theme_set_transparency(b);
        break;
    }
    case 3: {
        int n = atoi(j->value);
        if (n < 40 || n > 255) { snprintf(j->err, sizeof(j->err), "expected 40-255"); j->rc = -1; }
        else purr_theme_set_tile_opacity(n);
        break;
    }
    case 4: {                           /* the look: auto (the shell's own), or one by id */
        if (strcmp(j->value, "auto") == 0) {
            look_auto();
            break;
        }
        int found = -1;
        for (int i = 0; i < PURR_LOOK_COUNT; i++) {
            if (strcmp(j->value, s_looks[i].id) == 0) {
                found = i;
            }
        }
        if (found < 0 || purr_theme_set_look((purr_look_t)found) != 0) {
            snprintf(j->err, sizeof(j->err), "expected auto, w10m, type or ipod (android is the shell's own)");
            j->rc = -1;
        }
        break;
    }
    default:                            /* 5..9: the colour of a messaging link, as #RRGGBB or an accent name */
        if (j->what >= 5 && j->what <= 9) {
            uint32_t rgb = 0;
            int ok = 0;
            if (j->value[0] == '#' && strlen(j->value) == 7) {
                rgb = (uint32_t)strtoul(j->value + 1, NULL, 16);
                ok = 1;
            } else {
                for (int i = 0; i < N_ACCENTS - 1; i++) {
                    if (strcasecmp(j->value, s_accents[i].name) == 0) {
                        rgb = s_accents[i].color;
                        ok = 1;
                    }
                }
            }
            if (!ok) {
                snprintf(j->err, sizeof(j->err), "expected #RRGGBB or a colour name");
                j->rc = -1;
            } else {
                purr_theme_set_link_color(j->what - 5, rgb);
            }
        }
        break;
    }
    return NULL;
}

static int th_set(int what, const char *v, char *err, size_t cap)
{
    th_job_t j = {.what = what};
    snprintf(j.value, sizeof(j.value), "%s", v);
    if (purr_ui_service_run(th_set_cb, &j, NULL) != ESP_OK) {
        snprintf(err, cap, "the screen is not running");
        return -1;
    }
    if (j.rc != 0) {
        snprintf(err, cap, "%s", j.err);
    }
    return j.rc;
}

static int accent_get(char *o, size_t c) { snprintf(o, c, "%s", s_accents[s_accent].name); return 0; }
static int accent_set(const char *v, char *e, size_t c) { return th_set(0, v, e, c); }
static int base_get(char *o, size_t c) { snprintf(o, c, "%s", s_dark ? "dark" : "light"); return 0; }
static int base_set(const char *v, char *e, size_t c) { return th_set(1, v, e, c); }
static int transp_get(char *o, size_t c) { snprintf(o, c, "%s", s_transparency ? "on" : "off"); return 0; }
static int transp_set(const char *v, char *e, size_t c) { return th_set(2, v, e, c); }
static int tileopa_get(char *o, size_t c) { snprintf(o, c, "%d", s_tile_opa); return 0; }
static int tileopa_set(const char *v, char *e, size_t c) { return th_set(3, v, e, c); }
static int look_get(char *o, size_t c) { snprintf(o, c, "%s", s_look_user > 0 ? s_looks[s_look_user - 1].id : "auto"); return 0; }
static int look_set(const char *v, char *e, size_t c) { return th_set(4, v, e, c); }
static int link_get_i(int i, char *o, size_t c) { snprintf(o, c, "#%06X", (unsigned)s_link[i].rgb); return 0; }
static int link0_get(char *o, size_t c) { return link_get_i(0, o, c); }
static int link1_get(char *o, size_t c) { return link_get_i(1, o, c); }
static int link2_get(char *o, size_t c) { return link_get_i(2, o, c); }
static int link3_get(char *o, size_t c) { return link_get_i(3, o, c); }
static int link4_get(char *o, size_t c) { return link_get_i(4, o, c); }
static int link0_set(const char *v, char *e, size_t c) { return th_set(5, v, e, c); }
static int link1_set(const char *v, char *e, size_t c) { return th_set(6, v, e, c); }
static int link2_set(const char *v, char *e, size_t c) { return th_set(7, v, e, c); }
static int link3_set(const char *v, char *e, size_t c) { return th_set(8, v, e, c); }
static int link4_set(const char *v, char *e, size_t c) { return th_set(9, v, e, c); }

static const purr_setting_t s_keys[] = {
    {"theme.accent", "accent colour (yours; saved per user)",
     "Lime Green Emerald Teal Cyan Cobalt Indigo Violet Pink Magenta Crimson Red Orange Amber Yellow Brown Olive Steel Mauve Taupe",
     0, accent_get, accent_set},
    {"theme.base", "light or dark background", "dark|light", 0, base_get, base_set},
    {"theme.transparency", "see-through status bar and sheets", "on|off", 0, transp_get, transp_set},
    {"theme.tile_opacity", "how solid the start tiles are", "40-255", 0, tileopa_get, tileopa_set},
    {"theme.look", "the look every app is painted in (auto: the shell's own)", "auto|w10m|type|ipod", 0, look_get, look_set},
    {"theme.link.meshtastic", "colour of Meshtastic messages", "#RRGGBB or a colour name", 0, link0_get, link0_set},
    {"theme.link.reticulum", "colour of Reticulum messages", "#RRGGBB or a colour name", 0, link1_get, link1_set},
    {"theme.link.local", "colour of Wi-Fi and local messages", "#RRGGBB or a colour name", 0, link2_get, link2_set},
    {"theme.link.other", "colour of messages on any other link", "#RRGGBB or a colour name", 0, link3_get, link3_set},
    {"theme.link.meshcore", "colour of MeshCore messages", "#RRGGBB or a colour name", 0, link4_get, link4_set},
};

void purr_theme_init(void)
{
    for (size_t i = 0; i < sizeof(s_keys) / sizeof(s_keys[0]); i++) {
        purr_settings_register(&s_keys[i]);
    }
    for (int i = 0; i < PURR_TH_COUNT; i++) {
        lv_style_init(&s_st[i]);
    }
    lv_style_t *all[] = {&s_tile_pr, &s_accent_pr, &s_row_div, &s_btn, &s_btn_pr, &s_sw, &s_sw_ind, &s_sw_knob,
                         &s_sl, &s_sl_ind, &s_sl_knob, &s_dd, &s_dd_list, &s_dd_sel, &s_ta, &s_ta_focus};
    for (size_t i = 0; i < sizeof(all) / sizeof(all[0]); i++) {
        lv_style_init(all[i]);
    }
    load_file(SYS_FILE);
    fill_styles();

    lv_theme_t *base = lv_display_get_theme(NULL);
    lv_theme_set_apply_cb(&s_theme, theme_apply_cb);
    if (base != NULL) {
        lv_theme_set_parent(&s_theme, base);
    }
    lv_display_set_theme(NULL, &s_theme);
    s_ready = 1;
    ESP_LOGI(TAG, "theme: accent %s, %s, transparency %s, tiles %d", s_accents[s_accent].name,
             s_dark ? "dark" : "light", s_transparency ? "on" : "off", s_tile_opa);
}
