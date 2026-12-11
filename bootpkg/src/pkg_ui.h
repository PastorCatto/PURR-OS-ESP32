/*
 * pkg_ui.h - the boot package's look: one frame, and a bottom band that changes (plan1.md, boot redesign).
 *
 * Every boot screen shares the same frame: the cat's-eye mark, the wordmark and the version line at the top, the
 * progress bar low on the screen with its line of text above it, and the small status chips under the bar. What
 * is between the version line and the bar changes (nothing while verifying, the entry rows in the menu). The bar
 * is always in the same place; it fills while something is verified or installed, and drains while the menu counts
 * down.
 *
 * Only hw_fill() and hw_text() are used, so the same code draws on the ST7789 and on the two-tone e-ink panel:
 * nothing depends on colour alone (a chip is an outline, a selection is a border).
 */
#ifndef PKG_UI_H
#define PKG_UI_H

#include <stdint.h>

#include "pkg_brand.h"

#ifndef PKG_UI_SHIM
#include "board.h"
#endif
#if defined(LCD_H) && LCD_H >= 240            /* the colour boards: the fastboot look (pkg_ui_fastboot.inc); the e-ink board keeps the outline look */
#ifdef PKG_LOOK_IPOD                          /* -DPKG_LOOK_IPOD: the iPod look of the earlier draft (pkg_ui_ipod.inc, kept for reference) */
#define PKG_UI_IPOD 1
#else
#define PKG_UI_FB 1
#endif
#endif

#ifdef PKG_UI_FB
#define UI_C(r, g, b) ((uint16_t)((((r) >> 3) << 11) | (((g) >> 2) << 5) | ((b) >> 3)))
#define UI_BLACK  0x0000
#define UI_WHITE  UI_C(0xEB, 0xEB, 0xEB)
#define UI_GREY   UI_C(0x8C, 0x8C, 0x8C)
#define UI_ORANGE UI_C(0xFF, 0x96, 0x00)
#define UI_WARN   UI_C(0xFF, 0x3C, 0x32)    /* red: the title, warnings, the power-off style choices */
#define UI_DIM    UI_C(0x46, 0x46, 0x46)
#define UI_GREEN  UI_C(0x3C, 0xDC, 0x5A)
#elif defined(PKG_UI_IPOD)
#ifndef PKG_VARIANT
#define PKG_VARIANT 0
#endif
#define UI_C(r, g, b) ((uint16_t)((((r) >> 3) << 11) | (((g) >> 2) << 5) | ((b) >> 3)))
#if PKG_VARIANT == 0
#define UI_BLACK  0xFFFF       /* the paper: the name stays, the colour is white (the code says "black" for "the background") */
#define UI_WHITE  0x10A3       /* the ink */
#define UI_GREY   0x6B6F
#define UI_ORANGE 0x2B58       /* the accent: the iPod's blue */
#define UI_WARN   0xCB21       /* a warning: orange */
#define UI_DIM    0xD6BB
#define UI_GREEN  0x1C69
#else                          /* the dark looks: the paper is dark, the ink light (inc holds the rest of each palette) */
#define UI_DIM    UI_C(0x2A, 0x2D, 0x34)
#define UI_WARN   UI_C(0xF0, 0x8A, 0x2A)
#define UI_GREEN  UI_C(0x4C, 0xC3, 0x6B)
#if PKG_VARIANT == 1
#define UI_BLACK  UI_C(0x0C, 0x0E, 0x12)
#define UI_WHITE  UI_C(0xF2, 0xF4, 0xF8)
#define UI_GREY   UI_C(0x8A, 0x90, 0x9A)
#define UI_ORANGE UI_C(0x5B, 0x95, 0xF0)
#elif PKG_VARIANT == 2
#define UI_BLACK  UI_C(0x08, 0x08, 0x0A)
#define UI_WHITE  UI_C(0xF6, 0xF0, 0xE4)
#define UI_GREY   UI_C(0x93, 0x8D, 0x80)
#define UI_ORANGE UI_C(0xF3, 0x9C, 0x1E)
#elif PKG_VARIANT == 3
#define UI_BLACK  UI_C(0x07, 0x0D, 0x1E)
#define UI_WHITE  UI_C(0xE8, 0xEE, 0xFA)
#define UI_GREY   UI_C(0x7D, 0x8C, 0xA8)
#define UI_ORANGE UI_C(0x2E, 0xC4, 0xD8)
#elif PKG_VARIANT >= 5                 /* minimal: pure black, white text, Apple-style greys, flat shapes */
#define UI_BLACK  UI_C(0x00, 0x00, 0x00)
#define UI_WHITE  UI_C(0xF5, 0xF5, 0xF7)
#define UI_GREY   UI_C(0x86, 0x86, 0x8B)
#define UI_ORANGE UI_C(0x2A, 0x8C, 0xFF)
#else
#define UI_BLACK  UI_C(0x16, 0x17, 0x1B)
#define UI_WHITE  UI_C(0xEE, 0xEF, 0xF2)
#define UI_GREY   UI_C(0x8E, 0x91, 0x99)
#define UI_ORANGE UI_C(0x4C, 0xC3, 0x6B)
#endif
#endif
#else
#define UI_BLACK  0x0000
#define UI_WHITE  PKG_BRAND_COLOUR_TEXT
#define UI_GREY   PKG_BRAND_COLOUR_DIM
#define UI_ORANGE PKG_BRAND_COLOUR_ACCENT   /* the accent, whatever the flavor makes it */
#define UI_WARN   PKG_BRAND_COLOUR_ACCENT
#define UI_DIM    0x39E7       /* the empty part of the bar */
#define UI_GREEN  PKG_BRAND_COLOUR_OK
#endif

/* Where the menu's parts are (pkg_main.c): the heading, the rows, the description lines and the foot, per look. */
#if defined(PKG_UI_IPOD) || defined(PKG_UI_FB)
#define UI_Y_HEAD     30
#define UI_Y_SUB      50
#define UI_ROWS_Y     66
#define UI_ROWS_Y_PROBLEM 66
#define UI_ROW_PITCH  28
#define UI_Y_RULE     179
#define UI_Y_DESC     183
#define UI_Y_DESC2    193
#define UI_Y_FOOT     201
#define UI_Y_HINT     203
#define UI_Y_COUNT    214
#else
#define UI_Y_HEAD     46
#define UI_Y_SUB      66
#define UI_ROWS_Y     90
#define UI_ROWS_Y_PROBLEM 68
#define UI_ROW_PITCH  24
#define UI_Y_RULE     147
#define UI_Y_DESC     155
#define UI_Y_DESC2    166
#define UI_Y_FOOT     189
#define UI_Y_HINT     189
#define UI_Y_COUNT    200
#endif

/* Chip kinds. */
#define UI_CHIP_OK    0        /* grey outline, green dot: fine */
#define UI_CHIP_PLAIN 1        /* grey outline, no dot: just information */
#define UI_CHIP_WARN  2        /* orange outline and text: look at this */
#define UI_CHIP_HOT   3        /* filled orange: cannot be missed (development mode) */

typedef struct {
    const char *label;
    uint8_t kind;
} ui_chip_t;

#ifdef PKG_UI_FB
/* The fastboot look's own screens (pkg_main.c): title and line next to the cat, "LABEL - value" lines, one big choice, the foot; and the animation
 * (per_mille 0..1000 of the verify progress, or ms of waiting). */
void ui_fb_header(const char *title, const char *sub, uint16_t col);
void ui_fb_info(int row, const char *key, const char *val, uint16_t col);
void ui_fb_choice(const char *name, uint16_t col, const char *d1, const char *d2);
void ui_fb_foot(const char *hint, const char *count);
void ui_anim(int per_mille);
void ui_anim_begin(void);           /* the logo phase ends: the lock goes, the animation starts (call after ui_frame) */
void ui_lock(int state);           /* 0 locked, 1 unlocked (development mode), 2 not enforced or unsigned; before ui_frame */
void ui_set_word(const char *w);   /* the wordmark of the OS that is starting */
#endif

/* Clears the screen and draws the logo ("PURR OS!", bold italic, the "!" in orange) and the version line. */
void ui_frame(void);
/* The same with a small logo at the top, for the menu and problem screens. */
void ui_frame_small(void);

/* Text on the 8x8 font at scale 1: centred, or from the left margin (x = UI_MARGIN). */
#define UI_MARGIN 20
void ui_centred(int y, const char *s, uint16_t fg);
void ui_left(int y, const char *s, uint16_t fg);
/* The heading of a menu screen: 16 px in the iPod look, 8 px in the outline look. */
void ui_heading(int y, const char *s, uint16_t fg);
/* A thin dim rule across the text margins. */
void ui_rule(int y);
/* A clear band across the whole width, from y for h pixels. */
void ui_clear_rect(int y, int h);
/* A menu row, 24 px tall (rows at y, y+24, ...): name on the left, tag on the right. A selected row has an orange border. tag_hot draws the tag
 * orange; grey is for "unusable" and plain tags. usable 0 draws the name grey. */
void ui_menu_row(int y, const char *name, const char *tag, int tag_hot, int selected, int usable);
/* Draws the chips centred, dropping the last ones if they would not fit. */
void ui_chips(const ui_chip_t *chips, int n);
/* The bottom band below the chips, cleared. */
void ui_clear_band(void);

/* One menu row, 0-based. A selected row has a border. tag is drawn at the right (orange if "default"). */
void ui_row(int index, const char *name, const char *tag, int selected, int usable);

/* The bar: per_mille 0..1000, and the line above it (left text, right text; the right one only if it fits). The
 * status chips go under the bar. */
void ui_bar(int per_mille);
void ui_above(const char *left, const char *right);

/* A whole screen for a stage that has a name and progress: frame, stage line, bar, chips. */
void ui_splash(const ui_chip_t *chips, int n, const char *stage, const char *right, int per_mille);

#if BOARD_HAS_KEYBOARD
#define UI_BAR_STEPS 40        /* redraw the countdown bar this often over its length */
#else
#define UI_BAR_STEPS 3         /* a slow panel: only a few refreshes */
#endif

#endif /* PKG_UI_H */
