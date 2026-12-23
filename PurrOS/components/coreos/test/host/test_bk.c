/* The Broken Kitty screens (purr_bk.c) driven by scripted keys over a mock system: every flow the mock-ups show, and the failures. */
#include <stdio.h>
#include <string.h>

#include "testkit.h"
#include "purr_bk.h"

typedef struct {
    int wired;
    purr_bk_sd_t sd;
    purr_bk_lock_t lock;
    purr_bk_ap_t aps[3];
    int n_aps;
    purr_bk_job_t started[8];
    char a[8][40], b[8][40];
    int n_started;
    int polls_left;                     /* a job reports "running" this many times, then finishes */
    int result;                         /* 0 done, 1 failed */
    char fail_msg[40];
    int reboots, kitten;
    int lock_after_fetch;               /* what lock_status says after a fetch */
    int dev_ok;                         /* dev_allowed */
    int check_bad;                      /* check_failed */
    int relax_ok;                       /* relax(0): 1 = the device may be weakened */
    int relaxed;                        /* relax(1) calls */
    int relax_rc;                       /* what relax(1) returns */
    purr_bk_server_t srv[3];
    int n_srv;
    int used;                           /* use_server was called with this index, or -1 */
    int use_fail;
    purr_bk_ver_t ver[5];
    int n_ver;
    int pick_rc, pick_after_relax;      /* what pick_version answers, before and after relax(1) */
    int picks, picked;                  /* pick_version calls and the last index */
} mock_t;

static const char *m_reason(void *c) { (void)c; return "Boot failed 3 times: watchdog"; }
static int m_wired(void *c) { return ((mock_t *)c)->wired; }
static void m_sd(void *c, purr_bk_sd_t *o) { *o = ((mock_t *)c)->sd; }
static purr_bk_lock_t m_lock(void *c) { return ((mock_t *)c)->lock; }
static int m_scan(void *c, purr_bk_ap_t *o, int max)
{
    mock_t *m = c;
    int n = m->n_aps < max ? m->n_aps : max;
    memcpy(o, m->aps, (size_t)n * sizeof(o[0]));
    return n;
}
static int m_start(void *c, purr_bk_job_t k, const char *a, const char *b)
{
    mock_t *m = c;
    snprintf(m->a[m->n_started], sizeof(m->a[0]), "%s", a != NULL ? a : "");
    snprintf(m->b[m->n_started], sizeof(m->b[0]), "%s", b != NULL ? b : "");
    m->started[m->n_started++] = k;
    m->polls_left = 2;
    return 0;
}
static int m_poll(void *c, purr_bk_job_t k, char *msg, size_t cap, int *pm)
{
    mock_t *m = c;
    (void)k;
    if (m->polls_left > 0) {
        m->polls_left--;
        *pm = m->polls_left == 1 ? 300 : 700;
        snprintf(msg, cap, "working");
        return -1;
    }
    if (m->result == 1) {
        snprintf(msg, cap, "%s", m->fail_msg);
        return 1;
    }
    if (k == PURR_BK_JOB_LOCK_FETCH) {
        m->lock = (purr_bk_lock_t)m->lock_after_fetch;
    }
    return 0;
}
static void m_kitten(void *c) { ((mock_t *)c)->kitten++; }
static void m_reboot(void *c) { ((mock_t *)c)->reboots++; }

static int m_dev_ok(void *c) { return ((mock_t *)c)->dev_ok; }
static int m_check(void *c) { return ((mock_t *)c)->check_bad; }
static int m_relax(void *c, int do_it)
{
    mock_t *m = c;
    if (!do_it) {
        return m->relax_ok;
    }
    m->relaxed++;
    return m->relax_rc;
}
static int m_servers(void *c, purr_bk_server_t *o, int max)
{
    mock_t *m = c;
    int n = m->n_srv < max ? m->n_srv : max;
    memcpy(o, m->srv, (size_t)n * sizeof(o[0]));
    return n;
}
static int m_use(void *c, int i)
{
    mock_t *m = c;
    m->used = i;
    return m->use_fail ? -1 : 0;
}

static const purr_bk_ops_t ops = {m_reason, m_wired, m_sd, m_lock, m_scan, m_start, m_poll, m_kitten, m_reboot, m_dev_ok, m_servers, m_use, m_check, m_relax,
                                  NULL, NULL, NULL};          /* no version picker: a restore starts at once */

static int m_versions(void *c, purr_bk_ver_t *o, int max)
{
    mock_t *m = c;
    int n = m->n_ver < max ? m->n_ver : max;
    memcpy(o, m->ver, (size_t)n * sizeof(o[0]));
    return n;
}
static int m_pick(void *c, int i)
{
    mock_t *m = c;
    m->picks++;
    m->picked = i;
    return m->relaxed ? m->pick_after_relax : m->pick_rc;
}
static const char *m_installed(void *c) { (void)c; return "1.3.0"; }
static const purr_bk_ops_t vops = {m_reason, m_wired, m_sd, m_lock, m_scan, m_start, m_poll, m_kitten, m_reboot, m_dev_ok, m_servers, m_use, m_check, m_relax,
                                   m_versions, m_pick, m_installed};

static purr_tui_cell_t front[PURR_TUI_MAX_COLS * PURR_TUI_MAX_ROWS], shown[PURR_TUI_MAX_COLS * PURR_TUI_MAX_ROWS];

static void key(purr_bk_t *bk, int k)
{
    purr_tui_event_t ev = {PURR_TUI_EV_KEY, k, 0, 0};
    purr_bk_event(bk, &ev);
}

static void typeit(purr_bk_t *bk, const char *s)
{
    for (; *s; s++) {
        key(bk, *s);
    }
}

static void run_job(purr_bk_t *bk)
{
    for (int i = 0; i < 6; i++) {
        purr_bk_tick(bk, 100);
    }
}

static int screen_has(purr_bk_t *bk, int small, const char *text)
{
    purr_tui_t t;
    purr_tui_init(&t, small ? 25 : 40, small ? 25 : 15, front, shown);
    purr_bk_draw(bk, &t);
    size_t n = strlen(text);
    for (int y = 0; y < t.rows; y++) {
        for (int x = 0; x + (int)n <= t.cols; x++) {
            int ok = 1;
            for (size_t i = 0; i < n && ok; i++) {
                ok = t.front[y * t.cols + x + (int)i].ch == (uint8_t)text[i];
            }
            if (ok) {
                return 1;
            }
        }
    }
    return 0;
}

static void base(mock_t *m)
{
    memset(m, 0, sizeof(*m));
    m->sd.found = 1;
    m->sd.card_mb = 14000;
    m->sd.n = 3;
    snprintf(m->sd.img[0].name, sizeof(m->sd.img[0].name), "KittenOS");
    snprintf(m->sd.img[0].version, sizeof(m->sd.img[0].version), "1.3");
    snprintf(m->sd.img[1].name, sizeof(m->sd.img[1].name), "Kernel");
    snprintf(m->sd.img[2].name, sizeof(m->sd.img[2].name), "Loader");
    m->sd.all_signed = 1;
    snprintf(m->aps[0].ssid, sizeof(m->aps[0].ssid), "HomeNet");
    m->aps[0].rssi = -50;
    m->aps[0].secure = 1;
    snprintf(m->aps[1].ssid, sizeof(m->aps[1].ssid), "CoffeeShop");
    m->aps[1].rssi = -80;
    m->aps[1].secure = 0;
    m->n_aps = 2;
}

static void test_home_draws(void)
{
    mock_t m;
    base(&m);
    purr_bk_t bk;
    for (int small = 0; small < 2; small++) {
        purr_bk_init(&bk, &ops, &m, &purr_bk_style_dos, small ? 25 : 40, small ? 25 : 15, small);
        CHECK(screen_has(&bk, small, "Broken Kitty"));
        CHECK(screen_has(&bk, small, small ? "Wi-Fi restore" : "Restore over Wi-Fi"));
        CHECK(screen_has(&bk, small, small ? "Harden" : "Harden this device"));
        if (!small) {
            CHECK(screen_has(&bk, small, "Boot failed 3 times"));
        }
    }
    m.wired = 1;
    purr_bk_init(&bk, &ops, &m, &purr_bk_style_dos, 40, 15, 0);
    CHECK(screen_has(&bk, 0, "Restore over the network"));
}

static void test_sd_restore(void)
{
    mock_t m;
    base(&m);
    purr_bk_t bk;
    purr_bk_init(&bk, &ops, &m, &purr_bk_style_dos, 40, 15, 0);
    key(&bk, PURR_TUI_K_DOWN);
    key(&bk, PURR_TUI_K_ENTER);
    CHECK_EQ(bk.screen, PURR_BK_SD);
    CHECK(screen_has(&bk, 0, "Card found: 14000 MB"));
    CHECK(screen_has(&bk, 0, "All signed by PURR."));
    key(&bk, PURR_TUI_K_ENTER);                                   /* Restore */
    CHECK_EQ(bk.screen, PURR_BK_RUN);
    CHECK_EQ(m.started[0], PURR_BK_JOB_RESTORE_SD);
    purr_bk_tick(&bk, 100);
    CHECK(bk.per_mille >= 0);
    CHECK(screen_has(&bk, 0, "Do not switch off."));
    key(&bk, PURR_TUI_K_ESC);                                     /* nothing to cancel with while it writes */
    CHECK_EQ(bk.screen, PURR_BK_RUN);
    run_job(&bk);
    CHECK_EQ(bk.screen, PURR_BK_DONE);
    CHECK_EQ(m.reboots, 0);
    for (int i = 0; i < 50; i++) {
        purr_bk_tick(&bk, 100);
    }
    CHECK_EQ(m.reboots, 1);                                       /* it restarts by itself, once */
}

static void test_sd_problems(void)
{
    mock_t m;
    base(&m);
    purr_bk_t bk;
    m.sd.found = 0;
    purr_bk_init(&bk, &ops, &m, &purr_bk_style_dos, 40, 15, 0);
    key(&bk, PURR_TUI_K_DOWN);
    key(&bk, PURR_TUI_K_ENTER);
    CHECK(screen_has(&bk, 0, "No SD card found."));
    m.sd.found = 1;
    key(&bk, PURR_TUI_K_ENTER);                                   /* Retry finds it */
    CHECK(screen_has(&bk, 0, "Card found"));
    key(&bk, PURR_TUI_K_ESC);
    CHECK_EQ(bk.screen, PURR_BK_HOME);
    m.sd.all_signed = 0;                                          /* an image that is not signed by PURR cannot be restored */
    key(&bk, PURR_TUI_K_ENTER);
    CHECK(screen_has(&bk, 0, "Not signed by PURR."));
    CHECK_EQ(bk.btn.n, 1);
    key(&bk, PURR_TUI_K_ENTER);
    CHECK_EQ(bk.screen, PURR_BK_HOME);
    CHECK_EQ(m.n_started, 0);
}

static void test_wifi_restore(void)
{
    mock_t m;
    base(&m);
    purr_bk_t bk;
    purr_bk_init(&bk, &ops, &m, &purr_bk_style_dos, 40, 15, 0);
    key(&bk, PURR_TUI_K_ENTER);                                   /* Restore over Wi-Fi */
    CHECK_EQ(bk.screen, PURR_BK_SCANNING);
    run_job(&bk);
    CHECK_EQ(bk.screen, PURR_BK_WIFI);
    CHECK(screen_has(&bk, 0, "HomeNet"));
    CHECK(screen_has(&bk, 0, "CoffeeShop"));
    key(&bk, PURR_TUI_K_ENTER);                                   /* HomeNet is secure */
    CHECK_EQ(bk.screen, PURR_BK_PASSWORD);
    key(&bk, PURR_TUI_K_ENTER);                                   /* an empty password does nothing */
    CHECK_EQ(bk.screen, PURR_BK_PASSWORD);
    typeit(&bk, "hunter2");
    key(&bk, PURR_TUI_K_ENTER);
    CHECK_EQ(bk.screen, PURR_BK_RUN);
    CHECK_EQ(m.started[1], PURR_BK_JOB_CONNECT);
    CHECK(strcmp(m.a[1], "HomeNet") == 0 && strcmp(m.b[1], "hunter2") == 0);
    run_job(&bk);
    CHECK_EQ(m.started[2], PURR_BK_JOB_RESTORE_NET);              /* connected: the restore starts by itself */
    run_job(&bk);
    CHECK_EQ(bk.screen, PURR_BK_DONE);

    base(&m);                                                     /* an open network goes straight to connecting */
    purr_bk_init(&bk, &ops, &m, &purr_bk_style_dos, 40, 15, 0);
    key(&bk, PURR_TUI_K_ENTER);
    run_job(&bk);
    key(&bk, PURR_TUI_K_DOWN);
    key(&bk, PURR_TUI_K_ENTER);
    CHECK_EQ(m.started[1], PURR_BK_JOB_CONNECT);
    CHECK(strcmp(m.a[1], "CoffeeShop") == 0 && m.b[1][0] == '\0');

    base(&m);                                                     /* a wired network skips all of it */
    m.wired = 1;
    purr_bk_init(&bk, &ops, &m, &purr_bk_style_dos, 40, 15, 0);
    key(&bk, PURR_TUI_K_ENTER);
    CHECK_EQ(m.started[0], PURR_BK_JOB_RESTORE_NET);
}

static void test_failures_and_cancel(void)
{
    mock_t m;
    base(&m);
    purr_bk_t bk;
    m.result = 1;
    snprintf(m.fail_msg, sizeof(m.fail_msg), "wrong password");
    purr_bk_init(&bk, &ops, &m, &purr_bk_style_dos, 40, 15, 0);
    key(&bk, PURR_TUI_K_ENTER);
    run_job(&bk);
    CHECK_EQ(bk.screen, PURR_BK_ERROR);                           /* the scan itself failed */
    key(&bk, PURR_TUI_K_ENTER);
    CHECK_EQ(bk.screen, PURR_BK_HOME);
    m.result = 0;
    key(&bk, PURR_TUI_K_ENTER);
    run_job(&bk);
    key(&bk, PURR_TUI_K_ENTER);
    typeit(&bk, "x");
    m.result = 1;
    key(&bk, PURR_TUI_K_ENTER);
    run_job(&bk);
    CHECK_EQ(bk.screen, PURR_BK_ERROR);
    CHECK(screen_has(&bk, 0, "wrong password"));
    CHECK(screen_has(&bk, 0, "Could not connect"));
    key(&bk, PURR_TUI_K_ESC);
    CHECK_EQ(bk.screen, PURR_BK_HOME);

    m.result = 0;                                                 /* Esc while scanning gives the job up */
    key(&bk, PURR_TUI_K_ENTER);
    CHECK_EQ(bk.screen, PURR_BK_SCANNING);
    key(&bk, PURR_TUI_K_ESC);
    CHECK_EQ(bk.screen, PURR_BK_HOME);
    CHECK_EQ(bk.job_running, 0);

    m.n_aps = 0;                                                  /* no networks at all */
    key(&bk, PURR_TUI_K_ENTER);
    run_job(&bk);
    CHECK_EQ(bk.screen, PURR_BK_ERROR);
    CHECK(screen_has(&bk, 0, "No networks found"));
}

static void test_harden(void)
{
    mock_t m;
    base(&m);
    purr_bk_t bk;
    m.lock = PURR_BK_LOCK_ALREADY;
    purr_bk_init(&bk, &ops, &m, &purr_bk_style_dos, 40, 15, 0);
    key(&bk, PURR_TUI_K_DOWN);
    key(&bk, PURR_TUI_K_DOWN);
    key(&bk, PURR_TUI_K_ENTER);
    CHECK_EQ(bk.screen, PURR_BK_HARDEN);
    CHECK(screen_has(&bk, 0, "Already hardened."));
    key(&bk, PURR_TUI_K_ENTER);
    CHECK_EQ(bk.screen, PURR_BK_HOME);
    CHECK_EQ(m.n_started, 0);

    m.lock = PURR_BK_LOCK_NONE;                                   /* no lock block anywhere */
    key(&bk, PURR_TUI_K_ENTER);
    CHECK(screen_has(&bk, 0, "No lock block found."));
    key(&bk, PURR_TUI_K_ENTER);                                   /* SD card: look again, still not there */
    CHECK(screen_has(&bk, 0, "Not on the SD card."));
    m.wired = 1;                                                  /* a wired device fetches it over the network */
    key(&bk, PURR_TUI_K_RIGHT);
    key(&bk, PURR_TUI_K_ENTER);
    CHECK_EQ(m.started[0], PURR_BK_JOB_LOCK_FETCH);
    m.lock_after_fetch = PURR_BK_LOCK_FOUND;
    run_job(&bk);
    CHECK_EQ(bk.screen, PURR_BK_HARDEN);                          /* fetched and checked: the confirmation page */
    CHECK(screen_has(&bk, 0, "Type HARDEN to go on:"));
    CHECK_EQ(bk.btn.focus, 1);                                    /* Cancel is the default */

    typeit(&bk, "HARD");                                          /* a wrong confirmation does not harden */
    key(&bk, PURR_TUI_K_ENTER);
    key(&bk, PURR_TUI_K_LEFT);
    key(&bk, PURR_TUI_K_ENTER);
    CHECK_EQ(m.n_started, 1);
    CHECK(screen_has(&bk, 0, "Type HARDEN first."));
    CHECK_EQ(bk.hfocus, 0);
    typeit(&bk, "EN");
    key(&bk, PURR_TUI_K_ENTER);                                   /* to the buttons */
    CHECK_EQ(bk.hfocus, 1);
    key(&bk, PURR_TUI_K_ENTER);                                   /* Enter alone is Cancel */
    CHECK_EQ(bk.screen, PURR_BK_HOME);
    CHECK_EQ(m.n_started, 1);

    for (int i = 0; i < 5; i++) {                                 /* once more, and this time through (the highlight stays where it was) */
        key(&bk, PURR_TUI_K_UP);
    }
    key(&bk, PURR_TUI_K_DOWN);
    key(&bk, PURR_TUI_K_DOWN);
    m.lock = PURR_BK_LOCK_FOUND;
    key(&bk, PURR_TUI_K_ENTER);
    typeit(&bk, "HARDEN");
    key(&bk, PURR_TUI_K_TAB);
    key(&bk, PURR_TUI_K_LEFT);
    key(&bk, PURR_TUI_K_ENTER);
    CHECK_EQ(m.started[1], PURR_BK_JOB_HARDEN);
    run_job(&bk);
    CHECK_EQ(bk.screen, PURR_BK_DONE);
    CHECK(screen_has(&bk, 0, "This device is hardened."));
    key(&bk, PURR_TUI_K_ENTER);
    CHECK_EQ(bk.screen, PURR_BK_HOME);                            /* hardening does not restart the device */
    CHECK_EQ(m.reboots, 0);
}

static void test_kitten_and_reboot(void)
{
    mock_t m;
    base(&m);
    purr_bk_t bk;
    purr_bk_init(&bk, &ops, &m, &purr_bk_style_dos, 40, 15, 0);
    for (int i = 0; i < 3; i++) {
        key(&bk, PURR_TUI_K_DOWN);
    }
    key(&bk, PURR_TUI_K_ENTER);
    CHECK_EQ(m.kitten, 1);
    key(&bk, PURR_TUI_K_DOWN);
    key(&bk, PURR_TUI_K_ENTER);
    CHECK_EQ(m.reboots, 1);
}

static void test_pointer(void)
{
    mock_t m;
    base(&m);
    purr_bk_t bk;
    purr_bk_init(&bk, &ops, &m, &purr_bk_style_dos, 40, 15, 0);
    purr_tui_t t;
    purr_tui_init(&t, 40, 15, front, shown);
    purr_bk_draw(&bk, &t);
    /* a click on the second item (the SD card) needs a press and a release on it */
    purr_tui_event_t down = {PURR_TUI_EV_PTR_DOWN, 0, 10, 6}, up = {PURR_TUI_EV_PTR_UP, 0, 10, 6};
    purr_bk_event(&bk, &down);
    purr_bk_event(&bk, &up);
    CHECK_EQ(bk.screen, PURR_BK_SD);
}

static void test_backspace_goes_back(void)
{
    mock_t m;
    base(&m);
    purr_bk_t bk;
    purr_bk_init(&bk, &ops, &m, &purr_bk_style_dos, 40, 15, 0);
    key(&bk, PURR_TUI_K_DOWN);                                    /* Restore from the SD card */
    key(&bk, PURR_TUI_K_ENTER);
    CHECK_EQ(bk.screen, PURR_BK_SD);
    key(&bk, PURR_TUI_K_BACKSPACE);
    CHECK_EQ(bk.screen, PURR_BK_HOME);
}

static void test_weaken(void)
{
    mock_t m;
    base(&m);
    m.wired = 1;
    purr_bk_t bk;
    purr_bk_init(&bk, &ops, &m, &purr_bk_style_dos, 40, 15, 0);
    CHECK_EQ(bk.n_home, 5);                                       /* no failed check: the usual five rows */
    CHECK(!screen_has(&bk, 0, "Weaken security"));

    m.check_bad = 1;                                              /* a failed check, but not offered (the device may be hardened) */
    purr_bk_init(&bk, &ops, &m, &purr_bk_style_dos, 40, 15, 0);
    CHECK_EQ(bk.n_home, 5);
    CHECK_EQ(bk.screen, PURR_BK_HOME);                            /* Broken Kitty always opens on the home page */

    m.relax_ok = 1;                                               /* a failed check on a device that is not hardened: the row appears */
    purr_bk_init(&bk, &ops, &m, &purr_bk_style_dos, 40, 15, 0);
    CHECK_EQ(bk.n_home, 6);
    CHECK(screen_has(&bk, 0, "Weaken security"));
    key(&bk, PURR_TUI_K_DOWN);
    key(&bk, PURR_TUI_K_DOWN);                                    /* Wi-Fi, SD card, then Weaken security above Harden */
    key(&bk, PURR_TUI_K_ENTER);
    CHECK_EQ(bk.screen, PURR_BK_WEAKEN);
    CHECK(screen_has(&bk, 0, "Weaken security?"));
    key(&bk, PURR_TUI_K_ENTER);                                   /* Enter alone is Cancel */
    CHECK_EQ(bk.screen, PURR_BK_HOME);
    CHECK_EQ(m.relaxed, 0);
    key(&bk, PURR_TUI_K_ENTER);
    key(&bk, PURR_TUI_K_LEFT);                                    /* to the Weaken button */
    key(&bk, PURR_TUI_K_ENTER);
    CHECK_EQ(m.relaxed, 1);
    CHECK_EQ(bk.screen, PURR_BK_DONE);
    CHECK(bk.result_restart);
    CHECK(screen_has(&bk, 0, "Security weakened"));

    m.relax_rc = -2;                                              /* a lock that appeared meanwhile: refused */
    purr_bk_init(&bk, &ops, &m, &purr_bk_style_dos, 40, 15, 0);
    key(&bk, PURR_TUI_K_DOWN);
    key(&bk, PURR_TUI_K_DOWN);
    key(&bk, PURR_TUI_K_ENTER);
    key(&bk, PURR_TUI_K_LEFT);
    key(&bk, PURR_TUI_K_ENTER);
    CHECK_EQ(bk.screen, PURR_BK_ERROR);
    CHECK(screen_has(&bk, 0, "hardened"));

    purr_bk_init(&bk, &ops, &m, &purr_bk_style_dos, 25, 25, 1);   /* the small layout */
    CHECK(screen_has(&bk, 1, "Weaken"));
}

static void test_dev_server(void)
{
    mock_t m;
    base(&m);
    m.dev_ok = 1;
    m.wired = 1;
    m.used = -1;
    m.n_srv = 2;
    snprintf(m.srv[0].name, sizeof(m.srv[0].name), "PURR dev");
    snprintf(m.srv[0].base, sizeof(m.srv[0].base), "http://192.168.86.29:47801");
    snprintf(m.srv[1].name, sizeof(m.srv[1].name), "Bench");
    purr_bk_t bk;
    purr_bk_init(&bk, &ops, &m, &purr_bk_style_dos, 40, 15, 0);
    CHECK_EQ(bk.n_home, 6);
    CHECK(screen_has(&bk, 0, "Use a dev server"));
    key(&bk, PURR_TUI_K_DOWN);
    key(&bk, PURR_TUI_K_DOWN);                                    /* Wi-Fi, SD card, then the dev server above Harden */
    key(&bk, PURR_TUI_K_ENTER);
    CHECK_EQ(bk.screen, PURR_BK_RUN);
    CHECK_EQ(m.started[0], PURR_BK_JOB_DEVSCAN);                  /* wired: straight to the scan */
    run_job(&bk);
    CHECK_EQ(bk.screen, PURR_BK_SERVERS);
    CHECK(screen_has(&bk, 0, "PURR dev"));
    CHECK(screen_has(&bk, 0, "Bench"));
    key(&bk, PURR_TUI_K_BACKSPACE);                               /* back goes home */
    CHECK_EQ(bk.screen, PURR_BK_HOME);

    key(&bk, PURR_TUI_K_ENTER);                                   /* the highlight is still on the dev server row */
    run_job(&bk);
    CHECK_EQ(bk.screen, PURR_BK_SERVERS);
    key(&bk, PURR_TUI_K_DOWN);
    key(&bk, PURR_TUI_K_ENTER);                                   /* "Bench" */
    CHECK_EQ(m.used, 1);
    CHECK_EQ(bk.screen, PURR_BK_RUN);
    CHECK_EQ(m.started[m.n_started - 1], PURR_BK_JOB_RESTORE_NET);
    run_job(&bk);
    CHECK_EQ(bk.screen, PURR_BK_DONE);
    CHECK_EQ(bk.result_restart, 1);

    /* a server that cannot be saved is an error, and nothing restores */
    base(&m);
    m.dev_ok = 1; m.wired = 1; m.used = -1; m.n_srv = 1; m.use_fail = 1;
    snprintf(m.srv[0].name, sizeof(m.srv[0].name), "PURR dev");
    purr_bk_init(&bk, &ops, &m, &purr_bk_style_dos, 40, 15, 0);
    bk.home.sel = 2;
    key(&bk, PURR_TUI_K_ENTER);
    run_job(&bk);
    int before = m.n_started;
    key(&bk, PURR_TUI_K_ENTER);
    CHECK_EQ(bk.screen, PURR_BK_ERROR);
    CHECK_EQ(m.n_started, before);

    /* none found: a clear error, then home */
    base(&m);
    m.dev_ok = 1; m.wired = 1; m.n_srv = 0;
    purr_bk_init(&bk, &ops, &m, &purr_bk_style_dos, 40, 15, 0);
    bk.home.sel = 2;
    key(&bk, PURR_TUI_K_ENTER);
    run_job(&bk);
    CHECK_EQ(bk.screen, PURR_BK_ERROR);
    CHECK(screen_has(&bk, 0, "No dev server found"));
    key(&bk, PURR_TUI_K_ENTER);
    CHECK_EQ(bk.screen, PURR_BK_HOME);

    /* Wi-Fi: connect first, then the scan, then the list */
    base(&m);
    m.dev_ok = 1; m.wired = 0; m.n_srv = 1;
    snprintf(m.srv[0].name, sizeof(m.srv[0].name), "PURR dev");
    purr_bk_init(&bk, &ops, &m, &purr_bk_style_dos, 40, 15, 0);
    bk.home.sel = 2;
    key(&bk, PURR_TUI_K_ENTER);
    run_job(&bk);
    CHECK_EQ(bk.screen, PURR_BK_WIFI);
    key(&bk, PURR_TUI_K_DOWN);                                    /* CoffeeShop, open */
    key(&bk, PURR_TUI_K_ENTER);
    run_job(&bk);
    CHECK_EQ(m.started[m.n_started - 1], PURR_BK_JOB_DEVSCAN);
    run_job(&bk);
    CHECK_EQ(bk.screen, PURR_BK_SERVERS);

    /* not allowed (a hardened device, or developer mode off): no row at all, and the old five stay where they were */
    base(&m);
    m.dev_ok = 0;
    purr_bk_init(&bk, &ops, &m, &purr_bk_style_dos, 40, 15, 0);
    CHECK_EQ(bk.n_home, 5);
    CHECK(!screen_has(&bk, 0, "dev server"));

    /* the small (e-paper) layout draws it too */
    base(&m);
    m.dev_ok = 1; m.n_srv = 1;
    snprintf(m.srv[0].name, sizeof(m.srv[0].name), "PURR dev");
    purr_bk_init(&bk, &ops, &m, &purr_bk_style_paper, 25, 25, 1);
    CHECK(screen_has(&bk, 1, "Dev server"));
}

static void test_long_message_wraps(void)
{
    mock_t m;
    base(&m);
    purr_bk_t bk;
    purr_bk_init(&bk, &ops, &m, &purr_bk_style_dos, 40, 15, 0);
    key(&bk, PURR_TUI_K_ENTER);                                   /* Restore over Wi-Fi: the scan page, then a run page below */
    bk.screen = PURR_BK_RUN;
    bk.job_running = 1;
    snprintf(bk.msg, sizeof(bk.msg), "(1/4) Downloading KittenOS from your dev server");
    CHECK(screen_has(&bk, 0, "(1/4) Downloading KittenOS"));      /* the first row ends at a space */
    CHECK(screen_has(&bk, 0, "your dev server"));                 /* the rest is on the next row, not cut off */
    snprintf(bk.msg, sizeof(bk.msg), "Looking for networks");
    CHECK(screen_has(&bk, 0, "Looking for networks"));
}

static void test_auto(void)
{
    mock_t m;
    base(&m);
    purr_bk_t bk;
    purr_bk_init(&bk, &vops, &m, &purr_bk_style_dos, 40, 15, 0);
    purr_bk_auto(&bk);                                            /* the system asked: no menu, no version page */
    CHECK_EQ(bk.screen, PURR_BK_RUN);
    CHECK_EQ(m.started[0], PURR_BK_JOB_RESTORE_NET);
    run_job(&bk);
    CHECK_EQ(bk.screen, PURR_BK_DONE);
    for (int i = 0; i < 50; i++) {
        purr_bk_tick(&bk, 100);
    }
    CHECK_EQ(m.reboots, 1);
}

static void versions_base(mock_t *m)
{
    base(m);
    m->wired = 1;
    static const struct { const char *name, *version; int legacy; } v[4] = {
        {"Stable", "1.3.0", 0}, {"Beta", "1.3.1", 0}, {"Edge", "", 0}, {"PURR OS", "1.1", 1}};
    for (int i = 0; i < 4; i++) {
        snprintf(m->ver[i].name, sizeof(m->ver[i].name), "%s", v[i].name);
        snprintf(m->ver[i].version, sizeof(m->ver[i].version), "%s", v[i].version);
        m->ver[i].legacy = (uint8_t)v[i].legacy;
    }
    m->n_ver = 4;
    m->picked = -1;
}

static void open_picker(purr_bk_t *bk, mock_t *m, int small)
{
    purr_bk_init(bk, &vops, m, &purr_bk_style_dos, small ? 25 : 40, small ? 25 : 15, small);
    key(bk, PURR_TUI_K_ENTER);                                    /* Restore over the network */
    CHECK_EQ(m->started[0], PURR_BK_JOB_VERSIONS);                /* it looks at the channels before it installs anything */
    run_job(bk);
    CHECK_EQ(bk->screen, PURR_BK_VERSIONS);
}

static void test_versions(void)
{
    mock_t m;
    purr_bk_t bk;
    versions_base(&m);
    open_picker(&bk, &m, 0);
    CHECK(screen_has(&bk, 0, "Which version?"));
    CHECK(screen_has(&bk, 0, "Installed now: 1.3.0"));
    CHECK(screen_has(&bk, 0, "Stable    1.3.0"));
    CHECK(screen_has(&bk, 0, "Beta      1.3.1"));
    CHECK(screen_has(&bk, 0, "Edge      none yet"));
    CHECK(screen_has(&bk, 0, "Legacy versions"));
    CHECK(screen_has(&bk, 0, "Stable is the safe choice."));
    key(&bk, PURR_TUI_K_ENTER);                                   /* Stable, not older: installs at once */
    CHECK_EQ(m.picked, 0);
    CHECK_EQ(m.started[1], PURR_BK_JOB_RESTORE_NET);
    run_job(&bk);
    CHECK_EQ(bk.screen, PURR_BK_DONE);

    versions_base(&m);                                            /* an empty channel says so and picks nothing */
    open_picker(&bk, &m, 0);
    key(&bk, PURR_TUI_K_DOWN);
    key(&bk, PURR_TUI_K_DOWN);
    key(&bk, PURR_TUI_K_ENTER);
    CHECK_EQ(bk.screen, PURR_BK_VERSIONS);
    CHECK(screen_has(&bk, 0, "Nothing published there yet."));
    CHECK_EQ(m.picks, 0);
    key(&bk, PURR_TUI_K_ESC);
    CHECK_EQ(bk.screen, PURR_BK_HOME);
}

static void test_versions_older(void)
{
    mock_t m;
    purr_bk_t bk;
    versions_base(&m);
    m.pick_rc = PURR_PICK_OLDER;
    open_picker(&bk, &m, 0);
    for (int i = 0; i < 3; i++) {
        key(&bk, PURR_TUI_K_DOWN);
    }
    key(&bk, PURR_TUI_K_ENTER);                                   /* Legacy versions */
    CHECK_EQ(bk.screen, PURR_BK_LEGACY);
    CHECK(screen_has(&bk, 0, "PURR OS 1.1"));
    key(&bk, PURR_TUI_K_ENTER);
    CHECK_EQ(m.picked, 3);
    CHECK_EQ(bk.screen, PURR_BK_OLDER);
    CHECK(screen_has(&bk, 0, "1.1 is OLDER than 1.3.0."));
    key(&bk, PURR_TUI_K_ENTER);                                   /* Enter alone is Cancel */
    CHECK_EQ(bk.screen, PURR_BK_LEGACY);
    CHECK_EQ(m.n_started, 1);
    key(&bk, PURR_TUI_K_ENTER);
    key(&bk, PURR_TUI_K_LEFT);
    key(&bk, PURR_TUI_K_ENTER);                                   /* Install */
    CHECK_EQ(m.started[1], PURR_BK_JOB_RESTORE_NET);
    CHECK_EQ(m.relaxed, 0);

    versions_base(&m);                                            /* below the floor on an enforcing device: weaken first, then ask again */
    m.pick_rc = PURR_PICK_WEAKEN;
    m.pick_after_relax = PURR_PICK_OLDER;
    open_picker(&bk, &m, 0);
    key(&bk, PURR_TUI_K_DOWN);
    key(&bk, PURR_TUI_K_ENTER);                                   /* Beta */
    CHECK_EQ(bk.screen, PURR_BK_OLDER);
    CHECK(screen_has(&bk, 0, "Weaken, install"));
    CHECK(screen_has(&bk, 0, "developer mode"));
    key(&bk, PURR_TUI_K_ESC);
    CHECK_EQ(bk.screen, PURR_BK_VERSIONS);
    CHECK_EQ(m.relaxed, 0);
    key(&bk, PURR_TUI_K_ENTER);
    key(&bk, PURR_TUI_K_LEFT);
    key(&bk, PURR_TUI_K_ENTER);
    CHECK_EQ(m.relaxed, 1);
    CHECK_EQ(m.picks, 3);
    CHECK_EQ(m.started[1], PURR_BK_JOB_RESTORE_NET);

    versions_base(&m);                                            /* a lock that refuses the weakening: no install */
    m.pick_rc = PURR_PICK_WEAKEN;
    m.relax_rc = -2;
    open_picker(&bk, &m, 0);
    key(&bk, PURR_TUI_K_ENTER);
    key(&bk, PURR_TUI_K_LEFT);
    key(&bk, PURR_TUI_K_ENTER);
    CHECK_EQ(bk.screen, PURR_BK_ERROR);
    CHECK_EQ(m.n_started, 1);

    versions_base(&m);                                            /* hardened: told, and nothing to press but OK */
    m.pick_rc = PURR_PICK_HARDENED;
    open_picker(&bk, &m, 0);
    key(&bk, PURR_TUI_K_ENTER);
    CHECK_EQ(bk.screen, PURR_BK_OLDER);
    CHECK(screen_has(&bk, 0, "cannot go back"));
    key(&bk, PURR_TUI_K_LEFT);
    key(&bk, PURR_TUI_K_ENTER);
    CHECK_EQ(bk.screen, PURR_BK_VERSIONS);
    CHECK_EQ(m.n_started, 1);
    CHECK_EQ(m.relaxed, 0);
}

static void test_versions_failures_and_small(void)
{
    mock_t m;
    purr_bk_t bk;
    versions_base(&m);
    purr_bk_init(&bk, &vops, &m, &purr_bk_style_dos, 40, 15, 0);
    key(&bk, PURR_TUI_K_ENTER);
    m.result = 1;
    run_job(&bk);
    CHECK_EQ(bk.screen, PURR_BK_ERROR);
    CHECK(screen_has(&bk, 0, "Could not check"));

    versions_base(&m);
    m.n_ver = 0;
    purr_bk_init(&bk, &vops, &m, &purr_bk_style_dos, 40, 15, 0);
    key(&bk, PURR_TUI_K_ENTER);
    run_job(&bk);
    CHECK_EQ(bk.screen, PURR_BK_ERROR);
    CHECK(screen_has(&bk, 0, "No versions found"));

    versions_base(&m);
    m.pick_rc = PURR_PICK_OLDER;
    open_picker(&bk, &m, 1);                                      /* the 25-column layout */
    CHECK(screen_has(&bk, 1, "Stable  1.3.0"));
    CHECK(screen_has(&bk, 1, "Legacy"));
    CHECK(screen_has(&bk, 1, "Now: 1.3.0"));
    key(&bk, PURR_TUI_K_ENTER);
    CHECK_EQ(bk.screen, PURR_BK_OLDER);
    CHECK(screen_has(&bk, 1, "1.3.0 is OLDER"));
    CHECK(screen_has(&bk, 1, "than 1.3.0."));
    CHECK(screen_has(&bk, 1, "Install it?"));
    CHECK(screen_has(&bk, 1, "[ Yes ] [ No ]"));
}

int main(void)
{
    test_home_draws();
    test_sd_restore();
    test_sd_problems();
    test_wifi_restore();
    test_failures_and_cancel();
    test_harden();
    test_kitten_and_reboot();
    test_pointer();
    test_backspace_goes_back();
    test_dev_server();
    test_weaken();
    test_long_message_wraps();
    test_auto();
    test_versions();
    test_versions_older();
    test_versions_failures_and_small();
    TK_DONE("test_bk");
}
