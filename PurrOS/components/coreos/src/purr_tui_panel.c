/* See purr_tui_panel.h. */
#include "purr_tui_panel.h"

void purr_tui_panel_init(purr_tui_panel_t *p, purr_tui_blit_fn blit, void *ctx, const purr_tui_font_t *font, const purr_tui_theme_t *theme,
                         int x0, int y0, int max_chunk_px, uint16_t *scratch, int scratch_px)
{
    p->blit = blit;
    p->ctx = ctx;
    p->font = font;
    p->theme = theme;
    p->x0 = x0;
    p->y0 = y0;
    p->max_chunk_px = max_chunk_px;
    p->scratch = scratch;
    p->scratch_px = scratch_px;
    p->blits = 0;
    p->runs = 0;
    p->err = 0;
}

static void on_run(void *ctx, int x, int y, const purr_tui_cell_t *cells, int n)
{
    purr_tui_panel_t *p = ctx;
    if (p->err != 0) {
        return;                                          /* a failed flush stops sending; the rest is reported as failed below */
    }
    int w = n * p->font->w, h = p->font->h;
    if (p->scratch == NULL || w * h > p->scratch_px) {
        p->err = -1;
        return;
    }
    purr_tui_render_run(p->font, p->theme, cells, n, p->scratch);
    int px = p->x0 + x * p->font->w, py = p->y0 + y * p->font->h;
    int rows_per = h;
    if (p->max_chunk_px > 0 && w * h > p->max_chunk_px) {
        rows_per = p->max_chunk_px / w;                  /* whole pixel rows only */
        if (rows_per < 1) {
            rows_per = 1;                                /* a driver that wants less than one row gets one row at a time */
        }
    }
    for (int r = 0; r < h; r += rows_per) {
        int hh = h - r < rows_per ? h - r : rows_per;
        int rc = p->blit(p->ctx, px, py + r, w, hh, p->scratch + r * w);
        p->blits++;
        if (rc != 0) {
            p->err = rc;
            return;
        }
    }
    p->runs++;
}

int purr_tui_panel_flush(purr_tui_panel_t *p, purr_tui_t *t)
{
    p->err = 0;
    p->runs = 0;
    p->blits = 0;
    purr_tui_diff(t, on_run, p);
    if (p->err != 0) {
        purr_tui_invalidate(t);                          /* the diff already marked these cells shown: the next flush must send the whole grid again */
        return -1;
    }
    return p->runs;
}

int purr_tui_panel_repaint(purr_tui_panel_t *p, purr_tui_t *t)
{
    purr_tui_invalidate(t);
    return purr_tui_panel_flush(p, t);
}
