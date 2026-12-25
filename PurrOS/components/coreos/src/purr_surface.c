/* purr_surface.c - see purr_surface.h. */
#include "purr_surface.h"

#include <string.h>

void purr_surface_view(purr_surface_view_t *v, int sw, int sh, int pw, int ph)
{
    v->pw = pw;
    v->ph = ph;
    v->scale_down = 1;
    if ((sw > pw || sh > ph) && sw <= 2 * pw && sh <= 2 * ph) {
        v->scale_down = 2;
    }
    int dw = sw / v->scale_down, dh = sh / v->scale_down;
    v->off_x = (pw - dw) / 2;
    v->off_y = (ph - dh) / 2;
}

/* The average of four RGB565 pixels, channel by channel. */
static uint16_t avg4(uint16_t a, uint16_t b, uint16_t c, uint16_t d)
{
    uint32_t r = ((a >> 11) & 31) + ((b >> 11) & 31) + ((c >> 11) & 31) + ((d >> 11) & 31);
    uint32_t g = ((a >> 5) & 63) + ((b >> 5) & 63) + ((c >> 5) & 63) + ((d >> 5) & 63);
    uint32_t bl = (a & 31) + (b & 31) + (c & 31) + (d & 31);
    return (uint16_t)(((r >> 2) << 11) | ((g >> 2) << 5) | (bl >> 2));
}

int purr_surface_present(const purr_surface_t *s, const purr_surface_view_t *v, int x, int y, int w, int h, uint16_t *scratch, size_t scratch_px, purr_surface_blit_fn blit, void *ctx)
{
    if (s == NULL || s->px == NULL || v == NULL || scratch == NULL || blit == NULL || w <= 0 || h <= 0 || s->w <= 0 || s->h <= 0) {
        return PURR_SURFACE_BAD;
    }
    int k = v->scale_down == 2 ? 2 : 1;
    /* clip to the surface, and to whole blocks when it is halved */
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > s->w) { w = s->w - x; }
    if (y + h > s->h) { h = s->h - y; }
    if (w <= 0 || h <= 0) {
        return 0;
    }
    int sx0 = x - (x % k), sy0 = y - (y % k);
    int sx1 = x + w, sy1 = y + h;
    sx1 += (k - sx1 % k) % k;
    sy1 += (k - sy1 % k) % k;
    if (sx1 > s->w - s->w % k) { sx1 = s->w - s->w % k; }
    if (sy1 > s->h - s->h % k) { sy1 = s->h - s->h % k; }
    /* in display pixels */
    int dx0 = sx0 / k + v->off_x, dy0 = sy0 / k + v->off_y, dx1 = sx1 / k + v->off_x, dy1 = sy1 / k + v->off_y;
    int cx0 = dx0 < 0 ? 0 : dx0, cy0 = dy0 < 0 ? 0 : dy0, cx1 = dx1 > v->pw ? v->pw : dx1, cy1 = dy1 > v->ph ? v->ph : dy1;
    if (cx1 <= cx0 || cy1 <= cy0) {
        return 0;
    }
    int cw = cx1 - cx0;
    size_t rows = scratch_px / (size_t)cw;
    if (rows == 0) {
        return PURR_SURFACE_SCRATCH;
    }
    int blocks = 0;
    for (int dy = cy0; dy < cy1;) {
        int n = (int)rows < cy1 - dy ? (int)rows : cy1 - dy;
        for (int r = 0; r < n; r++) {
            int srow = (dy + r - v->off_y) * k;
            for (int c = 0; c < cw; c++) {
                int scol = (cx0 + c - v->off_x) * k;
                const uint16_t *p = s->px + (size_t)srow * (size_t)s->w + (size_t)scol;
                scratch[(size_t)r * (size_t)cw + (size_t)c] = k == 2 ? avg4(p[0], p[1], p[s->w], p[s->w + 1]) : p[0];
            }
        }
        if (blit(ctx, cx0, dy, cw, n, scratch) != 0) {
            return PURR_SURFACE_SINK;
        }
        blocks++;
        dy += n;
    }
    return blocks;
}

int purr_surface_blank(int dw, int dh, uint16_t *scratch, size_t scratch_px, purr_surface_blit_fn blit, void *ctx)
{
    if (scratch == NULL || blit == NULL || dw <= 0 || dh <= 0) {
        return PURR_SURFACE_BAD;
    }
    size_t rows = scratch_px / (size_t)dw;
    if (rows == 0) {
        return PURR_SURFACE_SCRATCH;
    }
    if (rows > (size_t)dh) {
        rows = (size_t)dh;
    }
    memset(scratch, 0, rows * (size_t)dw * sizeof(*scratch));
    int blocks = 0;
    for (int y = 0; y < dh; y += (int)rows) {
        int n = (int)rows < dh - y ? (int)rows : dh - y;
        if (blit(ctx, 0, y, dw, n, scratch) != 0) {
            return PURR_SURFACE_SINK;
        }
        blocks++;
    }
    return blocks;
}
