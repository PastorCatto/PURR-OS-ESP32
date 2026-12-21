/*
 * purr_tui_font.h - the bitmap fonts of the text UI (plan1.md D26): Unscii 8x8 and 8x16, code page 437 order.
 *
 * A glyph is `h` bytes, one per pixel row from the top; the high bit of a byte is the leftmost pixel (the width is always 8).
 */
#ifndef PURR_TUI_FONT_H
#define PURR_TUI_FONT_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    int w, h;                    /* the cell in pixels: 8 by 8 or 8 by 16 */
    const uint8_t *glyphs;       /* 256 glyphs of h bytes, indexed by the code page 437 character */
} purr_tui_font_t;

extern const purr_tui_font_t purr_tui_font_8x8;      /* the Waveshare 1.54 e-paper: 200 x 200 is 25 x 25 cells */
extern const purr_tui_font_t purr_tui_font_8x16;     /* the T-Deck Plus: 320 x 240 is 40 x 15 cells */

#ifdef __cplusplus
}
#endif

#endif /* PURR_TUI_FONT_H */
