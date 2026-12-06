/*
 * purr_ipod_fonts.h - the iPod shell's typefaces (plan7.md, "a more faithful redraft"; UI/fonts/README.md): Liberation Sans (SIL OFL 1.1, metric-compatible with Helvetica and
 * Arial), bold for rows and titles, regular for values and small print. Bitmap fonts in ipodfonts/, made by tools/ui/gen_lvgl_font.py. Compiled into the built-in shell; the
 * loadable build of the same source (purrstrap shells build) has no font files yet and falls back to Montserrat through the same names.
 */
#pragma once

#include "lvgl.h"

#if defined(CONFIG_PURR_SHELL_IPOD) && CONFIG_PURR_SHELL_IPOD && !defined(PURR_SHELL_MODULE_BUILD)
extern const lv_font_t ipod_font_bold_14;      /* row text */
extern const lv_font_t ipod_font_bold_12;      /* title strip, section strips */
extern const lv_font_t ipod_font_reg_12;      /* body text, a text box */
extern const lv_font_t ipod_font_reg_11;       /* the value at the right of a row, second lines */
extern const lv_font_t ipod_font_reg_10;       /* the clock, small print */
#define IPOD_F_ROW   (&ipod_font_bold_14)
#define IPOD_F_TITLE (&ipod_font_bold_12)
#define IPOD_F_BODY  (&ipod_font_reg_12)
#define IPOD_F_VAL   (&ipod_font_reg_11)
#define IPOD_F_SMALL (&ipod_font_reg_10)
#else
#define IPOD_F_ROW   (&lv_font_montserrat_14)
#define IPOD_F_TITLE (&lv_font_montserrat_12)
#define IPOD_F_BODY  (&lv_font_montserrat_12)
#define IPOD_F_VAL   (&lv_font_montserrat_12)
#define IPOD_F_SMALL (&lv_font_montserrat_12)
#endif
