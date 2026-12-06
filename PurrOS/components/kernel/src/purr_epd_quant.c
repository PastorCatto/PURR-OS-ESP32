/* purr_epd_quant.c - see purr_epd_quant.h. */
#include "purr_epd_quant.h"

#include <stddef.h>

int purr_epd_level(uint16_t c)
{
    int r = (c >> 11) & 31, g = (c >> 5) & 63, b = c & 31;
    r = (r << 3) | (r >> 2);
    g = (g << 2) | (g >> 4);
    b = (b << 3) | (b >> 2);
    int lum = (r * 299 + g * 587 + b * 114) / 1000;      /* 0..255 */
    if (lum < 43) {
        return 0;
    }
    if (lum < 128) {
        return 1;
    }
    return lum < 213 ? 2 : 3;
}

void purr_epd_pack_set(uint8_t *packed, int x, int y, int level)
{
    if ((unsigned)x >= PURR_EPD_WIDTH || (unsigned)y >= PURR_EPD_HEIGHT) {
        return;
    }
    uint8_t *b = &packed[y * PURR_EPD_ROW_BYTES + (x >> 2)];
    int sh = (x & 3) * 2;
    *b = (uint8_t)((*b & ~(3u << sh)) | ((unsigned)(level & 3) << sh));
}

int purr_epd_pack_get(const uint8_t *packed, int x, int y)
{
    if ((unsigned)x >= PURR_EPD_WIDTH || (unsigned)y >= PURR_EPD_HEIGHT) {
        return 3;
    }
    return (packed[y * PURR_EPD_ROW_BYTES + (x >> 2)] >> ((x & 3) * 2)) & 3;
}

int purr_epd_pack_fill(uint8_t *packed, int x, int y, int w, int h, int level)
{
    int changed = 0;
    for (int yy = y < 0 ? 0 : y; yy < y + h && yy < PURR_EPD_HEIGHT; yy++) {
        for (int xx = x < 0 ? 0 : x; xx < x + w && xx < PURR_EPD_WIDTH; xx++) {
            if (purr_epd_pack_get(packed, xx, yy) != level) {
                purr_epd_pack_set(packed, xx, yy, level);
                changed = 1;
            }
        }
    }
    return changed;
}

int purr_epd_pack_blit(uint8_t *packed, int x, int y, int w, int h, const uint16_t *px)
{
    int changed = 0;
    for (int row = 0; row < h; row++) {
        int yy = y + row;
        if ((unsigned)yy >= PURR_EPD_HEIGHT) {
            continue;
        }
        for (int col = 0; col < w; col++) {
            int xx = x + col;
            if ((unsigned)xx >= PURR_EPD_WIDTH) {
                continue;
            }
            int level = purr_epd_level(px[row * w + col]);
            if (purr_epd_pack_get(packed, xx, yy) != level) {
                purr_epd_pack_set(packed, xx, yy, level);
                changed = 1;
            }
        }
    }
    return changed;
}

void purr_epd_to_mono(const uint8_t *packed, uint8_t *mono, int invert)
{
    for (int y = 0; y < PURR_EPD_HEIGHT; y++) {
        for (int bx = 0; bx < PURR_EPD_MONO_ROW; bx++) {
            uint8_t out = 0;
            for (int k = 0; k < 8; k++) {
                int white = purr_epd_pack_get(packed, bx * 8 + k, y) >= 2;
                out = (uint8_t)((out << 1) | (white ^ (invert != 0)));
            }
            mono[y * PURR_EPD_MONO_ROW + bx] = out;
        }
    }
}
