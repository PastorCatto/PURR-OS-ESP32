/*
 * purr_tui_ui.h - input and widgets of the text UI (plan1.md D26). Plain C, no heap, host-tested.
 *
 * Input: the trackball moves a pointer (with acceleration), a touch sets it and presses, the keyboard sends keys. The UI sees one stream of events;
 * keyboard focus and the pointer coexist, and the last device used decides which one the highlight follows.
 *
 * Widgets are small structs the program owns. Each has a draw function (paints into the grid) and an event function (returns what happened); the
 * program calls both every frame, so there is no widget tree and nothing to free.
 */
#ifndef PURR_TUI_UI_H
#define PURR_TUI_UI_H

#include <stddef.h>
#include <stdint.h>

#include "purr_tui.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ---- events ---- */

enum {
    PURR_TUI_K_ENTER = 0x100, PURR_TUI_K_ESC, PURR_TUI_K_TAB, PURR_TUI_K_BACKSPACE,
    PURR_TUI_K_UP, PURR_TUI_K_DOWN, PURR_TUI_K_LEFT, PURR_TUI_K_RIGHT, PURR_TUI_K_PGUP, PURR_TUI_K_PGDN, PURR_TUI_K_HOME, PURR_TUI_K_END
};

typedef enum { PURR_TUI_EV_NONE = 0, PURR_TUI_EV_KEY, PURR_TUI_EV_PTR_MOVE, PURR_TUI_EV_PTR_DOWN, PURR_TUI_EV_PTR_UP } purr_tui_ev_type_t;
typedef enum { PURR_TUI_DEV_NONE = 0, PURR_TUI_DEV_KEY, PURR_TUI_DEV_TRACKBALL, PURR_TUI_DEV_TOUCH } purr_tui_dev_t;

typedef struct {
    purr_tui_ev_type_t type;
    int key;            /* PURR_TUI_EV_KEY: a printable ASCII character or a PURR_TUI_K_ code */
    int cx, cy;         /* pointer events: the cell the pointer is over */
} purr_tui_event_t;

#define PURR_TUI_EV_QUEUE 16

typedef struct {
    int cols, rows, cell_w, cell_h;      /* the grid and one cell in pixels */
    int px, py;                          /* the pointer, in pixels */
    int down;                            /* a pointer button or a touch is pressed */
    int touching;
    purr_tui_dev_t last_dev;
    purr_tui_event_t q[PURR_TUI_EV_QUEUE];
    int head, count;
    int dropped;                         /* events lost because the queue was full */
} purr_tui_input_t;

void purr_tui_in_init(purr_tui_input_t *in, int cols, int rows, int cell_w, int cell_h);      /* the pointer starts in the middle */
void purr_tui_in_key(purr_tui_input_t *in, int c);                                           /* a character from purr_kernel_key(): CR, ESC, BS, TAB are translated */
void purr_tui_in_trackball(purr_tui_input_t *in, int dx, int dy, int click);                 /* the {dx, dy, click} the trackball driver reports */
void purr_tui_in_touch(purr_tui_input_t *in, int x, int y, int pressed);                     /* screen pixels, pressed while the finger is down */
int purr_tui_in_poll(purr_tui_input_t *in, purr_tui_event_t *ev);                            /* 1 and the next event, or 0 */
int purr_tui_in_cell(const purr_tui_input_t *in, int *cx, int *cy);                          /* the cell under the pointer; 0 if the last device was not a pointer */
void purr_tui_in_overlay(purr_tui_t *t, const purr_tui_input_t *in);                         /* draws the pointer as an inverted cell, after the frame is painted */

/* ---- widgets ---- */

enum { PURR_TUI_ACT_NONE = 0, PURR_TUI_ACT_CHANGED = 1, PURR_TUI_ACT_ACTIVATED = 2, PURR_TUI_ACT_CANCEL = 3 };

typedef struct {
    uint8_t normal, selected, bar;       /* attributes: a row, the highlighted row, the scroll bar */
} purr_tui_look_t;

/* A frame with a title, a drop shadow and a filled inside (dialog, window). */
void purr_tui_dialog(purr_tui_t *t, purr_tui_rect_t r, const char *title, uint8_t attr, uint8_t title_attr);

/* The bottom key bar: keys[i] in hot, labels[i] in normal, one space between and after. */
void purr_tui_keybar(purr_tui_t *t, int y, uint8_t attr, uint8_t hot, const char *const *keys, const char *const *labels, int n);

/* A list of choices with scrolling. pitch is the rows one item takes (2 for a finger). */
typedef struct {
    const char *const *items;
    int n;
    int sel, top;
    int pressed;                         /* the item a pointer press began on, -1 for none */
} purr_tui_menu_t;

void purr_tui_menu_init(purr_tui_menu_t *m, const char *const *items, int n);
void purr_tui_menu_draw(purr_tui_t *t, const purr_tui_menu_t *m, purr_tui_rect_t r, int pitch, purr_tui_look_t look);
int purr_tui_menu_event(purr_tui_menu_t *m, purr_tui_rect_t r, int pitch, const purr_tui_event_t *ev);   /* ACT_CHANGED when the highlight moved, ACT_ACTIVATED on Enter or a click */

/* A row of buttons ("[ OK ]"). */
typedef struct {
    const char *const *labels;
    int n, focus, pressed;
} purr_tui_buttons_t;

void purr_tui_buttons_init(purr_tui_buttons_t *b, const char *const *labels, int n);
void purr_tui_buttons_draw(purr_tui_t *t, const purr_tui_buttons_t *b, int x, int y, purr_tui_look_t look);
int purr_tui_buttons_event(purr_tui_buttons_t *b, int x, int y, const purr_tui_event_t *ev);            /* ACT_ACTIVATED: b->focus is the button */

/* A checkbox "[x] label". */
typedef struct { const char *label; int on; int pressed; } purr_tui_check_t;

void purr_tui_check_draw(purr_tui_t *t, const purr_tui_check_t *c, int x, int y, int focused, purr_tui_look_t look);
int purr_tui_check_event(purr_tui_check_t *c, int x, int y, int focused, const purr_tui_event_t *ev);   /* ACT_CHANGED when it toggled */

/* A one-line text field over a caller buffer. */
typedef struct {
    char *buf;
    int cap;                             /* the buffer size, including the terminating 0 */
    int len, cur;
    int secret;                          /* show '*' instead of the text */
} purr_tui_field_t;

void purr_tui_field_init(purr_tui_field_t *f, char *buf, int cap, int secret);
void purr_tui_field_draw(purr_tui_t *t, const purr_tui_field_t *f, int x, int y, int w, int focused, purr_tui_look_t look);
int purr_tui_field_event(purr_tui_field_t *f, int x, int y, int w, const purr_tui_event_t *ev);         /* ACT_CHANGED on an edit, ACT_ACTIVATED on Enter, ACT_CANCEL on Esc */

#ifdef __cplusplus
}
#endif

#endif /* PURR_TUI_UI_H */
