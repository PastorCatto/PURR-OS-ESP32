/* The Auditor's hook, event ring and rules (purr_audit.c, plan1.md D22). */
#include <stdio.h>
#include <string.h>

#include "testkit.h"
#include "purr_audit.h"
#include "purr_perm.h"

static purr_audit_event_t g_buf[300];

static const purr_audit_finding_t *find(const purr_audit_finding_t *f, int n, int rule, const char *app)
{
    for (int i = 0; i < n; i++) {
        if (f[i].rule == rule && strcmp(f[i].app, app) == 0) {
            return &f[i];
        }
    }
    return NULL;
}

int main(void)
{
    purr_audit_ring_t ring;
    purr_audit_ops_t ops = {purr_audit_ring_event, &ring};

    /* nothing installed: every call is a no-op and the hook reports inactive */
    purr_audit_ring_init(&ring, g_buf, 300, 0);
    CHECK_EQ(purr_audit_active(), 0);
    purr_audit_perm(1, "a", PURR_PERM_MIC, PURR_PERM_YES, 0);
    purr_audit_mic(2, "a", PURR_PERM_MIC, 1, 0);
    CHECK_EQ(ring.count, 0);
    purr_audit_set(&ops);
    CHECK_EQ(purr_audit_active(), 1);
    purr_audit_ops_t bad = {NULL, NULL};
    purr_audit_set(&bad);
    CHECK_EQ(purr_audit_active(), 0);                                    /* a table with no callback is not an auditor */
    purr_audit_perm(3, "a", 0, 0, 0);
    purr_audit_set(&ops);

    /* the emit functions fill the event as asked */
    purr_audit_event_t e;
    purr_audit_perm(100, "notes", PURR_PERM_MESSAGING, PURR_PERM_NO, PURR_AUDIT_F_FOREGROUND);
    purr_audit_grant(110, "notes", PURR_PERM_MESSAGING, 0);
    purr_audit_mic(120, "rec", PURR_PERM_MIC, 1, PURR_AUDIT_F_SCREEN_OFF | PURR_AUDIT_F_HARDENED);
    purr_audit_catcall(130, "notes", 7, 3, 0);
    purr_audit_app(140, "notes", 1, 0, 0);
    purr_audit_app(150, "notes", 0, PURR_AUDIT_STOP_CRASH, 0);
    purr_audit_perm(160, NULL, PURR_PERM_RADIO, PURR_PERM_PROMPT, 0);            /* the system itself */
    purr_audit_perm(170, "an-app-with-a-very-long-identifier-indeed", 0, 0, 0);
    CHECK_EQ(ring.count, 8);
    CHECK_EQ(purr_audit_ring_get(&ring, 0, &e), 0);
    CHECK(e.ms == 100 && e.kind == PURR_AUDIT_PERM && e.perm == PURR_PERM_MESSAGING && e.result == PURR_PERM_NO && e.flags == PURR_AUDIT_F_FOREGROUND && strcmp(e.app, "notes") == 0);
    purr_audit_ring_get(&ring, 1, &e);
    CHECK(e.kind == PURR_AUDIT_GRANT && e.perm == PURR_PERM_MESSAGING);
    purr_audit_ring_get(&ring, 2, &e);
    CHECK(e.kind == PURR_AUDIT_MIC && e.result == 1 && (e.flags & PURR_AUDIT_F_HARDENED) && e.perm == PURR_PERM_MIC);
    purr_audit_ring_get(&ring, 3, &e);
    CHECK(e.kind == PURR_AUDIT_CATCALL && e.arg == ((7 << 16) | 3));
    purr_audit_ring_get(&ring, 4, &e);
    CHECK(e.kind == PURR_AUDIT_APP_START && e.arg == 0);
    purr_audit_ring_get(&ring, 5, &e);
    CHECK(e.kind == PURR_AUDIT_APP_STOP && e.arg == PURR_AUDIT_STOP_CRASH);
    purr_audit_ring_get(&ring, 6, &e);
    CHECK(e.app[0] == '\0' && e.result == PURR_PERM_PROMPT);
    purr_audit_ring_get(&ring, 7, &e);
    CHECK(strlen(e.app) == PURR_AUDIT_APP_LEN - 1 && strncmp(e.app, "an-app-with-a-very-long-identifier-indeed", PURR_AUDIT_APP_LEN - 1) == 0);   /* cut, still terminated */
    CHECK_EQ(purr_audit_ring_get(&ring, 8, &e), -1);
    CHECK_EQ(purr_audit_ring_get(&ring, -1, &e), -1);

    /* the ring: the oldest go first, drops are counted, a sealed log cannot be cleared */
    purr_audit_event_t small[4];
    purr_audit_ring_init(&ring, small, 4, 0);
    for (int i = 0; i < 6; i++) {
        e = (purr_audit_event_t){.ms = (uint32_t)(i + 1), .kind = PURR_AUDIT_CATCALL};
        purr_audit_ring_push(&ring, &e);
    }
    CHECK(ring.count == 4 && ring.dropped == 2);
    purr_audit_ring_get(&ring, 0, &e);
    CHECK_EQ(e.ms, 3);                                                   /* events 1 and 2 were pushed out */
    purr_audit_ring_get(&ring, 3, &e);
    CHECK_EQ(e.ms, 6);
    CHECK_EQ(purr_audit_ring_clear(&ring), 0);
    CHECK_EQ(ring.count, 0);
    purr_audit_ring_init(&ring, small, 4, 1);
    e = (purr_audit_event_t){.ms = 9, .kind = PURR_AUDIT_MIC};
    purr_audit_ring_push(&ring, &e);
    CHECK_EQ(purr_audit_ring_clear(&ring), -1);                          /* append-only */
    CHECK_EQ(ring.count, 1);
    purr_audit_ring_init(&ring, NULL, 10, 0);                            /* no buffer: nothing kept, nothing crashes */
    purr_audit_ring_push(&ring, &e);
    CHECK(ring.count == 0 && ring.dropped == 1);
    purr_audit_ring_init(&ring, small, 0, 0);
    purr_audit_ring_push(&ring, &e);
    CHECK_EQ(ring.count, 0);

    purr_audit_finding_t f[16];
    const purr_audit_rules_t *rules = &purr_audit_default_rules;
    purr_audit_ring_init(&ring, g_buf, 300, 0);

    /* the microphone in the background or with the screen off; refused and foreground opens are fine */
    purr_audit_mic(1000, "spy", PURR_PERM_MIC, 1, PURR_AUDIT_F_SCREEN_OFF | PURR_AUDIT_F_FOREGROUND);     /* in front but the screen is off */
    purr_audit_mic(2000, "spy", PURR_PERM_MIC, 1, 0);                                                        /* not in front */
    purr_audit_mic(3000, "ok", PURR_PERM_MIC, 1, PURR_AUDIT_F_FOREGROUND);                                    /* normal use */
    purr_audit_mic(4000, "ref", PURR_PERM_MIC, -1, 0);                                                        /* refused: no microphone was opened */
    purr_audit_mic(5000, "ok", PURR_PERM_MIC, 0, 0);                                                          /* a close is never a finding */
    int n = purr_audit_scan(&ring, 6000, rules, f, 16);
    CHECK_EQ(n, 1);
    CHECK(f[0].rule == PURR_AUDIT_R_MIC_BACKGROUND && strcmp(f[0].app, "spy") == 0 && f[0].count == 2 && f[0].last_ms == 2000 && f[0].perm == PURR_PERM_MIC);
    n = purr_audit_scan(&ring, 1000 + 60000 + 1, rules, f, 16);                                                 /* the first open is now outside the window */
    CHECK(n == 1 && f[0].count == 1 && f[0].last_ms == 2000);
    n = purr_audit_scan(&ring, 2000 + 60001, rules, f, 16);
    CHECK_EQ(n, 0);                                                                                              /* everything is older than the window */
    n = purr_audit_scan(&ring, 500, rules, f, 16);                                                               /* "now" before the events: they are from the future, ignored */
    CHECK_EQ(n, 0);

    /* the clock wraps every 49 days; the window arithmetic must survive it */
    purr_audit_ring_init(&ring, g_buf, 300, 0);
    purr_audit_mic(0xFFFFFF00u, "wrap", PURR_PERM_MIC, 1, 0);
    n = purr_audit_scan(&ring, 0x100u, rules, f, 16);                                                            /* 0x200 ms later, across the wrap */
    CHECK(n == 1 && strcmp(f[0].app, "wrap") == 0);

    /* a flood: more than flood_calls catcalls from one app in the window */
    purr_audit_ring_init(&ring, g_buf, 300, 0);
    for (int i = 0; i < 200; i++) {
        purr_audit_catcall(1000 + (uint32_t)i, "busy", 5, 1, PURR_AUDIT_F_FOREGROUND);
    }
    CHECK_EQ(purr_audit_scan(&ring, 5000, rules, f, 16), 0);                                                     /* exactly the limit: not a flood */
    purr_audit_catcall(1300, "busy", 5, 1, 0);
    for (int i = 0; i < 50; i++) {
        purr_audit_catcall(1400, "quiet", 5, 1, 0);
    }
    n = purr_audit_scan(&ring, 5000, rules, f, 16);
    CHECK_EQ(n, 1);
    CHECK(f[0].rule == PURR_AUDIT_R_CATCALL_FLOOD && strcmp(f[0].app, "busy") == 0 && f[0].count == 201);

    /* repeated refusals of the same permission */
    purr_audit_ring_init(&ring, g_buf, 300, 0);
    purr_audit_perm(100, "nag", PURR_PERM_CONTACTS, PURR_PERM_NO, 0);
    purr_audit_perm(200, "nag", PURR_PERM_CONTACTS, PURR_PERM_NO, 0);
    purr_audit_perm(300, "nag", PURR_PERM_MESSAGING, PURR_PERM_NO, 0);                                           /* a different permission: its own count */
    purr_audit_perm(400, "nag", PURR_PERM_CONTACTS, PURR_PERM_YES, 0);                                           /* a yes is not a refusal */
    CHECK_EQ(purr_audit_scan(&ring, 1000, rules, f, 16), 0);
    purr_audit_perm(500, "nag", PURR_PERM_CONTACTS, PURR_PERM_NO, 0);
    n = purr_audit_scan(&ring, 1000, rules, f, 16);
    CHECK_EQ(n, 1);
    CHECK(f[0].rule == PURR_AUDIT_R_DENIED_REPEATEDLY && f[0].perm == PURR_PERM_CONTACTS && f[0].count == 3 && f[0].last_ms == 500);

    /* a grant used within moments */
    purr_audit_ring_init(&ring, g_buf, 300, 0);
    purr_audit_grant(1000, "quick", PURR_PERM_MIC, 0);
    purr_audit_mic(2500, "quick", PURR_PERM_MIC, 1, PURR_AUDIT_F_FOREGROUND);                                    /* 1.5 s later */
    purr_audit_grant(10000, "slow", PURR_PERM_MIC, 0);
    purr_audit_mic(13000, "slow", PURR_PERM_MIC, 1, PURR_AUDIT_F_FOREGROUND);                                    /* 3 s: past the limit */
    purr_audit_grant(20000, "other", PURR_PERM_CONTACTS, 0);
    purr_audit_perm(20500, "other", PURR_PERM_MESSAGING, PURR_PERM_YES, 0);                                      /* a different permission */
    purr_audit_grant(30000, "third", PURR_PERM_CONTACTS, 0);
    purr_audit_perm(30100, "someone", PURR_PERM_CONTACTS, PURR_PERM_YES, 0);                                     /* a different app */
    purr_audit_grant(40000, "perm", PURR_PERM_CONTACTS, 0);
    purr_audit_perm(40200, "perm", PURR_PERM_CONTACTS, PURR_PERM_YES, 0);                                        /* a plain permission use counts too */
    n = purr_audit_scan(&ring, 50000, rules, f, 16);
    CHECK_EQ(n, 2);
    CHECK(find(f, n, PURR_AUDIT_R_GRANT_THEN_USE, "quick") != NULL && find(f, n, PURR_AUDIT_R_GRANT_THEN_USE, "perm") != NULL);
    CHECK(find(f, n, PURR_AUDIT_R_GRANT_THEN_USE, "slow") == NULL && find(f, n, PURR_AUDIT_R_GRANT_THEN_USE, "other") == NULL && find(f, n, PURR_AUDIT_R_GRANT_THEN_USE, "third") == NULL);

    /* an app that keeps ending badly; a normal stop does not count */
    purr_audit_ring_init(&ring, g_buf, 300, 0);
    purr_audit_app(100, "flaky", 0, PURR_AUDIT_STOP_CRASH, 0);
    purr_audit_app(200, "flaky", 0, PURR_AUDIT_STOP_KILLED, 0);
    purr_audit_app(300, "flaky", 0, PURR_AUDIT_STOP_NORMAL, 0);
    purr_audit_app(350, "flaky", 1, 0, 0);                                                                       /* a start is not a stop */
    CHECK_EQ(purr_audit_scan(&ring, 1000, rules, f, 16), 0);
    purr_audit_app(400, "flaky", 0, PURR_AUDIT_STOP_CRASH, 0);
    n = purr_audit_scan(&ring, 1000, rules, f, 16);
    CHECK(n == 1 && f[0].rule == PURR_AUDIT_R_CRASH_LOOP && f[0].count == 3);

    /* custom rules, and the findings table is bounded */
    purr_audit_rules_t tight = {.window_ms = 100, .flood_calls = 1, .denied_repeat = 1, .grant_use_ms = 1, .crash_repeat = 1};
    purr_audit_ring_init(&ring, g_buf, 300, 0);
    purr_audit_catcall(10, "a", 1, 1, 0);
    purr_audit_catcall(11, "a", 1, 1, 0);
    purr_audit_catcall(12, "b", 1, 1, 0);
    purr_audit_catcall(13, "b", 1, 1, 0);
    purr_audit_catcall(14, "c", 1, 1, 0);
    purr_audit_catcall(15, "c", 1, 1, 0);
    CHECK_EQ(purr_audit_scan(&ring, 50, &tight, f, 16), 3);
    CHECK_EQ(purr_audit_scan(&ring, 50, &tight, f, 2), 2);                                                      /* the table is full: no overrun, the extra ones are left out */
    CHECK_EQ(purr_audit_scan(&ring, 50, &tight, f, 0), 0);
    CHECK_EQ(purr_audit_scan(&ring, 500, &tight, f, 16), 0);                                                    /* all outside a 100 ms window */
    CHECK_EQ(purr_audit_scan(&ring, 50, NULL, f, 16), 0);                                                       /* a NULL set means the defaults */

    /* more apps than the tally holds: the first 16 are watched, nothing overflows */
    purr_audit_ring_init(&ring, g_buf, 300, 0);
    for (int i = 0; i < 20; i++) {
        char nm[8];
        snprintf(nm, sizeof(nm), "app%d", i);
        purr_audit_catcall(10, nm, 1, 1, 0);
        purr_audit_catcall(11, nm, 1, 1, 0);
    }
    CHECK_EQ(purr_audit_scan(&ring, 50, &tight, f, 16), 16);

    /* the privacy question: who used the microphone, when, how often */
    purr_audit_ring_init(&ring, g_buf, 300, 0);
    purr_audit_mic(1000, "rec", PURR_PERM_MIC, 1, PURR_AUDIT_F_FOREGROUND);
    purr_audit_mic(2000, "rec", PURR_PERM_MIC, 0, PURR_AUDIT_F_FOREGROUND);
    purr_audit_mic(9000, "rec", PURR_PERM_MIC, 1, PURR_AUDIT_F_FOREGROUND);
    purr_audit_mic(9500, "other", PURR_PERM_MIC, 1, PURR_AUDIT_F_FOREGROUND);
    purr_audit_mic(9600, "rec", PURR_PERM_MIC, -1, 0);
    int times = -1;
    CHECK_EQ(purr_audit_last_mic_ms(&ring, "rec", 10000, 60000, &times), 9000);
    CHECK_EQ(times, 2);
    CHECK_EQ(purr_audit_last_mic_ms(&ring, "rec", 10000, 2000, &times), 9000);
    CHECK_EQ(times, 1);                                                                                         /* only the recent open is in a 2 s window */
    CHECK_EQ(purr_audit_last_mic_ms(&ring, "nobody", 10000, 60000, &times), 0);
    CHECK_EQ(times, 0);
    CHECK_EQ(purr_audit_last_mic_ms(&ring, "rec", 10000, 60000, NULL), 9000);

    /* repeats are counted into one entry, so a busy app cannot push the grant and microphone records out */
    purr_audit_event_t two[8];
    purr_audit_ring_init(&ring, two, 8, 0);
    purr_audit_grant(10, "files", PURR_PERM_SHARED_STORAGE, 0);
    for (int i = 0; i < 1000; i++) {
        purr_audit_catcall(20 + (uint32_t)i, "files", PURR_AUDIT_CAT_FILES, 1, PURR_AUDIT_F_FOREGROUND);
        purr_audit_perm(20 + (uint32_t)i, "files", PURR_PERM_SHARED_STORAGE, PURR_PERM_YES, PURR_AUDIT_F_FOREGROUND);
    }
    CHECK(ring.count == 3 && ring.dropped == 0);
    purr_audit_ring_get(&ring, 1, &e);
    CHECK(e.kind == PURR_AUDIT_CATCALL && e.count == 1000 && e.ms == 20 && e.last_ms == 1019);
    purr_audit_ring_get(&ring, 2, &e);
    CHECK(e.kind == PURR_AUDIT_PERM && e.count == 1000);
    n = purr_audit_scan(&ring, 2000, rules, f, 16);                                                             /* the rules see every call, not every entry */
    CHECK(find(f, n, PURR_AUDIT_R_CATCALL_FLOOD, "files") != NULL && find(f, n, PURR_AUDIT_R_CATCALL_FLOOD, "files")->count == 1000);
    CHECK(find(f, n, PURR_AUDIT_R_GRANT_THEN_USE, "files") != NULL);

    purr_audit_ring_init(&ring, two, 8, 0);
    purr_audit_perm(100, "a", PURR_PERM_NETWORK, PURR_PERM_YES, 0);
    purr_audit_perm(200, "a", PURR_PERM_NETWORK, PURR_PERM_YES, PURR_AUDIT_F_SCREEN_OFF);                        /* the screen went off: not the same thing */
    purr_audit_perm(300, "a", PURR_PERM_NETWORK, PURR_PERM_NO, 0);                                               /* nor is a refusal */
    CHECK_EQ(ring.count, 3);
    purr_audit_perm(400, "a", PURR_PERM_NETWORK, PURR_PERM_YES, 0);                                              /* back to the first: counted into it */
    CHECK_EQ(ring.count, 3);
    purr_audit_grant(500, "a", PURR_PERM_NETWORK, 0);
    purr_audit_perm(600, "a", PURR_PERM_NETWORK, PURR_PERM_YES, 0);                                              /* after a grant: its own entry */
    CHECK_EQ(ring.count, 5);
    purr_audit_perm(700, "b", PURR_PERM_NETWORK, PURR_PERM_YES, 0);
    purr_audit_perm(800, "a", PURR_PERM_NETWORK, PURR_PERM_YES, 0);                                              /* another app in between does not matter */
    CHECK_EQ(ring.count, 6);
    purr_audit_perm(800 + PURR_AUDIT_REPEAT_MS, "a", PURR_PERM_NETWORK, PURR_PERM_YES, 0);                       /* long after: a new entry */
    CHECK_EQ(ring.count, 7);
    purr_audit_mic(900, "a", PURR_PERM_MIC, 1, 0);
    purr_audit_mic(901, "a", PURR_PERM_MIC, 1, 0);                                                               /* the microphone is never merged */
    CHECK_EQ(ring.count, 8);

    purr_audit_ring_init(&ring, two, 8, 1);                                                                      /* a sealed log still counts repeats */
    purr_audit_perm(100, "nag", PURR_PERM_CONTACTS, PURR_PERM_NO, 0);
    purr_audit_perm(200, "nag", PURR_PERM_CONTACTS, PURR_PERM_NO, 0);
    purr_audit_perm(300, "nag", PURR_PERM_CONTACTS, PURR_PERM_NO, 0);
    CHECK_EQ(ring.count, 1);
    n = purr_audit_scan(&ring, 1000, rules, f, 16);
    CHECK(n == 1 && f[0].rule == PURR_AUDIT_R_DENIED_REPEATEDLY && f[0].count == 3 && f[0].last_ms == 300);

    /* what the privacy screen reads: one line per app, the most telling thing first, then every permission of one app */
    purr_audit_set(&ops);
    purr_audit_ring_init(&ring, g_buf, 300, 0);
    purr_audit_perm(100, "files", PURR_PERM_SHARED_STORAGE, PURR_PERM_YES, 0);
    purr_audit_perm(150, "files", PURR_PERM_SHARED_STORAGE, PURR_PERM_YES, 0);                                   /* merged: counted twice */
    purr_audit_perm(200, "rec", PURR_PERM_MIC, PURR_PERM_YES, 0);                                                /* the check is not the use */
    purr_audit_mic(210, "rec", PURR_PERM_MIC, 1, PURR_AUDIT_F_SCREEN_OFF);
    purr_audit_mic(300, "rec", PURR_PERM_MIC, 0, 0);                                                             /* closing is not a use */
    purr_audit_mic(400, "rec", PURR_PERM_MIC, 1, PURR_AUDIT_F_SCREEN_OFF);
    purr_audit_perm(500, "mesh", PURR_PERM_MESSAGING, PURR_PERM_YES, 0);
    purr_audit_perm(600, "mesh", PURR_PERM_RADIO, PURR_PERM_YES, 0);
    purr_audit_perm(700, "nope", PURR_PERM_NETWORK, PURR_PERM_NO, 0);                                            /* refused: it got nothing */
    purr_audit_perm(800, NULL, PURR_PERM_RADIO, PURR_PERM_YES, 0);                                               /* the system itself */
    purr_audit_use_t u[8];
    int m = purr_audit_summary(&ring, u, 8);
    CHECK_EQ(m, 3);
    CHECK(m == 3 && strcmp(u[0].app, "mesh") == 0 && u[0].perm == PURR_PERM_RADIO && u[0].count == 1 && u[0].last_ms == 600);
    CHECK(m == 3 && strcmp(u[1].app, "rec") == 0 && u[1].perm == PURR_PERM_MIC && u[1].count == 2 && u[1].last_ms == 400);
    CHECK(m == 3 && strcmp(u[2].app, "files") == 0 && u[2].perm == PURR_PERM_SHARED_STORAGE && u[2].count == 2 && u[2].last_ms == 150);
    m = purr_audit_uses(&ring, "mesh", u, 8);
    CHECK(m == 2 && u[0].perm == PURR_PERM_RADIO && u[1].perm == PURR_PERM_MESSAGING);
    CHECK_EQ(purr_audit_uses(&ring, "nope", u, 8), 0);
    CHECK_EQ(purr_audit_summary(&ring, u, 1), 1);
    static const purr_audit_rules_t since = {.window_ms = 0x7FFFFFFF, .flood_calls = 0x7FFFFFFF, .denied_repeat = 3, .grant_use_ms = 0, .crash_repeat = 3};
    purr_audit_finding_t g[4];
    m = purr_audit_scan(&ring, 10 * 60 * 1000, &since, g, 4);                                                    /* long after: still there */
    CHECK(m == 1 && g[0].rule == PURR_AUDIT_R_MIC_BACKGROUND && g[0].count == 2 && g[0].last_ms == 400 && (g[0].flags & PURR_AUDIT_F_SCREEN_OFF));

    purr_audit_set(NULL);
    TK_DONE("test_audit");
}
