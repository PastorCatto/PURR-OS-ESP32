/* purr_takeover.c - see purr_takeover.h. */
#include "purr_takeover.h"

#include <string.h>

void purr_takeover_init(purr_takeover_t *t)
{
    memset(t, 0, sizeof(*t));
}

static int same(const purr_takeover_t *t, const uint8_t peer[8])
{
    return memcmp(t->peer, peer, 8) == 0;
}

const char *purr_takeover_may_ask(purr_takeover_t *t, const uint8_t peer[8], int allowed_at_setup, int paired, uint32_t now_ms)
{
    (void)peer;
    if (!allowed_at_setup) {
        return "this device does not allow remote administrators";
    }
    if (!paired) {
        return "only a paired device may ask";
    }
    if (t->state != PURR_TAKE_IDLE) {
        return "another remote administrator is here";
    }
    if (t->wrong >= PURR_TAKE_TRIES) {
        if (now_ms - t->wrong_ms < PURR_TAKE_WAIT_MS) {
            return "too many wrong passwords: try again in a few minutes";
        }
        t->wrong = 0;
    }
    return NULL;
}

int purr_takeover_answer(purr_takeover_t *t, const uint8_t peer[8], int admin_ok, uint32_t now_ms)
{
    if (t->state != PURR_TAKE_IDLE) {
        return 0;
    }
    if (!admin_ok) {
        t->wrong++;
        t->wrong_ms = now_ms;
        return 0;
    }
    t->wrong = 0;
    memcpy(t->peer, peer, 8);
    t->state = PURR_TAKE_WARNING;
    t->since_ms = t->heard_ms = now_ms;
    return 1;
}

static purr_take_event_t end(purr_takeover_t *t)
{
    purr_take_event_t ev = t->state == PURR_TAKE_ACTIVE ? PURR_TAKE_END : PURR_TAKE_NOTHING;   /* a warning stopped changes no session */
    t->state = PURR_TAKE_IDLE;
    memset(t->peer, 0, sizeof(t->peer));
    return ev;
}

int purr_takeover_stop_here(purr_takeover_t *t, int local_admin_ok, purr_take_event_t *ev)
{
    *ev = PURR_TAKE_NOTHING;
    if (!local_admin_ok || t->state == PURR_TAKE_IDLE) {
        return 0;
    }
    *ev = end(t);
    return 1;
}

purr_take_event_t purr_takeover_stop_there(purr_takeover_t *t, const uint8_t peer[8])
{
    if (t->state == PURR_TAKE_IDLE || !same(t, peer)) {
        return PURR_TAKE_NOTHING;
    }
    return end(t);
}

void purr_takeover_heard(purr_takeover_t *t, const uint8_t peer[8], uint32_t now_ms)
{
    if (t->state != PURR_TAKE_IDLE && same(t, peer)) {
        t->heard_ms = now_ms;
    }
}

purr_take_event_t purr_takeover_tick(purr_takeover_t *t, uint32_t now_ms)
{
    if (t->state == PURR_TAKE_WARNING && now_ms - t->since_ms >= PURR_TAKE_WARNING_MS) {
        if (now_ms - t->heard_ms >= PURR_TAKE_GONE_MS) {
            end(t);
            return PURR_TAKE_GONE;
        }
        t->state = PURR_TAKE_ACTIVE;
        t->heard_ms = now_ms;
        return PURR_TAKE_NOW;
    }
    if (t->state == PURR_TAKE_ACTIVE && now_ms - t->heard_ms >= PURR_TAKE_SILENT_MS) {
        return end(t);
    }
    return PURR_TAKE_NOTHING;
}

uint32_t purr_takeover_seconds_left(const purr_takeover_t *t, uint32_t now_ms)
{
    if (t->state != PURR_TAKE_WARNING || now_ms - t->since_ms >= PURR_TAKE_WARNING_MS) {
        return 0;
    }
    return (PURR_TAKE_WARNING_MS - (now_ms - t->since_ms) + 999) / 1000;
}
