/*
 * purr_epd_quant.h - the four shades of the Waveshare e-paper screen (plan3.md, Release 1.2, W2): how a colour becomes one of black, dark grey, light grey and white, and
 * how the screen is kept as a packed two-bit image from which the fast driver (third_party/esp32-ws154) makes whatever its mode needs. Plain C, no ESP-IDF: tested on the host.
 *
 * The packed image is the one the driver's grayscale planner takes: 200 x 200 pixels, four to a byte, the leftmost pixel in the low two bits, rows of 50 bytes. A shade is
 * 0 black, 1 dark grey, 2 light grey, 3 white (the driver's own numbering: its black-and-white bitmaps are shade 0 and shade 3).
 */
#ifndef PURR_EPD_QUANT_H
#define PURR_EPD_QUANT_H

#include <stdint.h>

#define PURR_EPD_WIDTH        200
#define PURR_EPD_HEIGHT       200
#define PURR_EPD_ROW_BYTES    (PURR_EPD_WIDTH / 4)                 /* 50: the packed rows */
#define PURR_EPD_PACKED_BYTES (PURR_EPD_ROW_BYTES * PURR_EPD_HEIGHT)  /* 10000 */
#define PURR_EPD_MONO_ROW     (PURR_EPD_WIDTH / 8)                 /* 25: the black and white rows */
#define PURR_EPD_MONO_BYTES   (PURR_EPD_MONO_ROW * PURR_EPD_HEIGHT)   /* 5000 */

#define PURR_EPD_K 0
#define PURR_EPD_D 1
#define PURR_EPD_L 2
#define PURR_EPD_W3 3

/* The RGB565 colour that is exactly shade `level` (0..3): what a drawing routine for this screen uses, so that nothing depends on rounding. */
#define PURR_EPD_RGB(level) ((uint16_t)((level) == 0 ? 0x0000 : (level) == 1 ? 0x52AA : (level) == 2 ? 0xAD55 : 0xFFFF))

/* The shade of any RGB565 colour: its brightness (0.299 R + 0.587 G + 0.114 B) rounded to the nearest of 0, 85, 170 and 255. */
int purr_epd_level(uint16_t rgb565);

void purr_epd_pack_set(uint8_t *packed, int x, int y, int level);            /* out of the screen: ignored */
int purr_epd_pack_get(const uint8_t *packed, int x, int y);                  /* out of the screen: white */
/* Fills a rectangle (clipped); returns 1 if any pixel changed. */
int purr_epd_pack_fill(uint8_t *packed, int x, int y, int w, int h, int level);
/* Copies a w by h rectangle of RGB565 pixels (clipped); returns 1 if any pixel changed. */
int purr_epd_pack_blit(uint8_t *packed, int x, int y, int w, int h, const uint16_t *px);

/* The black and white bitmap of the standard mode: 1 bit a pixel, the leftmost pixel in the high bit, a set bit is white (the panel's own order). Light grey and white are
 * white, dark grey and black are black; `invert` swaps them (a mostly black screen costs the panel more than a mostly white one). */
void purr_epd_to_mono(const uint8_t *packed, uint8_t *mono, int invert);

#endif
