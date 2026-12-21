/*
 * purr_tui_render.h - cells to pixels (plan1.md D26). Pure functions over a font and a theme; a backend blits what they produce.
 */
#ifndef PURR_TUI_RENDER_H
#define PURR_TUI_RENDER_H

#include <stdint.h>

#include "purr_tui.h"
#include "purr_tui_font.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Draws n cells of one row into out, a block of (n * font->w) x font->h RGB565 pixels with a stride of n * font->w. This is one blit for a changed run
 * (purr_tui_diff hands the runs over). */
void purr_tui_render_run(const purr_tui_font_t *font, const purr_tui_theme_t *theme, const purr_tui_cell_t *cells, int n, uint16_t *out);

/* Draws the whole grid into a frame buffer of (cols * font->w) x (rows * font->h) pixels, stride cols * font->w. */
void purr_tui_render_all(const purr_tui_t *t, const purr_tui_font_t *font, const purr_tui_theme_t *theme, uint16_t *fb);

#ifdef __cplusplus
}
#endif

#endif /* PURR_TUI_RENDER_H */
