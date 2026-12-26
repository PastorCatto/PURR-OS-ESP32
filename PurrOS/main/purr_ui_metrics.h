/*
 * purr_ui_metrics.h - the metric table of the 4.4-style shell (plan1.md D20): dp, sp and the UI scale.
 *
 * Every size of the 4.4-style shell is written in dp, the way the numbers of UI/holo-444-spec.md are. A board's density (CONFIG_PURR_UI_DENSITY16) says how many
 * pixels a dp is at 1x: 1.5 on PURR Studio's screen. One dp is 0.75 px at scale 1x on the T-Deck Plus (a 320x240 screen is
 * 427x320 dp) and the scale is 1x to 3x in quarter steps (the setting ui.scale holds the quarters, 4 to 12), so a dp is 3 * quarters / 16 px: 0.75 at 1x, 1.5 at 2x, 2.25 at 3x.
 * Text sizes are in sp (the same unit here) and pick the nearest typeface: Roboto at 10 to 14 px, Montserrat above.
 * UI service task only for set; the readers may be called anywhere.
 */
#ifndef PURR_UI_METRICS_H
#define PURR_UI_METRICS_H

#include "lvgl.h"
#include "sdkconfig.h"

#ifndef CONFIG_PURR_UI_DENSITY16
#define CONFIG_PURR_UI_DENSITY16 12             /* sixteenths of a pixel per dp at 1x: 12 is the T-Deck's 0.75 */
#endif

/* The shared screens (Settings, the setup wizard, the dialogs) are written in the T-Deck's pixels. PURR_PX gives the same size in dp on a denser screen and is exactly
 * the number written on the T-Deck; PURR_FONT(14) is Montserrat 14 there and a Roboto face of the same place in the layout on a denser one. Both are constants. */
#define PURR_PX(n) ((n) * CONFIG_PURR_UI_DENSITY16 / 12)
#define PURR_FONT(n) PURR_FONT_##n
#if CONFIG_PURR_UI_DENSITY16 > 12
extern const lv_font_t holo_font_18, holo_font_21, holo_font_24, holo_font_28, holo_font_36;       /* holofonts_hd/ */
#define PURR_FONT_12 (&holo_font_21)
#define PURR_FONT_14 (&holo_font_24)
#define PURR_FONT_16 (&holo_font_28)
#define PURR_FONT_20 (&holo_font_36)
#define PURR_FONT_28 (&holo_font_36)
#define PURR_FONT_40 (&holo_font_36)
#else
#define PURR_FONT_12 (&lv_font_montserrat_12)
#define PURR_FONT_14 (&lv_font_montserrat_14)
#define PURR_FONT_16 (&lv_font_montserrat_16)
#define PURR_FONT_20 (&lv_font_montserrat_20)
#define PURR_FONT_28 (&lv_font_montserrat_28)
#define PURR_FONT_40 (&lv_font_montserrat_40)
#endif

#define PURR_UI_SCALE_MIN 4        /* 1x */
#define PURR_UI_SCALE_MAX 12       /* 3x */

int purr_ui_scale_q(void);                       /* quarters, 4..12 */
void purr_ui_scale_load(void);                   /* reads ui.scale (call at start-up) */
int purr_ui_scale_set(int q);                    /* clamps, saves ui.scale; the caller lays the shell out again. Returns the value in use */
int purr_ui_dp(int dp);                          /* dp -> px at the current scale, rounded, at least 1 for a positive dp */
const lv_font_t *purr_ui_font(int sp);           /* the typeface for a text of `sp` scaled sp */
const lv_font_t *purr_ui_font_clock(void);       /* the lock screen's clock: Roboto 56 px, digits, colon, A, M, P and a space only */

#endif /* PURR_UI_METRICS_H */
