/* purr_finish.c - see purr_finish.h. */
#include "purr_finish.h"

#include <stdio.h>
#include <string.h>

#define POLL_MS 250

void purr_finish_init(purr_finish_t *f, const purr_bk_style_t *style, int (*poll)(void *ctx, char *msg, size_t cap), void *ctx, int small)
{
    memset(f, 0, sizeof(*f));
    f->style = style;
    f->poll = poll;
    f->ctx = ctx;
    f->small = small;
    snprintf(f->msg, sizeof(f->msg), "Getting ready...");
    f->since_ms = POLL_MS;                                  /* the first tick polls at once */
}

void purr_finish_tick(purr_finish_t *f, uint32_t dt_ms)
{
    if (f->state != PURR_FINISH_RUNNING) {
        return;
    }
    f->since_ms += dt_ms;
    if (f->since_ms < POLL_MS) {
        return;
    }
    f->since_ms = 0;
    char msg[48] = "";
    int r = f->poll != NULL ? f->poll(f->ctx, msg, sizeof(msg)) : -2;
    if (msg[0] != '\0') {
        snprintf(f->msg, sizeof(f->msg), "%s", msg);
    }
    if (r >= 1000) {
        f->pct = 100;
        f->state = PURR_FINISH_OK;
    } else if (r == -2) {
        f->state = PURR_FINISH_FAILED;
    } else if (r >= 0) {
        f->pct = r / 10;
    }
}

purr_finish_state_t purr_finish_state(const purr_finish_t *f) { return f->state; }

void purr_finish_draw(const purr_finish_t *f, purr_tui_t *t)
{
    const purr_bk_style_t *st = f->style;
    purr_tui_clear(t, st->desk);
    purr_tui_fill(t, (purr_tui_rect_t){0, 0, t->cols, 1}, ' ', st->bar);
    purr_tui_text(t, 1, 0, "PURR OS", st->bar);
    purr_tui_rect_t d = f->small ? (purr_tui_rect_t){1, 2, t->cols - 3, 17} : (purr_tui_rect_t){2, 2, t->cols - 4, 11};
    purr_tui_dialog(t, d, f->small ? "Almost there" : "Just a few more minutes", st->dlg, st->dlg_title);
    int x = d.x + 2, w = d.w - 4;
    if (f->state == PURR_FINISH_FAILED) {
        purr_tui_text_n(t, x, d.y + 2, "The install did not finish.", w, st->warn);
        purr_tui_text_n(t, x, d.y + 3, f->msg, w, st->dlg);
        if (f->hint != NULL) {
            purr_tui_text_n(t, x, d.y + 5, f->hint, w, st->dlg);
        }
        return;
    }
    purr_tui_text_n(t, x, d.y + 2, f->msg, w, st->dlg);
    purr_tui_text(t, x, d.y + 3, "Your files are safe.", st->dlg);
    int by = f->small ? d.y + 6 : d.y + 5;
    purr_tui_hbar(t, x, by, d.w - 10, f->pct, 100, st->dlg_title);
    char n[8];
    snprintf(n, sizeof(n), "%3d%%", f->pct);
    purr_tui_text(t, d.x + d.w - 7, by, n, st->dlg_title);
    purr_tui_text(t, x, by + 2, f->small ? "Starts by itself." : "PURR OS starts by itself.", st->dlg);
    purr_tui_text_n(t, x, by + 3, f->small ? "Keep it charged." : "Keep it charged or plugged in.", w, st->warn);
}
