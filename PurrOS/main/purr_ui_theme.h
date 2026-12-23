/*
 * purr_ui_theme.h - the Windows 10 Mobile look as data (plan7.md, "Theme and Settings").
 *
 * One place says what the UI looks like: light or dark, the accent colour, whether the sheets are
 * see-through, how opaque the tiles are. The shell and every widget an app makes draw from it:
 *
 *  - the shell adds the shared styles below to its objects (so a change restyles them all at once);
 *  - an LVGL theme layer styles standard widgets (button, switch, slider, dropdown, text area) the
 *    same way, so an app that makes a button through the `ui` catcall gets a W10M button with no
 *    styling code of its own.
 *
 * Everything here runs on the UI service task, the only place LVGL may be called from.
 *
 * There are two skins over the same roles, chosen at start-up by the shell that runs (purr_theme_set_skin(): the built-in Android shell, or a loaded shell's own skin): the Windows 10 Mobile
 * look (flat, square, accent fills) and the Android 2.2 look (grey bevelled buttons with small corners, black list rows
 * with a divider, orange when pressed or selected, a gradient title bar). Callers name the role (a button, a list row, a
 * title bar) and the skin decides how it looks, so shared code, apps' windows included, runs in either.
 */
#ifndef PURR_UI_THEME_H
#define PURR_UI_THEME_H

#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    const char *name;
    uint32_t color;
} purr_accent_t;

typedef enum {
    PURR_TH_SHEET,          /* a full-screen sheet: control center, app list, settings (opaque or see-through) */
    PURR_TH_STRIP,          /* the status strip (see-through over the wallpaper, or solid) */
    PURR_TH_TILE,           /* a start tile: accent fill at the tile opacity, darker when pressed */
    PURR_TH_ACCENT_BG,      /* a solid accent fill, darker when pressed */
    PURR_TH_ACCENT_TEXT,    /* text in the accent colour */
    PURR_TH_ACCENT_BORDER,  /* a left edge in the accent colour */
    PURR_TH_TEXT,           /* normal text on a sheet */
    PURR_TH_DIM,            /* secondary text on a sheet */
    PURR_TH_SURFACE,        /* a raised block on a sheet (a notification, a settings row) */
    PURR_TH_ROW_PRESSED,    /* a list row while it is touched */
    PURR_TH_ICON,           /* a line icon (white art with alpha) recoloured to the accent */
    PURR_TH_BUTTON,         /* a clickable object that acts as a button (apply to a plain object; lv_button already gets this) */
    PURR_TH_LIST_ROW,       /* a tappable list row: its fill, edge or divider, and the pressed look (the three W10M row roles in one) */
    PURR_TH_TITLE_BAR,      /* the header strip of a sheet or window; see purr_theme_title_bar() */
    PURR_TH_COUNT
} purr_th_style_t;

/* Builds the styles and installs the LVGL theme layer on the display. Call once, after
 * purr_lvgl_init(), before any widget is made. Then loads the system default settings. */
void purr_theme_init(void);

/* Adds one of the shared styles to an object (and its pressed-state twin where it has one). */
void purr_theme_apply(lv_obj_t *obj, purr_th_style_t which);

typedef enum {
    PURR_SKIN_W10M,
    PURR_SKIN_ANDROID,
} purr_skin_t;

/* Which skin this image was built with. */
purr_skin_t purr_theme_skin(void);

/* Chooses the skin (and so the shell whose pictures and layout are used). Call once at start-up, before purr_theme_init(): purr_shell_select() does. */
void purr_theme_set_skin(purr_skin_t skin);

/* The Type look over the W10M roles (the Type shell, plan7.md): paper, ink and the accent, outlined controls, an ink title bar. Call right after purr_theme_set_skin(PURR_SKIN_W10M),
 * before purr_theme_init(). It changes the colours and outlines only; the layout tests in the shared screens still see the W10M skin. */
void purr_theme_set_type_look(int on);
void purr_theme_set_wheel_look(int on);       /* the Click Wheel shell: the Type layout in a white, silver and accent palette (call instead of purr_theme_set_type_look) */

/* Dresses a window or sheet header made of a container, a back arrow and a title: the title bar role on the
 * container, and in the Android skin the arrow is hidden (Back is a key there) and the title moves to the left edge.
 * The container stays clickable and goes back when tapped, in both skins. */
void purr_theme_title_bar(lv_obj_t *head, lv_obj_t *arrow, lv_obj_t *title);

/* The text colour that reads on a PURR_TH_BUTTON: white on the W10M accent fill, dark on the Android grey bevel. */
lv_color_t purr_theme_button_text_color(void);

int purr_theme_accent_count(void);
const purr_accent_t *purr_theme_accent_at(int index);
int purr_theme_accent(void);                    /* index of the current accent */
int purr_theme_dark(void);                      /* 1 = dark base, 0 = light */
int purr_theme_transparency(void);              /* 1 = see-through sheets, 0 = solid */
int purr_theme_tile_opacity(void);              /* 0..255 */

lv_color_t purr_theme_accent_color(void);
int purr_theme_status_h(void);                  /* the height the shell reserves at the top (the status strip): 18, 19 in the Android skin, or what the shell set */
void purr_theme_set_status_h(int px);
int purr_theme_nav_h(void);                     /* the key bar at the bottom (px; 28 in the Froyo skin, 0 in the W10M one, or what the shell set) */
int purr_theme_nav_w(void);                     /* the key bar at the side (px; 0 unless the 4.4-style shell put it there) */
void purr_theme_set_nav(int bottom_h, int side_w);
int purr_theme_holo(void);                      /* 1 in the 4.4-style (Holo) shell */
void purr_theme_set_holo_look(int on);          /* the 4.4 look over the Android skin: call right after purr_theme_set_skin(PURR_SKIN_ANDROID), before purr_theme_init() */
int purr_theme_wheel_look(void);               /* 1 in the Click Wheel shell (type_look is 1 there too) */
int purr_theme_type_look(void);                 /* 1 in the Type shell: the shared primitives lay themselves out the Type way */
void purr_theme_row_divider(lv_obj_t *obj);     /* the hairline under a list row (Type look only; no effect in the other looks) */
lv_color_t purr_theme_warn_color(void);        /* warning text on a sheet */
lv_color_t purr_theme_text_color(void);
lv_color_t purr_theme_dim_color(void);
lv_color_t purr_theme_surface_color(void);

/* Each applies at once (every object restyles), saves the settings, and runs the change hook. */
void purr_theme_set_accent(int index);
void purr_theme_set_custom(uint32_t rgb);       /* the user's own colour (the last accent, "Custom"): sets it, selects it, saves it */
void purr_theme_set_dark(int dark);
void purr_theme_set_transparency(int on);
void purr_theme_set_tile_opacity(int opa);

/* The shell registers one function to refresh the parts it coloured by hand. */
void purr_theme_on_change(void (*cb)(void));

/* Loads the signed-in user's own settings (/home/<name>/.config/theme.conf) over the system ones.
 * The sign-in screen itself uses the system file, which holds whatever was saved last. */
void purr_theme_load_user(const char *name);

/* The looks (plan7.md, "looks table"): a look is a named set of painters for the roles above; the shell that runs picks it (purr_theme_set_skin, set_type_look, set_wheel_look) and
 * the user can choose another in Settings (theme.look). Apps ask for roles and never name a look. Android is bound to its shell's layout: it cannot be chosen from another one. */
typedef enum {
    PURR_LOOK_W10M,
    PURR_LOOK_ANDROID,
    PURR_LOOK_TYPE,
    PURR_LOOK_IPOD,
    PURR_LOOK_HOLO,
    PURR_LOOK_COUNT
} purr_look_t;
purr_look_t purr_theme_look(void);
const char *purr_theme_look_name(purr_look_t look);
int purr_theme_set_look(purr_look_t look);               /* the user's choice over the shell's; -1 for Android */

/* The colour of a messaging link (Meshtastic green, Reticulum purple, Wi-Fi and local blue, anything else orange; the user can change each): its RGB, by the link's service name. */
int purr_theme_link_count(void);
const char *purr_theme_link_name(int i);
uint32_t purr_theme_link_rgb(int i);
uint32_t purr_theme_link_color(const char *service);
int purr_theme_set_link_color(int i, uint32_t rgb);

/* A message bubble (a role: each look draws it its own way; the iPod look is the glossy rounded one with a tail). `rgb` is the colour of a sent bubble (the link's); a received one is
 * light grey. The text is wrapped at max_w pixels, the bubble is as small as it can be; the caller places it. UI service task only. */
lv_obj_t *purr_theme_bubble(lv_obj_t *parent, const char *text, int mine, uint32_t rgb, int max_w);
/* The same with the time inside the bubble (Holo look only; NULL or empty for none). */
lv_obj_t *purr_theme_bubble_at(lv_obj_t *parent, const char *text, const char *when, int mine, uint32_t rgb, int max_w);

#ifdef __cplusplus
}
#endif

#endif /* PURR_UI_THEME_H */
