/* purr_compat: recorded old app tables (ABI 1, 2, 3) normalise to one shape; the floor; the use counters. */
#include <stdio.h>
#include <string.h>
#include "testkit.h"
#include "purr_compat.h"
#include "purr_runtime.h"

static int on_create(const purr_app_env_t *e, const void *s, uint32_t n) { (void)e; (void)s; (void)n; return 7; }
static void on_destroy(int r) { (void)r; }
static void on_resume(void) {}
static void on_event(const purr_app_event_t *ev) { (void)ev; }
static int view_count(const char *v, const char *a) { (void)v; (void)a; return 3; }

int main(void)
{
    purr_compat_reset();
    purr_compat_app_t c;

    /* the table of an ABI 1 app, as 1.0 apps were built */
    purr_app_table_t v1 = { PURR_APP_ABI_VERSION, on_create, on_destroy };
    CHECK_EQ(purr_compat_app(&v1, &c), 0);
    CHECK_EQ(c.abi, 1);
    CHECK(c.t3 == NULL);
    CHECK_EQ(c.t2.kind, PURR_APP_KIND_COMMAND_LINE);
    CHECK_EQ(c.t2.memory_needed, PURR_COMPAT_V1_MEMORY);
    CHECK(c.t2.base.on_create == on_create && c.t2.base.on_destroy == on_destroy);
    CHECK(c.t2.on_event == NULL && c.t2.on_resume == NULL);

    /* ABI 2: the table is copied whole, kind and memory as the app declared them */
    purr_app_table2_t v2;
    memset(&v2, 0, sizeof(v2));
    v2.base.abi_version = PURR_APP_ABI_VERSION_2;
    v2.base.on_create = on_create;
    v2.on_resume = on_resume;
    v2.on_event = on_event;
    v2.memory_needed = 40000;
    v2.kind = PURR_APP_KIND_UI;
    CHECK_EQ(purr_compat_app(&v2.base, &c), 0);
    CHECK_EQ(c.abi, 2);
    CHECK(c.t3 == NULL);
    CHECK_EQ(c.t2.memory_needed, 40000);
    CHECK_EQ(c.t2.kind, PURR_APP_KIND_UI);
    CHECK(c.t2.on_event == on_event && c.t2.on_resume == on_resume);

    /* ABI 3: the v2 part is the lifecycle, the v3 table is kept by pointer */
    purr_app_table3_t v3;
    memset(&v3, 0, sizeof(v3));
    v3.base = v2;
    v3.base.base.abi_version = PURR_APP_ABI_VERSION_3;
    v3.on_view_count = view_count;
    CHECK_EQ(purr_compat_app(&v3.base.base, &c), 0);
    CHECK_EQ(c.abi, 3);
    CHECK(c.t3 == &v3);
    CHECK(c.t3->on_view_count == view_count);
    CHECK_EQ(c.t2.memory_needed, 40000);

    /* outside the range, and bad arguments */
    purr_app_table_t bad = { 0, NULL, NULL };
    CHECK_EQ(purr_compat_app(&bad, &c), -1);
    bad.abi_version = 4;
    CHECK_EQ(purr_compat_app(&bad, &c), -1);
    CHECK_EQ(purr_compat_app(NULL, &c), -1);
    CHECK_EQ(purr_compat_app(&v1, NULL), -1);
    CHECK_EQ(purr_compat_abi_count(1), 1);
    CHECK_EQ(purr_compat_abi_count(2), 1);
    CHECK_EQ(purr_compat_abi_count(3), 1);                 /* refused tables are not counted */
    CHECK_EQ(purr_compat_abi_count(9), 0);

    /* the use counters */
    char rep[400];
    purr_compat_note_catcall("game", 1);
    purr_compat_note_catcall("game", 1);
    purr_compat_note_catcall("game", 2);
    purr_compat_note_catcall("ui", 1);
    purr_compat_note_catcall(NULL, 1);
    size_t n = purr_compat_report(rep, sizeof(rep));
    CHECK_EQ(n, strlen(rep));
    CHECK(strstr(rep, "app ABI 1: 1 app(s) (older)") != NULL);
    CHECK(strstr(rep, "app ABI 3: 1 app(s)\n") != NULL);
    CHECK(strstr(rep, "catcall game v1: asked 2 time(s)") != NULL);
    CHECK(strstr(rep, "catcall game v2: asked 1 time(s)") != NULL);
    char small[20];
    CHECK(purr_compat_report(small, sizeof(small)) < sizeof(small));       /* a short buffer is cut, never overrun */
    CHECK_EQ(small[sizeof(small) - 1] == 0 || strlen(small) < sizeof(small), 1);
    for (int i = 0; i < 40; i++) {                                         /* the table fills; the rest are counted as lost */
        char nm[16];
        snprintf(nm, sizeof(nm), "c%d", i);
        purr_compat_note_catcall(nm, 1);
    }
    purr_compat_report(rep, sizeof(rep) + 0 > 0 ? sizeof(rep) : 0);
    purr_compat_reset();
    CHECK_EQ(purr_compat_abi_count(1), 0);
    CHECK_EQ(purr_compat_report(rep, sizeof(rep)), 0);
    TK_DONE("compat");
}
