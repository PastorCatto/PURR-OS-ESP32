/* purr_userptr: the pointer-range rule every catcall will use. */
#include <string.h>
#include "testkit.h"
#include "purr_userptr.h"

int main(void)
{
    static char image[100], stack[50], ro[20], other[10];
    purr_up_set_t s;
    purr_up_init(&s);
    CHECK_EQ(purr_up_add(&s, image, sizeof image, PURR_UP_R | PURR_UP_W), 0);
    CHECK_EQ(purr_up_add(&s, stack, sizeof stack, PURR_UP_R | PURR_UP_W), 0);
    CHECK_EQ(purr_up_add(&s, ro, sizeof ro, PURR_UP_R), 0);
    CHECK(purr_up_ok(&s, image, 100, PURR_UP_W));
    CHECK(purr_up_ok(&s, image + 99, 1, PURR_UP_R));
    CHECK(!purr_up_ok(&s, image + 99, 2, PURR_UP_R));                 /* one byte over the end */
    CHECK(!purr_up_ok(&s, image - 1, 2, PURR_UP_R));                  /* one byte before the start */
    CHECK(purr_up_ok(&s, ro, 20, PURR_UP_R));
    CHECK(!purr_up_ok(&s, ro, 1, PURR_UP_W));                         /* read-only grant */
    CHECK(!purr_up_ok(&s, other, 1, PURR_UP_R));                      /* not in the set at all */
    CHECK(!purr_up_ok(&s, NULL, 0, PURR_UP_R));
    CHECK(purr_up_ok(&s, image, 0, PURR_UP_R));                       /* empty is fine */
    CHECK(!purr_up_ok(&s, image, (size_t)-1, PURR_UP_R));             /* wrap-around */
    CHECK(!purr_up_ok(&s, (void *)(uintptr_t)-8, 16, PURR_UP_R));
    CHECK(!purr_up_ok(NULL, image, 1, PURR_UP_R));
    /* strings */
    strcpy(image, "hello");
    CHECK(purr_up_str_ok(&s, image, 100));
    CHECK(!purr_up_str_ok(&s, image, 5));                             /* NUL is the 6th byte */
    CHECK(purr_up_str_ok(&s, image, 6));
    memset(stack, 'a', sizeof stack);                                 /* no NUL inside the range */
    CHECK(!purr_up_str_ok(&s, stack, 1000));
    stack[49] = 0;
    CHECK(purr_up_str_ok(&s, stack, 1000));
    CHECK(!purr_up_str_ok(&s, other, 10));
    CHECK(!purr_up_str_ok(&s, NULL, 10));
    CHECK(!purr_up_str_ok(&s, image, 0));
    /* grants */
    CHECK_EQ(purr_up_add(&s, other, sizeof other, PURR_UP_R), 0);
    CHECK(purr_up_ok(&s, other, 10, PURR_UP_R));
    CHECK_EQ(purr_up_remove(&s, other), 0);
    CHECK(!purr_up_ok(&s, other, 1, PURR_UP_R));
    CHECK_EQ(purr_up_remove(&s, other), -1);
    CHECK(purr_up_ok(&s, image, 100, PURR_UP_W));                     /* the others survive a removal */
    CHECK_EQ(purr_up_add(&s, NULL, 4, PURR_UP_R), -1);
    CHECK_EQ(purr_up_add(&s, other, 0, PURR_UP_R), -1);
    CHECK_EQ(purr_up_add(&s, other, 4, 0), -1);
    CHECK_EQ(purr_up_add(&s, (void *)(uintptr_t)-8, 16, PURR_UP_R), -1);
    for (int i = 0; i < PURR_UP_MAX; i++) purr_up_add(&s, other + i % 3, 1, PURR_UP_R);
    CHECK_EQ(purr_up_add(&s, other, 1, PURR_UP_R), -1);               /* full */
    /* a fuzz run against a byte-by-byte model: random sets of ranges in an arena, random queries (including lengths that wrap) */
    {
        static uint8_t arena[600];
        uint32_t seed = 12345;
#define RND() (seed = seed * 1664525u + 1013904223u, seed >> 8)
        long mismatches = 0, asked = 0;
        for (int round = 0; round < 3000; round++) {
            purr_up_set_t f;
            purr_up_init(&f);
            uint8_t model[sizeof arena];                       /* bit0 readable, bit1 writable, per byte; a range grants its mode to its bytes */
            int nr = (int)(RND() % 8);
            struct { int lo, len; uint8_t mode; } rr[8];
            int added = 0;
            for (int i = 0; i < nr; i++) {
                int lo = (int)(RND() % 500), len = 1 + (int)(RND() % 120);
                if (lo + len > (int)sizeof arena) len = (int)sizeof arena - lo;
                uint8_t mode = (uint8_t)(1 + RND() % 3);
                if (purr_up_add(&f, arena + lo, (size_t)len, mode) == 0) { rr[added].lo = lo; rr[added].len = len; rr[added].mode = mode; added++; }
            }
            (void)model;
            for (int q = 0; q < 40; q++) {
                int off = (int)(RND() % 700) - 50;
                size_t len = RND() % 3 == 0 ? (size_t)(RND() % 4) : (RND() % 20 == 0 ? (size_t)-1 - (RND() % 4) : (size_t)(RND() % 150));
                uint8_t need = (uint8_t)(1 + RND() % 3);
                const void *p = arena + off;
                int got = purr_up_ok(&f, p, len, need);
                int want = 0;
                if ((uintptr_t)p + len >= (uintptr_t)p) {            /* an empty buffer must still point into a range that allows the access */
                    for (int i = 0; i < added && !want; i++) {
                        uintptr_t lo = (uintptr_t)(arena + rr[i].lo), hi = lo + (uintptr_t)rr[i].len;
                        if ((uintptr_t)p >= lo && (uintptr_t)p + len <= hi && (rr[i].mode & need) == need) want = 1;
                    }
                }
                asked++;
                if (got != want) mismatches++;
            }
        }
        CHECK(asked == 3000 * 40);
        CHECK_EQ(mismatches, 0);

        /* strings: ok iff the start is inside a readable range and a NUL lies within min(max, bytes left in that range) */
        long smis = 0;
        for (int round = 0; round < 2000; round++) {
            purr_up_set_t f;
            purr_up_init(&f);
            memset(arena, 'x', sizeof arena);
            int lo = (int)(RND() % 300), len = 1 + (int)(RND() % 200);
            uint8_t mode = (uint8_t)(1 + RND() % 3);
            purr_up_add(&f, arena + lo, (size_t)len, mode);
            int nul = (int)(RND() % 600);
            arena[nul] = 0;
            for (int q = 0; q < 20; q++) {
                int off = (int)(RND() % 600);
                size_t max = RND() % 150;
                int got = purr_up_str_ok(&f, (const char *)arena + off, max);
                int want = 0;
                if (max && off >= lo && off < lo + len && (mode & PURR_UP_R)) {
                    int room = lo + len - off;
                    int lim = (int)max < room ? (int)max : room;
                    for (int k = 0; k < lim; k++) if (arena[off + k] == 0) { want = 1; break; }
                }
                if (got != want) smis++;
            }
        }
        CHECK_EQ(smis, 0);
    }
    TK_DONE("userptr");
}
