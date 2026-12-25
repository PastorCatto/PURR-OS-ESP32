/* The Auditor's device side (D22). The core (components/coreos/src/purr_audit.c) is plain C; this file gives it
 * a ring in PSRAM, a lock, the clock, and the foreground/screen/hardened flags. It records and reports: it
 * never blocks an app. (Acting on a finding is a separate, opt-in step, and only on a hardened device.) */
#include "purr_audit_plat.h"
#include "purr_secdb_plat.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_attr.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#include "purr_audit.h"
#include "login.h"
#include "purr_catrt.h"
#include "purr_cli.h"
#include "purr_mem.h"
#include "purr_mem_plat.h"
#include "purr_perm.h"
#include "purr_power_plat.h"
#include "purr_trust_os.h"

#define RING_EVENTS 256

static purr_audit_ring_t s_ring;
static purr_audit_event_t *s_buf;
static SemaphoreHandle_t s_lock;
static purr_audit_ops_t s_ops;

uint32_t purr_audit_plat_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

uint8_t purr_audit_plat_flags(const char *app)
{
    uint8_t f = 0;
    purr_catrt_slot_info_t si;
    int slot = app != NULL ? purr_catrt_slot_of(app) : -1;
    if (slot >= 0 && purr_catrt_slot_info(slot, &si) == 0 && si.foreground) {
        f |= PURR_AUDIT_F_FOREGROUND;
    }
    if (!purr_power_sys_screen_is_on()) {
        f |= PURR_AUDIT_F_SCREEN_OFF;
    }
    if (purr_secure_dev_locked()) {
        f |= PURR_AUDIT_F_HARDENED;
    }
    return f;
}

static void on_event(void *ctx, const purr_audit_event_t *e)
{
    (void)ctx;
    if (s_lock == NULL || xSemaphoreTake(s_lock, pdMS_TO_TICKS(20)) != pdTRUE) {
        return;                                   /* never make an app wait for the log */
    }
    purr_audit_ring_event(&s_ring, e);
    xSemaphoreGive(s_lock);
}

void purr_audit_plat_start(void)
{
    if (s_buf != NULL) {
        return;
    }
    s_buf = purr_mem_sys_alloc(PURR_MEM_BULK, RING_EVENTS * sizeof(purr_audit_event_t), "audit");
    if (s_buf == NULL) {
        return;                                   /* no PSRAM: the hooks stay off */
    }
    s_lock = xSemaphoreCreateMutex();
    if (s_lock == NULL) {
        purr_mem_sys_free(s_buf);
        s_buf = NULL;
        return;
    }
    /* A hardened device keeps an append-only log. */
    purr_audit_ring_init(&s_ring, s_buf, RING_EVENTS, purr_secure_dev_locked());
    s_ops.event = on_event;
    s_ops.ctx = NULL;
    purr_audit_set(&s_ops);
}

static const char *kind_name(int k)
{
    switch (k) {
    case PURR_AUDIT_CATCALL: return "catcall";
    case PURR_AUDIT_PERM: return "perm";
    case PURR_AUDIT_GRANT: return "grant";
    case PURR_AUDIT_MIC: return "mic";
    case PURR_AUDIT_APP_START: return "start";
    case PURR_AUDIT_APP_STOP: return "stop";
    default: return "?";
    }
}

size_t purr_audit_plat_log(char *out, size_t cap, int last_n)
{
    size_t n = 0;
    if (out == NULL || cap == 0) {
        return 0;
    }
    out[0] = '\0';
    if (s_buf == NULL || xSemaphoreTake(s_lock, pdMS_TO_TICKS(200)) != pdTRUE) {
        return snprintf(out, cap, "the audit log is off (no PSRAM)\n");
    }
    int first = last_n > 0 && last_n < s_ring.count ? s_ring.count - last_n : 0;
    for (int i = first; i < s_ring.count && n + 80 < cap; i++) {
        purr_audit_event_t e;
        if (purr_audit_ring_get(&s_ring, i, &e) != 0) {
            continue;
        }
        const char *what = e.perm < PURR_PERM_COUNT ? purr_perm_name(e.perm) : "-";
        if (e.kind == PURR_AUDIT_CATCALL) {
            what = (e.arg >> 16) == PURR_AUDIT_CAT_FILES ? ((e.arg & 0xFFFF) == 2 ? "file-write" : "file-read") : "-";
        }
        char times[12] = "";
        if (e.count > 1) {
            snprintf(times, sizeof(times), " x%u", (unsigned)e.count);
        }
        n += snprintf(out + n, cap - n, "%lu.%03lu %-7s %-14s %s r=%d%s%s%s\n",
                      (unsigned long)(e.ms / 1000), (unsigned long)(e.ms % 1000), kind_name(e.kind), e.app, what, e.result, times,
                      (e.flags & PURR_AUDIT_F_FOREGROUND) ? "" : " bg", (e.flags & PURR_AUDIT_F_SCREEN_OFF) ? " screen-off" : "");
    }
    n += snprintf(out + n, cap - n, "%d events, %lu dropped%s\n", s_ring.count, (unsigned long)s_ring.dropped,
                  s_ring.sealed ? " (sealed)" : "");
    xSemaphoreGive(s_lock);
    return n;
}

size_t purr_audit_plat_report(char *out, size_t cap)
{
    static const char *const rule[] = {"?", "mic in the background", "catcall flood", "refused again and again",
                                       "grant used at once", "crash loop"};
    size_t n = 0;
    purr_audit_finding_t f[8];
    if (out == NULL || cap == 0) {
        return 0;
    }
    purr_audit_rules_t rules;
    purr_secdb_plat_rules(&rules);
    if (s_buf == NULL || xSemaphoreTake(s_lock, pdMS_TO_TICKS(200)) != pdTRUE) {
        return snprintf(out, cap, "the audit log is off (no PSRAM)\n");
    }
    int got = purr_audit_scan(&s_ring, purr_audit_plat_ms(), &rules, f, 8);
    xSemaphoreGive(s_lock);
    for (int i = 0; i < got && n + 80 < cap; i++) {
        n += snprintf(out + n, cap - n, "%-14s %s x%d\n", f[i].app, f[i].rule < 6 ? rule[f[i].rule] : "?", f[i].count);
    }
    if (got == 0) {
        n += snprintf(out + n, cap - n, "nothing unusual\n");
    }
    return n;
}

static int take(void) { return s_buf != NULL && xSemaphoreTake(s_lock, pdMS_TO_TICKS(200)) == pdTRUE; }

int purr_audit_plat_findings(purr_audit_finding_t *out, int max)
{
    purr_audit_rules_t rules;                                /* the security database may set the limits */
    purr_secdb_plat_rules(&rules);
    purr_audit_rules_t since = {.window_ms = 0x7FFFFFFF, .flood_calls = 0x7FFFFFFF, .denied_repeat = rules.denied_repeat, .grant_use_ms = 0, .crash_repeat = 3};
    static EXT_RAM_BSS_ATTR purr_audit_finding_t all[16], now[16];       /* not for the UI task's stack; used under the lock */
    if (!take()) {
        return 0;
    }
    uint32_t t = purr_audit_plat_ms();
    int na = purr_audit_scan(&s_ring, t, &since, all, 16);
    int nn = purr_audit_scan(&s_ring, t, &rules, now, 16);
    int n = 0;
    for (int i = 0; i < na && i < 16 && n < max; i++) {
        if (all[i].rule != PURR_AUDIT_R_GRANT_THEN_USE && all[i].rule != PURR_AUDIT_R_CATCALL_FLOOD && all[i].app[0] != '\0') {
            out[n++] = all[i];
        }
    }
    for (int i = 0; i < nn && i < 16 && n < max; i++) {
        if (now[i].rule == PURR_AUDIT_R_CATCALL_FLOOD && now[i].app[0] != '\0') {
            out[n++] = now[i];
        }
    }
    xSemaphoreGive(s_lock);
    for (int i = 1; i < n; i++) {                                   /* newest first */
        purr_audit_finding_t x = out[i];
        int j = i - 1;
        while (j >= 0 && (int32_t)(out[j].last_ms - x.last_ms) < 0) {
            out[j + 1] = out[j];
            j--;
        }
        out[j + 1] = x;
    }
    return n;
}

int purr_audit_plat_summary(purr_audit_use_t *out, int max)
{
    if (!take()) {
        return 0;
    }
    int n = purr_audit_summary(&s_ring, out, max);
    xSemaphoreGive(s_lock);
    return n;
}

int purr_audit_plat_uses(const char *app, purr_audit_use_t *out, int max)
{
    if (!take()) {
        return 0;
    }
    int n = purr_audit_uses(&s_ring, app, out, max);
    xSemaphoreGive(s_lock);
    return n;
}

uint32_t purr_audit_plat_since_ms(void)
{
    purr_audit_event_t e;
    uint32_t at = 0;
    if (take()) {
        if (s_ring.dropped > 0 && purr_audit_ring_get(&s_ring, 0, &e) == 0) {
            at = e.ms;
        }
        xSemaphoreGive(s_lock);
    }
    return at;
}

int purr_audit_plat_clear(void)
{
    int rc = -1;
    if (s_buf != NULL && xSemaphoreTake(s_lock, pdMS_TO_TICKS(200)) == pdTRUE) {
        rc = purr_audit_ring_clear(&s_ring);
        xSemaphoreGive(s_lock);
    }
    return rc;
}

/* audit [log [n] | clear]: with no argument, what looks unusual. Administrators only. */
int purr_audit_cmd(purr_cli_t *cli, int argc, char **argv)
{
    if (!(purr_login_is_root() || purr_login_current()->role == PURR_ROLE_USER_ADMIN)) {
        purr_cli_printf(cli, "only an administrator can read the audit log\n");
        return 1;
    }
    if (argc >= 2 && strcmp(argv[1], "clear") == 0) {
        if (purr_audit_plat_clear() != 0) {
            purr_cli_printf(cli, "the log cannot be cleared on this device\n");
            return 1;
        }
        purr_cli_printf(cli, "the audit log is empty\n");
        return 0;
    }
    size_t cap = 4096;
    char *b = malloc(cap);
    if (b == NULL) {
        purr_cli_printf(cli, "out of memory\n");
        return 1;
    }
    if (argc >= 2 && strcmp(argv[1], "log") == 0) {
        purr_audit_plat_log(b, cap, argc >= 3 ? atoi(argv[2]) : 20);
    } else {
        purr_audit_plat_report(b, cap);
    }
    purr_cli_puts(cli, b);
    free(b);
    return 0;
}
