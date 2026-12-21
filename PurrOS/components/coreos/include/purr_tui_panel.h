/*
 * purr_tui_panel.h - the panel backend of the text UI (plan1.md D26): changed cells become pixels and go to a display.
 *
 * Plain C over a blit function the caller supplies (on the device: purr_display_v2_t.blit; in a host test: a mock panel), so the same code is tested on a PC.
 * Flushing takes the runs purr_tui_diff reports, renders each with purr_tui_render_run into the caller's scratch buffer and blits it. A run wider than the
 * driver wants in one call is cut into strips of whole pixel rows (a run's pixels are row-major with a stride of its width, so a strip is contiguous).
 * No heap: the scratch buffer is the caller's, at least cols * font width * font height pixels.
 */
#ifndef PURR_TUI_PANEL_H
#define PURR_TUI_PANEL_H

#include <stdint.h>

#include "purr_tui.h"
#include "purr_tui_font.h"
#include "purr_tui_render.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Sends a w by h block of RGB565 pixels to (x, y) on the panel. Returns 0 when it is sent, anything else on an error. */
typedef int (*purr_tui_blit_fn)(void *ctx, int x, int y, int w, int h, const uint16_t *pixels);

typedef struct {
    purr_tui_blit_fn blit;
    void *ctx;
    const purr_tui_font_t *font;
    const purr_tui_theme_t *theme;
    int x0, y0;                         /* where the grid's top-left cell sits on the panel (a grid smaller than the panel is centred by the caller) */
    int max_chunk_px;                   /* the most pixels one blit call may carry (the driver's max_chunk_pixels); 0 for no limit */
    uint16_t *scratch;                  /* caller-owned */
    int scratch_px;                     /* its size in pixels: at least cols * font->w * font->h */
    /* what happened (for the tests and the log) */
    int blits;                          /* blit calls made */
    int runs;                           /* changed runs flushed */
    int err;                            /* the first blit error, 0 for none */
} purr_tui_panel_t;

void purr_tui_panel_init(purr_tui_panel_t *p, purr_tui_blit_fn blit, void *ctx, const purr_tui_font_t *font, const purr_tui_theme_t *theme,
                         int x0, int y0, int max_chunk_px, uint16_t *scratch, int scratch_px);

/* Sends every cell that changed since the last flush. Returns how many runs it sent, or -1 when the scratch buffer is too small or a blit failed (p->err
 * has the blit's code). After a failure the whole grid is marked changed, so the next call sends everything again. */
int purr_tui_panel_flush(purr_tui_panel_t *p, purr_tui_t *t);

/* Sends the whole grid, whatever changed (after a screen was off, a theme change, or any doubt). */
int purr_tui_panel_repaint(purr_tui_panel_t *p, purr_tui_t *t);

#ifdef __cplusplus
}
#endif

#endif /* PURR_TUI_PANEL_H */
