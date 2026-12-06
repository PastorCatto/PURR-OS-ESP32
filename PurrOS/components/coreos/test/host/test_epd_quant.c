/* The four shades of the Waveshare e-paper screen (kernel/src/purr_epd_quant.c): the exact palette, the rounding of other colours, the packed layout the fast driver reads,
 * clipping, change detection and the black and white bitmap. */
#include <stdio.h>
#include <string.h>

#include "testkit.h"
#include "purr_epd_quant.h"

#define RGB(r, g, b) ((uint16_t)((((r) >> 3) << 11) | (((g) >> 2) << 5) | ((b) >> 3)))

int main(void)
{
    /* the four palette colours are exactly their shades */
    for (int l = 0; l < 4; l++) {
        CHECK(purr_epd_level(PURR_EPD_RGB(l)) == l);
    }
    /* the colours of the iPod look: ink text is black, the accent blue of a chosen row is dark grey, its lighter half is light grey, white stays white */
    CHECK(purr_epd_level(RGB(0x15, 0x17, 0x1C)) == 0);
    CHECK(purr_epd_level(RGB(0x24, 0x68, 0xB6)) == 1);
    CHECK(purr_epd_level(RGB(0x7C, 0xC3, 0xF2)) == 2);
    CHECK(purr_epd_level(RGB(0xFF, 0xFF, 0xFF)) == 3);
    CHECK(purr_epd_level(RGB(0xE3, 0xE6, 0xEA)) == 3);        /* a hairline on white vanishes: the e-paper UI draws its rules in light grey itself */

    static uint8_t packed[PURR_EPD_PACKED_BYTES];
    memset(packed, 0xFF, sizeof(packed));                      /* all white */
    CHECK(purr_epd_pack_get(packed, 0, 0) == 3 && purr_epd_pack_get(packed, 199, 199) == 3);

    /* the layout the driver reads: four pixels a byte, the leftmost in the low bits, 50 bytes a row */
    purr_epd_pack_set(packed, 1, 0, 0);
    CHECK(packed[0] == 0xF3);
    purr_epd_pack_set(packed, 3, 2, 1);
    CHECK(packed[2 * 50 + 0] == (uint8_t)((0xFFu & ~(3u << 6)) | (1u << 6)));
    CHECK(purr_epd_pack_get(packed, 3, 2) == 1);

    /* out of the screen: nothing happens, white comes back */
    purr_epd_pack_set(packed, -1, 0, 0);
    purr_epd_pack_set(packed, 200, 0, 0);
    purr_epd_pack_set(packed, 0, 200, 0);
    CHECK(purr_epd_pack_get(packed, -1, 0) == 3 && purr_epd_pack_get(packed, 200, 5) == 3);

    /* a fill reports whether it changed anything, and is clipped */
    memset(packed, 0xFF, sizeof(packed));
    CHECK(purr_epd_pack_fill(packed, 10, 10, 5, 5, 0) == 1);
    CHECK(purr_epd_pack_fill(packed, 10, 10, 5, 5, 0) == 0);
    CHECK(purr_epd_pack_get(packed, 14, 14) == 0 && purr_epd_pack_get(packed, 15, 14) == 3);
    CHECK(purr_epd_pack_fill(packed, 195, 195, 20, 20, 2) == 1);
    CHECK(purr_epd_pack_get(packed, 199, 199) == 2);
    CHECK(purr_epd_pack_fill(packed, -5, -5, 8, 8, 1) == 1);
    CHECK(purr_epd_pack_get(packed, 0, 0) == 1 && purr_epd_pack_get(packed, 2, 2) == 1 && purr_epd_pack_get(packed, 3, 3) == 3);

    /* a blit of RGB565 pixels */
    uint16_t px[6] = {PURR_EPD_RGB(0), PURR_EPD_RGB(1), PURR_EPD_RGB(2), PURR_EPD_RGB(3), PURR_EPD_RGB(0), PURR_EPD_RGB(2)};
    CHECK(purr_epd_pack_blit(packed, 100, 100, 3, 2, px) == 1);
    CHECK(purr_epd_pack_get(packed, 100, 100) == 0 && purr_epd_pack_get(packed, 101, 100) == 1 && purr_epd_pack_get(packed, 102, 100) == 2);
    CHECK(purr_epd_pack_get(packed, 100, 101) == 3 && purr_epd_pack_get(packed, 101, 101) == 0 && purr_epd_pack_get(packed, 102, 101) == 2);
    CHECK(purr_epd_pack_blit(packed, 100, 100, 3, 2, px) == 0);
    CHECK(purr_epd_pack_blit(packed, 199, 199, 3, 2, px) == 1);             /* clipped to the one pixel that is on the screen */
    CHECK(purr_epd_pack_get(packed, 199, 199) == 0);

    /* the black and white bitmap: light grey and white are white (a set bit), the leftmost pixel in the high bit */
    memset(packed, 0xFF, sizeof(packed));
    static uint8_t mono[PURR_EPD_MONO_BYTES];
    purr_epd_to_mono(packed, mono, 0);
    CHECK(mono[0] == 0xFF && mono[PURR_EPD_MONO_BYTES - 1] == 0xFF);
    purr_epd_pack_set(packed, 0, 0, 0);
    purr_epd_pack_set(packed, 9, 0, 1);
    purr_epd_pack_set(packed, 10, 0, 2);                                      /* light grey stays white */
    purr_epd_to_mono(packed, mono, 0);
    CHECK(mono[0] == 0x7F);                                                   /* pixel 0 black: the high bit clear */
    CHECK(mono[1] == 0xBF);                                                   /* pixel 9 (bit 1 of byte 1) black */
    purr_epd_to_mono(packed, mono, 1);
    CHECK(mono[0] == 0x80 && mono[2] == 0x00);                                /* inverted: everything swaps */

    TK_DONE("epd_quant");
}
