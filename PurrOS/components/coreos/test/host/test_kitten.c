/* The KittenOS recovery screens (purr_kitten.c) driven by scripted keys over a mock system. */
#include <stdio.h>
#include <string.h>

#include "testkit.h"
#include "purr_kitten.h"

typedef struct {
    int gate_open, hardened, dev_mode, dev_allowed, source, no_card;
    int version_set, source_set;
    purr_kt_job_t started[8];
    int n_started, polls_left, result;
    int reboots, admin_ok;
    char fail[40];
} mock_t;

static const char *m_reason(void *c) { (void)c; return "Boot failed 3 times: watchdog"; }
static int m_gate(void *c) { return ((mock_t *)c)->gate_open; }
static int m_admin(void *c, const char *u, const char *p)
{
    mock_t *m = c;
    m->admin_ok = strcmp(u, "catto") == 0 && strcmp(p, "pw") == 0;
    return m->admin_ok ? 0 : 1;
}
static int m_hard(void *c) { return ((mock_t *)c)->hardened; }
static int m_dev(void *c) { return ((mock_t *)c)->dev_mode; }
static int m_get_src(void *c) { return ((mock_t *)c)->source; }
static void m_set_src(void *c, int s) { ((mock_t *)c)->source = s; ((mock_t *)c)->source_set++; }
static int m_dev_ok(void *c) { return ((mock_t *)c)->dev_allowed; }
static int m_ver(void *c, char (*out)[24], int max, int *cur)
{
    (void)c;
    (void)max;
    snprintf(out[0], 24, "Stable 1.3");
    snprintf(out[1], 24, "Beta 1.4");
    *cur = 0;
    return 2;
}
static void m_setver(void *c, int i) { ((mock_t *)c)->version_set = i + 100; }
static int m_sd(void *c, const char *path, purr_kt_dirent_t *out, int max)
{
    mock_t *m = c;
    (void)max;
    if (m->no_card) {
        return -1;
    }
    if (strcmp(path, "/") == 0) {
        snprintf(out[0].name, sizeof(out[0].name), "purr-recovery");
        out[0].is_dir = 1;
        snprintf(out[1].name, sizeof(out[1].name), "notes.txt");
        out[1].kb = 4;
        return 2;
    }
    snprintf(out[0].name, sizeof(out[0].name), "kernel.bin");
    out[0].kb = 1700;
    return 1;
}
static int m_log(void *c, int i, char *out, size_t cap)
{
    (void)c;
    if (i >= 5) {
        return 0;
    }
    snprintf(out, cap, "log line %d", i);
    return 1;
}
static int m_start(void *c, purr_kt_job_t k)
{
    mock_t *m = c;
    m->started[m->n_started++] = k;
    m->polls_left = 2;
    return 0;
}
static int m_poll(void *c, purr_kt_job_t k, char *msg, size_t cap, int *pm)
{
    mock_t *m = c;
    (void)k;
    if (m->polls_left > 0) {
        m->polls_left--;
        *pm = 500;
        snprintf(msg, cap, "working");
        return -1;
    }
    if (m->result == 1) {
        snprintf(msg, cap, "%s", m->fail);
        return 1;
    }
    return 0;
}
static void m_reboot(void *c) { ((mock_t *)c)->reboots++; }

static const purr_kitten_ops_t ops = {m_reason, m_gate, m_admin, m_hard, m_dev, m_get_src, m_set_src, m_dev_ok, m_ver, m_setver, m_sd, m_log, m_start, m_poll, m_reboot};

/* the embedded Wi-Fi pages need Broken Kitty's calls; none of these flows reach a job, so a minimal set will do */
static const char *b_reason(void *c) { (void)c; return NULL; }
static int b_wired(void *c) { (void)c; return 0; }
static void b_sd(void *c, purr_bk_sd_t *o) { (void)c; memset(o, 0, sizeof(*o)); }
static purr_bk_lock_t b_lock(void *c) { (void)c; return (purr_bk_lock_t)0; }
static int b_scan(void *c, purr_bk_ap_t *o, int max) { (void)c; (void)max; snprintf(o[0].ssid, sizeof(o[0].ssid), "HomeNet"); o[0].secure = 1; return 1; }
static int b_start(void *c, purr_bk_job_t k, const char *a, const char *b) { (void)c; (void)k; (void)a; (void)b; return 0; }
static int b_poll(void *c, purr_bk_job_t k, char *msg, size_t cap, int *pm) { (void)c; (void)k; (void)msg; (void)cap; *pm = 1000; return 0; }
static void b_none(void *c) { (void)c; }
static const purr_bk_ops_t bops = {b_reason, b_wired, b_sd, b_lock, b_scan, b_start, b_poll, b_none, b_none, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL};

static purr_tui_cell_t front[PURR_TUI_MAX_COLS * PURR_TUI_MAX_ROWS], shown[PURR_TUI_MAX_COLS * PURR_TUI_MAX_ROWS];

static void key(purr_kitten_t *kt, int k)
{
    purr_tui_event_t ev = {PURR_TUI_EV_KEY, k, 0, 0};
    purr_kitten_event(kt, &ev);
}
static void typeit(purr_kitten_t *kt, const char *s)
{
    for (; *s; s++) {
        key(kt, *s);
    }
}
static void down(purr_kitten_t *kt, int n)
{
    for (int i = 0; i < n; i++) {
        key(kt, PURR_TUI_K_DOWN);
    }
}
static void run_job(purr_kitten_t *kt)
{
    for (int i = 0; i < 6; i++) {
        purr_kitten_tick(kt, 100);
    }
}
static int has(const purr_kitten_t *kt, int small, const char *text)
{
    purr_tui_t t;
    purr_tui_init(&t, small ? 25 : 40, small ? 25 : 15, front, shown);
    purr_kitten_draw(kt, &t);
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
static void open(purr_kitten_t *kt, mock_t *m, int small)
{
    memset(m, 0, sizeof(*m));
    m->gate_open = 1;
    purr_kitten_init(kt, &ops, m, &bops, m, &purr_bk_style_dos, small ? 25 : 40, small ? 25 : 15, small);
}

static void test_home_draws(void)
{
    for (int small = 0; small < 2; small++) {
        mock_t m;
        purr_kitten_t kt;
        open(&kt, &m, small);
        CHECK(has(&kt, small, "KittenOS 2"));
        CHECK(has(&kt, small, "Reinstall"));
        CHECK(has(&kt, small, "Boot failed"));
    }
}

static void test_reinstall_keeps_files(void)
{
    mock_t m;
    purr_kitten_t kt;
    open(&kt, &m, 0);
    key(&kt, PURR_TUI_K_ENTER);                                   /* Reinstall (keep my files) */
    CHECK_EQ(kt.screen, PURR_KT_CONFIRM);
    CHECK(has(&kt, 0, "files and accounts stay"));
    key(&kt, PURR_TUI_K_ENTER);                                   /* the first button goes ahead */
    CHECK_EQ(kt.screen, PURR_KT_RUN);
    CHECK_EQ(m.n_started, 1);
    CHECK_EQ(m.started[0], PURR_KT_JOB_REINSTALL_KEEP);
    run_job(&kt);
    CHECK_EQ(kt.screen, PURR_KT_DONE);
    for (int i = 0; i < 50; i++) {
        purr_kitten_tick(&kt, 100);
    }
    CHECK_EQ(m.reboots, 1);
}

static void test_confirm_cancel_and_back(void)
{
    mock_t m;
    purr_kitten_t kt;
    open(&kt, &m, 0);
    key(&kt, PURR_TUI_K_ENTER);
    key(&kt, PURR_TUI_K_ESC);
    CHECK_EQ(kt.screen, PURR_KT_HOME);
    CHECK_EQ(m.n_started, 0);
}

static void test_repair(void)
{
    mock_t m;
    purr_kitten_t kt;
    open(&kt, &m, 0);
    down(&kt, 1);
    key(&kt, PURR_TUI_K_ENTER);
    CHECK(has(&kt, 0, "Repair the part"));
    key(&kt, PURR_TUI_K_ENTER);
    CHECK_EQ(m.started[0], PURR_KT_JOB_REPAIR);
}

static void test_failure_shows_reason(void)
{
    mock_t m;
    purr_kitten_t kt;
    open(&kt, &m, 0);
    m.result = 1;
    snprintf(m.fail, sizeof(m.fail), "signature failed");
    key(&kt, PURR_TUI_K_ENTER);
    key(&kt, PURR_TUI_K_ENTER);
    run_job(&kt);
    CHECK_EQ(kt.screen, PURR_KT_ERROR);
    CHECK(has(&kt, 0, "signature failed"));
    CHECK_EQ(m.reboots, 0);
    key(&kt, PURR_TUI_K_ENTER);
    CHECK_EQ(kt.screen, PURR_KT_HOME);
}

static void test_version_and_source(void)
{
    mock_t m;
    purr_kitten_t kt;
    open(&kt, &m, 0);
    down(&kt, 2);
    key(&kt, PURR_TUI_K_ENTER);                                   /* Choose version or channel */
    CHECK_EQ(kt.screen, PURR_KT_VERSION);
    CHECK(has(&kt, 0, "Beta 1.4"));
    down(&kt, 1);
    key(&kt, PURR_TUI_K_ENTER);
    CHECK_EQ(m.version_set, 101);
    CHECK_EQ(kt.screen, PURR_KT_HOME);
    down(&kt, 1);                                                 /* Choose the source */
    key(&kt, PURR_TUI_K_ENTER);
    CHECK_EQ(kt.screen, PURR_KT_SOURCE);
    CHECK(!has(&kt, 0, "Dev server"));                            /* only offered when allowed */
    down(&kt, 1);
    key(&kt, PURR_TUI_K_ENTER);
    CHECK_EQ(m.source, PURR_KT_SRC_SD);
    CHECK(has(&kt, 0, "(*) SD card"));
    key(&kt, PURR_TUI_K_ESC);
    CHECK_EQ(kt.screen, PURR_KT_HOME);
}

static void test_dev_server_only_when_allowed(void)
{
    mock_t m;
    purr_kitten_t kt;
    open(&kt, &m, 0);
    m.dev_allowed = 1;
    down(&kt, 3);
    key(&kt, PURR_TUI_K_ENTER);
    CHECK(has(&kt, 0, "Dev server"));
}

static void test_sd_browser_is_read_only(void)
{
    mock_t m;
    purr_kitten_t kt;
    open(&kt, &m, 0);
    down(&kt, 5);
    key(&kt, PURR_TUI_K_ENTER);                                   /* Browse the SD card */
    CHECK_EQ(kt.screen, PURR_KT_SD);
    CHECK(has(&kt, 0, "purr-recovery/"));
    key(&kt, PURR_TUI_K_ENTER);                                   /* into the folder */
    CHECK(has(&kt, 0, "kernel.bin"));
    CHECK(has(&kt, 0, ".."));
    key(&kt, PURR_TUI_K_ENTER);                                   /* ".." goes back up */
    CHECK(has(&kt, 0, "notes.txt"));
    key(&kt, PURR_TUI_K_ESC);
    CHECK_EQ(kt.screen, PURR_KT_HOME);
    CHECK_EQ(m.n_started, 0);
}

static void test_sd_without_card(void)
{
    mock_t m;
    purr_kitten_t kt;
    open(&kt, &m, 0);
    m.no_card = 1;
    down(&kt, 5);
    key(&kt, PURR_TUI_K_ENTER);
    CHECK(has(&kt, 0, "No SD card"));
    key(&kt, PURR_TUI_K_ENTER);
    CHECK_EQ(kt.screen, PURR_KT_HOME);
}

static void test_log_scrolls(void)
{
    mock_t m;
    purr_kitten_t kt;
    open(&kt, &m, 0);
    down(&kt, 6);
    key(&kt, PURR_TUI_K_ENTER);
    CHECK_EQ(kt.screen, PURR_KT_LOG);
    CHECK(has(&kt, 0, "log line 0"));
    key(&kt, PURR_TUI_K_DOWN);
    CHECK_EQ(kt.log_top, 1);
    for (int i = 0; i < 20; i++) {
        key(&kt, PURR_TUI_K_DOWN);
    }
    CHECK_EQ(kt.log_top, 4);                                      /* stops on the last line */
    key(&kt, PURR_TUI_K_ESC);
    CHECK_EQ(kt.screen, PURR_KT_HOME);
}

static void test_security_needs_an_admin(void)
{
    mock_t m;
    purr_kitten_t kt;
    open(&kt, &m, 0);
    down(&kt, 7);
    key(&kt, PURR_TUI_K_ENTER);                                   /* Security: asks even with the gate open */
    CHECK_EQ(kt.screen, PURR_KT_GATE);
    typeit(&kt, "catto");
    key(&kt, PURR_TUI_K_ENTER);
    typeit(&kt, "wrong");
    key(&kt, PURR_TUI_K_ENTER);
    CHECK_EQ(kt.screen, PURR_KT_GATE);
    CHECK(has(&kt, 0, "Not an administrator"));
    typeit(&kt, "pw");
    key(&kt, PURR_TUI_K_ENTER);
    CHECK_EQ(kt.screen, PURR_KT_SECURITY);
    CHECK(has(&kt, 0, "Full security is on"));
    CHECK_EQ(kt.pass_buf[0], '\0');                               /* the password is not kept */
}

static void admin_in(purr_kitten_t *kt)
{
    typeit(kt, "catto");
    key(kt, PURR_TUI_K_ENTER);
    typeit(kt, "pw");
    key(kt, PURR_TUI_K_ENTER);
}

static void test_weaken_defaults_to_cancel(void)
{
    mock_t m;
    purr_kitten_t kt;
    open(&kt, &m, 0);
    down(&kt, 7);
    key(&kt, PURR_TUI_K_ENTER);
    admin_in(&kt);
    key(&kt, PURR_TUI_K_ENTER);                                   /* turn on developer mode (wipes first) */
    CHECK_EQ(kt.screen, PURR_KT_CONFIRM);
    CHECK(has(&kt, 0, "unsigned"));
    key(&kt, PURR_TUI_K_ENTER);                                   /* Enter alone is Cancel */
    CHECK_EQ(kt.screen, PURR_KT_HOME);
    CHECK_EQ(m.n_started, 0);
}

static void test_weaken_runs_when_chosen(void)
{
    mock_t m;
    purr_kitten_t kt;
    open(&kt, &m, 0);
    down(&kt, 7);
    key(&kt, PURR_TUI_K_ENTER);
    admin_in(&kt);
    key(&kt, PURR_TUI_K_ENTER);
    key(&kt, PURR_TUI_K_LEFT);
    key(&kt, PURR_TUI_K_ENTER);
    CHECK_EQ(m.started[0], PURR_KT_JOB_DEV_ON_WIPE);
}

static void test_hardened_is_read_only(void)
{
    mock_t m;
    purr_kitten_t kt;
    open(&kt, &m, 0);
    m.hardened = 1;
    down(&kt, 7);
    key(&kt, PURR_TUI_K_ENTER);
    admin_in(&kt);
    CHECK_EQ(kt.screen, PURR_KT_SECURITY);
    CHECK(has(&kt, 0, "hardened"));
    key(&kt, PURR_TUI_K_DOWN);
    key(&kt, PURR_TUI_K_ENTER);                                   /* nothing here can start a job */
    CHECK_EQ(kt.screen, PURR_KT_HOME);
    CHECK_EQ(m.n_started, 0);
}

static void test_dev_mode_can_be_turned_off(void)
{
    mock_t m;
    purr_kitten_t kt;
    open(&kt, &m, 0);
    m.dev_mode = 1;
    down(&kt, 7);
    key(&kt, PURR_TUI_K_ENTER);
    admin_in(&kt);
    CHECK(has(&kt, 0, "Developer mode is ON"));
    key(&kt, PURR_TUI_K_ENTER);
    key(&kt, PURR_TUI_K_ENTER);
    CHECK_EQ(m.started[0], PURR_KT_JOB_DEV_OFF);
}

static void test_wipe_needs_erase_typed(void)
{
    mock_t m;
    purr_kitten_t kt;
    open(&kt, &m, 0);
    down(&kt, 8);
    key(&kt, PURR_TUI_K_ENTER);                                   /* gate open: straight to the wipe page */
    CHECK_EQ(kt.screen, PURR_KT_WIPE);
    key(&kt, PURR_TUI_K_TAB);                                     /* to the buttons without typing */
    key(&kt, PURR_TUI_K_ENTER);                                   /* Cancel is the default */
    CHECK_EQ(kt.screen, PURR_KT_HOME);
    CHECK_EQ(m.n_started, 0);

    key(&kt, PURR_TUI_K_ENTER);                                   /* again: type the wrong word */
    typeit(&kt, "erase");
    key(&kt, PURR_TUI_K_ENTER);
    key(&kt, PURR_TUI_K_LEFT);
    key(&kt, PURR_TUI_K_ENTER);
    CHECK_EQ(kt.screen, PURR_KT_WIPE);
    CHECK_EQ(m.n_started, 0);
    CHECK(has(&kt, 0, "Type ERASE first"));
}

static void test_wipe_runs_with_erase(void)
{
    mock_t m;
    purr_kitten_t kt;
    open(&kt, &m, 0);
    down(&kt, 8);
    key(&kt, PURR_TUI_K_ENTER);
    typeit(&kt, "ERASE");
    key(&kt, PURR_TUI_K_ENTER);
    key(&kt, PURR_TUI_K_LEFT);
    key(&kt, PURR_TUI_K_ENTER);
    CHECK_EQ(kt.screen, PURR_KT_RUN);
    CHECK_EQ(m.started[0], PURR_KT_JOB_WIPE);
}

static void test_wipe_asks_for_an_admin_when_not_damaged(void)
{
    mock_t m;
    purr_kitten_t kt;
    open(&kt, &m, 0);
    m.gate_open = 0;
    down(&kt, 8);
    key(&kt, PURR_TUI_K_ENTER);
    CHECK_EQ(kt.screen, PURR_KT_GATE);
    admin_in(&kt);
    CHECK_EQ(kt.screen, PURR_KT_WIPE);
}

static void test_wifi_pages_are_embedded(void)
{
    mock_t m;
    purr_kitten_t kt;
    open(&kt, &m, 0);
    down(&kt, 4);
    key(&kt, PURR_TUI_K_ENTER);
    CHECK_EQ(kt.screen, PURR_KT_NET);
    CHECK(has(&kt, 0, "KittenOS 2"));
    key(&kt, PURR_TUI_K_ESC);
    CHECK_EQ(kt.screen, PURR_KT_HOME);
}

static void test_reboot_item(void)
{
    mock_t m;
    purr_kitten_t kt;
    open(&kt, &m, 0);
    down(&kt, 9);
    key(&kt, PURR_TUI_K_ENTER);
    CHECK_EQ(m.reboots, 1);
}

static void test_wasd_keys(void)
{
    mock_t m;
    purr_kitten_t kt;
    open(&kt, &m, 0);
    key(&kt, 's');                                                /* the T-Deck has no arrow keys: W and S move, D picks, A goes back */
    key(&kt, 'd');
    CHECK_EQ(kt.screen, PURR_KT_CONFIRM);
    CHECK(has(&kt, 0, "Repair the part"));
    key(&kt, 'd');                                                /* in the buttons D moves on to Cancel */
    key(&kt, ' ');                                                /* space picks it */
    CHECK_EQ(kt.screen, PURR_KT_HOME);
    CHECK_EQ(m.n_started, 0);
    key(&kt, 'w');
    key(&kt, 'w');                                                /* up from the top stays on the first item */
    key(&kt, 'd');
    CHECK_EQ(kt.screen, PURR_KT_CONFIRM);
    key(&kt, PURR_TUI_K_ESC);
    key(&kt, 'a');                                                /* A on a menu goes back: nothing above home */
    CHECK_EQ(kt.screen, PURR_KT_HOME);
}

static void test_backspace_goes_back(void)
{
    mock_t m;
    purr_kitten_t kt;
    open(&kt, &m, 0);
    key(&kt, PURR_TUI_K_ENTER);                                   /* reinstall: the confirm page */
    key(&kt, PURR_TUI_K_BACKSPACE);
    CHECK_EQ(kt.screen, PURR_KT_HOME);
    down(&kt, 7);
    key(&kt, PURR_TUI_K_ENTER);                                   /* the administrator page: backspace deletes in the name field */
    typeit(&kt, "cax");
    key(&kt, PURR_TUI_K_BACKSPACE);
    CHECK_EQ(kt.screen, PURR_KT_GATE);
    CHECK_EQ(strcmp(kt.user_buf, "ca"), 0);
    key(&kt, PURR_TUI_K_ESC);
    CHECK_EQ(kt.screen, PURR_KT_HOME);
}

int main(void)
{
    test_home_draws();
    test_reinstall_keeps_files();
    test_confirm_cancel_and_back();
    test_repair();
    test_failure_shows_reason();
    test_version_and_source();
    test_dev_server_only_when_allowed();
    test_sd_browser_is_read_only();
    test_sd_without_card();
    test_log_scrolls();
    test_security_needs_an_admin();
    test_weaken_defaults_to_cancel();
    test_weaken_runs_when_chosen();
    test_hardened_is_read_only();
    test_dev_mode_can_be_turned_off();
    test_wipe_needs_erase_typed();
    test_wipe_runs_with_erase();
    test_wipe_asks_for_an_admin_when_not_damaged();
    test_wifi_pages_are_embedded();
    test_reboot_item();
    test_wasd_keys();
    test_backspace_goes_back();
    TK_DONE("test_kitten");
}
