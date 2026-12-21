/* The text UI's panel backend (purr_tui_panel.c): what a mock panel receives must equal the whole grid rendered at once, for a first paint, for small changes,
 * for a panel larger than the grid (an offset), for a driver that takes only a few pixels per call, and after a failed blit. */
#include <stdlib.h>
#include <string.h>

#include "testkit.h"
#include "purr_tui.h"
#include "purr_tui_font.h"
#include "purr_tui_panel.h"
#include "purr_tui_render.h"

#define A(fg, bg) PURR_TUI_ATTR(fg, bg)

typedef struct {
    uint16_t *fb;                       /* the panel */
    int w, h;
    int calls, max_px_seen;
    int fail_on;                        /* fail the Nth call (1-based), 0 for never */
    int out_of_range;                   /* a block that left the panel */
} mock_t;

static int mock_blit(void *ctx, int x, int y, int w, int h, const uint16_t *px)
{
    mock_t *m = ctx;
    m->calls++;
    if (m->fail_on != 0 && m->calls == m->fail_on) {
        return -7;
    }
    if (w * h > m->max_px_seen) {
        m->max_px_seen = w * h;
    }
    if (x < 0 || y < 0 || x + w > m->w || y + h > m->h) {
        m->out_of_range++;
        return 0;
    }
    for (int r = 0; r < h; r++) {
        memcpy(m->fb + (size_t)(y + r) * m->w + x, px + r * w, (size_t)w * sizeof(uint16_t));
    }
    return 0;
}

static void mock_init(mock_t *m, int w, int h)
{
    memset(m, 0, sizeof(*m));
    m->w = w;
    m->h = h;
    m->fb = calloc((size_t)w * (size_t)h, sizeof(uint16_t));
}

static void paint(purr_tui_t *t, int variant)
{
    purr_tui_clear(t, A(PURR_TUI_LGREY, PURR_TUI_BLUE));
    purr_tui_text(t, 1, 0, variant ? "Second screen" : "First screen", A(PURR_TUI_WHITE, PURR_TUI_BLUE));
    purr_tui_box(t, (purr_tui_rect_t){2, 2, 20, 6}, 1, A(PURR_TUI_YELLOW, PURR_TUI_BLUE));
    purr_tui_hbar(t, 4, 4, 12, variant ? 90 : 30, 100, A(PURR_TUI_LGREEN, PURR_TUI_BLUE));
}

/* The panel must hold exactly what render_all makes of the grid. */
static int panel_matches(const mock_t *m, const purr_tui_t *t, const purr_tui_font_t *f, const purr_tui_theme_t *th, int x0, int y0)
{
    int gw = t->cols * f->w, gh = t->rows * f->h;
    uint16_t *want = calloc((size_t)gw * (size_t)gh, sizeof(uint16_t));
    purr_tui_render_all(t, f, th, want);
    int ok = 1;
    for (int y = 0; y < gh && ok; y++) {
        ok = memcmp(m->fb + (size_t)(y0 + y) * m->w + x0, want + (size_t)y * gw, (size_t)gw * sizeof(uint16_t)) == 0;
    }
    free(want);
    return ok;
}

static void test_first_paint_and_changes(void)
{
    static purr_tui_cell_t front[PURR_TUI_MAX_COLS * PURR_TUI_MAX_ROWS], shown[PURR_TUI_MAX_COLS * PURR_TUI_MAX_ROWS];
    static uint16_t scratch[40 * 8 * 16];
    purr_tui_t t;
    purr_tui_init(&t, 40, 15, front, shown);
    mock_t m;
    mock_init(&m, 320, 240);
    purr_tui_panel_t p;
    purr_tui_panel_init(&p, mock_blit, &m, &purr_tui_font_8x16, &purr_tui_theme_dos, 0, 0, 0, scratch, (int)(sizeof(scratch) / sizeof(scratch[0])));

    paint(&t, 0);
    int runs = purr_tui_panel_flush(&p, &t);
    CHECK(runs > 0);
    CHECK_EQ(p.blits, runs);                              /* no chunk limit: one blit per run */
    CHECK(panel_matches(&m, &t, &purr_tui_font_8x16, &purr_tui_theme_dos, 0, 0));
    CHECK_EQ(m.out_of_range, 0);

    CHECK_EQ(purr_tui_panel_flush(&p, &t), 0);            /* nothing changed: nothing sent */
    CHECK_EQ(p.blits, 0);

    m.calls = 0;
    purr_tui_text(&t, 1, 0, "Second screen", A(PURR_TUI_WHITE, PURR_TUI_BLUE));
    runs = purr_tui_panel_flush(&p, &t);
    CHECK_EQ(runs, 2);                                    /* the two words differ on one row except for one letter in the middle: two runs, not the screen */
    CHECK_EQ(m.calls, runs);
    CHECK(panel_matches(&m, &t, &purr_tui_font_8x16, &purr_tui_theme_dos, 0, 0));

    paint(&t, 1);
    CHECK(purr_tui_panel_flush(&p, &t) > 0);
    CHECK(panel_matches(&m, &t, &purr_tui_font_8x16, &purr_tui_theme_dos, 0, 0));
    free(m.fb);
}

static void test_offset_on_a_bigger_panel(void)
{
    static purr_tui_cell_t front[PURR_TUI_MAX_COLS * PURR_TUI_MAX_ROWS], shown[PURR_TUI_MAX_COLS * PURR_TUI_MAX_ROWS];
    static uint16_t scratch[25 * 8 * 8];
    purr_tui_t t;
    purr_tui_init(&t, 25, 25, front, shown);              /* 200 x 200 pixels on a 240 x 240 panel */
    mock_t m;
    mock_init(&m, 240, 240);
    purr_tui_panel_t p;
    purr_tui_panel_init(&p, mock_blit, &m, &purr_tui_font_8x8, &purr_tui_theme_paper, 20, 20, 0, scratch, (int)(sizeof(scratch) / sizeof(scratch[0])));
    paint(&t, 0);
    CHECK(purr_tui_panel_flush(&p, &t) > 0);
    CHECK_EQ(m.out_of_range, 0);
    CHECK(panel_matches(&m, &t, &purr_tui_font_8x8, &purr_tui_theme_paper, 20, 20));
    CHECK_EQ(m.fb[0], 0);                                 /* the margin was not touched */
    free(m.fb);
}

static void test_chunk_limit(void)
{
    static purr_tui_cell_t front[PURR_TUI_MAX_COLS * PURR_TUI_MAX_ROWS], shown[PURR_TUI_MAX_COLS * PURR_TUI_MAX_ROWS];
    static uint16_t scratch[40 * 8 * 16];
    purr_tui_t t;
    purr_tui_init(&t, 40, 15, front, shown);
    mock_t m;
    mock_init(&m, 320, 240);
    purr_tui_panel_t p;
    purr_tui_panel_init(&p, mock_blit, &m, &purr_tui_font_8x16, &purr_tui_theme_dos, 0, 0, 1000, scratch, (int)(sizeof(scratch) / sizeof(scratch[0])));
    paint(&t, 0);
    int runs = purr_tui_panel_flush(&p, &t);
    CHECK(runs > 0);
    CHECK(p.blits > runs);                                /* runs were cut into strips */
    CHECK(m.max_px_seen <= 1000);
    CHECK(panel_matches(&m, &t, &purr_tui_font_8x16, &purr_tui_theme_dos, 0, 0));
    /* A driver that wants less than one pixel row still works, one row at a time. */
    purr_tui_panel_init(&p, mock_blit, &m, &purr_tui_font_8x16, &purr_tui_theme_dos, 0, 0, 5, scratch, (int)(sizeof(scratch) / sizeof(scratch[0])));
    paint(&t, 1);
    CHECK(purr_tui_panel_flush(&p, &t) > 0);
    CHECK(panel_matches(&m, &t, &purr_tui_font_8x16, &purr_tui_theme_dos, 0, 0));
    free(m.fb);
}

static void test_failures(void)
{
    static purr_tui_cell_t front[PURR_TUI_MAX_COLS * PURR_TUI_MAX_ROWS], shown[PURR_TUI_MAX_COLS * PURR_TUI_MAX_ROWS];
    static uint16_t scratch[40 * 8 * 16];
    purr_tui_t t;
    purr_tui_init(&t, 40, 15, front, shown);
    mock_t m;
    mock_init(&m, 320, 240);
    purr_tui_panel_t p;
    purr_tui_panel_init(&p, mock_blit, &m, &purr_tui_font_8x16, &purr_tui_theme_dos, 0, 0, 0, scratch, (int)(sizeof(scratch) / sizeof(scratch[0])));
    paint(&t, 0);
    m.fail_on = 3;                                        /* the panel drops the third call */
    CHECK_EQ(purr_tui_panel_flush(&p, &t), -1);
    CHECK_EQ(p.err, -7);
    CHECK(!panel_matches(&m, &t, &purr_tui_font_8x16, &purr_tui_theme_dos, 0, 0));
    m.fail_on = 0;
    CHECK(purr_tui_panel_flush(&p, &t) > 0);              /* the next flush sends the whole grid again */
    CHECK(panel_matches(&m, &t, &purr_tui_font_8x16, &purr_tui_theme_dos, 0, 0));
    CHECK_EQ(p.err, 0);

    /* A scratch buffer that is too small is an error, not a crash. */
    static uint16_t tiny[16];
    purr_tui_panel_init(&p, mock_blit, &m, &purr_tui_font_8x16, &purr_tui_theme_dos, 0, 0, 0, tiny, 16);
    paint(&t, 1);
    CHECK_EQ(purr_tui_panel_flush(&p, &t), -1);
    purr_tui_panel_init(&p, mock_blit, &m, &purr_tui_font_8x16, &purr_tui_theme_dos, 0, 0, 0, scratch, (int)(sizeof(scratch) / sizeof(scratch[0])));
    CHECK(purr_tui_panel_repaint(&p, &t) > 0);            /* a repaint after the screen was off sends everything */
    CHECK(panel_matches(&m, &t, &purr_tui_font_8x16, &purr_tui_theme_dos, 0, 0));
    free(m.fb);
}

int main(void)
{
    test_first_paint_and_changes();
    test_offset_on_a_bigger_panel();
    test_chunk_limit();
    test_failures();
    TK_DONE("test_tui_panel");
}
