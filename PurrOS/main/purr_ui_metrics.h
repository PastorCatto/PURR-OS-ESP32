/*
 * purr_ui_metrics.h - the metric table of the 4.4-style shell (plan1.md D20): dp, sp and the UI scale.
 *
 * Every size of the 4.4-style shell is written in dp, the way the numbers of UI/holo-444-spec.md are. One dp is 0.75 px at scale 1x on the T-Deck Plus (a 320x240 screen is
 * 427x320 dp) and the scale is 1x to 3x in quarter steps (the setting ui.scale holds the quarters, 4 to 12), so a dp is 3 * quarters / 16 px: 0.75 at 1x, 1.5 at 2x, 2.25 at 3x.
 * Text sizes are in sp (the same unit here) and pick the nearest typeface: Roboto at 10 to 14 px, Montserrat above.
 * UI service task only for set; the readers may be called anywhere.
 */
#ifndef PURR_UI_METRICS_H
#define PURR_UI_METRICS_H

#include "lvgl.h"

#define PURR_UI_SCALE_MIN 4        /* 1x */
#define PURR_UI_SCALE_MAX 12       /* 3x */

int purr_ui_scale_q(void);                       /* quarters, 4..12 */
void purr_ui_scale_load(void);                   /* reads ui.scale (call at start-up) */
int purr_ui_scale_set(int q);                    /* clamps, saves ui.scale; the caller lays the shell out again. Returns the value in use */
int purr_ui_dp(int dp);                          /* dp -> px at the current scale, rounded, at least 1 for a positive dp */
const lv_font_t *purr_ui_font(int sp);           /* the typeface for a text of `sp` scaled sp */
const lv_font_t *purr_ui_font_clock(void);       /* the lock screen's clock: Roboto 56 px, digits, colon, A, M, P and a space only */

#endif /* PURR_UI_METRICS_H */
