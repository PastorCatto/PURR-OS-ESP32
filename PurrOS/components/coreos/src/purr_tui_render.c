#include "purr_tui_render.h"

void purr_tui_render_run(const purr_tui_font_t *font, const purr_tui_theme_t *theme, const purr_tui_cell_t *cells, int n, uint16_t *out)
{
    int stride = n * font->w;
    for (int i = 0; i < n; i++) {
        uint16_t fg = theme->rgb565[PURR_TUI_FG(cells[i].attr)], bg = theme->rgb565[PURR_TUI_BG(cells[i].attr)];
        const uint8_t *g = font->glyphs + (size_t)cells[i].ch * (size_t)font->h;
        for (int row = 0; row < font->h; row++) {
            uint16_t *px = out + row * stride + i * font->w;
            for (int col = 0; col < font->w; col++) {
                px[col] = (g[row] & (0x80 >> col)) ? fg : bg;
            }
        }
    }
}

void purr_tui_render_all(const purr_tui_t *t, const purr_tui_font_t *font, const purr_tui_theme_t *theme, uint16_t *fb)
{
    int stride = t->cols * font->w;
    for (int y = 0; y < t->rows; y++) {
        /* a row at a time into a strip of the frame buffer: render_run writes (n*w) x h with its own stride, which here is the same stride */
        purr_tui_render_run(font, theme, &t->front[y * t->cols], t->cols, fb + (size_t)y * font->h * stride);
    }
}
