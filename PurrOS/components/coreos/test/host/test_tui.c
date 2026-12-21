/* The text UI grid (purr_tui.c): painting with clipping, the changed-run report, the serial backend's exact bytes, and the code page 437 mapping. */
#include <stdio.h>
#include <string.h>

#include "testkit.h"
#include "purr_tui.h"
#include "purr_tui_font.h"
#include "purr_tui_render.h"

#define A(fg, bg) PURR_TUI_ATTR(fg, bg)

typedef struct { int runs; int cells; int xs[16], ys[16], ns[16]; } rec_t;

static void on_run(void *ctx, int x, int y, const purr_tui_cell_t *c, int n)
{
    rec_t *r = ctx;
    (void)c;
    if (r->runs < 16) {
        r->xs[r->runs] = x;
        r->ys[r->runs] = y;
        r->ns[r->runs] = n;
    }
    r->runs++;
    r->cells += n;
}

static purr_tui_cell_t g_front[PURR_TUI_MAX_COLS * PURR_TUI_MAX_ROWS], g_shown[PURR_TUI_MAX_COLS * PURR_TUI_MAX_ROWS];

static const purr_tui_cell_t *at(const purr_tui_t *t, int x, int y) { return &t->front[y * t->cols + x]; }

int main(void)
{
    purr_tui_t t;

    /* init: sizes clamp, buffers are required */
    CHECK_EQ(purr_tui_init(&t, 40, 15, NULL, g_shown), -1);
    CHECK_EQ(purr_tui_init(&t, 40, 15, g_front, g_shown), 0);
    CHECK(t.cols == 40 && t.rows == 15);
    CHECK_EQ(purr_tui_init(&t, 500, 0, g_front, g_shown), 0);
    CHECK(t.cols == PURR_TUI_MAX_COLS && t.rows == 1);
    CHECK_EQ(purr_tui_init(&t, 40, 15, g_front, g_shown), 0);
    CHECK(at(&t, 0, 0)->ch == ' ' && at(&t, 39, 14)->attr == A(PURR_TUI_LGREY, PURR_TUI_BLACK));
    CHECK_EQ(A(PURR_TUI_YELLOW, PURR_TUI_BLUE), 0x1E);
    CHECK(PURR_TUI_FG(0x1E) == PURR_TUI_YELLOW && PURR_TUI_BG(0x1E) == PURR_TUI_BLUE);

    /* put and text clip to the grid and never touch the neighbours */
    purr_tui_put(&t, -1, 0, 'x', 7);
    purr_tui_put(&t, 40, 0, 'x', 7);
    purr_tui_put(&t, 0, -1, 'x', 7);
    purr_tui_put(&t, 0, 15, 'x', 7);
    CHECK_EQ(memcmp(at(&t, 0, 0), &(purr_tui_cell_t){' ', A(PURR_TUI_LGREY, PURR_TUI_BLACK)}, sizeof(purr_tui_cell_t)), 0);
    CHECK_EQ(purr_tui_text(&t, 36, 2, "ABCDEFG", 0x1F), 4);                       /* stops at the right edge */
    CHECK(at(&t, 36, 2)->ch == 'A' && at(&t, 39, 2)->ch == 'D' && at(&t, 35, 2)->ch == ' ');
    CHECK_EQ(purr_tui_text(&t, -2, 3, "WXYZ", 0x1F), 4);                         /* a start left of 0 clips the first two, the rest land at 0 and 1 */
    CHECK(at(&t, 0, 3)->ch == 'Y' && at(&t, 1, 3)->ch == 'Z');
    CHECK_EQ(purr_tui_text(&t, 0, 20, "no", 7), 0);                              /* a row off the grid writes nothing */
    CHECK_EQ(purr_tui_text_n(&t, 0, 4, "abcdef", 3, 7), 3);
    CHECK(at(&t, 2, 4)->ch == 'c' && at(&t, 3, 4)->ch == ' ');
    CHECK_EQ(purr_tui_text(&t, 0, 5, NULL, 7), 0);

    /* clear, fill */
    purr_tui_clear(&t, A(PURR_TUI_WHITE, PURR_TUI_BLUE));
    CHECK(at(&t, 20, 7)->ch == ' ' && at(&t, 20, 7)->attr == A(PURR_TUI_WHITE, PURR_TUI_BLUE));
    purr_tui_fill(&t, (purr_tui_rect_t){38, 13, 10, 10}, '#', 5);                 /* a rectangle that runs off the corner */
    CHECK(at(&t, 39, 14)->ch == '#' && at(&t, 38, 13)->ch == '#' && at(&t, 37, 13)->ch == ' ');

    /* boxes: single, double, too small */
    purr_tui_clear(&t, 7);
    purr_tui_box(&t, (purr_tui_rect_t){2, 1, 6, 4}, 0, 9);
    CHECK(at(&t, 2, 1)->ch == PURR_TUI_TL && at(&t, 7, 1)->ch == PURR_TUI_TR && at(&t, 2, 4)->ch == PURR_TUI_BL && at(&t, 7, 4)->ch == PURR_TUI_BR);
    CHECK(at(&t, 4, 1)->ch == PURR_TUI_HLINE && at(&t, 4, 4)->ch == PURR_TUI_HLINE && at(&t, 2, 2)->ch == PURR_TUI_VLINE && at(&t, 7, 3)->ch == PURR_TUI_VLINE);
    CHECK(at(&t, 4, 2)->ch == ' ' && at(&t, 3, 2)->attr == 7);                      /* the inside is left alone */
    purr_tui_box(&t, (purr_tui_rect_t){10, 1, 4, 3}, 1, 9);
    CHECK(at(&t, 10, 1)->ch == PURR_TUI_DTL && at(&t, 13, 3)->ch == PURR_TUI_DBR && at(&t, 11, 1)->ch == PURR_TUI_DHLINE && at(&t, 10, 2)->ch == PURR_TUI_DVLINE);
    purr_tui_box(&t, (purr_tui_rect_t){20, 1, 1, 5}, 0, 9);
    CHECK(at(&t, 20, 1)->ch == ' ');                                               /* narrower than 2 draws nothing */

    /* the drop shadow: right column from one row down, bottom row up to the corner, characters kept */
    purr_tui_clear(&t, 7);
    purr_tui_text(&t, 8, 5, "abcdef", 7);
    purr_tui_shadow(&t, (purr_tui_rect_t){2, 2, 4, 3});
    CHECK(at(&t, 6, 3)->attr == A(PURR_TUI_DGREY, PURR_TUI_BLACK) && at(&t, 6, 5)->attr == A(PURR_TUI_DGREY, PURR_TUI_BLACK));    /* x = 2+4, rows 3 to 5 */
    CHECK(at(&t, 6, 2)->attr == 7);                                                 /* the row of the top edge has no shadow */
    CHECK(at(&t, 3, 5)->attr == A(PURR_TUI_DGREY, PURR_TUI_BLACK) && at(&t, 5, 5)->attr == A(PURR_TUI_DGREY, PURR_TUI_BLACK) && at(&t, 2, 5)->attr == 7);
    CHECK(at(&t, 2, 3)->attr == 7);                                                 /* the box itself is untouched */
    purr_tui_text(&t, 0, 14, "edge", 7);
    purr_tui_shadow(&t, (purr_tui_rect_t){36, 12, 4, 3});                           /* shadow off the right and bottom edge: clipped, no crash */
    CHECK(at(&t, 39, 14)->attr == 7);

    /* the progress bar */
    purr_tui_clear(&t, 7);
    purr_tui_hbar(&t, 0, 0, 10, 50, 100, 7);
    CHECK(at(&t, 4, 0)->ch == PURR_TUI_FULL && at(&t, 5, 0)->ch == PURR_TUI_LIGHT);
    purr_tui_hbar(&t, 0, 1, 10, 0, 100, 7);
    CHECK(at(&t, 0, 1)->ch == PURR_TUI_LIGHT);
    purr_tui_hbar(&t, 0, 2, 10, 100, 100, 7);
    CHECK(at(&t, 9, 2)->ch == PURR_TUI_FULL);
    purr_tui_hbar(&t, 0, 3, 10, 999, 100, 7);                                       /* over the maximum fills it */
    CHECK(at(&t, 9, 3)->ch == PURR_TUI_FULL);
    purr_tui_hbar(&t, 0, 4, 10, 5, 0, 7);                                           /* a zero maximum is empty, not a division by zero */
    CHECK(at(&t, 0, 4)->ch == PURR_TUI_LIGHT);
    purr_tui_hbar(&t, 0, 5, 10, 99, 100, 7);
    CHECK(at(&t, 8, 5)->ch == PURR_TUI_FULL && at(&t, 9, 5)->ch == PURR_TUI_LIGHT);

    /* the changed-run report */
    rec_t r;
    purr_tui_init(&t, 10, 3, g_front, g_shown);
    memset(&r, 0, sizeof(r));
    CHECK_EQ(purr_tui_diff(&t, on_run, &r), 3);                                    /* a fresh grid reports every cell once: one run per row */
    CHECK(r.cells == 30 && r.ns[0] == 10 && r.ys[2] == 2);
    memset(&r, 0, sizeof(r));
    CHECK_EQ(purr_tui_diff(&t, on_run, &r), 0);                                    /* and nothing the second time */
    purr_tui_put(&t, 3, 1, 'a', 7);
    purr_tui_put(&t, 4, 1, 'b', 7);
    purr_tui_put(&t, 7, 1, 'c', 7);
    purr_tui_put(&t, 0, 2, 'd', 7);
    memset(&r, 0, sizeof(r));
    CHECK_EQ(purr_tui_diff(&t, on_run, &r), 3);                                    /* 'ab' together, 'c' apart, 'd' on the next row */
    CHECK(r.xs[0] == 3 && r.ys[0] == 1 && r.ns[0] == 2 && r.xs[1] == 7 && r.ns[1] == 1 && r.xs[2] == 0 && r.ys[2] == 2);
    purr_tui_put(&t, 3, 1, 'a', 7);                                                 /* the same value again is not a change */
    memset(&r, 0, sizeof(r));
    CHECK_EQ(purr_tui_diff(&t, on_run, &r), 0);
    purr_tui_put(&t, 3, 1, 'a', 9);                                                 /* a colour change alone is */
    CHECK_EQ(purr_tui_diff(&t, on_run, &r), 1);
    purr_tui_invalidate(&t);
    memset(&r, 0, sizeof(r));
    CHECK_EQ(purr_tui_diff(&t, on_run, &r), 3);
    CHECK_EQ(purr_tui_diff(&t, NULL, NULL), 0);                                    /* a null callback still commits */

    /* the serial backend: exact bytes */
    char buf[512];
    purr_tui_init(&t, 4, 2, g_front, g_shown);
    purr_tui_clear(&t, A(PURR_TUI_LGREY, PURR_TUI_BLACK));
    CHECK_EQ(purr_tui_ansi(&t, buf, sizeof(buf), 0) > 0, 1);                       /* the first call paints everything */
    CHECK_EQ(purr_tui_ansi(&t, buf, sizeof(buf), 0), 0);                           /* nothing left: no bytes, not even a reset */
    purr_tui_put(&t, 1, 0, 'A', A(PURR_TUI_YELLOW, PURR_TUI_BLUE));
    purr_tui_put(&t, 2, 0, PURR_TUI_FULL, A(PURR_TUI_YELLOW, PURR_TUI_BLUE));
    int n = purr_tui_ansi(&t, buf, sizeof(buf), 0);
    /* cursor to row 1 col 2; yellow (bright brown = ANSI 3) is 93, blue is 44; 'A'; the block U+2588; reset */
    const char *want = "\x1b[1;2H\x1b[93;44mA\xE2\x96\x88\x1b[0m";
    CHECK_EQ(n, (int)strlen(want));
    CHECK_EQ(memcmp(buf, want, strlen(want)), 0);
    purr_tui_put(&t, 0, 1, 'x', A(PURR_TUI_BLACK, PURR_TUI_LGREY));
    purr_tui_put(&t, 3, 1, 'y', A(PURR_TUI_BLACK, PURR_TUI_LGREY));               /* two runs, the same colour: one colour code, one cursor move each */
    n = purr_tui_ansi(&t, buf, sizeof(buf), 0);
    want = "\x1b[2;1H\x1b[30;47mx\x1b[2;4Hy\x1b[0m";
    CHECK_EQ(n, (int)strlen(want));
    CHECK_EQ(memcmp(buf, want, strlen(want)), 0);
    purr_tui_put(&t, 0, 0, 'q', 7);                                                 /* red on the second column: DOS red is ANSI 31, bright red 91 */
    purr_tui_put(&t, 1, 0, 'r', A(PURR_TUI_RED, PURR_TUI_BLACK));
    purr_tui_put(&t, 2, 0, 's', A(PURR_TUI_LRED, PURR_TUI_CYAN));
    n = purr_tui_ansi(&t, buf, sizeof(buf), 0);
    want = "\x1b[1;1H\x1b[37;40mq\x1b[31;40mr\x1b[91;46ms\x1b[0m";
    CHECK_EQ(n, (int)strlen(want));
    CHECK_EQ(memcmp(buf, want, strlen(want)), 0);

    /* a buffer too small: -1, and the same changes come again */
    purr_tui_put(&t, 0, 0, 'Z', 7);
    CHECK_EQ(purr_tui_ansi(&t, buf, 5, 0), -1);
    n = purr_tui_ansi(&t, buf, sizeof(buf), 0);
    CHECK(n > 0 && strstr(buf, "Z") != NULL);
    CHECK_EQ(purr_tui_ansi(&t, buf, sizeof(buf), 0), 0);

    /* full: clears the terminal and reports every cell; a too-small buffer afterwards keeps the grid pending */
    n = purr_tui_ansi(&t, buf, sizeof(buf), 1);
    CHECK(n > 8 && memcmp(buf, "\x1b[2J", 4) == 0);
    CHECK_EQ(purr_tui_ansi(&t, buf, 10, 1), -1);
    CHECK(purr_tui_ansi(&t, buf, sizeof(buf), 0) == 0);                            /* the failed full call changed nothing: still all shown */
    purr_tui_invalidate(&t);
    CHECK_EQ(purr_tui_ansi(&t, buf, 10, 0), -1);
    CHECK(purr_tui_ansi(&t, buf, sizeof(buf), 0) > 8);                             /* and the invalidation survived the failed call */

    /* code page 437 to UTF-8 */
    char u[4];
    CHECK_EQ(purr_tui_cp437_to_utf8('A', u), 1);
    CHECK(u[0] == 'A');
    CHECK_EQ(purr_tui_cp437_to_utf8(0, u), 1);
    CHECK(u[0] == ' ');
    CHECK_EQ(purr_tui_cp437_to_utf8(PURR_TUI_HLINE, u), 3);
    CHECK(memcmp(u, "\xE2\x94\x80", 3) == 0);                                       /* U+2500 */
    CHECK_EQ(purr_tui_cp437_to_utf8(PURR_TUI_DTL, u), 3);
    CHECK(memcmp(u, "\xE2\x95\x94", 3) == 0);                                       /* U+2554 */
    CHECK_EQ(purr_tui_cp437_to_utf8(PURR_TUI_DARK, u), 3);
    CHECK(memcmp(u, "\xE2\x96\x93", 3) == 0);                                       /* U+2593 */
    CHECK_EQ(purr_tui_cp437_to_utf8(PURR_TUI_UP, u), 3);
    CHECK(memcmp(u, "\xE2\x86\x91", 3) == 0);                                       /* U+2191 */
    CHECK_EQ(purr_tui_cp437_to_utf8(0xF8, u), 2);
    CHECK(memcmp(u, "\xC2\xB0", 2) == 0);                                           /* the degree sign */
    CHECK_EQ(purr_tui_cp437_to_utf8(0x80, u), 1);
    CHECK(u[0] == '?');                                                             /* not in the set: a question mark */
    for (int c = 0xB0; c <= 0xDF; c++) {                                            /* every box and block character maps to a 3-byte U+25xx */
        CHECK_EQ(purr_tui_cp437_to_utf8((uint8_t)c, u), 3);
        CHECK((unsigned char)u[0] == 0xE2 && ((unsigned char)u[1] == 0x94 || (unsigned char)u[1] == 0x95 || (unsigned char)u[1] == 0x96));
    }

    /* themes */
    CHECK_EQ(purr_tui_theme_dos.rgb565[PURR_TUI_BLACK], 0);
    CHECK_EQ(purr_tui_theme_dos.rgb565[PURR_TUI_WHITE], 0xFFFF);
    CHECK_EQ(purr_tui_theme_dos.rgb565[PURR_TUI_BLUE], 0x0015);                      /* (0,0,170) */
    CHECK_EQ(purr_tui_theme_amber.rgb565[PURR_TUI_BLACK], 0);
    CHECK(purr_tui_theme_amber.rgb565[PURR_TUI_WHITE] > purr_tui_theme_amber.rgb565[PURR_TUI_LGREY]);
    CHECK(purr_tui_theme_green.rgb565[PURR_TUI_WHITE] != purr_tui_theme_green.rgb565[PURR_TUI_BLACK]);
    CHECK(strcmp(purr_tui_theme_green.name, "green") == 0);

    /* the fonts: sizes, and glyphs that must be what the PC had */
    CHECK(purr_tui_font_8x8.w == 8 && purr_tui_font_8x8.h == 8 && purr_tui_font_8x16.w == 8 && purr_tui_font_8x16.h == 16);
    const purr_tui_font_t *fonts[2] = {&purr_tui_font_8x8, &purr_tui_font_8x16};
    for (int f = 0; f < 2; f++) {
        const purr_tui_font_t *ft = fonts[f];
        int ink_space = 0, ink_a = 0, ink_full = 0;
        for (int row = 0; row < ft->h; row++) {
            ink_space += ft->glyphs[' ' * ft->h + row];
            ink_a += ft->glyphs['A' * ft->h + row] != 0;
            ink_full += ft->glyphs[PURR_TUI_FULL * ft->h + row] == 0xFF;
        }
        CHECK_EQ(ink_space, 0);                                                    /* a space is empty */
        CHECK(ink_a >= 5);                                                         /* an A has ink on most rows */
        CHECK_EQ(ink_full, ft->h);                                                 /* the full block is solid */
        int hline_rows = 0, vline_ok = 1;
        for (int row = 0; row < ft->h; row++) {
            hline_rows += ft->glyphs[PURR_TUI_HLINE * ft->h + row] == 0xFF;       /* a horizontal line has one solid row */
            if (ft->glyphs[PURR_TUI_VLINE * ft->h + row] == 0) {
                vline_ok = 0;                                                      /* a vertical line is inked on every row, so lines join */
            }
        }
        CHECK(hline_rows >= 1 && vline_ok);
        for (int c = 0x20; c < 0x7F; c++) {                                        /* all printable ASCII has a glyph */
            int any = 0;
            for (int row = 0; row < ft->h; row++) {
                any |= ft->glyphs[c * ft->h + row];
            }
            CHECK(c == ' ' || any);
        }
        for (int c = 0xB0; c <= 0xDF; c++) {                                       /* every box and block character has one */
            int any = 0;
            for (int row = 0; row < ft->h; row++) {
                any |= ft->glyphs[c * ft->h + row];
            }
            CHECK(any);
        }
        static const uint8_t k_blank[] = {0x0F, 0x20, 0x7F, 0xA9, 0xFF};        /* the glyphs Unscii lacks, the space and the no-break space: exactly these are empty */
        int nb = 0, unexpected = 0;
        for (int c = 1; c < 256; c++) {
            int any = 0, listed = 0;
            for (int row = 0; row < ft->h; row++) {
                any |= ft->glyphs[c * ft->h + row];
            }
            for (size_t i = 0; i < sizeof(k_blank); i++) {
                listed |= k_blank[i] == c;
            }
            nb += !any;
            unexpected += (!any) != listed;
        }
        CHECK_EQ(nb, 5);
        CHECK_EQ(unexpected, 0);
    }

    /* rendering: pixels come out in the cell's colours */
    {
        static uint16_t px[8 * 16 * 3 * 2];
        purr_tui_cell_t cells[3] = {{PURR_TUI_FULL, A(PURR_TUI_WHITE, PURR_TUI_BLUE)}, {' ', A(PURR_TUI_WHITE, PURR_TUI_BLUE)}, {PURR_TUI_FULL, A(PURR_TUI_BLACK, PURR_TUI_RED)}};
        purr_tui_render_run(&purr_tui_font_8x16, &purr_tui_theme_dos, cells, 3, px);
        int ok = 1, stride = 24;
        for (int row = 0; row < 16; row++) {
            for (int col = 0; col < 8; col++) {
                ok &= px[row * stride + col] == 0xFFFF;                           /* the full block is all foreground */
                ok &= px[row * stride + 8 + col] == 0x0015;                       /* the space is all background (DOS blue) */
                ok &= px[row * stride + 16 + col] == 0x0000;                      /* black ink on red: the block takes the foreground */
            }
        }
        CHECK(ok);
        purr_tui_t g;
        static purr_tui_cell_t gf[6], gs[6];
        purr_tui_init(&g, 3, 2, gf, gs);
        purr_tui_clear(&g, A(PURR_TUI_WHITE, PURR_TUI_BLUE));
        purr_tui_put(&g, 2, 1, PURR_TUI_FULL, A(PURR_TUI_YELLOW, PURR_TUI_BLUE));
        purr_tui_render_all(&g, &purr_tui_font_8x8, &purr_tui_theme_dos, px);     /* 24 x 16 pixels */
        CHECK_EQ(px[0], 0x0015);                                                   /* a blank cell, top left */
        CHECK_EQ(px[15 * 24 + 23], purr_tui_theme_dos.rgb565[PURR_TUI_YELLOW]);   /* the yellow block's last pixel, bottom right */
        CHECK_EQ(px[8 * 24 + 16], purr_tui_theme_dos.rgb565[PURR_TUI_YELLOW]);    /* and its first, row 8 column 16 */
        CHECK_EQ(px[7 * 24 + 16], 0x0015);                                         /* the pixel above it belongs to a blank cell */
    }
    CHECK_EQ(purr_tui_theme_paper.rgb565[PURR_TUI_BLACK], 0xFFFF);                  /* paper: the usual light-on-dark attribute is dark ink on white */
    CHECK_EQ(purr_tui_theme_paper.rgb565[PURR_TUI_LGREY], 0x0000);
    CHECK(strcmp(purr_tui_theme_paper.name, "paper") == 0);

    TK_DONE("test_tui");
}
