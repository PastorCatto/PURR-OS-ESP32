/*
 * purr_tui.h - the DOS-style text UI: a grid of character cells (plan1.md D26).
 *
 * Pure state, no drawing and no heap. The caller hands in two buffers of cols*rows cells (the
 * picture and the copy of what the screen shows); the library paints into the first and reports
 * only the cells that differ from the second. A backend (the kernel display, the e-paper panel, the
 * serial port) takes those runs and puts them on its own medium.
 *
 * Characters are code page 437 (box drawing 0xB0..0xDF, blocks, arrows), as in MS-DOS. A cell's
 * attribute is one byte: foreground in the low nibble, background in the high nibble, both
 * indexes into a 16-colour palette (a theme is a table of 16 RGB565 values).
 */
#ifndef PURR_TUI_H
#define PURR_TUI_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PURR_TUI_MAX_COLS 80
#define PURR_TUI_MAX_ROWS 50

/* DOS colour numbers (the order of the PC text-mode palette). */
enum {
    PURR_TUI_BLACK, PURR_TUI_BLUE, PURR_TUI_GREEN, PURR_TUI_CYAN, PURR_TUI_RED, PURR_TUI_MAGENTA, PURR_TUI_BROWN, PURR_TUI_LGREY,
    PURR_TUI_DGREY, PURR_TUI_LBLUE, PURR_TUI_LGREEN, PURR_TUI_LCYAN, PURR_TUI_LRED, PURR_TUI_LMAGENTA, PURR_TUI_YELLOW, PURR_TUI_WHITE
};

#define PURR_TUI_ATTR(fg, bg) ((uint8_t)(((bg) << 4) | ((fg) & 0x0F)))
#define PURR_TUI_FG(a) ((a) & 0x0F)
#define PURR_TUI_BG(a) (((a) >> 4) & 0x0F)

typedef struct {
    uint8_t ch;      /* code page 437 */
    uint8_t attr;
} purr_tui_cell_t;

typedef struct {
    int cols, rows;
    purr_tui_cell_t *front;     /* what the program has painted */
    purr_tui_cell_t *shown;     /* what the backend has put on the screen */
    int force_all;              /* the next diff reports every cell (after init, or when a backend lost the screen) */
} purr_tui_t;

/* A theme is 16 RGB565 colours indexed by the DOS colour number. */
typedef struct {
    const char *name;
    uint16_t rgb565[16];
} purr_tui_theme_t;

extern const purr_tui_theme_t purr_tui_theme_dos;       /* the PC text-mode palette */
extern const purr_tui_theme_t purr_tui_theme_amber;     /* one-colour phosphor, in shades */
extern const purr_tui_theme_t purr_tui_theme_green;
extern const purr_tui_theme_t purr_tui_theme_paper;     /* black on white, for the e-paper panel */

/* Box and line characters (code page 437). */
enum {
    PURR_TUI_HLINE = 0xC4, PURR_TUI_VLINE = 0xB3, PURR_TUI_TL = 0xDA, PURR_TUI_TR = 0xBF, PURR_TUI_BL = 0xC0, PURR_TUI_BR = 0xD9,
    PURR_TUI_DHLINE = 0xCD, PURR_TUI_DVLINE = 0xBA, PURR_TUI_DTL = 0xC9, PURR_TUI_DTR = 0xBB, PURR_TUI_DBL = 0xC8, PURR_TUI_DBR = 0xBC,
    PURR_TUI_FULL = 0xDB, PURR_TUI_LIGHT = 0xB0, PURR_TUI_MEDIUM = 0xB1, PURR_TUI_DARK = 0xB2,
    PURR_TUI_UP = 0x18, PURR_TUI_DOWN = 0x19, PURR_TUI_RIGHT = 0x1A, PURR_TUI_LEFT = 0x1B
};

typedef struct { int x, y, w, h; } purr_tui_rect_t;

/* Sets up a grid over two caller buffers of cols*rows cells each. Sizes are clamped to the maximum; returns 0, or -1 for a null buffer. */
int purr_tui_init(purr_tui_t *t, int cols, int rows, purr_tui_cell_t *front, purr_tui_cell_t *shown);

/* Painting. Everything is clipped to the grid; nothing writes outside it. */
void purr_tui_clear(purr_tui_t *t, uint8_t attr);                                        /* blank the whole grid */
void purr_tui_put(purr_tui_t *t, int x, int y, uint8_t ch, uint8_t attr);
int purr_tui_text(purr_tui_t *t, int x, int y, const char *s, uint8_t attr);             /* characters consumed (those left of column 0 count, none are drawn); stops at the right edge */
int purr_tui_text_n(purr_tui_t *t, int x, int y, const char *s, int max, uint8_t attr);  /* at most max cells */
void purr_tui_fill(purr_tui_t *t, purr_tui_rect_t r, uint8_t ch, uint8_t attr);
void purr_tui_box(purr_tui_t *t, purr_tui_rect_t r, int double_line, uint8_t attr);      /* the frame only, inside r */
void purr_tui_shadow(purr_tui_t *t, purr_tui_rect_t r);                                  /* the DOS drop shadow: one cell right and one below r, dimmed */
void purr_tui_hbar(purr_tui_t *t, int x, int y, int w, int value, int max, uint8_t attr);   /* a progress bar of FULL and LIGHT cells */

/* Changed cells. Calls cb for each run of consecutive changed cells in a row, then marks them shown. Returns the number of runs. */
typedef void (*purr_tui_run_cb)(void *ctx, int x, int y, const purr_tui_cell_t *cells, int n);
int purr_tui_diff(purr_tui_t *t, purr_tui_run_cb cb, void *ctx);
void purr_tui_invalidate(purr_tui_t *t);                                                 /* a backend lost the screen: report everything next time */

/* The serial backend: the changes since the last call as ANSI/UTF-8 text in out (cursor moves and colours). Returns the bytes written, or -1 if out is too
 * small (then nothing is committed, so the same changes come again). With full=1 it first clears the terminal and reports every cell. */
int purr_tui_ansi(purr_tui_t *t, char *out, size_t cap, int full);

/* UTF-8 for a code page 437 character (the box and block set, arrows and the plain ASCII range); returns the byte count (1 to 3), '?' for the rest. */
int purr_tui_cp437_to_utf8(uint8_t ch, char out[4]);

#ifdef __cplusplus
}
#endif

#endif /* PURR_TUI_H */
