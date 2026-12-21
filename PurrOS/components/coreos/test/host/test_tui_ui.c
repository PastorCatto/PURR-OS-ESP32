/* The text UI's input model and widgets (purr_tui_ui.c): one event stream from keys, trackball and touch, and what each widget does with it. */
#include <stdio.h>
#include <string.h>

#include "testkit.h"
#include "purr_tui_ui.h"

#define A(fg, bg) PURR_TUI_ATTR(fg, bg)

static purr_tui_cell_t g_front[40 * 15], g_shown[40 * 15];
static const purr_tui_look_t LOOK = {A(PURR_TUI_BLACK, PURR_TUI_LGREY), A(PURR_TUI_WHITE, PURR_TUI_BLACK), A(PURR_TUI_BLUE, PURR_TUI_LGREY)};

static purr_tui_event_t key(int k) { return (purr_tui_event_t){PURR_TUI_EV_KEY, k, 0, 0}; }
static purr_tui_event_t ptr(purr_tui_ev_type_t type, int cx, int cy) { return (purr_tui_event_t){type, 0, cx, cy}; }
static const purr_tui_cell_t *at(const purr_tui_t *t, int x, int y) { return &t->front[y * t->cols + x]; }

static void test_input(void)
{
    purr_tui_input_t in;
    purr_tui_event_t e;
    purr_tui_in_init(&in, 40, 15, 8, 16);
    CHECK(in.px == 160 && in.py == 120);
    CHECK_EQ(purr_tui_in_poll(&in, &e), 0);

    /* keys are translated to one vocabulary */
    purr_tui_in_key(&in, 'a');
    purr_tui_in_key(&in, '\r');
    purr_tui_in_key(&in, '\n');
    purr_tui_in_key(&in, 27);
    purr_tui_in_key(&in, 8);
    purr_tui_in_key(&in, 127);
    purr_tui_in_key(&in, '\t');
    purr_tui_in_key(&in, 0);                                       /* no key */
    purr_tui_in_key(&in, 3);                                       /* a control code nobody asked for */
    purr_tui_in_key(&in, PURR_TUI_K_UP);                           /* a driver that reports special keys itself */
    int want[] = {'a', PURR_TUI_K_ENTER, PURR_TUI_K_ENTER, PURR_TUI_K_ESC, PURR_TUI_K_BACKSPACE, PURR_TUI_K_BACKSPACE, PURR_TUI_K_TAB, PURR_TUI_K_UP};
    for (int i = 0; i < 8; i++) {
        CHECK_EQ(purr_tui_in_poll(&in, &e), 1);
        CHECK(e.type == PURR_TUI_EV_KEY && e.key == want[i]);
    }
    CHECK_EQ(purr_tui_in_poll(&in, &e), 0);
    CHECK(in.last_dev == PURR_TUI_DEV_KEY);
    int cx, cy;
    CHECK_EQ(purr_tui_in_cell(&in, &cx, &cy), 0);                   /* the last device was the keyboard: no pointer to show */

    /* the trackball: acceleration, clamping, a move event only when the cell changes */
    purr_tui_in_trackball(&in, 1, 0, 0);                           /* +4 px: still the same cell (160 -> 164, cell 20) */
    CHECK_EQ(in.px, 164);
    CHECK_EQ(purr_tui_in_poll(&in, &e), 0);
    purr_tui_in_trackball(&in, 2, 0, 0);                           /* +12 px: 176 = cell 22 */
    CHECK_EQ(in.px, 176);
    CHECK(purr_tui_in_poll(&in, &e) && e.type == PURR_TUI_EV_PTR_MOVE && e.cx == 22 && e.cy == 7);
    purr_tui_in_trackball(&in, -3, 0, 0);                          /* -24 px */
    CHECK_EQ(in.px, 152);
    purr_tui_in_poll(&in, &e);
    purr_tui_in_trackball(&in, -8, -8, 0);                         /* the biggest roll: 8 * 9 * 2 = 144 px, clamped at the edge */
    CHECK(in.px == 8 && in.py == 0);                               /* 152 - 144 = 8 on x; y: 120 - 144 clamps to 0 */
    purr_tui_in_trackball(&in, -127, -127, 0);                     /* a raw byte far out of range counts as 8 steps */
    CHECK(in.px == 0 && in.py == 0);
    purr_tui_in_trackball(&in, 100, 100, 0);
    CHECK(in.px == 144 && in.py == 144);                           /* 8 steps = 144 px each way from the corner */
    in.count = 0;
    CHECK(in.last_dev == PURR_TUI_DEV_TRACKBALL);
    CHECK_EQ(purr_tui_in_cell(&in, &cx, &cy), 1);
    CHECK(cx == 18 && cy == 9);

    /* the click: one down, one up, at the cell under the pointer */
    purr_tui_in_trackball(&in, 0, 0, 1);
    purr_tui_in_trackball(&in, 0, 0, 1);                           /* held: no second event */
    purr_tui_in_trackball(&in, 0, 0, 0);
    CHECK(purr_tui_in_poll(&in, &e) && e.type == PURR_TUI_EV_PTR_DOWN && e.cx == 18 && e.cy == 9);
    CHECK(purr_tui_in_poll(&in, &e) && e.type == PURR_TUI_EV_PTR_UP);
    CHECK_EQ(purr_tui_in_poll(&in, &e), 0);

    /* touch: down, a move across a cell, up; a lifted finger keeps the last position and a bare release is ignored */
    purr_tui_in_init(&in, 40, 15, 8, 16);
    purr_tui_in_touch(&in, 100, 50, 0);
    CHECK_EQ(purr_tui_in_poll(&in, &e), 0);
    purr_tui_in_touch(&in, 100, 50, 1);
    purr_tui_in_touch(&in, 103, 52, 1);                            /* same cell */
    purr_tui_in_touch(&in, 120, 52, 1);                            /* another */
    purr_tui_in_touch(&in, 0, 0, 0);                               /* the coordinates of a release are not trusted */
    CHECK(purr_tui_in_poll(&in, &e) && e.type == PURR_TUI_EV_PTR_DOWN && e.cx == 12 && e.cy == 3);
    CHECK(purr_tui_in_poll(&in, &e) && e.type == PURR_TUI_EV_PTR_MOVE && e.cx == 15 && e.cy == 3);
    CHECK(purr_tui_in_poll(&in, &e) && e.type == PURR_TUI_EV_PTR_UP && e.cx == 15 && e.cy == 3);
    CHECK_EQ(purr_tui_in_poll(&in, &e), 0);
    purr_tui_in_touch(&in, 9999, -5, 1);                           /* off the panel is clamped */
    CHECK(in.px == 319 && in.py == 0);
    CHECK(in.last_dev == PURR_TUI_DEV_TOUCH);

    /* a full queue drops and counts, and the oldest events survive */
    purr_tui_in_init(&in, 40, 15, 8, 16);
    for (int i = 0; i < PURR_TUI_EV_QUEUE + 5; i++) {
        purr_tui_in_key(&in, 'a' + i % 26);
    }
    CHECK_EQ(in.dropped, 5);
    CHECK(purr_tui_in_poll(&in, &e) && e.key == 'a');
    for (int i = 0; i < PURR_TUI_EV_QUEUE - 1; i++) {
        CHECK(purr_tui_in_poll(&in, &e));
    }
    CHECK_EQ(purr_tui_in_poll(&in, &e), 0);
    purr_tui_in_key(&in, 'z');                                     /* the ring wraps cleanly */
    CHECK(purr_tui_in_poll(&in, &e) && e.key == 'z');

    /* the pointer overlay inverts the cell under it, and only for a pointer device */
    purr_tui_t t;
    purr_tui_init(&t, 40, 15, g_front, g_shown);
    purr_tui_clear(&t, A(PURR_TUI_LGREY, PURR_TUI_BLUE));
    purr_tui_in_init(&in, 40, 15, 8, 16);
    purr_tui_in_key(&in, 'q');
    purr_tui_in_overlay(&t, &in);
    CHECK_EQ(at(&t, 20, 7)->attr, A(PURR_TUI_LGREY, PURR_TUI_BLUE));
    purr_tui_in_trackball(&in, 0, 0, 1);
    purr_tui_in_overlay(&t, &in);
    CHECK_EQ(at(&t, 20, 7)->attr, A(PURR_TUI_BLUE, PURR_TUI_LGREY));
    purr_tui_in_init(&in, 0, 0, 0, 0);                              /* degenerate sizes do not divide by zero */
    purr_tui_in_touch(&in, 5, 5, 1);
    CHECK(purr_tui_in_poll(&in, &e));
}

static const char *const ITEMS[7] = {"Start", "Repair", "Reinstall", "Version", "Wi-Fi", "Log", "Reboot"};

static void test_menu(void)
{
    purr_tui_menu_t m;
    purr_tui_t t;
    purr_tui_event_t e;
    purr_tui_init(&t, 40, 15, g_front, g_shown);
    purr_tui_menu_init(&m, ITEMS, 7);
    purr_tui_rect_t r = {2, 3, 20, 4};                              /* four rows: shows four of seven, so there is a scroll bar */

    /* keys */
    e = key(PURR_TUI_K_DOWN);
    CHECK_EQ(purr_tui_menu_event(&m, r, 1, &e), PURR_TUI_ACT_CHANGED);
    CHECK_EQ(m.sel, 1);
    e = key(PURR_TUI_K_UP);
    purr_tui_menu_event(&m, r, 1, &e);
    CHECK_EQ(purr_tui_menu_event(&m, r, 1, &e), PURR_TUI_ACT_NONE);   /* at the top: nothing changes */
    CHECK_EQ(m.sel, 0);
    e = key(PURR_TUI_K_END);
    CHECK_EQ(purr_tui_menu_event(&m, r, 1, &e), PURR_TUI_ACT_CHANGED);
    CHECK(m.sel == 6 && m.top == 3);                                 /* the last four are showing */
    e = key(PURR_TUI_K_DOWN);
    CHECK_EQ(purr_tui_menu_event(&m, r, 1, &e), PURR_TUI_ACT_NONE);   /* at the bottom */
    e = key(PURR_TUI_K_PGUP);
    purr_tui_menu_event(&m, r, 1, &e);
    CHECK(m.sel == 2 && m.top == 2);
    e = key(PURR_TUI_K_HOME);
    purr_tui_menu_event(&m, r, 1, &e);
    CHECK(m.sel == 0 && m.top == 0);
    e = key(PURR_TUI_K_PGDN);
    purr_tui_menu_event(&m, r, 1, &e);
    CHECK_EQ(m.sel, 4);
    e = key(PURR_TUI_K_ENTER);
    CHECK_EQ(purr_tui_menu_event(&m, r, 1, &e), PURR_TUI_ACT_ACTIVATED);
    CHECK_EQ(m.sel, 4);
    e = key(PURR_TUI_K_ESC);
    CHECK_EQ(purr_tui_menu_event(&m, r, 1, &e), PURR_TUI_ACT_CANCEL);
    e = key('x');
    CHECK_EQ(purr_tui_menu_event(&m, r, 1, &e), PURR_TUI_ACT_NONE);

    /* drawing: the highlighted row, the scroll bar and its thumb */
    purr_tui_clear(&t, 7);
    m.sel = 0;
    m.top = 0;
    purr_tui_menu_draw(&t, &m, r, 1, LOOK);
    CHECK(at(&t, 3, 3)->ch == 'S' && at(&t, 3, 3)->attr == LOOK.selected && at(&t, 3, 4)->attr == LOOK.normal);
    CHECK(at(&t, 2, 3)->attr == LOOK.selected && at(&t, 20, 3)->attr == LOOK.selected);          /* the bar covers the row's width, minus the scroll bar column */
    CHECK(at(&t, 21, 3)->ch == PURR_TUI_FULL && at(&t, 21, 4)->ch == PURR_TUI_FULL && at(&t, 21, 5)->ch == PURR_TUI_LIGHT);   /* thumb at the top: 4 rows * 4 / 7 = 2 rows */
    m.sel = 6;
    purr_tui_menu_draw(&t, &m, r, 1, LOOK);                           /* draw alone scrolls the selection into view */
    CHECK(at(&t, 3, 6)->ch == 'R' && at(&t, 3, 6)->attr == LOOK.selected);
    CHECK(at(&t, 21, 6)->ch == PURR_TUI_FULL);                       /* the thumb is at the bottom */
    purr_tui_menu_t few;
    purr_tui_menu_init(&few, ITEMS, 3);
    purr_tui_clear(&t, 7);
    purr_tui_menu_draw(&t, &few, r, 1, LOOK);
    CHECK(at(&t, 21, 3)->ch == ' ' && at(&t, 21, 3)->attr == LOOK.selected);       /* nothing to scroll: no scroll bar, the row uses the full width */
    CHECK(at(&t, 21, 5)->ch == ' ' && at(&t, 21, 5)->attr == LOOK.normal);
    CHECK(at(&t, 3, 6)->ch == ' ' && at(&t, 3, 6)->attr == 7);                     /* the row of a fourth item is not drawn */

    /* a finger needs two rows an item: pitch 2 */
    purr_tui_menu_init(&m, ITEMS, 7);
    purr_tui_rect_t r2 = {2, 1, 20, 8};
    purr_tui_clear(&t, 7);
    m.sel = 1;
    purr_tui_menu_draw(&t, &m, r2, 2, LOOK);
    CHECK(at(&t, 3, 3)->ch == 'R' && at(&t, 5, 4)->attr == LOOK.selected);   /* the whole two-row item is highlighted */
    e = ptr(PURR_TUI_EV_PTR_DOWN, 5, 8);                              /* row 8 is item 3 (rows 7 and 8) */
    CHECK_EQ(purr_tui_menu_event(&m, r2, 2, &e), PURR_TUI_ACT_CHANGED);
    CHECK_EQ(m.sel, 3);

    /* the pointer: hover moves the highlight, a click activates, a press that slides off does not */
    purr_tui_menu_init(&m, ITEMS, 7);
    e = ptr(PURR_TUI_EV_PTR_MOVE, 6, 5);                              /* r.y = 3: row 5 is item 2 */
    CHECK_EQ(purr_tui_menu_event(&m, r, 1, &e), PURR_TUI_ACT_CHANGED);
    CHECK_EQ(m.sel, 2);
    e = ptr(PURR_TUI_EV_PTR_MOVE, 40 - 1, 5);                         /* off the list: unchanged */
    CHECK_EQ(purr_tui_menu_event(&m, r, 1, &e), PURR_TUI_ACT_NONE);
    e = ptr(PURR_TUI_EV_PTR_DOWN, 6, 4);
    CHECK_EQ(purr_tui_menu_event(&m, r, 1, &e), PURR_TUI_ACT_CHANGED);
    CHECK_EQ(m.pressed, 1);
    e = ptr(PURR_TUI_EV_PTR_UP, 6, 4);
    CHECK_EQ(purr_tui_menu_event(&m, r, 1, &e), PURR_TUI_ACT_ACTIVATED);
    e = ptr(PURR_TUI_EV_PTR_UP, 6, 4);                                 /* a second release is not a second click */
    CHECK_EQ(purr_tui_menu_event(&m, r, 1, &e), PURR_TUI_ACT_NONE);
    e = ptr(PURR_TUI_EV_PTR_DOWN, 6, 4);
    purr_tui_menu_event(&m, r, 1, &e);
    e = ptr(PURR_TUI_EV_PTR_UP, 6, 6);                                 /* released on another item */
    CHECK_EQ(purr_tui_menu_event(&m, r, 1, &e), PURR_TUI_ACT_NONE);
    e = ptr(PURR_TUI_EV_PTR_DOWN, 6, 20);                              /* a press below the list selects nothing */
    CHECK_EQ(purr_tui_menu_event(&m, r, 1, &e), PURR_TUI_ACT_NONE);
    e = ptr(PURR_TUI_EV_PTR_UP, 6, 20);
    CHECK_EQ(purr_tui_menu_event(&m, r, 1, &e), PURR_TUI_ACT_NONE);

    /* the scroll bar column: a click below the thumb pages down, above it pages up */
    purr_tui_menu_init(&m, ITEMS, 7);
    e = ptr(PURR_TUI_EV_PTR_DOWN, 21, 6);
    CHECK_EQ(purr_tui_menu_event(&m, r, 1, &e), PURR_TUI_ACT_CHANGED);
    CHECK_EQ(m.sel, 4);
    e = ptr(PURR_TUI_EV_PTR_DOWN, 21, 4);                              /* a click on the thumb itself (rows 0 and 1) does nothing */
    CHECK_EQ(purr_tui_menu_event(&m, r, 1, &e), PURR_TUI_ACT_NONE);
    e = key(PURR_TUI_K_END);                                           /* the thumb is now at the bottom (rows 2 and 3) */
    purr_tui_menu_event(&m, r, 1, &e);
    e = ptr(PURR_TUI_EV_PTR_DOWN, 21, 3);                              /* above it: a page up */
    CHECK_EQ(purr_tui_menu_event(&m, r, 1, &e), PURR_TUI_ACT_CHANGED);
    CHECK_EQ(m.sel, 2);
    e = ptr(PURR_TUI_EV_PTR_UP, 21, 3);
    CHECK_EQ(purr_tui_menu_event(&m, r, 1, &e), PURR_TUI_ACT_NONE);   /* releasing on the bar is not a click */

    /* an empty menu does not crash and still cancels */
    purr_tui_menu_init(&m, ITEMS, 0);
    e = key(PURR_TUI_K_DOWN);
    CHECK_EQ(purr_tui_menu_event(&m, r, 1, &e), PURR_TUI_ACT_NONE);
    e = key(PURR_TUI_K_ESC);
    CHECK_EQ(purr_tui_menu_event(&m, r, 1, &e), PURR_TUI_ACT_CANCEL);
    purr_tui_menu_draw(&t, &m, r, 1, LOOK);
    purr_tui_menu_init(&m, ITEMS, -3);
    CHECK_EQ(m.n, 0);
}

static void test_buttons_check_field(void)
{
    purr_tui_t t;
    purr_tui_event_t e;
    purr_tui_init(&t, 40, 15, g_front, g_shown);

    /* buttons: "[ Next ] [ Pick ]" */
    static const char *const labels[2] = {"Next", "Pick"};
    purr_tui_buttons_t b;
    purr_tui_buttons_init(&b, labels, 2);
    purr_tui_clear(&t, 7);
    purr_tui_buttons_draw(&t, &b, 1, 10, LOOK);
    CHECK(at(&t, 1, 10)->ch == '[' && at(&t, 3, 10)->ch == 'N' && at(&t, 8, 10)->ch == ']' && at(&t, 8, 10)->attr == LOOK.selected);
    CHECK(at(&t, 10, 10)->ch == '[' && at(&t, 10, 10)->attr == LOOK.normal && at(&t, 12, 10)->ch == 'P');
    e = key(PURR_TUI_K_RIGHT);
    CHECK_EQ(purr_tui_buttons_event(&b, 1, 10, &e), PURR_TUI_ACT_CHANGED);
    CHECK_EQ(b.focus, 1);
    CHECK_EQ(purr_tui_buttons_event(&b, 1, 10, &e), PURR_TUI_ACT_NONE);       /* the end: no wrap on the arrows */
    e = key(PURR_TUI_K_TAB);
    CHECK_EQ(purr_tui_buttons_event(&b, 1, 10, &e), PURR_TUI_ACT_CHANGED);
    CHECK_EQ(b.focus, 0);                                                      /* Tab wraps */
    e = key(PURR_TUI_K_LEFT);
    CHECK_EQ(purr_tui_buttons_event(&b, 1, 10, &e), PURR_TUI_ACT_NONE);
    e = key(PURR_TUI_K_ENTER);
    CHECK_EQ(purr_tui_buttons_event(&b, 1, 10, &e), PURR_TUI_ACT_ACTIVATED);
    e = key(PURR_TUI_K_ESC);
    CHECK_EQ(purr_tui_buttons_event(&b, 1, 10, &e), PURR_TUI_ACT_CANCEL);
    e = ptr(PURR_TUI_EV_PTR_DOWN, 12, 10);                                     /* press and release on Pick */
    CHECK_EQ(purr_tui_buttons_event(&b, 1, 10, &e), PURR_TUI_ACT_CHANGED);
    CHECK_EQ(b.focus, 1);
    e = ptr(PURR_TUI_EV_PTR_UP, 12, 10);
    CHECK_EQ(purr_tui_buttons_event(&b, 1, 10, &e), PURR_TUI_ACT_ACTIVATED);
    e = ptr(PURR_TUI_EV_PTR_DOWN, 4, 10);
    purr_tui_buttons_event(&b, 1, 10, &e);
    e = ptr(PURR_TUI_EV_PTR_UP, 12, 10);                                       /* slid onto the other button: no activation */
    CHECK_EQ(purr_tui_buttons_event(&b, 1, 10, &e), PURR_TUI_ACT_NONE);
    e = ptr(PURR_TUI_EV_PTR_DOWN, 4, 11);                                      /* the row below is not a button */
    purr_tui_buttons_event(&b, 1, 10, &e);
    CHECK_EQ(b.pressed, -1);
    purr_tui_buttons_init(&b, labels, 0);
    CHECK_EQ(purr_tui_buttons_event(&b, 1, 10, &e), PURR_TUI_ACT_NONE);

    /* checkbox */
    purr_tui_check_t c = {"Keep my files", 0, 0};
    purr_tui_clear(&t, 7);
    purr_tui_check_draw(&t, &c, 2, 5, 0, LOOK);
    CHECK(at(&t, 2, 5)->ch == '[' && at(&t, 3, 5)->ch == ' ' && at(&t, 6, 5)->ch == 'K' && at(&t, 2, 5)->attr == LOOK.normal);
    c.on = 1;
    purr_tui_check_draw(&t, &c, 2, 5, 1, LOOK);
    CHECK(at(&t, 3, 5)->ch == 'x' && at(&t, 3, 5)->attr == LOOK.selected);
    e = key(' ');
    CHECK_EQ(purr_tui_check_event(&c, 2, 5, 1, &e), PURR_TUI_ACT_CHANGED);
    CHECK_EQ(c.on, 0);
    CHECK_EQ(purr_tui_check_event(&c, 2, 5, 0, &e), PURR_TUI_ACT_NONE);       /* not focused: the key is not for it */
    CHECK_EQ(c.on, 0);
    e = ptr(PURR_TUI_EV_PTR_DOWN, 10, 5);
    purr_tui_check_event(&c, 2, 5, 0, &e);
    e = ptr(PURR_TUI_EV_PTR_UP, 10, 5);
    CHECK_EQ(purr_tui_check_event(&c, 2, 5, 0, &e), PURR_TUI_ACT_CHANGED);
    CHECK_EQ(c.on, 1);
    e = ptr(PURR_TUI_EV_PTR_UP, 10, 5);                                         /* a lone release toggles nothing */
    CHECK_EQ(purr_tui_check_event(&c, 2, 5, 0, &e), PURR_TUI_ACT_NONE);
    CHECK_EQ(c.on, 1);

    /* text field: typing, editing in the middle, a full buffer, a secret, scrolling a long text */
    char buf[8] = "ab";
    purr_tui_field_t f;
    purr_tui_field_init(&f, buf, sizeof(buf), 0);
    CHECK(f.len == 2 && f.cur == 2);
    e = key('c');
    CHECK_EQ(purr_tui_field_event(&f, 5, 2, 10, &e), PURR_TUI_ACT_CHANGED);
    CHECK_EQ(strcmp(buf, "abc"), 0);
    e = key(PURR_TUI_K_LEFT);
    purr_tui_field_event(&f, 5, 2, 10, &e);
    e = key('X');
    purr_tui_field_event(&f, 5, 2, 10, &e);
    CHECK_EQ(strcmp(buf, "abXc"), 0);                                          /* inserted at the cursor */
    CHECK_EQ(f.cur, 3);
    e = key(PURR_TUI_K_BACKSPACE);
    CHECK_EQ(purr_tui_field_event(&f, 5, 2, 10, &e), PURR_TUI_ACT_CHANGED);
    CHECK_EQ(strcmp(buf, "abc"), 0);
    e = key(PURR_TUI_K_HOME);
    purr_tui_field_event(&f, 5, 2, 10, &e);
    e = key(PURR_TUI_K_BACKSPACE);
    CHECK_EQ(purr_tui_field_event(&f, 5, 2, 10, &e), PURR_TUI_ACT_NONE);       /* nothing before the cursor */
    e = key(PURR_TUI_K_END);
    purr_tui_field_event(&f, 5, 2, 10, &e);
    for (int i = 0; i < 10; i++) {
        e = key('0' + i);
        purr_tui_field_event(&f, 5, 2, 10, &e);
    }
    CHECK_EQ(f.len, 7);                                                         /* capacity 8 leaves room for 7 and the 0 */
    CHECK_EQ(buf[7], '\0');
    CHECK_EQ(strcmp(buf, "abc0123"), 0);
    e = key(PURR_TUI_K_ENTER);
    CHECK_EQ(purr_tui_field_event(&f, 5, 2, 10, &e), PURR_TUI_ACT_ACTIVATED);
    e = key(PURR_TUI_K_ESC);
    CHECK_EQ(purr_tui_field_event(&f, 5, 2, 10, &e), PURR_TUI_ACT_CANCEL);
    e = ptr(PURR_TUI_EV_PTR_DOWN, 7, 2);                                        /* a click puts the cursor on that character */
    purr_tui_field_event(&f, 5, 2, 10, &e);
    CHECK_EQ(f.cur, 2);
    e = ptr(PURR_TUI_EV_PTR_DOWN, 14, 2);                                       /* past the end of the text: at the end */
    purr_tui_field_event(&f, 5, 2, 10, &e);
    CHECK_EQ(f.cur, 7);
    purr_tui_clear(&t, 7);
    purr_tui_field_draw(&t, &f, 5, 2, 10, 1, LOOK);
    CHECK(at(&t, 5, 2)->ch == 'a' && at(&t, 5, 2)->attr == LOOK.selected && at(&t, 12, 2)->ch == ' ' && at(&t, 12, 2)->attr == LOOK.normal);   /* the cursor cell, past the text */
    CHECK(at(&t, 14, 2)->attr == LOOK.selected && at(&t, 15, 2)->attr == 7);   /* the field is exactly 10 cells wide */

    char sec[16] = "";
    purr_tui_field_t s;
    purr_tui_field_init(&s, sec, sizeof(sec), 1);
    e = key('p');
    purr_tui_field_event(&s, 0, 0, 5, &e);
    e = key('w');
    purr_tui_field_event(&s, 0, 0, 5, &e);
    purr_tui_clear(&t, 7);
    purr_tui_field_draw(&t, &s, 0, 0, 5, 0, LOOK);
    CHECK(at(&t, 0, 0)->ch == '*' && at(&t, 1, 0)->ch == '*' && at(&t, 2, 0)->ch == ' ');
    CHECK_EQ(strcmp(sec, "pw"), 0);                                              /* the text itself is kept, only drawn masked */

    char longb[64] = "0123456789ABCDEF";                                         /* longer than the field: the end stays in view */
    purr_tui_field_t lf;
    purr_tui_field_init(&lf, longb, sizeof(longb), 0);
    purr_tui_clear(&t, 7);
    purr_tui_field_draw(&t, &lf, 0, 0, 6, 1, LOOK);
    CHECK(at(&t, 0, 0)->ch == 'B' && at(&t, 4, 0)->ch == 'F' && at(&t, 5, 0)->ch == ' ');   /* the last five characters and the cursor cell */
    char tiny[1] = "x";
    purr_tui_field_t tf;
    purr_tui_field_init(&tf, tiny, sizeof(tiny), 0);                             /* a one-byte buffer holds only the terminator */
    e = key('a');
    CHECK_EQ(purr_tui_field_event(&tf, 0, 0, 5, &e), PURR_TUI_ACT_NONE);
    CHECK_EQ(tf.len, 0);
}

static void test_dialog_keybar(void)
{
    purr_tui_t t;
    purr_tui_init(&t, 40, 15, g_front, g_shown);
    purr_tui_clear(&t, 7);
    purr_tui_dialog(&t, (purr_tui_rect_t){2, 1, 20, 8}, "Reinstalling", A(PURR_TUI_BLACK, PURR_TUI_LGREY), A(PURR_TUI_WHITE, PURR_TUI_LGREY));
    CHECK(at(&t, 2, 1)->ch == PURR_TUI_DTL && at(&t, 21, 8)->ch == PURR_TUI_DBR);
    CHECK(at(&t, 12, 4)->ch == ' ' && at(&t, 12, 4)->attr == A(PURR_TUI_BLACK, PURR_TUI_LGREY));
    CHECK(at(&t, 22, 3)->attr == A(PURR_TUI_DGREY, PURR_TUI_BLACK) && at(&t, 5, 9)->attr == A(PURR_TUI_DGREY, PURR_TUI_BLACK));   /* the shadow */
    int title_x = -1;
    for (int x = 2; x < 22; x++) {
        if (at(&t, x, 1)->ch == 'R') {
            title_x = x;
        }
    }
    CHECK(title_x == 6 && at(&t, title_x - 1, 1)->ch == ' ' && at(&t, title_x + 12, 1)->ch == ' ');       /* centred, with a space either side */
    purr_tui_dialog(&t, (purr_tui_rect_t){0, 10, 12, 4}, "A very long title that cannot fit", 7, 15);        /* a long title is cut, not wrapped over the corners */
    CHECK(at(&t, 0, 10)->ch == PURR_TUI_DTL && at(&t, 11, 10)->ch == PURR_TUI_DTR);
    purr_tui_dialog(&t, (purr_tui_rect_t){0, 0, 5, 3}, "T", 7, 15);                                          /* too narrow for a title: none */
    purr_tui_dialog(&t, (purr_tui_rect_t){30, 10, 20, 8}, NULL, 7, 15);                                      /* off the grid: clipped */

    static const char *const keys[3] = {"Enter", "Esc", "F1"}, *const labels[3] = {"Select", "Back", "Help"};
    purr_tui_keybar(&t, 14, A(PURR_TUI_BLACK, PURR_TUI_CYAN), A(PURR_TUI_RED, PURR_TUI_CYAN), keys, labels, 3);
    CHECK(at(&t, 0, 14)->attr == A(PURR_TUI_BLACK, PURR_TUI_CYAN) && at(&t, 39, 14)->attr == A(PURR_TUI_BLACK, PURR_TUI_CYAN));
    CHECK(at(&t, 1, 14)->ch == 'E' && at(&t, 1, 14)->attr == A(PURR_TUI_RED, PURR_TUI_CYAN));
    CHECK(at(&t, 7, 14)->ch == 'S' && at(&t, 7, 14)->attr == A(PURR_TUI_BLACK, PURR_TUI_CYAN));            /* "Enter" then a space, then "Select" */
    CHECK(at(&t, 14, 14)->ch == 'E' && at(&t, 14, 14)->attr == A(PURR_TUI_RED, PURR_TUI_CYAN));            /* "Select" and a space: the next key */
}

int main(void)
{
    test_input();
    test_menu();
    test_buttons_check_field();
    test_dialog_keybar();
    TK_DONE("test_tui_ui");
}
