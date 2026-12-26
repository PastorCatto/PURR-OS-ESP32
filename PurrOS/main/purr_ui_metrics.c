/* purr_ui_metrics.c - dp, sp and the UI scale (purr_ui_metrics.h). */
#include "purr_ui_metrics.h"

#include <stdio.h>

#include "sdkconfig.h"
#include "purr_settings.h"

#if defined(CONFIG_PURR_SHELL_HOLO) && CONFIG_PURR_SHELL_HOLO
extern const lv_font_t holo_font_11, holo_font_12, holo_font_14, holo_font_clock;     /* holofonts/: Roboto Regular (SIL OFL 1.1), UI/fonts/README.md */
#define F10 (&holo_font_11)           /* no 10 px face: it would cost 5 KB of the kernel slot */
#define F11 (&holo_font_11)
#define F12 (&holo_font_12)
#define F14 (&holo_font_14)
#define FCLOCK (&holo_font_clock)
#else
#define F10 (&lv_font_montserrat_12)
#define F11 (&lv_font_montserrat_12)
#define F12 (&lv_font_montserrat_12)
#define F14 (&lv_font_montserrat_12)
#define FCLOCK (&lv_font_montserrat_20)
#endif

static int s_q = PURR_UI_SCALE_MIN;

int purr_ui_scale_q(void) { return s_q; }

static int clamp_q(int q) { return q < PURR_UI_SCALE_MIN ? PURR_UI_SCALE_MIN : (q > PURR_UI_SCALE_MAX ? PURR_UI_SCALE_MAX : q); }

void purr_ui_scale_load(void) { s_q = clamp_q(purr_settings_kv_int("ui.scale", PURR_UI_SCALE_MIN)); }

int purr_ui_scale_set(int q)
{
    s_q = clamp_q(q);
    char v[8];
    snprintf(v, sizeof(v), "%d", s_q);
    purr_settings_kv_set("ui.scale", v);
    return s_q;
}

int purr_ui_dp(int dp)
{
    int px = (dp * CONFIG_PURR_UI_DENSITY16 * s_q + 32) / 64;       /* on the T-Deck: (dp * 3 * s_q + 8) / 16 */
    return px < 1 && dp > 0 ? 1 : px;
}

const lv_font_t *purr_ui_font(int sp)
{
    int px = purr_ui_dp(sp);
#if CONFIG_PURR_UI_DENSITY16 > 12
    return px <= 19 ? &holo_font_18 : px <= 22 ? &holo_font_21 : px <= 25 ? &holo_font_24 : px <= 30 ? &holo_font_28 : &holo_font_36;
#endif
    if (px <= 10) {
        return F10;
    } else if (px == 11) {
        return F11;
    } else if (px == 12) {
        return F12;
    } else if (px <= 14) {
        return F14;
    } else if (px <= 17) {
        return &lv_font_montserrat_16;
    }
    return &lv_font_montserrat_20;                  /* the largest Montserrat in the image: 28 and 40 cost 100 KB between them, and a big face is only the lock clock's (purr_ui_font_clock) */
}

#if CONFIG_PURR_UI_DENSITY16 > 12
extern const lv_font_t holo_font_clock_hd;
const lv_font_t *purr_ui_font_clock(void) { return &holo_font_clock_hd; }
#else
const lv_font_t *purr_ui_font_clock(void) { return FCLOCK; }
#endif
