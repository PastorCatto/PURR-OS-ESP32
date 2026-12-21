#include "purr_tui.h"

#include <string.h>

/* ---- themes: 16 RGB565 colours indexed by the DOS colour number ---- */

#define RGB(r, g, b) ((uint16_t)((((r) >> 3) << 11) | (((g) >> 2) << 5) | ((b) >> 3)))

const purr_tui_theme_t purr_tui_theme_dos = {
    "dos",
    {RGB(0, 0, 0), RGB(0, 0, 170), RGB(0, 170, 0), RGB(0, 170, 170), RGB(170, 0, 0), RGB(170, 0, 170), RGB(170, 85, 0), RGB(170, 170, 170),
     RGB(85, 85, 85), RGB(85, 85, 255), RGB(85, 255, 85), RGB(85, 255, 255), RGB(255, 85, 85), RGB(255, 85, 255), RGB(255, 255, 85), RGB(255, 255, 255)},
};

/* A phosphor theme maps the 16 colours onto 16 brightness steps of one hue, so any screen stays legible in it (a dark background stays dark). */
#define SHADE(r, g, b, n) RGB((r) * (n) / 15, (g) * (n) / 15, (b) * (n) / 15)
const purr_tui_theme_t purr_tui_theme_amber = {
    "amber",
    {SHADE(255, 176, 0, 0), SHADE(255, 176, 0, 2), SHADE(255, 176, 0, 5), SHADE(255, 176, 0, 7), SHADE(255, 176, 0, 4), SHADE(255, 176, 0, 6), SHADE(255, 176, 0, 8), SHADE(255, 176, 0, 10),
     SHADE(255, 176, 0, 6), SHADE(255, 176, 0, 9), SHADE(255, 176, 0, 11), SHADE(255, 176, 0, 12), SHADE(255, 176, 0, 10), SHADE(255, 176, 0, 12), SHADE(255, 176, 0, 14), SHADE(255, 176, 0, 15)},
};
const purr_tui_theme_t purr_tui_theme_green = {
    "green",
    {SHADE(51, 255, 51, 0), SHADE(51, 255, 51, 2), SHADE(51, 255, 51, 5), SHADE(51, 255, 51, 7), SHADE(51, 255, 51, 4), SHADE(51, 255, 51, 6), SHADE(51, 255, 51, 8), SHADE(51, 255, 51, 10),
     SHADE(51, 255, 51, 6), SHADE(51, 255, 51, 9), SHADE(51, 255, 51, 11), SHADE(51, 255, 51, 12), SHADE(51, 255, 51, 10), SHADE(51, 255, 51, 12), SHADE(51, 255, 51, 14), SHADE(51, 255, 51, 15)},
};

/* Ink on paper (the e-paper panel): the dark half of the colours is white and the light half black, so the usual light-on-dark attributes come out as dark text on a white page. */
const purr_tui_theme_t purr_tui_theme_paper = {
    "paper",
    {0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000},
};

/* ---- the grid ---- */

int purr_tui_init(purr_tui_t *t, int cols, int rows, purr_tui_cell_t *front, purr_tui_cell_t *shown)
{
    if (t == NULL || front == NULL || shown == NULL) {
        return -1;
    }
    t->cols = cols < 1 ? 1 : (cols > PURR_TUI_MAX_COLS ? PURR_TUI_MAX_COLS : cols);
    t->rows = rows < 1 ? 1 : (rows > PURR_TUI_MAX_ROWS ? PURR_TUI_MAX_ROWS : rows);
    t->front = front;
    t->shown = shown;
    memset(shown, 0, (size_t)t->cols * (size_t)t->rows * sizeof(*shown));
    purr_tui_clear(t, PURR_TUI_ATTR(PURR_TUI_LGREY, PURR_TUI_BLACK));
    t->force_all = 1;
    return 0;
}

void purr_tui_clear(purr_tui_t *t, uint8_t attr)
{
    for (int i = 0; i < t->cols * t->rows; i++) {
        t->front[i].ch = ' ';
        t->front[i].attr = attr;
    }
}

void purr_tui_put(purr_tui_t *t, int x, int y, uint8_t ch, uint8_t attr)
{
    if (x < 0 || y < 0 || x >= t->cols || y >= t->rows) {
        return;
    }
    purr_tui_cell_t *c = &t->front[y * t->cols + x];
    c->ch = ch;
    c->attr = attr;
}

int purr_tui_text_n(purr_tui_t *t, int x, int y, const char *s, int max, uint8_t attr)
{
    int n = 0;
    if (s == NULL || y < 0 || y >= t->rows) {
        return 0;
    }
    for (; s[n] != '\0' && n < max; n++) {
        if (x + n >= t->cols) {
            break;
        }
        purr_tui_put(t, x + n, y, (uint8_t)s[n], attr);        /* a column left of 0 is clipped by put */
    }
    return n;
}

int purr_tui_text(purr_tui_t *t, int x, int y, const char *s, uint8_t attr)
{
    return purr_tui_text_n(t, x, y, s, 0x7FFFFFFF, attr);
}

void purr_tui_fill(purr_tui_t *t, purr_tui_rect_t r, uint8_t ch, uint8_t attr)
{
    for (int yy = r.y; yy < r.y + r.h; yy++) {
        for (int xx = r.x; xx < r.x + r.w; xx++) {
            purr_tui_put(t, xx, yy, ch, attr);
        }
    }
}

void purr_tui_box(purr_tui_t *t, purr_tui_rect_t r, int double_line, uint8_t attr)
{
    if (r.w < 2 || r.h < 2) {
        return;
    }
    uint8_t h = double_line ? PURR_TUI_DHLINE : PURR_TUI_HLINE, v = double_line ? PURR_TUI_DVLINE : PURR_TUI_VLINE;
    uint8_t tl = double_line ? PURR_TUI_DTL : PURR_TUI_TL, tr = double_line ? PURR_TUI_DTR : PURR_TUI_TR;
    uint8_t bl = double_line ? PURR_TUI_DBL : PURR_TUI_BL, br = double_line ? PURR_TUI_DBR : PURR_TUI_BR;
    for (int xx = r.x + 1; xx < r.x + r.w - 1; xx++) {
        purr_tui_put(t, xx, r.y, h, attr);
        purr_tui_put(t, xx, r.y + r.h - 1, h, attr);
    }
    for (int yy = r.y + 1; yy < r.y + r.h - 1; yy++) {
        purr_tui_put(t, r.x, yy, v, attr);
        purr_tui_put(t, r.x + r.w - 1, yy, v, attr);
    }
    purr_tui_put(t, r.x, r.y, tl, attr);
    purr_tui_put(t, r.x + r.w - 1, r.y, tr, attr);
    purr_tui_put(t, r.x, r.y + r.h - 1, bl, attr);
    purr_tui_put(t, r.x + r.w - 1, r.y + r.h - 1, br, attr);
}

/* Dims one cell in place, keeping its character. Cells outside the grid are left alone. */
static void dim(purr_tui_t *t, int x, int y)
{
    if (x < 0 || y < 0 || x >= t->cols || y >= t->rows) {
        return;
    }
    t->front[y * t->cols + x].attr = PURR_TUI_ATTR(PURR_TUI_DGREY, PURR_TUI_BLACK);
}

void purr_tui_shadow(purr_tui_t *t, purr_tui_rect_t r)
{
    if (r.w < 1 || r.h < 1) {
        return;
    }
    for (int yy = r.y + 1; yy <= r.y + r.h; yy++) {              /* the column to the right, starting one row down */
        dim(t, r.x + r.w, yy);
    }
    for (int xx = r.x + 1; xx < r.x + r.w; xx++) {               /* the row below, up to the corner already done */
        dim(t, xx, r.y + r.h);
    }
}

void purr_tui_hbar(purr_tui_t *t, int x, int y, int w, int value, int max, uint8_t attr)
{
    if (w < 1) {
        return;
    }
    int on = 0;
    if (max > 0 && value > 0) {
        on = value >= max ? w : (int)((int64_t)value * w / max);
    }
    for (int i = 0; i < w; i++) {
        purr_tui_put(t, x + i, y, i < on ? PURR_TUI_FULL : PURR_TUI_LIGHT, attr);
    }
}

/* ---- what changed ---- */

static int cell_differs(const purr_tui_t *t, int i)
{
    return t->force_all || t->front[i].ch != t->shown[i].ch || t->front[i].attr != t->shown[i].attr;
}

/* The next run of changed cells in row y starting at or after x: sets *x0 and the length, 0 when there is none. */
static int next_run(const purr_tui_t *t, int y, int from, int *x0)
{
    int x = from;
    while (x < t->cols && !cell_differs(t, y * t->cols + x)) {
        x++;
    }
    if (x >= t->cols) {
        return 0;
    }
    int e = x;
    while (e < t->cols && cell_differs(t, y * t->cols + e)) {
        e++;
    }
    *x0 = x;
    return e - x;
}

static void commit_run(purr_tui_t *t, int x, int y, int n)
{
    memcpy(&t->shown[y * t->cols + x], &t->front[y * t->cols + x], (size_t)n * sizeof(purr_tui_cell_t));
}

int purr_tui_diff(purr_tui_t *t, purr_tui_run_cb cb, void *ctx)
{
    int runs = 0;
    for (int y = 0; y < t->rows; y++) {
        int x = 0, x0, n;
        while (x < t->cols && (n = next_run(t, y, x, &x0)) > 0) {
            if (cb != NULL) {
                cb(ctx, x0, y, &t->front[y * t->cols + x0], n);
            }
            commit_run(t, x0, y, n);
            runs++;
            x = x0 + n;
        }
    }
    t->force_all = 0;
    return runs;
}

void purr_tui_invalidate(purr_tui_t *t)
{
    t->force_all = 1;
}

/* ---- the serial backend ---- */

typedef struct {
    char *out;
    size_t cap, len;
    int over;
} sink_t;

static void put_bytes(sink_t *s, const char *p, size_t n)
{
    if (s->len + n > s->cap) {
        s->over = 1;
        return;
    }
    memcpy(s->out + s->len, p, n);
    s->len += n;
}

static void put_num(sink_t *s, int v)
{
    char b[12];
    int n = 0;
    if (v <= 0) {
        b[n++] = '0';
    }
    while (v > 0 && n < (int)sizeof(b)) {
        b[n++] = (char)('0' + v % 10);
        v /= 10;
    }
    while (n > 0) {
        put_bytes(s, &b[--n], 1);
    }
}

static const uint8_t k_ansi_of_dos[8] = {0, 4, 2, 6, 1, 5, 3, 7};      /* the PC order (blue, green, red) to the ANSI order (red, green, blue) */

static void put_attr(sink_t *s, uint8_t attr)
{
    int fg = PURR_TUI_FG(attr), bg = PURR_TUI_BG(attr);
    put_bytes(s, "\x1b[", 2);
    put_num(s, (fg < 8 ? 30 : 90) + k_ansi_of_dos[fg & 7]);
    put_bytes(s, ";", 1);
    put_num(s, (bg < 8 ? 40 : 100) + k_ansi_of_dos[bg & 7]);
    put_bytes(s, "m", 1);
}

static void put_move(sink_t *s, int x, int y)
{
    put_bytes(s, "\x1b[", 2);
    put_num(s, y + 1);
    put_bytes(s, ";", 1);
    put_num(s, x + 1);
    put_bytes(s, "H", 1);
}

/* Code page 437 box, block and shade characters 0xB0 to 0xDF as Unicode. */
static const uint16_t k_box[48] = {
    0x2591, 0x2592, 0x2593, 0x2502, 0x2524, 0x2561, 0x2562, 0x2556, 0x2555, 0x2563, 0x2551, 0x2557, 0x255D, 0x255C, 0x255B, 0x2510,
    0x2514, 0x2534, 0x252C, 0x251C, 0x2500, 0x253C, 0x255E, 0x255F, 0x255A, 0x2554, 0x2569, 0x2566, 0x2560, 0x2550, 0x256C, 0x2567,
    0x2568, 0x2564, 0x2565, 0x2559, 0x2558, 0x2552, 0x2553, 0x256B, 0x256A, 0x2518, 0x250C, 0x2588, 0x2584, 0x258C, 0x2590, 0x2580,
};

int purr_tui_cp437_to_utf8(uint8_t ch, char out[4])
{
    uint32_t cp;
    if (ch == 0) {
        cp = ' ';
    } else if (ch >= 0x20 && ch < 0x7F) {
        cp = ch;
    } else if (ch >= 0xB0 && ch <= 0xDF) {
        cp = k_box[ch - 0xB0];
    } else {
        switch (ch) {
        case 0x10: cp = 0x25BA; break;
        case 0x11: cp = 0x25C4; break;
        case 0x18: cp = 0x2191; break;
        case 0x19: cp = 0x2193; break;
        case 0x1A: cp = 0x2192; break;
        case 0x1B: cp = 0x2190; break;
        case 0x1E: cp = 0x25B2; break;
        case 0x1F: cp = 0x25BC; break;
        case 0xF8: cp = 0x00B0; break;
        case 0xFA: cp = 0x00B7; break;
        case 0xFE: cp = 0x25A0; break;
        default: cp = '?'; break;
        }
    }
    if (cp < 0x80) {
        out[0] = (char)cp;
        return 1;
    }
    if (cp < 0x800) {
        out[0] = (char)(0xC0 | (cp >> 6));
        out[1] = (char)(0x80 | (cp & 0x3F));
        return 2;
    }
    out[0] = (char)(0xE0 | (cp >> 12));
    out[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
    out[2] = (char)(0x80 | (cp & 0x3F));
    return 3;
}

int purr_tui_ansi(purr_tui_t *t, char *out, size_t cap, int full)
{
    sink_t s = {out, cap, 0, 0};
    int saved_force = t->force_all;
    if (full) {
        put_bytes(&s, "\x1b[2J", 4);
        t->force_all = 1;                       /* restored below if the buffer turns out too small */
    }
    int have_attr = 0, cur_x = -1, cur_y = -1;
    uint8_t last_attr = 0;
    for (int y = 0; y < t->rows; y++) {
        int x = 0, x0, n;
        while (x < t->cols && (n = next_run(t, y, x, &x0)) > 0) {
            if (cur_y != y || cur_x != x0) {
                put_move(&s, x0, y);
            }
            for (int i = 0; i < n; i++) {
                const purr_tui_cell_t *c = &t->front[y * t->cols + x0 + i];
                if (!have_attr || c->attr != last_attr) {
                    put_attr(&s, c->attr);
                    last_attr = c->attr;
                    have_attr = 1;
                }
                char u[4];
                put_bytes(&s, u, (size_t)purr_tui_cp437_to_utf8(c->ch, u));
            }
            cur_y = y;
            cur_x = x0 + n;
            x = x0 + n;
        }
    }
    if (have_attr) {
        put_bytes(&s, "\x1b[0m", 4);
    }
    if (s.over) {
        t->force_all = saved_force;             /* nothing was committed: the same changes come again */
        return -1;
    }
    memcpy(t->shown, t->front, (size_t)t->cols * (size_t)t->rows * sizeof(purr_tui_cell_t));
    t->force_all = 0;
    return (int)s.len;
}
