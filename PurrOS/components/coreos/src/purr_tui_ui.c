#include "purr_tui_ui.h"

#include <string.h>

/* ---- input ---- */

static int clampi(int v, int lo, int hi) { return v < lo ? lo : (v > hi ? hi : v); }
static int absi(int v) { return v < 0 ? -v : v; }

void purr_tui_in_init(purr_tui_input_t *in, int cols, int rows, int cell_w, int cell_h)
{
    memset(in, 0, sizeof(*in));
    in->cols = cols < 1 ? 1 : cols;
    in->rows = rows < 1 ? 1 : rows;
    in->cell_w = cell_w < 1 ? 1 : cell_w;
    in->cell_h = cell_h < 1 ? 1 : cell_h;
    in->px = in->cols * in->cell_w / 2;
    in->py = in->rows * in->cell_h / 2;
}

static void push(purr_tui_input_t *in, purr_tui_ev_type_t type, int key)
{
    if (in->count >= PURR_TUI_EV_QUEUE) {
        in->dropped++;
        return;
    }
    purr_tui_event_t *e = &in->q[(in->head + in->count) % PURR_TUI_EV_QUEUE];
    e->type = type;
    e->key = key;
    e->cx = clampi(in->px / in->cell_w, 0, in->cols - 1);
    e->cy = clampi(in->py / in->cell_h, 0, in->rows - 1);
    in->count++;
}

static void cell_of(const purr_tui_input_t *in, int *cx, int *cy)
{
    *cx = clampi(in->px / in->cell_w, 0, in->cols - 1);
    *cy = clampi(in->py / in->cell_h, 0, in->rows - 1);
}

void purr_tui_in_key(purr_tui_input_t *in, int c)
{
    int k;
    if (c == '\r' || c == '\n') {
        k = PURR_TUI_K_ENTER;
    } else if (c == 27) {
        k = PURR_TUI_K_ESC;
    } else if (c == 8 || c == 127) {
        k = PURR_TUI_K_BACKSPACE;
    } else if (c == '\t') {
        k = PURR_TUI_K_TAB;
    } else if (c >= 0x20 && c < 0x7F) {
        k = c;
    } else if (c >= PURR_TUI_K_ENTER && c <= PURR_TUI_K_END) {
        k = c;                                       /* a driver that already reports the special keys */
    } else {
        return;                                      /* 0 means no key; other control codes are ignored */
    }
    in->last_dev = PURR_TUI_DEV_KEY;
    push(in, PURR_TUI_EV_KEY, k);
}

/* A roll of one step is half a cell, and a fast roll accelerates: 1 step = 4 px, 2 = 12, 3 = 24 (a long roll is clamped at 8 steps). */
static int accel(int d)
{
    int a = absi(clampi(d, -8, 8));
    int step = a * (1 + a) * 2;
    return d < 0 ? -step : step;
}

void purr_tui_in_trackball(purr_tui_input_t *in, int dx, int dy, int click)
{
    int ox, oy;
    cell_of(in, &ox, &oy);
    if (dx != 0 || dy != 0 || click != in->down) {
        in->last_dev = PURR_TUI_DEV_TRACKBALL;
    }
    if (dx != 0 || dy != 0) {
        in->px = clampi(in->px + accel(dx), 0, in->cols * in->cell_w - 1);
        in->py = clampi(in->py + accel(dy), 0, in->rows * in->cell_h - 1);
        int nx, ny;
        cell_of(in, &nx, &ny);
        if (nx != ox || ny != oy) {
            push(in, PURR_TUI_EV_PTR_MOVE, 0);
        }
    }
    if (click && !in->down) {
        in->down = 1;
        push(in, PURR_TUI_EV_PTR_DOWN, 0);
    } else if (!click && in->down) {
        in->down = 0;
        push(in, PURR_TUI_EV_PTR_UP, 0);
    }
}

void purr_tui_in_touch(purr_tui_input_t *in, int x, int y, int pressed)
{
    if (pressed) {
        int ox, oy;
        cell_of(in, &ox, &oy);
        in->last_dev = PURR_TUI_DEV_TOUCH;
        in->px = clampi(x, 0, in->cols * in->cell_w - 1);
        in->py = clampi(y, 0, in->rows * in->cell_h - 1);
        if (!in->touching) {
            in->touching = 1;
            push(in, PURR_TUI_EV_PTR_DOWN, 0);
        } else {
            int nx, ny;
            cell_of(in, &nx, &ny);
            if (nx != ox || ny != oy) {
                push(in, PURR_TUI_EV_PTR_MOVE, 0);
            }
        }
    } else if (in->touching) {
        in->touching = 0;                           /* the position of a lifted finger is unknown: the last one stands */
        push(in, PURR_TUI_EV_PTR_UP, 0);
    }
}

int purr_tui_in_poll(purr_tui_input_t *in, purr_tui_event_t *ev)
{
    if (in->count == 0) {
        return 0;
    }
    *ev = in->q[in->head];
    in->head = (in->head + 1) % PURR_TUI_EV_QUEUE;
    in->count--;
    return 1;
}

int purr_tui_in_cell(const purr_tui_input_t *in, int *cx, int *cy)
{
    if (in->last_dev != PURR_TUI_DEV_TRACKBALL && in->last_dev != PURR_TUI_DEV_TOUCH) {
        return 0;
    }
    cell_of(in, cx, cy);
    return 1;
}

void purr_tui_in_overlay(purr_tui_t *t, const purr_tui_input_t *in)
{
    int cx, cy;
    if (!purr_tui_in_cell(in, &cx, &cy) || cx >= t->cols || cy >= t->rows) {
        return;
    }
    purr_tui_cell_t *c = &t->front[cy * t->cols + cx];
    c->attr = (uint8_t)((PURR_TUI_FG(c->attr) << 4) | PURR_TUI_BG(c->attr));       /* an inverted cell: visible on any theme */
}

/* ---- frames and the key bar ---- */

void purr_tui_dialog(purr_tui_t *t, purr_tui_rect_t r, const char *title, uint8_t attr, uint8_t title_attr)
{
    purr_tui_shadow(t, r);
    purr_tui_fill(t, r, ' ', attr);
    purr_tui_box(t, r, 1, attr);
    if (title != NULL && r.w > 6) {
        int n = (int)strlen(title);
        if (n > r.w - 6) {
            n = r.w - 6;
        }
        int x = r.x + (r.w - (n + 2)) / 2;
        purr_tui_put(t, x, r.y, ' ', title_attr);
        purr_tui_text_n(t, x + 1, r.y, title, n, title_attr);
        purr_tui_put(t, x + 1 + n, r.y, ' ', title_attr);
    }
}

void purr_tui_keybar(purr_tui_t *t, int y, uint8_t attr, uint8_t hot, const char *const *keys, const char *const *labels, int n)
{
    purr_tui_fill(t, (purr_tui_rect_t){0, y, t->cols, 1}, ' ', attr);
    int x = 1;
    for (int i = 0; i < n; i++) {
        x += purr_tui_text(t, x, y, keys[i], hot) + 1;
        x += purr_tui_text(t, x, y, labels[i], attr) + 1;
    }
}

/* ---- the menu ---- */

static int vis_of(purr_tui_rect_t r, int pitch) { int v = r.h / (pitch < 1 ? 1 : pitch); return v < 1 ? 1 : v; }

static int top_for(int sel, int top, int vis, int n)
{
    if (sel < top) {
        top = sel;
    }
    if (sel >= top + vis) {
        top = sel - vis + 1;
    }
    return clampi(top, 0, n > vis ? n - vis : 0);
}

void purr_tui_menu_init(purr_tui_menu_t *m, const char *const *items, int n)
{
    m->items = items;
    m->n = n < 0 ? 0 : n;
    m->sel = 0;
    m->top = 0;
    m->pressed = -1;
}

/* The thumb of the scroll bar: its first row and its length inside the track of r.h rows. */
static void thumb(const purr_tui_menu_t *m, int vis, int track, int top, int *pos, int *len)
{
    int l = track * vis / m->n;
    if (l < 1) {
        l = 1;
    }
    *len = l;
    *pos = m->n > vis ? (track - l) * top / (m->n - vis) : 0;
}

void purr_tui_menu_draw(purr_tui_t *t, const purr_tui_menu_t *m, purr_tui_rect_t r, int pitch, purr_tui_look_t look)
{
    if (pitch < 1) {
        pitch = 1;
    }
    int vis = vis_of(r, pitch);
    int top = top_for(m->sel, m->top, vis, m->n);
    int sb = m->n > vis;
    int tw = sb ? r.w - 1 : r.w;
    for (int i = 0; i < vis && top + i < m->n; i++) {
        int idx = top + i, y = r.y + i * pitch;
        uint8_t a = idx == m->sel ? look.selected : look.normal;
        purr_tui_fill(t, (purr_tui_rect_t){r.x, y, tw, pitch}, ' ', a);
        purr_tui_text_n(t, r.x + 1, y, m->items[idx], tw - 1, a);
    }
    if (sb) {
        int pos, len;
        thumb(m, vis, r.h, top, &pos, &len);
        for (int i = 0; i < r.h; i++) {
            purr_tui_put(t, r.x + r.w - 1, r.y + i, i >= pos && i < pos + len ? PURR_TUI_FULL : PURR_TUI_LIGHT, look.bar);
        }
    }
}

static int menu_hit(const purr_tui_menu_t *m, purr_tui_rect_t r, int pitch, int vis, int top, int cx, int cy)
{
    int sb = m->n > vis;
    int tw = sb ? r.w - 1 : r.w;
    if (cx < r.x || cx >= r.x + tw || cy < r.y || cy >= r.y + vis * pitch) {
        return -1;
    }
    int idx = top + (cy - r.y) / pitch;
    return idx < m->n ? idx : -1;
}

int purr_tui_menu_event(purr_tui_menu_t *m, purr_tui_rect_t r, int pitch, const purr_tui_event_t *ev)
{
    if (pitch < 1) {
        pitch = 1;
    }
    int vis = vis_of(r, pitch);
    int old = m->sel;
    m->top = top_for(m->sel, m->top, vis, m->n);
    if (m->n == 0) {
        return ev->type == PURR_TUI_EV_KEY && ev->key == PURR_TUI_K_ESC ? PURR_TUI_ACT_CANCEL : PURR_TUI_ACT_NONE;
    }
    switch (ev->type) {
    case PURR_TUI_EV_KEY:
        switch (ev->key) {
        case 'w': case 'W':                                 /* the T-Deck keyboard has no arrow keys: W and S move, D or space picks, A goes back (a menu has no text input) */
        case PURR_TUI_K_UP: m->sel--; break;
        case 's': case 'S':
        case PURR_TUI_K_DOWN: m->sel++; break;
        case PURR_TUI_K_PGUP: m->sel -= vis; break;
        case PURR_TUI_K_PGDN: m->sel += vis; break;
        case PURR_TUI_K_HOME: m->sel = 0; break;
        case PURR_TUI_K_END: m->sel = m->n - 1; break;
        case 'd': case 'D': case ' ':
        case PURR_TUI_K_ENTER: return PURR_TUI_ACT_ACTIVATED;
        case 'a': case 'A':
        case PURR_TUI_K_ESC: return PURR_TUI_ACT_CANCEL;
        default: return PURR_TUI_ACT_NONE;
        }
        break;
    case PURR_TUI_EV_PTR_MOVE: {
        int h = menu_hit(m, r, pitch, vis, m->top, ev->cx, ev->cy);
        if (h >= 0) {
            m->sel = h;
        }
        break;
    }
    case PURR_TUI_EV_PTR_DOWN: {
        int h = menu_hit(m, r, pitch, vis, m->top, ev->cx, ev->cy);
        m->pressed = h;
        if (h >= 0) {
            m->sel = h;
        } else if (m->n > vis && ev->cx == r.x + r.w - 1 && ev->cy >= r.y && ev->cy < r.y + r.h) {      /* the scroll bar: a page towards the click */
            int pos, len;
            thumb(m, vis, r.h, m->top, &pos, &len);
            m->sel += ev->cy < r.y + pos ? -vis : (ev->cy >= r.y + pos + len ? vis : 0);
        }
        break;
    }
    case PURR_TUI_EV_PTR_UP: {
        int h = menu_hit(m, r, pitch, vis, m->top, ev->cx, ev->cy);
        int was = m->pressed;
        m->pressed = -1;
        if (was >= 0 && h == was) {
            return PURR_TUI_ACT_ACTIVATED;
        }
        return PURR_TUI_ACT_NONE;
    }
    default:
        return PURR_TUI_ACT_NONE;
    }
    m->sel = clampi(m->sel, 0, m->n - 1);
    m->top = top_for(m->sel, m->top, vis, m->n);
    return m->sel != old ? PURR_TUI_ACT_CHANGED : PURR_TUI_ACT_NONE;
}

/* ---- buttons ---- */

void purr_tui_buttons_init(purr_tui_buttons_t *b, const char *const *labels, int n)
{
    b->labels = labels;
    b->n = n < 0 ? 0 : n;
    b->focus = 0;
    b->pressed = -1;
}

static int button_x(const purr_tui_buttons_t *b, int x, int i)
{
    for (int k = 0; k < i; k++) {
        x += (int)strlen(b->labels[k]) + 5;           /* "[ " + label + " ]" and a space */
    }
    return x;
}

void purr_tui_buttons_draw(purr_tui_t *t, const purr_tui_buttons_t *b, int x, int y, purr_tui_look_t look)
{
    for (int i = 0; i < b->n; i++) {
        uint8_t a = i == b->focus ? look.selected : look.normal;
        int bx = button_x(b, x, i);
        purr_tui_put(t, bx, y, '[', a);
        purr_tui_put(t, bx + 1, y, ' ', a);
        int n = purr_tui_text(t, bx + 2, y, b->labels[i], a);
        purr_tui_put(t, bx + 2 + n, y, ' ', a);
        purr_tui_put(t, bx + 3 + n, y, ']', a);
    }
}

static int button_hit(const purr_tui_buttons_t *b, int x, int y, int cx, int cy)
{
    if (cy != y) {
        return -1;
    }
    for (int i = 0; i < b->n; i++) {
        int bx = button_x(b, x, i);
        if (cx >= bx && cx < bx + (int)strlen(b->labels[i]) + 4) {
            return i;
        }
    }
    return -1;
}

int purr_tui_buttons_event(purr_tui_buttons_t *b, int x, int y, const purr_tui_event_t *ev)
{
    int old = b->focus;
    if (b->n == 0) {
        return PURR_TUI_ACT_NONE;
    }
    switch (ev->type) {
    case PURR_TUI_EV_KEY:
        switch (ev->key) {
        case 'a': case 'A':                                 /* A and D move between buttons, space picks (no arrow keys on the T-Deck) */
        case PURR_TUI_K_LEFT: b->focus = clampi(b->focus - 1, 0, b->n - 1); break;
        case 'd': case 'D':
        case PURR_TUI_K_RIGHT: b->focus = clampi(b->focus + 1, 0, b->n - 1); break;
        case PURR_TUI_K_TAB: b->focus = (b->focus + 1) % b->n; break;
        case ' ':
        case PURR_TUI_K_ENTER: return PURR_TUI_ACT_ACTIVATED;
        case PURR_TUI_K_ESC: return PURR_TUI_ACT_CANCEL;
        default: return PURR_TUI_ACT_NONE;
        }
        break;
    case PURR_TUI_EV_PTR_MOVE: {
        int h = button_hit(b, x, y, ev->cx, ev->cy);
        if (h >= 0) {
            b->focus = h;
        }
        break;
    }
    case PURR_TUI_EV_PTR_DOWN:
        b->pressed = button_hit(b, x, y, ev->cx, ev->cy);
        if (b->pressed >= 0) {
            b->focus = b->pressed;
        }
        break;
    case PURR_TUI_EV_PTR_UP: {
        int h = button_hit(b, x, y, ev->cx, ev->cy), was = b->pressed;
        b->pressed = -1;
        if (was >= 0 && h == was) {
            return PURR_TUI_ACT_ACTIVATED;
        }
        return PURR_TUI_ACT_NONE;
    }
    default:
        return PURR_TUI_ACT_NONE;
    }
    return b->focus != old ? PURR_TUI_ACT_CHANGED : PURR_TUI_ACT_NONE;
}

/* ---- checkbox ---- */

void purr_tui_check_draw(purr_tui_t *t, const purr_tui_check_t *c, int x, int y, int focused, purr_tui_look_t look)
{
    uint8_t a = focused ? look.selected : look.normal;
    purr_tui_put(t, x, y, '[', a);
    purr_tui_put(t, x + 1, y, c->on ? 'x' : ' ', a);
    purr_tui_put(t, x + 2, y, ']', a);
    purr_tui_put(t, x + 3, y, ' ', a);
    purr_tui_text(t, x + 4, y, c->label, a);
}

static int check_hit(const purr_tui_check_t *c, int x, int y, int cx, int cy)
{
    return cy == y && cx >= x && cx < x + 4 + (int)strlen(c->label);
}

int purr_tui_check_event(purr_tui_check_t *c, int x, int y, int focused, const purr_tui_event_t *ev)
{
    if (ev->type == PURR_TUI_EV_KEY && focused && (ev->key == ' ' || ev->key == PURR_TUI_K_ENTER)) {
        c->on = !c->on;
        return PURR_TUI_ACT_CHANGED;
    }
    if (ev->type == PURR_TUI_EV_PTR_DOWN) {
        c->pressed = check_hit(c, x, y, ev->cx, ev->cy);
    } else if (ev->type == PURR_TUI_EV_PTR_UP) {
        int was = c->pressed;
        c->pressed = 0;
        if (was && check_hit(c, x, y, ev->cx, ev->cy)) {
            c->on = !c->on;
            return PURR_TUI_ACT_CHANGED;
        }
    }
    return PURR_TUI_ACT_NONE;
}

/* ---- text field ---- */

void purr_tui_field_init(purr_tui_field_t *f, char *buf, int cap, int secret)
{
    f->buf = buf;
    f->cap = cap < 1 ? 1 : cap;
    f->secret = secret;
    buf[f->cap - 1] = '\0';
    f->len = (int)strlen(buf);
    f->cur = f->len;
}

static int field_start(const purr_tui_field_t *f, int w) { return f->cur >= w ? f->cur - w + 1 : 0; }

void purr_tui_field_draw(purr_tui_t *t, const purr_tui_field_t *f, int x, int y, int w, int focused, purr_tui_look_t look)
{
    purr_tui_fill(t, (purr_tui_rect_t){x, y, w, 1}, ' ', look.selected);
    int start = field_start(f, w);
    for (int i = 0; i < w && start + i < f->len; i++) {
        purr_tui_put(t, x + i, y, f->secret ? '*' : (uint8_t)f->buf[start + i], look.selected);
    }
    if (focused) {
        int cx = f->cur - start;
        if (cx >= 0 && cx < w) {
            uint8_t ch = cx + start < f->len ? (f->secret ? '*' : (uint8_t)f->buf[cx + start]) : ' ';
            purr_tui_put(t, x + cx, y, ch, look.normal);       /* the cursor is the cell in the other colours */
        }
    }
}

int purr_tui_field_event(purr_tui_field_t *f, int x, int y, int w, const purr_tui_event_t *ev)
{
    if (ev->type == PURR_TUI_EV_PTR_DOWN) {
        if (ev->cy == y && ev->cx >= x && ev->cx < x + w) {
            f->cur = clampi(field_start(f, w) + ev->cx - x, 0, f->len);
        }
        return PURR_TUI_ACT_NONE;
    }
    if (ev->type != PURR_TUI_EV_KEY) {
        return PURR_TUI_ACT_NONE;
    }
    int k = ev->key;
    if (k >= 0x20 && k < 0x7F) {
        if (f->len >= f->cap - 1) {
            return PURR_TUI_ACT_NONE;
        }
        memmove(f->buf + f->cur + 1, f->buf + f->cur, (size_t)(f->len - f->cur + 1));
        f->buf[f->cur++] = (char)k;
        f->len++;
        return PURR_TUI_ACT_CHANGED;
    }
    switch (k) {
    case PURR_TUI_K_BACKSPACE:
        if (f->cur == 0) {
            return PURR_TUI_ACT_NONE;
        }
        memmove(f->buf + f->cur - 1, f->buf + f->cur, (size_t)(f->len - f->cur + 1));
        f->cur--;
        f->len--;
        return PURR_TUI_ACT_CHANGED;
    case PURR_TUI_K_LEFT: f->cur = clampi(f->cur - 1, 0, f->len); break;
    case PURR_TUI_K_RIGHT: f->cur = clampi(f->cur + 1, 0, f->len); break;
    case PURR_TUI_K_HOME: f->cur = 0; break;
    case PURR_TUI_K_END: f->cur = f->len; break;
    case PURR_TUI_K_ENTER: return PURR_TUI_ACT_ACTIVATED;
    case PURR_TUI_K_ESC: return PURR_TUI_ACT_CANCEL;
    default: break;
    }
    return PURR_TUI_ACT_NONE;
}
