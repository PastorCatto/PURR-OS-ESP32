/* test_takeover.c - the forced sign-in rules of purr_takeover.c. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "purr_takeover.h"
#include "testkit.h"

static const uint8_t A[8] = {1, 2, 3, 4, 5, 6, 7, 8};
static const uint8_t B[8] = {9, 9, 9, 9, 9, 9, 9, 9};

static void test_asking(void)
{
    purr_takeover_t t;
    purr_takeover_init(&t);
    CHECK(purr_takeover_may_ask(&t, A, 0, 1, 0) != NULL);              /* not allowed at setup */
    CHECK(purr_takeover_may_ask(&t, A, 1, 0, 0) != NULL);              /* not paired */
    CHECK(purr_takeover_may_ask(&t, A, 1, 1, 0) == NULL);
    CHECK_EQ(purr_takeover_answer(&t, A, 1, 1000), 1);
    CHECK_EQ(t.state, PURR_TAKE_WARNING);
    CHECK(purr_takeover_may_ask(&t, B, 1, 1, 1000) != NULL);           /* one at a time */
    CHECK_EQ(purr_takeover_answer(&t, B, 1, 1000), 0);
}

static void test_wrong_passwords(void)
{
    purr_takeover_t t;
    purr_takeover_init(&t);
    for (int i = 0; i < PURR_TAKE_TRIES; i++) {
        CHECK(purr_takeover_may_ask(&t, A, 1, 1, 100) == NULL);
        CHECK_EQ(purr_takeover_answer(&t, A, 0, 100), 0);
    }
    CHECK(purr_takeover_may_ask(&t, A, 1, 1, 100 + PURR_TAKE_WAIT_MS - 1) != NULL);
    CHECK(purr_takeover_may_ask(&t, B, 1, 1, 200) != NULL);           /* another paired device does not get new tries */
    CHECK(purr_takeover_may_ask(&t, A, 1, 1, 100 + PURR_TAKE_WAIT_MS) == NULL);
    CHECK_EQ(t.wrong, 0);
}

static void test_warning_and_session(void)
{
    purr_takeover_t t;
    uint32_t t0 = 0xFFFFF000u;                                         /* across the wrap of the clock */
    purr_takeover_init(&t);
    CHECK_EQ(purr_takeover_answer(&t, A, 1, t0), 1);
    CHECK_EQ(purr_takeover_seconds_left(&t, t0), 30);
    CHECK_EQ(purr_takeover_seconds_left(&t, t0 + 29001), 1);
    purr_takeover_heard(&t, A, t0 + 20000);
    CHECK_EQ(purr_takeover_tick(&t, t0 + 29999), PURR_TAKE_NOTHING);
    CHECK_EQ(purr_takeover_tick(&t, t0 + PURR_TAKE_WARNING_MS), PURR_TAKE_NOW);
    CHECK_EQ(t.state, PURR_TAKE_ACTIVE);
    CHECK_EQ(purr_takeover_seconds_left(&t, t0 + PURR_TAKE_WARNING_MS), 0);
    uint32_t t1 = t0 + PURR_TAKE_WARNING_MS;
    purr_takeover_heard(&t, A, t1 + 100000);
    purr_takeover_heard(&t, B, t1 + 200000);                           /* another device's words do not keep it */
    CHECK_EQ(purr_takeover_tick(&t, t1 + 100000 + PURR_TAKE_SILENT_MS - 1), PURR_TAKE_NOTHING);
    CHECK_EQ(purr_takeover_tick(&t, t1 + 100000 + PURR_TAKE_SILENT_MS), PURR_TAKE_END);
    CHECK_EQ(t.state, PURR_TAKE_IDLE);
}

static void test_gone_during_warning(void)
{
    purr_takeover_t t;
    purr_takeover_init(&t);
    CHECK_EQ(purr_takeover_answer(&t, A, 1, 0), 1);
    CHECK_EQ(purr_takeover_tick(&t, PURR_TAKE_WARNING_MS), PURR_TAKE_GONE);     /* nothing since the start: nobody is signed out */
    CHECK_EQ(t.state, PURR_TAKE_IDLE);
}

static void test_stopping(void)
{
    purr_takeover_t t;
    purr_take_event_t ev;
    purr_takeover_init(&t);
    CHECK_EQ(purr_takeover_stop_here(&t, 1, &ev), 0);                  /* nothing to stop */
    CHECK_EQ(purr_takeover_answer(&t, A, 1, 0), 1);
    CHECK_EQ(purr_takeover_stop_here(&t, 0, &ev), 0);                  /* not an administrator of this device */
    CHECK_EQ(t.state, PURR_TAKE_WARNING);
    CHECK_EQ(purr_takeover_stop_here(&t, 1, &ev), 1);
    CHECK_EQ(ev, PURR_TAKE_NOTHING);                                   /* the local user was never signed out */
    CHECK_EQ(t.state, PURR_TAKE_IDLE);

    CHECK_EQ(purr_takeover_answer(&t, A, 1, 0), 1);
    purr_takeover_heard(&t, A, 25000);
    CHECK_EQ(purr_takeover_tick(&t, 30000), PURR_TAKE_NOW);
    CHECK_EQ(purr_takeover_stop_there(&t, B), PURR_TAKE_NOTHING);
    CHECK_EQ(purr_takeover_stop_there(&t, A), PURR_TAKE_END);
    CHECK_EQ(purr_takeover_answer(&t, A, 1, 0), 1);
    CHECK_EQ(purr_takeover_stop_there(&t, A), PURR_TAKE_NOTHING);      /* a request given up: no session to end */
    CHECK_EQ(t.state, PURR_TAKE_IDLE);
}

int main(void)
{
    test_asking();
    test_wrong_passwords();
    test_warning_and_session();
    test_gone_during_warning();
    test_stopping();
    TK_DONE("test_takeover");
}
