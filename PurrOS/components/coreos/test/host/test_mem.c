/* purr_mem: classes, tags, limits, the fast floor and the no-PSRAM fallback. */
#include <stdlib.h>
#include <string.h>
#include "testkit.h"
#include "purr_mem.h"

static size_t g_fast, g_bulk;            /* fake free bytes */
static void *fake_alloc(purr_mem_class_t c, size_t n)
{
    size_t *pool = (c == PURR_MEM_BULK) ? &g_bulk : &g_fast;
    if (n > *pool) {
        return NULL;
    }
    *pool -= n;
    size_t *p = aligned_alloc(16, n + 16);
    p[0] = n; p[1] = c;
    return (uint8_t *)p + 16;
}
static void fake_free(void *q)
{
    size_t *p = (size_t *)((uint8_t *)q - 16);
    ((p[1] == PURR_MEM_BULK) ? &g_bulk : &g_fast)[0] += p[0];
    free(p);
}
static size_t fake_avail(purr_mem_class_t c) { return c == PURR_MEM_BULK ? g_bulk : g_fast; }

int main(void)
{
    purr_mem_t m;
    purr_mem_ops_t with = { fake_alloc, fake_free, fake_avail, 1 };
    purr_mem_ops_t without = { fake_alloc, fake_free, fake_avail, 0 };
    purr_mem_policy_t pol = { 16384, 4096 };
    int err;

    /* tier A: a board with PSRAM */
    g_fast = 60000; g_bulk = 8000000;
    purr_mem_init(&m, &with, &pol);
    int store = purr_mem_tag(&m, "store"), ui = purr_mem_tag(&m, "ui");
    CHECK_EQ(purr_mem_tag(&m, "store"), store);                         /* same name, same id */
    CHECK(store != ui);
    void *a = purr_mem_alloc(&m, PURR_MEM_BULK, 30000, store, &err);
    CHECK(a != NULL); CHECK_EQ(err, 0);
    CHECK_EQ(g_bulk, 8000000 - 30000 - PURR_MEM_HDR);                  /* came from bulk */
    CHECK_EQ(g_fast, 60000);
    CHECK_EQ(m.cls[PURR_MEM_BULK].used, 30000);
    CHECK_EQ(m.tag[store].used, 30000);
    memset(a, 0xAB, 30000);                                             /* the whole buffer is usable */
    purr_mem_free(&m, a);
    CHECK_EQ(m.cls[PURR_MEM_BULK].used, 0);
    CHECK_EQ(m.cls[PURR_MEM_BULK].peak, 30000);
    CHECK_EQ(g_bulk, 8000000);
    CHECK_EQ(m.tag[store].used, 0);

    /* the fast floor: 60000 free, floor 16384: 43000 fits, a second 5000 does not */
    void *f1 = purr_mem_alloc(&m, PURR_MEM_FAST, 43000, ui, &err);
    CHECK(f1 != NULL);
    void *f2 = purr_mem_alloc(&m, PURR_MEM_FAST, 5000, ui, &err);
    CHECK(f2 == NULL); CHECK_EQ(err, PURR_MEM_E_FLOOR);
    CHECK_EQ(m.cls[PURR_MEM_FAST].fails, 1);
    CHECK_EQ(m.tag[ui].fails, 1);
    purr_mem_free(&m, f1);

    /* a tag limit */
    purr_mem_set_limit(&m, store, 10000);
    CHECK(purr_mem_alloc(&m, PURR_MEM_BULK, 10001, store, &err) == NULL);
    CHECK_EQ(err, PURR_MEM_E_LIMIT);
    void *b = purr_mem_alloc(&m, PURR_MEM_BULK, 10000, store, &err);
    CHECK(b != NULL);
    CHECK(purr_mem_alloc(&m, PURR_MEM_BULK, 1, store, &err) == NULL);   /* the limit is a total, not per call */
    purr_mem_free(&m, b);

    /* arguments */
    CHECK(purr_mem_alloc(&m, PURR_MEM_FAST, 0, -1, &err) == NULL);  CHECK_EQ(err, PURR_MEM_E_ARG);
    CHECK(purr_mem_alloc(&m, (purr_mem_class_t)9, 8, -1, &err) == NULL);
    CHECK(purr_mem_alloc(&m, PURR_MEM_FAST, 8, 99, &err) == NULL);   CHECK_EQ(err, PURR_MEM_E_ARG);
    purr_mem_free(&m, NULL);                                            /* fine */
    char stack[64] = {0};
    purr_mem_free(&m, stack + 32);                                      /* not ours: no crash, no change */
    CHECK_EQ(purr_mem_window(&m, 28000, 4096), 28000);                  /* with bulk memory the window is what was asked */

    /* tier B: no PSRAM */
    g_fast = 80000; g_bulk = 0;
    purr_mem_init(&m, &without, &pol);
    int st = purr_mem_tag(&m, "store");
    void *s1 = purr_mem_alloc(&m, PURR_MEM_BULK, 4096, st, &err);       /* small enough: served from fast RAM */
    CHECK(s1 != NULL);
    CHECK_EQ(m.cls[PURR_MEM_BULK].used, 4096);                          /* counted as what was asked for */
    CHECK_EQ(g_fast, 80000 - 4096 - PURR_MEM_HDR);
    CHECK(purr_mem_alloc(&m, PURR_MEM_BULK, 4097, st, &err) == NULL);   /* too big: the caller must stream */
    CHECK_EQ(err, PURR_MEM_E_NOBULK);
    purr_mem_free(&m, s1);
    CHECK_EQ(g_fast, 80000);                                            /* returned to fast RAM, not bulk */
    CHECK_EQ(purr_mem_window(&m, 28000, 2048), 4096);                   /* a stream window: capped by the fallback max */
    g_fast = 17000;
    CHECK_EQ(purr_mem_window(&m, 28000, 2048), 0);                      /* 616 B spare: not even the minimum */
    purr_mem_policy_t none = { 0, 0 };
    purr_mem_init(&m, &without, &none);
    CHECK(purr_mem_alloc(&m, PURR_MEM_BULK, 64, -1, &err) == NULL);     /* fallback off: never */
    CHECK(strlen(purr_mem_err_str(PURR_MEM_E_NOBULK)) > 5);

    /* tags fill up */
    purr_mem_init(&m, &with, &pol);
    static char names[PURR_MEM_TAGS + 1][8];
    for (int i = 0; i < PURR_MEM_TAGS; i++) { names[i][0] = 't'; names[i][1] = (char)('a' + i); CHECK(purr_mem_tag(&m, names[i]) >= 0); }
    names[PURR_MEM_TAGS][0] = 'z';
    CHECK_EQ(purr_mem_tag(&m, names[PURR_MEM_TAGS]), -1);
    /* the report */
    g_fast = 60000; g_bulk = 8000000;
    purr_mem_init(&m, &with, &pol);
    int rs = purr_mem_tag(&m, "store");
    void *r1 = purr_mem_alloc(&m, PURR_MEM_BULK, 1000, rs, &err);
    purr_mem_alloc(&m, PURR_MEM_FAST, 100000, rs, &err);                 /* refused: the floor */
    char rep[300];
    size_t rl = purr_mem_report(&m, rep, sizeof rep);
    CHECK_EQ(rl, strlen(rep));
    CHECK(strstr(rep, "bulk: 1000 used, peak 1000, 1 allocs, 0 frees, 0 refused") != NULL);
    CHECK(strstr(rep, "fast: 0 used") != NULL && strstr(rep, "1 refused") != NULL);
    CHECK(strstr(rep, "  store: 1000 used, peak 1000, limit 0, 1 refused") != NULL);
    char tiny[16];
    CHECK(purr_mem_report(&m, tiny, sizeof tiny) < sizeof tiny);
    purr_mem_free(&m, r1);
    TK_DONE("mem");
}
