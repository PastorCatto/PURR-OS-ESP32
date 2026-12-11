/*
 * pkg_ui_ipod.inc - the boot screens of the colour boards in the iPod look (plan3.md W8, 2026-12-10; pkg_ui.c includes this when LCD_H >= 240).
 *
 * White paper, near-black ink, the iPod's blue. The splash is a glossy blue disc with the cat's slit pupil over the wordmark, a pill-shaped progress bar and a plain
 * status line; the menu is an iPod list: a silver title bar, rows edge to edge, the chosen one a two-tone blue bar with a chevron, hairline separators. Only hw_fill() and
 * hw_text() are used. hw_text() paints its background, so text over a gradient or the blue bar is drawn from filled runs (txt() below) instead.
 */

#define C(r, g, b) ((uint16_t)((((r) >> 3) << 11) | (((g) >> 2) << 5) | ((b) >> 3)))
#if PKG_VARIANT == 0
#define K_PAPER   0xFFFF
#define K_ONACC   0xFFFF                    /* text and glints on the accent */
#define K_LINE    C(0xE3, 0xE6, 0xEA)
#define K_EDGE    C(0xB6, 0xBB, 0xC4)
#define K_BAR_T   C(0xF6, 0xF7, 0xF9)
#define K_BAR_B   C(0xD2, 0xD6, 0xDD)
#define K_BAR_E   C(0x8E, 0x93, 0x9C)
#define K_BLUE_T1 C(0x73, 0xA2, 0xEC)       /* the chosen row: a lighter upper half ... */
#define K_BLUE_T2 C(0x45, 0x80, 0xDA)
#define K_BLUE_B1 C(0x2F, 0x68, 0xC1)       /* ... and a deeper lower half */
#define K_BLUE_B2 C(0x1F, 0x4F, 0x9F)
#define K_PUPIL   C(0x0B, 0x1A, 0x38)
#else
#define K_PAPER   UI_BLACK
#define K_ONACC   C(0xFF, 0xFF, 0xFF)
#define K_LINE    C(0x25, 0x28, 0x2F)
#define K_EDGE    C(0x4A, 0x4F, 0x5A)
#define K_BAR_T   C(0x2E, 0x31, 0x38)
#define K_BAR_B   C(0x1A, 0x1C, 0x21)
#define K_BAR_E   C(0x3C, 0x40, 0x48)
#define K_PUPIL   K_PAPER
#if PKG_VARIANT == 1
#define K_BLUE_T1 C(0x73, 0xA2, 0xEC)
#define K_BLUE_T2 C(0x45, 0x80, 0xDA)
#define K_BLUE_B1 C(0x2F, 0x68, 0xC1)
#define K_BLUE_B2 C(0x1F, 0x4F, 0x9F)
#elif PKG_VARIANT >= 5
#define K_BLUE_T1 C(0x2A, 0x8C, 0xFF)
#define K_BLUE_T2 K_BLUE_T1
#define K_BLUE_B1 K_BLUE_T1
#define K_BLUE_B2 K_BLUE_T1
#elif PKG_VARIANT == 2
#define K_BLUE_T1 C(0xFF, 0xC2, 0x5A)
#define K_BLUE_T2 C(0xF3, 0x9C, 0x1E)
#define K_BLUE_B1 C(0xD9, 0x7E, 0x0A)
#define K_BLUE_B2 C(0xA8, 0x5A, 0x06)
#elif PKG_VARIANT == 3
#define K_BLUE_T1 C(0x6F, 0xE0, 0xEE)
#define K_BLUE_T2 C(0x2E, 0xC4, 0xD8)
#define K_BLUE_B1 C(0x1E, 0x9C, 0xBC)
#define K_BLUE_B2 C(0x13, 0x6C, 0x96)
#else
#define K_BLUE_T1 C(0x7E, 0xDB, 0x95)
#define K_BLUE_T2 C(0x4C, 0xC3, 0x6B)
#define K_BLUE_B1 C(0x30, 0x9A, 0x4F)
#define K_BLUE_B2 C(0x20, 0x70, 0x38)
#endif
#endif

static uint16_t lerp(uint16_t a, uint16_t b, int t, int max)
{
    int ar = a >> 11, ag = (a >> 5) & 63, ab = a & 31, br = b >> 11, bg = (b >> 5) & 63, bb = b & 31;
    return (uint16_t)(((ar + (br - ar) * t / max) << 11) | ((ag + (bg - ag) * t / max) << 5) | (ab + (bb - ab) * t / max));
}

static int isqrt(int v)
{
    int r = 0;
    while ((r + 1) * (r + 1) <= v) r++;
    return r;
}

/* Text without a background box: every run of set pixels of every glyph row is one fill. bold widens each run by a pixel. */
static void txt(int x, int y, const char *s, uint16_t fg, int scale, int bold)
{
    for (int ci = 0; s[ci]; ci++) {
        const uint8_t *g = UI_GLYPH(s[ci]);
        for (int r = 0; r < 8; r++) {
            int c = 0;
            while (c < 8) {
                if (!(g[r] & (0x80 >> c))) {
                    c++;
                    continue;
                }
                int e = c;
                while (e < 8 && (g[r] & (0x80 >> e))) e++;
                hw_fill(x + ci * 8 * scale + c * scale, y + r * scale, (e - c) * scale + (bold ? 1 : 0), scale, fg);
                c = e;
            }
        }
    }
}

static int txt_w(const char *s, int scale)
{
    int n = 0;
    while (s[n]) n++;
    return n * 8 * scale;
}

/* A pill (rounded ends): rows from top to bottom colour, the corners cut by a circle of the pill's own height. */
static void pill(int x, int y, int w, int h, uint16_t top, uint16_t bot)
{
    for (int i = 0; i < h; i++) {
        int d = 2 * i + 1 - h, inset = (h - isqrt(h * h - d * d)) / 2;
        hw_fill(x + inset, y + i, w - 2 * inset, 1, lerp(top, bot, i, h > 1 ? h - 1 : 1));
    }
}

/* The mark: a glossy blue disc, a pale sheen over its upper half, the cat's slit pupil with a small glint. */
static void mark_gloss(int cx, int cy, int r)
{
    for (int dy = -r; dy <= r; dy++) {
        int half = isqrt(r * r - dy * dy);
        hw_fill(cx - half, cy + dy, 2 * half, 1, lerp(K_BLUE_T1, K_BLUE_B2, dy + r, 2 * r));
    }
    int rs = r - 3;
    for (int dy = -rs; dy < 0; dy++) {                                  /* the sheen: an ellipse over the top half */
        int half = isqrt(rs * rs - dy * dy) * 85 / 100;
        hw_fill(cx - half, cy + dy - 1, 2 * half, 1, lerp(C(0xC8, 0xDC, 0xF8), C(0x8C, 0xB4, 0xEE), dy + rs, rs));
    }
    int ph = r * 7 / 10;                                                /* the pupil, a slit */
    for (int dy = -ph; dy <= ph; dy++) {
        int half = 1 + (r / 8) * isqrt(ph * ph - dy * dy) / ph;
        hw_fill(cx - half, cy + dy, 2 * half, 1, K_PUPIL);
    }
    if (r >= 16) {                                                      /* a small round glint, off the pupil */
        int g = r / 8 > 2 ? r / 8 : 2;
        pill(cx - r / 2 - g, cy - r / 2 - g, 2 * g, 2 * g, K_ONACC, C(0xDD, 0xE9, 0xFB));
    }
}

#if PKG_VARIANT == 2
/* A flat cat eye: a ring, an amber iris, a black slit. */
static void mark(int cx, int cy, int r)
{
    pill(cx - r, cy - r, 2 * r, 2 * r, K_BLUE_T1, K_BLUE_B2);
    int ri = r - (r >= 16 ? 3 : 2);
    for (int dy = -ri; dy <= ri; dy++) {
        int half = isqrt(ri * ri - dy * dy);
        hw_fill(cx - half, cy + dy, 2 * half, 1, lerp(K_BLUE_B1, K_BLUE_T2, dy + ri, 2 * ri));
    }
    for (int dy = -ri; dy <= ri; dy++) {                                /* the slit: a lens, widest in the middle */
        int half = 1 + (r / 7) * isqrt(ri * ri - dy * dy) / ri;
        hw_fill(cx - half, cy + dy, 2 * half, 1, UI_BLACK);
    }
}
#elif PKG_VARIANT == 3
/* A paw: a large pad and four toes. */
static void mark(int cx, int cy, int r)
{
    int t = r * 36 / 100;                                               /* toe radius */
    pill(cx - r * 55 / 100, cy + r * 5 / 100, r * 110 / 100, r * 90 / 100, K_BLUE_T1, K_BLUE_B2);
    pill(cx - r * 85 / 100 - t, cy - r * 15 / 100 - t, 2 * t, 2 * t + 2, K_BLUE_T1, K_BLUE_B2);
    pill(cx - r * 30 / 100 - t, cy - r * 62 / 100 - t, 2 * t, 2 * t + 2, K_BLUE_T1, K_BLUE_B2);
    pill(cx + r * 30 / 100 - t, cy - r * 62 / 100 - t, 2 * t, 2 * t + 2, K_BLUE_T1, K_BLUE_B2);
    pill(cx + r * 85 / 100 - t, cy - r * 15 / 100 - t, 2 * t, 2 * t + 2, K_BLUE_T1, K_BLUE_B2);
}
#elif PKG_VARIANT == 4
/* A cat's head: a round head, two pointed ears, two slit eyes cut out of it. */
static void mark(int cx, int cy, int r)
{
    int hr = r * 80 / 100, hy = cy + r * 15 / 100;
    for (int i = 0; i < r * 70 / 100; i++) {                            /* ears: triangles that widen downwards */
        int w = 1 + i * 100 / 110 + (r >= 16 ? i / 3 : 0);
        uint16_t col = lerp(K_BLUE_T1, K_BLUE_B1, i, r * 70 / 100);
        hw_fill(cx - r * 78 / 100, cy - r + i, w, 1, col);
        hw_fill(cx + r * 78 / 100 - w, cy - r + i, w, 1, col);
    }
    for (int dy = -hr; dy <= hr; dy++) {
        int half = isqrt(hr * hr - dy * dy) * 118 / 100;
        if (half > r) half = r;
        hw_fill(cx - half, hy + dy, 2 * half, 1, lerp(K_BLUE_T1, K_BLUE_B2, dy + hr, 2 * hr));
    }
    int ex = r * 42 / 100, eh = r * 32 / 100 + 1;
    for (int dy = -eh; dy <= eh; dy++) {
        int half = 1 + isqrt(eh * eh - dy * dy) * 3 / (eh * 2 > 3 ? 4 : 2);
        hw_fill(cx - ex - half / 2, hy - r / 10 + dy, half, 1, UI_BLACK);
        hw_fill(cx + ex - half / 2, hy - r / 10 + dy, half, 1, UI_BLACK);
    }
}
#elif PKG_VARIANT == 1 || PKG_VARIANT >= 5
static void mark(int cx, int cy, int r) { (void)cx; (void)cy; (void)r; }  /* no mark: the wordmark alone */
#else
static void mark(int cx, int cy, int r) { mark_gloss(cx, cy, r); }
#endif

#define Y_MARK    58
#define Y_WORD    102
#define Y_VER     142
#define Y_ABOVE   190
#define Y_BAR     204
#define Y_CHIPS   227
#define BAR_X     40
#define BAR_W     (LCD_W - 2 * BAR_X)
#define BAR_H     8

void ui_centred(int y, const char *s, uint16_t fg) { hw_text((LCD_W - hw_text_width(s, 1)) / 2, y, s, fg, UI_BLACK, 1); }
void ui_left(int y, const char *s, uint16_t fg) { hw_text(UI_MARGIN, y, s, fg, UI_BLACK, 1); }
void ui_heading(int y, const char *s, uint16_t fg) { hw_text(UI_MARGIN, y, s, fg, UI_BLACK, 2); }
void ui_rule(int y) { hw_fill(0, y, LCD_W, 1, K_LINE); }
void ui_clear_rect(int y, int h) { hw_fill(0, y, LCD_W, h, UI_BLACK); }
void ui_clear_band(void) { hw_fill(0, 70, LCD_W, Y_ABOVE - 70, UI_BLACK); }

/* The wordmark in bold italic (the same cut as before), ink with the "!" in blue. */
static void logo(int y, int scale)
{
    static const char word[] = PKG_BRAND_LOGO;
    int n = (int)sizeof(word) - 1;
    while (scale > 1 && n * 8 * scale > LCD_W - 2 * UI_MARGIN) scale--;
    int cell = 8 * scale, lean = 8 * scale - 1, bold = scale >= 3 ? 2 : 1;
#if PKG_VARIANT >= 5
    lean = 0; bold = 0;                                                  /* minimal: upright, thin */
#endif
    int x0 = (LCD_W - n * cell) / 2;
    for (int ci = 0; ci < n; ci++) {
        const uint8_t *g = UI_GLYPH(word[ci]);
        uint16_t col = ci >= PKG_BRAND_LOGO_ACCENT_FROM ? UI_ORANGE : UI_WHITE;
#if PKG_VARIANT >= 5
        col = UI_WHITE;
#endif
        for (int r = 0; r < 8; r++) {
            for (int sy = 0; sy < scale; sy++) {
                int py = r * scale + sy, shift = (lean - py) / 4, c = 0;
#if PKG_VARIANT >= 5
                shift = 0;
#endif
                while (c < 8) {
                    if (!(g[r] & (0x80 >> c))) {
                        c++;
                        continue;
                    }
                    int e = c;
                    while (e < 8 && (g[r] & (0x80 >> e))) e++;
                    hw_fill(x0 + ci * cell + c * scale + shift, y + py, (e - c) * scale + bold, 1, col);
                    c = e;
                }
            }
        }
    }
}

#ifdef PKG_BRAND_CODENAME                  /* a flavor names the board line itself */
#undef BOARD_CODENAME
#define BOARD_CODENAME PKG_BRAND_CODENAME
#endif

void ui_frame(void)
{
    hw_fill(0, 0, LCD_W, LCD_H, K_PAPER);
#if PKG_VARIANT >= 5
    logo(Y_WORD - 36, 3);
#elif PKG_VARIANT == 1
    logo(Y_WORD - 28, 4);
#else
    mark(LCD_W / 2, Y_MARK, 32);
    logo(Y_WORD, 3);
#endif
#ifdef BOARD_CODENAME
    ui_centred(Y_VER, BOARD_CODENAME "   " PKG_VERSION, UI_GREY);
#else
    ui_centred(Y_VER, PKG_VERSION, UI_GREY);
#endif
}

/* Menu and problem screens: a silver title bar with the disc and the wordmark, a hairline under it. */
void ui_frame_small(void)
{
    hw_fill(0, 0, LCD_W, LCD_H, K_PAPER);
#if PKG_VARIANT >= 5
    return;                                                              /* minimal: no title bar */
#endif
    for (int y = 0; y < 24; y++) hw_fill(0, y, LCD_W, 1, lerp(K_BAR_T, K_BAR_B, y, 23));
    hw_fill(0, 24, LCD_W, 1, K_BAR_E);
    mark(18, 12, 8);
    logo(4, 2);
}

/* One row: edge to edge, 26 px, the name in bold (16 px when it fits, else 8), the tag at the right; the chosen row is the two-tone blue bar with white text and a chevron. */
void ui_menu_row(int y, const char *name, const char *tag, int tag_hot, int selected, int usable)
{
    int tw = (tag && tag[0]) ? txt_w(tag, 1) : 0;
    int sc = txt_w(name, 2) + tw + 56 <= LCD_W ? 2 : 1;
    int ty = y + (26 - 8 * sc) / 2;
#if PKG_VARIANT >= 5
    hw_fill(0, y, LCD_W, 26, K_PAPER);
    if (selected) pill(10, y, LCD_W - 20, 26, PKG_VARIANT == 5 ? UI_WHITE : K_BLUE_T1, PKG_VARIANT == 5 ? UI_WHITE : K_BLUE_T1);
    uint16_t on = selected ? (PKG_VARIANT == 5 ? K_PAPER : K_ONACC) : (usable ? UI_WHITE : UI_GREY);
    txt(UI_MARGIN + 4, ty, name, on, sc, 0);
    if (tw) txt(LCD_W - 24 - tw, y + 9, tag, selected ? on : (tag_hot ? UI_ORANGE : UI_GREY), 1, 0);
    return;
#endif
    if (selected) {
        for (int i = 0; i < 26; i++) hw_fill(0, y + i, LCD_W, 1, i < 13 ? lerp(K_BLUE_T1, K_BLUE_T2, i, 12) : lerp(K_BLUE_B1, K_BLUE_B2, i - 13, 12));
    } else {
        hw_fill(0, y, LCD_W, 26, K_PAPER);
        hw_fill(0, y + 26, LCD_W, 1, K_LINE);
    }
    txt(UI_MARGIN, ty, name, selected ? K_ONACC : (usable ? UI_WHITE : UI_GREY), sc, sc == 2);
    if (selected) {
        txt(LCD_W - 16, y + 5, ">", K_ONACC, 2, 1);
    }
    if (tw) {
        txt(LCD_W - 24 - tw, y + 9, tag, selected ? K_ONACC : (tag_hot ? UI_ORANGE : UI_GREY), 1, 0);
    }
}

/* The status line: a dot and a word for each item, in one row; the loud one (development mode) is a blue pill with white text. Items are dropped from the end until it fits. */
static int chip_w(const ui_chip_t *c) { return txt_w(c->label, 1) + (c->kind == UI_CHIP_HOT ? 14 : 10); }

void ui_chips(const ui_chip_t *chips, int n)
{
    int total;
    for (;;) {
        total = 12 * (n > 0 ? n - 1 : 0);
        for (int i = 0; i < n; i++) total += chip_w(&chips[i]);
        if (total <= LCD_W - 12 || n <= 1) break;
        n--;
    }
    hw_fill(0, Y_CHIPS - 2, LCD_W, 14, K_PAPER);
    int x = (LCD_W - total) / 2;
    for (int i = 0; i < n; i++) {
        const ui_chip_t *c = &chips[i];
#if PKG_VARIANT >= 5
        txt(x + 5, Y_CHIPS, c->label, c->kind == UI_CHIP_HOT ? UI_ORANGE : (c->kind == UI_CHIP_WARN ? UI_WARN : UI_GREY), 1, 0);
        x += chip_w(c) + 12;
        continue;
#endif
        if (c->kind == UI_CHIP_HOT) {
            pill(x, Y_CHIPS - 2, chip_w(c), 12, K_BLUE_T1, K_BLUE_B2);
            txt(x + 7, Y_CHIPS, c->label, K_ONACC, 1, 1);
        } else {
            uint16_t dot = c->kind == UI_CHIP_OK ? UI_GREEN : (c->kind == UI_CHIP_WARN ? UI_WARN : K_EDGE);
            pill(x, Y_CHIPS + 1, 6, 6, dot, dot);
            hw_text(x + 10, Y_CHIPS, c->label, c->kind == UI_CHIP_WARN ? UI_WARN : UI_WHITE, K_PAPER, 1);
        }
        x += chip_w(c) + 12;
    }
}

void ui_row(int index, const char *name, const char *tag, int selected, int usable) { ui_menu_row(72 + index * 28, name, tag, tag && tag[0] == 'd', selected, usable); }

void ui_bar(int per_mille)
{
    if (per_mille < 0) per_mille = 0;
    if (per_mille > 1000) per_mille = 1000;
#if PKG_VARIANT >= 5
    hw_fill(BAR_X, Y_BAR + 3, BAR_W, 2, K_LINE);
    int f = BAR_W * per_mille / 1000;
    if (f > 0) hw_fill(BAR_X, Y_BAR + 3, f, 2, PKG_VARIANT == 5 ? UI_WHITE : K_BLUE_T1);
    return;
#endif
    pill(BAR_X, Y_BAR, BAR_W, BAR_H, K_EDGE, K_EDGE);                        /* the track: an edge ... */
    pill(BAR_X + 1, Y_BAR + 1, BAR_W - 2, BAR_H - 2, K_LINE, K_BAR_T);       /* ... and a pale inside */
    int fill = (BAR_W - 2) * per_mille / 1000;
    if (fill > 0) {
        if (fill < BAR_H - 2) fill = BAR_H - 2;
        pill(BAR_X + 1, Y_BAR + 1, fill, BAR_H - 2, K_BLUE_T1, K_BLUE_B2);
    }
}

void ui_above(const char *left, const char *right)
{
    hw_fill(BAR_X, Y_ABOVE, BAR_W, 8, K_PAPER);
    if (left) hw_text(BAR_X, Y_ABOVE, left, UI_WHITE, K_PAPER, 1);
    if (right && (!left || hw_text_width(left, 1) + hw_text_width(right, 1) + 8 <= BAR_W)) {
        hw_text(BAR_X + BAR_W - hw_text_width(right, 1), Y_ABOVE, right, UI_GREY, K_PAPER, 1);
    }
}

void ui_splash(const ui_chip_t *chips, int n, const char *stage, const char *right, int per_mille)
{
    ui_frame();
    ui_above(stage, right);
    ui_bar(per_mille);
    ui_chips(chips, n);
    hw_flush();
}
