/* The full-screen surface presenter (purr_surface.c): placement on a panel (centred, halved when it is up to twice the panel, cropped otherwise), clipping, the block size the scratch buffer allows,
 * and a display that refuses. */
#include <stdio.h>
#include <string.h>

#include "testkit.h"
#include "purr_surface.h"

#define PW 320
#define PH 240
static uint16_t panel[PW * PH];
static int blits;

static int sink(void *ctx, int x, int y, int w, int h, const uint16_t *px)
{
    int *fail_at = ctx;
    blits++;
    if (fail_at != NULL && blits == *fail_at) {
        return -1;
    }
    for (int j = 0; j < h; j++) {
        for (int i = 0; i < w; i++) {
            CHECK(x + i >= 0 && x + i < PW && y + j >= 0 && y + j < PH);          /* never writes outside the display */
            panel[(y + j) * PW + x + i] = px[j * w + i];
        }
    }
    return 0;
}

static void clear(void) { memset(panel, 0, sizeof(panel)); blits = 0; }

int main(void)
{
    static uint16_t src[640 * 400];
    static uint16_t scratch[PW * 16];
    purr_surface_view_t v;

    /* 320 x 200 on 320 x 240: one to one, centred (20 rows above and below) */
    purr_surface_view(&v, 320, 200, PW, PH);
    CHECK_EQ(v.scale_down, 1);
    CHECK_EQ(v.off_x, 0);
    CHECK_EQ(v.off_y, 20);
    for (int i = 0; i < 320 * 200; i++) src[i] = (uint16_t)(i % 251 + 1);
    purr_surface_t s = {src, 320, 200};
    clear();
    int n = purr_surface_present(&s, &v, 0, 0, 320, 200, scratch, sizeof(scratch) / sizeof(scratch[0]), sink, NULL);
    CHECK_EQ(n, 13);                                                              /* 200 rows, 16 at a time */
    CHECK_EQ(panel[19 * PW], 0);                                                  /* above the picture: untouched */
    CHECK_EQ(panel[20 * PW], src[0]);
    CHECK_EQ(panel[219 * PW + 319], src[199 * 320 + 319]);
    CHECK_EQ(panel[220 * PW], 0);

    /* a small changed rectangle goes to the right place and nothing else is written */
    clear();
    n = purr_surface_present(&s, &v, 10, 5, 4, 3, scratch, sizeof(scratch) / sizeof(scratch[0]), sink, NULL);
    CHECK_EQ(n, 1);
    CHECK_EQ(panel[(20 + 5) * PW + 10], src[5 * 320 + 10]);
    CHECK_EQ(panel[(20 + 7) * PW + 13], src[7 * 320 + 13]);
    CHECK_EQ(panel[(20 + 8) * PW + 10], 0);
    CHECK_EQ(panel[(20 + 5) * PW + 14], 0);

    /* clipping: a rectangle that hangs over the surface is cut, one fully outside writes nothing */
    clear();
    CHECK(purr_surface_present(&s, &v, 300, 190, 100, 100, scratch, sizeof(scratch) / sizeof(scratch[0]), sink, NULL) >= 1);
    CHECK_EQ(panel[(20 + 199) * PW + 319], src[199 * 320 + 319]);
    clear();
    CHECK_EQ(purr_surface_present(&s, &v, 400, 0, 10, 10, scratch, sizeof(scratch) / sizeof(scratch[0]), sink, NULL), 0);
    CHECK_EQ(blits, 0);
    CHECK_EQ(purr_surface_present(&s, &v, -50, -50, 60, 60, scratch, sizeof(scratch) / sizeof(scratch[0]), sink, NULL) >= 1, 1);

    /* 640 x 400 (Doom's default size) on the panel: halved to 320 x 200, each pixel the average of a 2 by 2 block, centred */
    purr_surface_view(&v, 640, 400, PW, PH);
    CHECK_EQ(v.scale_down, 2);
    CHECK_EQ(v.off_y, 20);
    for (int i = 0; i < 640 * 400; i++) src[i] = 0;
    src[0] = (uint16_t)(31 << 11);                 /* one pure red pixel in the first block: a quarter of the red */
    s = (purr_surface_t){src, 640, 400};
    clear();
    n = purr_surface_present(&s, &v, 0, 0, 640, 400, scratch, sizeof(scratch) / sizeof(scratch[0]), sink, NULL);
    CHECK(n > 0);
    CHECK_EQ(panel[20 * PW], (uint16_t)(7 << 11));                                 /* 31 / 4 = 7 */
    CHECK_EQ(panel[20 * PW + 1], 0);

    /* a surface bigger than twice the panel is cropped, not scaled */
    purr_surface_view(&v, 800, 600, PW, PH);
    CHECK_EQ(v.scale_down, 1);
    CHECK_EQ(v.off_x, (PW - 800) / 2);

    /* the scratch buffer limits the block: one row of 320 needs 320 pixels; less is refused */
    purr_surface_view(&v, 320, 200, PW, PH);
    s = (purr_surface_t){src, 320, 200};
    CHECK_EQ(purr_surface_present(&s, &v, 0, 0, 320, 200, scratch, 100, sink, NULL), PURR_SURFACE_SCRATCH);

    /* a display that refuses ends the present with an error */
    clear();
    int fail_at = 3;
    CHECK_EQ(purr_surface_present(&s, &v, 0, 0, 320, 200, scratch, sizeof(scratch) / sizeof(scratch[0]), sink, &fail_at), PURR_SURFACE_SINK);
    CHECK_EQ(blits, 3);

    /* nothing to draw from */
    CHECK_EQ(purr_surface_present(NULL, &v, 0, 0, 1, 1, scratch, 1000, sink, NULL), PURR_SURFACE_BAD);
    CHECK_EQ(purr_surface_present(&s, &v, 0, 0, 0, 5, scratch, 1000, sink, NULL), PURR_SURFACE_BAD);

    /* blanking a display: every pixel, once, in blocks of as many rows as the scratch holds */
    memset(panel, 0xFF, sizeof(panel));
    blits = 0;
    CHECK_EQ(purr_surface_blank(PW, PH, scratch, sizeof(scratch) / sizeof(scratch[0]), sink, NULL), 15);      /* 240 rows, 16 at a time */
    CHECK_EQ(blits, 15);
    int lit = 0;
    for (int i = 0; i < PW * PH; i++) lit += panel[i] != 0;
    CHECK_EQ(lit, 0);
    CHECK_EQ(purr_surface_blank(PW, 5, scratch, sizeof(scratch) / sizeof(scratch[0]), sink, NULL), 1);       /* shorter than one block */
    CHECK_EQ(purr_surface_blank(PW, PH, scratch, PW - 1, sink, NULL), PURR_SURFACE_SCRATCH);                /* not even one row */
    CHECK_EQ(purr_surface_blank(0, PH, scratch, 1000, sink, NULL), PURR_SURFACE_BAD);
    fail_at = 2;
    blits = 0;
    CHECK_EQ(purr_surface_blank(PW, PH, scratch, sizeof(scratch) / sizeof(scratch[0]), sink, &fail_at), PURR_SURFACE_SINK);
    CHECK_EQ(blits, 2);
    TK_DONE("surface");
}
