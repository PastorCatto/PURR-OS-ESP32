/*
 * pkg_ui_fastboot.inc - the boot screens of the colour boards in the old fastboot look (plan3.md W8, 2026-12-10; pkg_ui.c includes this when LCD_H >= 240).
 *
 * Pure black. A start shows the boot logo of the OS that is starting (its wordmark in brushed silver) and a padlock for the lock status, then the boot animation
 * (a band of light that sweeps across the wordmark, or a GIF) with nothing else on the screen: no text, no version, no bar; the animation's position is the progress. The menu is the fastboot screen of the KitKat years: a title, an information block (label - value lines), and ONE choice at a time
 * in big coloured capitals (W and S step through them, D takes it), with the countdown at the foot. Only hw_fill() and hw_text() are used, on black, so hw_text()'s
 * opaque background costs nothing.
 *
 * The animation can be replaced: `purrstrap bootpkg build --anim file.gif` converts a short GIF into pkg_anim.h (format in plan3.md W8) and defines PKG_ANIM_HEADER;
 * the player below then draws those frames instead of the sweep, advanced by the verify progress (or by time while the boot menu key is being waited for), so an
 * animation never adds time to a start.
 */

#define C(r, g, b) ((uint16_t)((((r) >> 3) << 11) | (((g) >> 2) << 5) | ((b) >> 3)))
#define K_AMBER  C(0xFF, 0xC8, 0x28)
#define K_ORANGE C(0xFF, 0x96, 0x00)
#define K_LINE   C(0x46, 0x46, 0x46)

static int isqrt(int v)
{
    int r = 0;
    while ((r + 1) * (r + 1) <= v) r++;
    return r;
}

void ui_centred(int y, const char *s, uint16_t fg) { hw_text((LCD_W - hw_text_width(s, 1)) / 2, y, s, fg, UI_BLACK, 1); }
void ui_left(int y, const char *s, uint16_t fg) { hw_text(UI_MARGIN, y, s, fg, UI_BLACK, 1); }
void ui_heading(int y, const char *s, uint16_t fg) { hw_text(UI_MARGIN, y, s, fg, UI_BLACK, 2); }
void ui_rule(int y) { hw_fill(10, y, LCD_W - 20, 1, K_LINE); }
void ui_clear_rect(int y, int h) { hw_fill(0, y, LCD_W, h, UI_BLACK); }
void ui_clear_band(void) { hw_fill(0, 70, LCD_W, 120, UI_BLACK); }

#define Y_WORD   84
#define Y_VER    160
#define Y_STAGE  190
#define Y_CHIPS  224

/* ---- the splash: the boot logo (the wordmark of the OS that is starting), then its animation ---- */

#ifndef UI_WORD
#define UI_WORD PKG_BRAND_PRODUCT        /* the recovery loader and KittenOS name their own word before including this file */
#endif
#define BAND 36                          /* half the width of the band of light, in pixels */
static const char *s_word = UI_WORD;
static int s_word_sc, s_word_x, s_pos = -10000;

void ui_set_word(const char *w) { s_word = w; }

static int word_len(void)
{
    int n = 0;
    while (s_word[n]) n++;
    return n;
}

static void word_geometry(void)
{
    int n = word_len();
    s_word_sc = 5;
    while (s_word_sc > 1 && n * 8 * s_word_sc > LCD_W - 20) s_word_sc--;
    s_word_x = (LCD_W - n * 8 * s_word_sc) / 2;
}

/* The silver of glyph row r, brightened towards white by g (0..5): lighter in the upper half. */
static uint16_t silver(int r, int g)
{
    int base = r < 4 ? 226 - r * 8 : 168 - (r - 4) * 14;
    int v = base + (255 - base) * g / 5;
    return C(v, v, v + 6 > 255 ? 255 : v + 6);
}

/* The wordmark with the band of light centred on pos (a slanted band: the centre moves 6 px right for every glyph row down). Runs of equal colour are one fill. */
static void word_draw(int pos)
{
    int sc = s_word_sc;
    for (int ci = 0; s_word[ci]; ci++) {
        const uint8_t *g = UI_GLYPH(s_word[ci]);
        for (int r = 0; r < 8; r++) {
            int y = Y_WORD + r * sc, c = 0;
            while (c < 8) {
                if (!(g[r] & (0x80 >> c))) {
                    c++;
                    continue;
                }
                int sx = 0, run = 0;
                uint16_t cur = 0;
                for (; c < 8 && (g[r] & (0x80 >> c)); c++) {
                    int xk = s_word_x + ci * 8 * sc + c * sc;
                    int d = xk + sc / 2 - (pos + r * 6);
                    d = d < 0 ? -d : d;
                    uint16_t col = silver(r, d >= BAND ? 0 : (BAND - d) * 5 / BAND);
                    if (run && col != cur) {
                        hw_fill(sx, y, run, sc, cur);
                        run = 0;
                    }
                    if (!run) {
                        sx = xk;
                        cur = col;
                    }
                    run += sc;
                }
                if (run) hw_fill(sx, y, run, sc, cur);
            }
        }
    }
}

/* A faint mirror image under the word: the lower three glyph rows, upside down, dimmer each step. */
static void word_reflection(void)
{
    int sc = s_word_sc;
    for (int ci = 0; s_word[ci]; ci++) {
        const uint8_t *g = UI_GLYPH(s_word[ci]);
        for (int k = 0; k < 3; k++) {
            int r = 7 - k, c = 0, v = 60 - k * 20;
            while (c < 8) {
                if (!(g[r] & (0x80 >> c))) {
                    c++;
                    continue;
                }
                int e = c;
                while (e < 8 && (g[r] & (0x80 >> e))) e++;
                hw_fill(s_word_x + ci * 8 * sc + c * sc, Y_WORD + 8 * sc + 4 + k * sc, (e - c) * sc, sc, C(v, v, v + 4));
                c = e;
            }
        }
    }
}

/* The lock status under the logo: a padlock, closed and grey when the device is locked, open and orange in development mode, open and red when what was checked
 * is not enforced or not signed. -1: none drawn (the animation phase). Set before ui_frame(). */
static int s_lock = -1;
void ui_lock(int state) { s_lock = state; }

static void lock_draw(int visible)
{
    int cx = LCD_W / 2, y = 186;
    hw_fill(cx - 16, y - 2, 32, 28, UI_BLACK);
    if (!visible || s_lock < 0) return;
    uint16_t col = s_lock == 0 ? UI_GREY : (s_lock == 1 ? UI_ORANGE : UI_WARN);
    hw_fill(cx - 9, y + 9, 18, 14, col);                       /* the body */
    hw_fill(cx - 1, y + 14, 2, 5, UI_BLACK);                   /* the keyhole */
    hw_fill(cx - 6, y + 2, 2, 8, col);                         /* the shackle: left leg ... */
    hw_fill(cx - 6, y, 12, 2, col);                            /* ... top ... */
    hw_fill(cx + 4, y + 2, 2, s_lock == 0 ? 8 : 3, col);       /* ... right leg: down when closed, lifted when open */
}

#ifdef PKG_ANIM_HEADER
#include PKG_ANIM_HEADER                 /* const uint8_t pkg_anim[]: the converted GIF (purrstrap bootpkg anim) */
static int s_a_frame = -1;               /* the last frame drawn; its bytes start at s_a_off */
static int s_a_off;

static int a_u16(int o) { return pkg_anim[o] | (pkg_anim[o + 1] << 8); }
#define A_FRAMES pkg_anim[0]
#define A_NCOL   pkg_anim[1]
#define A_PAL    12

static void a_restart(void)
{
    hw_fill(a_u16(6), a_u16(8), a_u16(2), a_u16(4), UI_BLACK);
    s_a_frame = -1;
    s_a_off = A_PAL + A_NCOL * 2;
}

static void a_to(int frame)
{
    if (frame < s_a_frame) {
        a_restart();
    }
    int x0 = a_u16(6), y0 = a_u16(8);
    while (s_a_frame < frame && s_a_frame + 1 < A_FRAMES) {
        int n = a_u16(s_a_off), o = s_a_off + 2;
        for (int i = 0; i < n; i++, o += 6) {
            hw_fill(x0 + a_u16(o + 1), y0 + pkg_anim[o], a_u16(o + 3), 1, (uint16_t)a_u16(A_PAL + pkg_anim[o + 5] * 2));
        }
        s_a_off = o;
        s_a_frame++;
    }
}

/* 0..1000 of the progress of what is starting. */
void ui_anim(int per_mille)
{
    a_to(per_mille >= 1000 ? A_FRAMES - 1 : per_mille * A_FRAMES / 1000);
}

/* The logo and the lock go, the animation's first frame comes: from here the screen holds the animation and nothing else. */
void ui_anim_begin(void)
{
    hw_fill(0, 0, LCD_W, LCD_H, UI_BLACK);
    s_lock = -1;
    s_a_frame = -1;
    s_a_off = A_PAL + A_NCOL * 2;
    a_to(0);
}
#else
/* 0..1000: where the band is. It starts before the first letter and ends past the last one (the word is then plain silver). */
void ui_anim(int per_mille)
{
    int span = word_len() * 8 * s_word_sc + 2 * BAND + 40;
    int pos = s_word_x - BAND + (per_mille < 0 ? 0 : per_mille > 1000 ? 1000 : per_mille) * span / 1000;
    if (per_mille > 0 && per_mille < 1000 && pos - s_pos < 3 && s_pos - pos < 3) {
        return;
    }
    s_pos = pos;
    word_draw(pos);
}

/* The lock status goes; the logo itself is the animation, so it stays and the light starts to move. */
void ui_anim_begin(void)
{
    lock_draw(0);
    s_lock = -1;
    ui_anim(0);
}
#endif

/* The boot logo and the lock status: the wordmark of the OS that is starting and a padlock, nothing else. */
void ui_frame(void)
{
    hw_fill(0, 0, LCD_W, LCD_H, UI_BLACK);
    word_geometry();
    word_reflection();
    s_pos = -10000;
    word_draw(s_word_x - BAND);
    lock_draw(1);
}

/* ---- the menu screens ---- */

static void tri(int x0, int y0, int x1, int y1, int x2, int y2, uint16_t col)
{
    int ymin = y0 < y1 ? (y0 < y2 ? y0 : y2) : (y1 < y2 ? y1 : y2);
    int ymax = y0 > y1 ? (y0 > y2 ? y0 : y2) : (y1 > y2 ? y1 : y2);
    for (int y = ymin; y <= ymax; y++) {
        int lo = 10000, hi = -10000;
        int xs[6] = {x0, y0, x1, y1, x2, y2};
        for (int e = 0; e < 3; e++) {
            int ax = xs[e * 2], ay = xs[e * 2 + 1], bx = xs[((e + 1) % 3) * 2], by = xs[((e + 1) % 3) * 2 + 1];
            if ((y < ay && y < by) || (y > ay && y > by) || ay == by) continue;
            int x = ax + (bx - ax) * (y - ay) / (by - ay);
            if (x < lo) lo = x;
            if (x > hi) hi = x;
        }
        if (hi >= lo) hw_fill(lo, y, hi - lo + 1, 1, col);
    }
}

/* The cat in the corner (in place of a robot): a round head, two ears, two slit eyes. s is its scale; it is about 20 s wide. */
static void cat(int cx, int cy, int s, uint16_t col)
{
    for (int dy = -8 * s; dy <= 9 * s; dy++) {
        int ry = dy < 0 ? 8 * s : 9 * s, half = 10 * s * isqrt(ry * ry - dy * dy) / ry;
        hw_fill(cx - half, cy + dy, 2 * half, 1, col);
    }
    tri(cx - 10 * s, cy - 3 * s, cx - 9 * s, cy - 14 * s, cx - 3 * s, cy - 8 * s, col);
    tri(cx + 10 * s, cy - 3 * s, cx + 9 * s, cy - 14 * s, cx + 3 * s, cy - 8 * s, col);
    for (int e = -1; e <= 1; e += 2) {
        for (int dy = -3 * s; dy <= 3 * s; dy++) {
            int half = 2 * s * isqrt(9 * s * s - dy * dy) / (3 * s);
            hw_fill(cx + e * 4 * s - half, cy + dy, 2 * half, 1, UI_BLACK);
        }
        hw_fill(cx + e * 4 * s - 1, cy - 3 * s, 2, 6 * s + 1, col);
    }
}

void ui_frame_small(void)
{
    hw_fill(0, 0, LCD_W, LCD_H, UI_BLACK);
    cat(40, 36, 2, UI_WHITE);
}

/* The title and the line under it, next to the cat. */
void ui_fb_header(const char *title, const char *sub, uint16_t col)
{
    hw_text(76, 12, title, col, UI_BLACK, 2);
    if (sub) hw_text(76, 34, sub, UI_GREY, UI_BLACK, 1);
}

/* One "LABEL - value" line of the information block, row 0 first. */
void ui_fb_info(int row, const char *key, const char *val, uint16_t col)
{
    int y = 72 + row * 11, w = hw_text_width(key, 1);
    hw_text(10, y, key, UI_WHITE, UI_BLACK, 1);
    hw_text(10 + w, y, " - ", UI_WHITE, UI_BLACK, 1);
    hw_text(10 + w + 24, y, val, col, UI_BLACK, 1);
}

/* The choice: big capitals centred, scale 3 when it fits, with up to two small description lines. */
void ui_fb_choice(const char *name, uint16_t col, const char *d1, const char *d2)
{
    hw_fill(0, 162, LCD_W, 78, UI_BLACK);
    hw_fill(10, 162, LCD_W - 20, 1, K_LINE);
    int sc = hw_text_width(name, 3) <= LCD_W - 60 ? 3 : 2;
    hw_text((LCD_W - hw_text_width(name, sc)) / 2, 170 + (3 - sc) * 4, name, col, UI_BLACK, sc);
    hw_text(10, 174, "^", UI_GREY, UI_BLACK, 1);
    hw_text(LCD_W - 18, 182, "v", UI_GREY, UI_BLACK, 1);
    if (d1) ui_centred(198, d1, UI_GREY);
    if (d2) ui_centred(208, d2, UI_GREY);
}

void ui_fb_foot(const char *hint, const char *count)
{
    hw_fill(0, 218, LCD_W, 22, UI_BLACK);
    if (hint) ui_centred(219, hint, UI_GREY);
    if (count) ui_centred(230, count, UI_WHITE);
}

/* The rest of the shared drawing API: rows are the choice's job here, so a row is one line of text. */
void ui_menu_row(int y, const char *name, const char *tag, int tag_hot, int selected, int usable)
{
    hw_fill(0, y, LCD_W, 24, UI_BLACK);
    hw_text(UI_MARGIN, y + 8, name, selected ? UI_ORANGE : (usable ? UI_WHITE : UI_GREY), UI_BLACK, 1);
    if (tag && tag[0]) hw_text(LCD_W - UI_MARGIN - hw_text_width(tag, 1), y + 8, tag, tag_hot ? UI_ORANGE : UI_GREY, UI_BLACK, 1);
}

void ui_row(int index, const char *name, const char *tag, int selected, int usable) { ui_menu_row(72 + index * 24, name, tag, tag && tag[0] == 'd', selected, usable); }

/* The status words under the splash: dim, with the loud ones (development mode, warnings) in colour. */
void ui_chips(const ui_chip_t *chips, int n)
{
    int total = 0;
    for (int i = 0; i < n; i++) total += hw_text_width(chips[i].label, 1) + (i ? 24 : 0);
    while (n > 1 && total > LCD_W - 12) {
        n--;
        total -= hw_text_width(chips[n].label, 1) + 24;
    }
    hw_fill(0, Y_CHIPS - 2, LCD_W, 12, UI_BLACK);
    int x = (LCD_W - total) / 2;
    for (int i = 0; i < n; i++) {
        uint16_t col = chips[i].kind == UI_CHIP_HOT ? UI_ORANGE : (chips[i].kind == UI_CHIP_WARN ? UI_WARN : UI_GREY);
        hw_text(x, Y_CHIPS, chips[i].label, col, UI_BLACK, 1);
        x += hw_text_width(chips[i].label, 1) + 24;
    }
}

/* There is no bar: the animation moves instead. */
void ui_bar(int per_mille) { ui_anim(per_mille); }

void ui_above(const char *left, const char *right)
{
    hw_fill(0, Y_STAGE, LCD_W, 10, UI_BLACK);
    if (left) hw_text(40, Y_STAGE, left, UI_WHITE, UI_BLACK, 1);
    if (right) hw_text(LCD_W - 40 - hw_text_width(right, 1), Y_STAGE, right, UI_GREY, UI_BLACK, 1);
}

/* A splash at a given progress: the animation alone (no text; the arguments stay for the callers of the other looks). */
void ui_splash(const ui_chip_t *chips, int n, const char *stage, const char *right, int per_mille)
{
    (void)chips; (void)n; (void)stage; (void)right;
    ui_frame();
    ui_anim_begin();
    ui_anim(per_mille);
    hw_flush();
}
