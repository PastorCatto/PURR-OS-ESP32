/* test_share.c - sharing a package over the link (purr_share.h): the frames, the receiving side and the sending side, with hostile and out-of-order input. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "purr_share.h"
#include "purr_abi.h"
#include "testkit.h"

static const uint8_t A[8] = {1, 2, 3, 4, 5, 6, 7, 8}, B[8] = {9, 9, 9, 9, 9, 9, 9, 9};

static int offer(uint8_t *out, const char *name, const char *ver, uint32_t size, uint8_t kind)
{
    purr_share_offer_t o = {.kind = kind, .size = size};
    snprintf(o.name, sizeof(o.name), "%s", name);
    snprintf(o.version, sizeof(o.version), "%s", ver);
    return purr_share_offer_put(&o, out, 64);
}

static void test_frames(void)
{
    uint8_t m[1024];
    purr_share_offer_t o;
    int n = offer(m, "nodes", "0.2.0", 30000, PURR_SHARE_KIND_APP);
    CHECK_EQ(n, 8 + 5 + 5);
    CHECK_EQ(purr_share_offer_get(m, n, &o), 0);
    CHECK(strcmp(o.name, "nodes") == 0 && strcmp(o.version, "0.2.0") == 0 && o.size == 30000 && o.kind == PURR_SHARE_KIND_APP);
    CHECK_EQ(purr_share_offer_get(m, n - 1, &o), -1);                 /* cut */
    CHECK_EQ(purr_share_offer_get(m, n + 1, &o), -1);                 /* padded */
    m[7] = 0x07;                                                      /* a control character in the name */
    CHECK_EQ(purr_share_offer_get(m, n, &o), -1);
    n = offer(m, "x", "", 1, PURR_SHARE_KIND_APP);
    CHECK_EQ(purr_share_offer_get(m, n, &o), 0);                      /* no version is fine */
    m[6] = 40;                                                        /* a name longer than its frame */
    CHECK_EQ(purr_share_offer_get(m, n, &o), -1);

    n = purr_share_reply_put(PURR_SHARE_ANSWER, PURR_SHARE_REFUSED, "not now", m, sizeof(m));
    CHECK(n == 9 && m[0] == PURR_SHARE_ANSWER && m[1] == PURR_SHARE_REFUSED && memcmp(m + 2, "not now", 7) == 0);
    CHECK_EQ(purr_share_reply_put(PURR_SHARE_DATA, 0, "x", m, sizeof(m)), -1);
    CHECK_EQ(purr_share_reply_put(PURR_SHARE_RESULT, 0, "a long explanation", m, 6), 6);
    CHECK_EQ(purr_share_data_put(0, m, 0, m + 100, 100), -1);
    CHECK_EQ(purr_share_data_put(0, m, PURR_SHARE_CHUNK + 1, m, 2000), -1);
}

/* a whole transfer of `size` bytes in chunks of `step` */
static void test_transfer(void)
{
    static uint8_t file[5000], got[5000];
    for (int i = 0; i < (int)sizeof(file); i++) {
        file[i] = (uint8_t)(i * 7 + i / 251);
    }
    purr_share_rx_t r;
    purr_share_rx_reset(&r);
    uint8_t m[1100];
    int n = offer(m, "game", "1.0.0", sizeof(file), PURR_SHARE_KIND_APP);
    CHECK_EQ(purr_share_rx_feed(&r, A, m, n, 100000, NULL, 10), PURR_SHARE_EV_OFFER);
    CHECK(r.state == PURR_SHARE_RX_IDLE && memcmp(r.peer, A, 8) == 0 && r.offer.size == sizeof(file));
    n = purr_share_data_put(0, file, 100, m, sizeof(m));                  /* data before it is accepted: ignored */
    CHECK_EQ(purr_share_rx_feed(&r, A, m, n, 100000, got, 11), PURR_SHARE_EV_NONE);
    purr_share_rx_accept(&r, 20);
    int off = 0, step = PURR_SHARE_CHUNK, datas = 0;
    purr_share_event_t ev = PURR_SHARE_EV_NONE;
    while (off < (int)sizeof(file)) {
        int k = (int)sizeof(file) - off < step ? (int)sizeof(file) - off : step;
        n = purr_share_data_put((uint32_t)off, file + off, k, m, sizeof(m));
        CHECK_EQ(n, 5 + k);
        CHECK_EQ(purr_share_rx_feed(&r, B, m, n, 100000, got, 30), PURR_SHARE_EV_NONE);     /* another device cannot add to it */
        ev = purr_share_rx_feed(&r, A, m, n, 100000, got, 30 + off);
        datas += ev == PURR_SHARE_EV_DATA;
        off += k;
    }
    CHECK_EQ(ev, PURR_SHARE_EV_COMPLETE);
    CHECK_EQ(datas, 5);
    CHECK(r.state == PURR_SHARE_RX_COMPLETE && r.got == sizeof(file) && memcmp(file, got, sizeof(file)) == 0);
    n = offer(m, "other", "1.0.0", 100, PURR_SHARE_KIND_APP);              /* one at a time, even once it is all in */
    CHECK_EQ(purr_share_rx_feed(&r, B, m, n, 100000, got, 99), PURR_SHARE_EV_BUSY);
    CHECK(memcmp(r.peer, A, 8) == 0 && r.offer.size == sizeof(file));
    m[0] = PURR_SHARE_CANCEL;
    CHECK_EQ(purr_share_rx_feed(&r, B, m, 1, 100000, got, 99), PURR_SHARE_EV_NONE);
    CHECK_EQ(purr_share_rx_feed(&r, A, m, 1, 100000, got, 99), PURR_SHARE_EV_ENDED);
    CHECK(r.state == PURR_SHARE_RX_IDLE);
}

static void test_refusals(void)
{
    purr_share_rx_t r;
    purr_share_rx_reset(&r);
    static uint8_t got[2000];
    uint8_t m[1100], file[2000] = {0};
    int n = offer(m, "big", "1", 100001, PURR_SHARE_KIND_APP);
    CHECK_EQ(purr_share_rx_feed(&r, A, m, n, 100000, NULL, 0), PURR_SHARE_EV_TOO_BIG);
    n = offer(m, "none", "1", 0, PURR_SHARE_KIND_APP);
    CHECK_EQ(purr_share_rx_feed(&r, A, m, n, 100000, NULL, 0), PURR_SHARE_EV_NONE);
    n = offer(m, "odd", "1", 10, 9);                                       /* a kind it does not know */
    CHECK_EQ(purr_share_rx_feed(&r, A, m, n, 100000, NULL, 0), PURR_SHARE_EV_NONE);
    CHECK_EQ(purr_share_rx_feed(&r, A, m, 0, 100000, NULL, 0), PURR_SHARE_EV_NONE);

    /* a gap, a repeat, and too much each end it */
    const struct { uint32_t first, second; int k2; } bad[] = {{0, 960, 100}, {0, 0, 100}, {0, 100, 960}};
    for (int i = 0; i < 3; i++) {
        purr_share_rx_reset(&r);
        n = offer(m, "app", "1", 1000, PURR_SHARE_KIND_APP);
        CHECK_EQ(purr_share_rx_feed(&r, A, m, n, 100000, got, 0), PURR_SHARE_EV_OFFER);
        purr_share_rx_accept(&r, 0);
        n = purr_share_data_put(bad[i].first, file, 100, m, sizeof(m));
        CHECK_EQ(purr_share_rx_feed(&r, A, m, n, 100000, got, 1), PURR_SHARE_EV_DATA);
        n = purr_share_data_put(bad[i].second, file, bad[i].k2, m, sizeof(m));
        CHECK_EQ(purr_share_rx_feed(&r, A, m, n, 100000, got, 2), PURR_SHARE_EV_ENDED);
        CHECK(r.state == PURR_SHARE_RX_IDLE);
    }
    /* a data frame with no bytes, or a header only */
    purr_share_rx_reset(&r);
    n = offer(m, "app", "1", 1000, PURR_SHARE_KIND_APP);
    purr_share_rx_feed(&r, A, m, n, 100000, got, 0);
    purr_share_rx_accept(&r, 0);
    m[0] = PURR_SHARE_DATA;
    CHECK_EQ(purr_share_rx_feed(&r, A, m, 3, 100000, got, 1), PURR_SHARE_EV_ENDED);

    /* the same device starts over before it finished: the new offer replaces the old; another device's does not */
    purr_share_rx_reset(&r);
    n = offer(m, "app", "1", 1000, PURR_SHARE_KIND_APP);
    purr_share_rx_feed(&r, A, m, n, 100000, got, 0);
    purr_share_rx_accept(&r, 0);
    n = purr_share_data_put(0, file, 100, m, sizeof(m));
    CHECK_EQ(purr_share_rx_feed(&r, A, m, n, 100000, got, 1), PURR_SHARE_EV_DATA);
    n = offer(m, "app2", "1", 500, PURR_SHARE_KIND_APP);
    CHECK_EQ(purr_share_rx_feed(&r, B, m, n, 100000, got, 2), PURR_SHARE_EV_BUSY);
    CHECK_EQ(purr_share_rx_feed(&r, A, m, n, 100000, got, 2), PURR_SHARE_EV_OFFER);
    CHECK(r.state == PURR_SHARE_RX_IDLE && r.got == 0 && r.offer.size == 500);
    n = offer(m, "huge", "1", 200000, PURR_SHARE_KIND_APP);                  /* too big: refused without touching the one under way */
    purr_share_rx_accept(&r, 3);
    CHECK_EQ(purr_share_rx_feed(&r, A, m, n, 100000, got, 4), PURR_SHARE_EV_TOO_BIG);
    CHECK(r.state == PURR_SHARE_RX_DATA && r.offer.size == 500);

    /* waiting too long */
    purr_share_rx_reset(&r);
    n = offer(m, "app", "1", 1000, PURR_SHARE_KIND_APP);
    purr_share_rx_feed(&r, A, m, n, 100000, got, 0);
    CHECK_EQ(purr_share_rx_timed_out(&r, 10000000u), 0);                  /* not accepted: nothing to time out */
    purr_share_rx_accept(&r, 0xFFFFFF00u);                                /* the millisecond counter may wrap */
    CHECK_EQ(purr_share_rx_timed_out(&r, 0x00000100u), 0);
    CHECK_EQ(purr_share_rx_timed_out(&r, PURR_SHARE_IDLE_MS), 1);
}

/* Both sides against each other: the frames each makes go to the other. */
static void test_sending(void)
{
    static uint8_t pkg[2500], got[2500], frame[PURR_SHARE_FRAME_MAX];
    for (int i = 0; i < (int)sizeof(pkg); i++) {
        pkg[i] = (uint8_t)(i * 7);
    }
    purr_share_offer_t o = {.kind = PURR_SHARE_KIND_APP, .size = sizeof(pkg)};
    snprintf(o.name, sizeof(o.name), "nodes");
    snprintf(o.version, sizeof(o.version), "0.2.0");
    purr_share_tx_t t;
    purr_share_rx_t r;
    uint8_t reply[64];
    CHECK_EQ(purr_share_tx_start(&t, B, &o, NULL, 0), -1);
    CHECK_EQ(purr_share_tx_start(&t, B, &o, pkg, 1000), 0);
    purr_share_rx_reset(&r);
    int n = purr_share_tx_next(&t, frame, sizeof(frame));
    CHECK(n > 0 && frame[0] == PURR_SHARE_OFFER);
    CHECK_EQ(purr_share_tx_next(&t, frame, sizeof(frame)), n);          /* until the link takes it, the same again */
    CHECK_EQ(purr_share_rx_feed(&r, A, frame, n, 100000, got, 1000), PURR_SHARE_EV_OFFER);
    purr_share_tx_sent(&t, 1000);
    CHECK_EQ(t.state, PURR_SHARE_TX_ASKED);
    CHECK_EQ(purr_share_tx_next(&t, frame, sizeof(frame)), 0);          /* nothing until the answer */
    purr_share_rx_accept(&r, 1000);
    n = purr_share_reply_put(PURR_SHARE_ANSWER, PURR_SHARE_OK, "", reply, sizeof(reply));
    CHECK_EQ(purr_share_tx_feed(&t, A, reply, n, 1100), 0);             /* not from the one it was offered to */
    CHECK_EQ(t.state, PURR_SHARE_TX_ASKED);
    CHECK_EQ(purr_share_tx_feed(&t, B, reply, n, 1100), 0);
    CHECK_EQ(t.state, PURR_SHARE_TX_DATA);
    int frames = 0;
    purr_share_event_t ev = PURR_SHARE_EV_NONE;
    while ((n = purr_share_tx_next(&t, frame, sizeof(frame))) > 0 && frames < 10) {
        ev = purr_share_rx_feed(&r, A, frame, n, 100000, got, 1200);
        purr_share_tx_sent(&t, 1200);
        frames++;
    }
    CHECK_EQ(frames, 3);
    CHECK_EQ(ev, PURR_SHARE_EV_COMPLETE);
    CHECK(t.state == PURR_SHARE_TX_SENT && t.sent == sizeof(pkg) && memcmp(got, pkg, sizeof(pkg)) == 0);
    n = purr_share_reply_put(PURR_SHARE_RESULT, PURR_SHARE_OK, "installed", reply, sizeof(reply));
    CHECK_EQ(purr_share_tx_feed(&t, B, reply, n, 1300), 1);
    CHECK(t.state == PURR_SHARE_TX_DONE && t.code == PURR_SHARE_OK && strcmp(t.text, "installed") == 0);
    CHECK_EQ(purr_share_tx_feed(&t, B, reply, n, 1301), 0);             /* over is over */

    /* said no; control characters in the words shown */
    purr_share_tx_start(&t, B, &o, pkg, 0);
    purr_share_tx_sent(&t, 0);
    n = purr_share_reply_put(PURR_SHARE_ANSWER, PURR_SHARE_REFUSED, "not\x1b[2J waiting\n", reply, sizeof(reply));
    CHECK_EQ(purr_share_tx_feed(&t, B, reply, n, 1), 1);
    CHECK(t.state == PURR_SHARE_TX_DONE && t.code == PURR_SHARE_REFUSED && strcmp(t.text, "not?[2J waiting?") == 0);

    /* a result or a second answer at the wrong time changes nothing; an early "installed" is a failure */
    purr_share_tx_start(&t, B, &o, pkg, 0);
    n = purr_share_reply_put(PURR_SHARE_RESULT, PURR_SHARE_OK, "", reply, sizeof(reply));
    CHECK_EQ(purr_share_tx_feed(&t, B, reply, n, 1), 0);                /* before the offer went */
    purr_share_tx_sent(&t, 1);
    CHECK_EQ(purr_share_tx_feed(&t, B, reply, n, 2), 0);                /* before the answer */
    n = purr_share_reply_put(PURR_SHARE_ANSWER, PURR_SHARE_OK, "", reply, sizeof(reply));
    purr_share_tx_feed(&t, B, reply, n, 3);
    CHECK_EQ(purr_share_tx_feed(&t, B, reply, n, 4), 0);
    CHECK_EQ(t.state, PURR_SHARE_TX_DATA);
    n = purr_share_reply_put(PURR_SHARE_RESULT, PURR_SHARE_OK, "", reply, sizeof(reply));
    CHECK_EQ(purr_share_tx_feed(&t, B, reply, n, 5), 1);
    CHECK_EQ(t.code, PURR_SHARE_FAILED);

    /* cancelled by the other side, short and unknown messages */
    purr_share_tx_start(&t, B, &o, pkg, 0);
    purr_share_tx_sent(&t, 0);
    uint8_t cancel[1] = {PURR_SHARE_CANCEL}, junk[3] = {77, 0, 0}, shortr[1] = {PURR_SHARE_ANSWER};
    CHECK_EQ(purr_share_tx_feed(&t, B, junk, 3, 1), 0);
    CHECK_EQ(purr_share_tx_feed(&t, B, shortr, 1, 1), 0);
    CHECK_EQ(purr_share_tx_feed(&t, B, cancel, 1, 1), 1);
    CHECK_EQ(t.code, PURR_SHARE_REFUSED);

    /* waiting too long, per state */
    purr_share_tx_start(&t, B, &o, pkg, 0xFFFFFFF0u);
    CHECK_EQ(purr_share_tx_timed_out(&t, 0x00000010u), 0);
    purr_share_tx_sent(&t, 0);
    CHECK_EQ(purr_share_tx_timed_out(&t, PURR_SHARE_ANSWER_MS - 1), 0);
    CHECK_EQ(purr_share_tx_timed_out(&t, PURR_SHARE_ANSWER_MS), 1);
    n = purr_share_reply_put(PURR_SHARE_ANSWER, PURR_SHARE_OK, "", reply, sizeof(reply));
    purr_share_tx_feed(&t, B, reply, n, 10);
    CHECK_EQ(purr_share_tx_timed_out(&t, 10 + PURR_SHARE_IDLE_MS), 1);
    while (purr_share_tx_next(&t, frame, sizeof(frame)) > 0) {
        purr_share_tx_sent(&t, 100);
    }
    CHECK_EQ(purr_share_tx_timed_out(&t, 100 + PURR_SHARE_IDLE_MS), 0);      /* the person may take their time */
    CHECK_EQ(purr_share_tx_timed_out(&t, 100 + PURR_SHARE_RESULT_MS), 1);
}

static void test_kinds(void)
{
    purr_image_header_t h;
    memset(&h, 0, sizeof(h));
    h.magic = PURR_IMAGE_MAGIC;
    h.image_type = PURR_IMG_APP;
    CHECK(purr_share_kind_of((const uint8_t *)&h, sizeof(h)) == PURR_SHARE_KIND_APP);
    h.image_type = PURR_IMG_MODULE;
    h.flags = PURR_MOD_SHELL;
    CHECK(purr_share_kind_of((const uint8_t *)&h, sizeof(h)) == PURR_SHARE_KIND_THEME);
    h.flags = PURR_MOD_DRIVER;
    CHECK(purr_share_kind_of((const uint8_t *)&h, sizeof(h)) == PURR_SHARE_KIND_DRIVER);
    h.flags = PURR_MOD_KERNEL;                                   /* a system image is never taken from another device */
    CHECK(purr_share_kind_of((const uint8_t *)&h, sizeof(h)) == 0);
    h.flags = PURR_MOD_LOADER;
    CHECK(purr_share_kind_of((const uint8_t *)&h, sizeof(h)) == 0);
    h.image_type = PURR_IMG_APP;
    h.magic ^= 1;
    CHECK(purr_share_kind_of((const uint8_t *)&h, sizeof(h)) == 0);
    h.magic ^= 1;
    CHECK(purr_share_kind_of((const uint8_t *)&h, sizeof(h) - 1) == 0);
}

static void test_offered_kinds(void)
{
    /* every kind that can be handed over reaches the receiver as an offer; no other number does */
    uint8_t m[128];
    purr_share_rx_t r;
    for (int kind = 0; kind <= 255; kind++) {
        purr_share_rx_reset(&r);
        int n = offer(m, "x", "1", 500, (uint8_t)kind);
        int wanted = kind == PURR_SHARE_KIND_APP || kind == PURR_SHARE_KIND_THEME || kind == PURR_SHARE_KIND_DRIVER;
        CHECK_EQ(purr_share_rx_feed(&r, A, m, n, 100000, NULL, 0), wanted ? PURR_SHARE_EV_OFFER : PURR_SHARE_EV_NONE);
        CHECK(!wanted || r.offer.kind == kind);
    }
}

int main(void)
{
    test_kinds();
    test_offered_kinds();
    test_frames();
    test_transfer();
    test_refusals();
    test_sending();
    TK_DONE("test_share");
}
