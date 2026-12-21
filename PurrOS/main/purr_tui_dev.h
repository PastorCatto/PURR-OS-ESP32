/*
 * purr_tui_dev.h - the device side of the text UI (plan1.md D26): a purr_tui grid on the real display, fed by the keyboard, the trackball and the touch panel.
 * The screens (purr_bk, purr_kitten) are host-tested; this is the thin layer that blits the changed cells and turns raw input into purr_tui events.
 * One screen at a time, on the calling task. Not LVGL: no LVGL object exists while this runs.
 */
#ifndef PURR_TUI_DEV_H
#define PURR_TUI_DEV_H

#include <stdint.h>

#include "purr_tui.h"
#include "purr_tui_ui.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    void (*draw)(void *ctx, purr_tui_t *t);                 /* draw the whole screen into the grid (the diff sends only what changed) */
    void (*event)(void *ctx, const purr_tui_event_t *ev);
    void (*tick)(void *ctx, uint32_t dt_ms);
    int (*done)(void *ctx);                                 /* 1 to leave the loop; may be NULL */
    void *ctx;
} purr_tui_dev_screen_t;

/* Brings the grid up on the kernel's display. 0 when ready, -1 if there is no display or no memory. Grid size follows the panel and the font. */
int purr_tui_dev_open(int small_font);
int purr_tui_dev_cols(void);
int purr_tui_dev_rows(void);
int purr_tui_dev_small(void);                              /* 1 when the cells are 8 by 8 (a small panel) */
/* Runs the screen until done() says so (or forever). Redraws about every 30 ms and reads input every 10 ms. */
void purr_tui_dev_run(const purr_tui_dev_screen_t *s);

#ifdef __cplusplus
}
#endif

#endif /* PURR_TUI_DEV_H */
