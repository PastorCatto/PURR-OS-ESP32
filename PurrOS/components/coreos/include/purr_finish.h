/*
 * purr_finish.h - the second stage's screen in the loader's look (owner, 2026-12-21): after an install or an update the system finishes installing itself, and this
 * shows it as one text-UI dialog with a progress bar, like Broken Kitty, instead of an LVGL page. A state machine over a poll call, so it runs the same on the
 * device and in a host test: no heap, no LVGL, no display (the caller flushes the purr_tui grid, purr_tui_dev.h). Failure and a missing network are not handled
 * here: the state says FAILED and the caller shows the setup wizard's own page (which has the Wi-Fi detour and Retry).
 */
#ifndef PURR_FINISH_H
#define PURR_FINISH_H

#include <stddef.h>
#include <stdint.h>

#include "purr_bk.h"
#include "purr_tui.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum { PURR_FINISH_RUNNING = 0, PURR_FINISH_OK, PURR_FINISH_FAILED } purr_finish_state_t;

typedef struct {
    const purr_bk_style_t *style;
    /* 0..999 working (per mille), 1000 finished, -1 not started yet, -2 failed. msg gets what it is doing now ("Installing the modules..."), or stays empty. */
    int (*poll)(void *ctx, char *msg, size_t cap);
    void *ctx;
    purr_finish_state_t state;
    int pct;                            /* 0..100 */
    char msg[48];
    const char *hint;                   /* under a failure: what Enter does (NULL = nothing) */
    uint32_t since_ms;
    int small;                          /* the 25 by 25 layout (the e-paper board) */
} purr_finish_t;

void purr_finish_init(purr_finish_t *f, const purr_bk_style_t *style, int (*poll)(void *ctx, char *msg, size_t cap), void *ctx, int small);
void purr_finish_tick(purr_finish_t *f, uint32_t dt_ms);              /* polls about every 250 ms */
void purr_finish_draw(const purr_finish_t *f, purr_tui_t *t);
purr_finish_state_t purr_finish_state(const purr_finish_t *f);

#ifdef __cplusplus
}
#endif

#endif
