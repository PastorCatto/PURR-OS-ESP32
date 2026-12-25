#include "purr_audit.h"

#include <string.h>

#include "purr_perm.h"

static const purr_audit_ops_t *s_ops;

void purr_audit_set(const purr_audit_ops_t *ops) { s_ops = ops; }
int purr_audit_active(void) { return s_ops != NULL && s_ops->event != NULL; }

static void copy_app(char *dst, const char *app)
{
    size_t n = 0;
    if (app != NULL) {
        while (n < PURR_AUDIT_APP_LEN - 1 && app[n] != '\0') {
            dst[n] = app[n];
            n++;
        }
    }
    memset(dst + n, 0, PURR_AUDIT_APP_LEN - n);
}

static void emit(uint32_t ms, purr_audit_kind_t kind, const char *app, int perm, int result, uint8_t flags, int32_t arg)
{
    if (!purr_audit_active()) {
        return;
    }
    purr_audit_event_t e;
    e.ms = ms;
    e.kind = (uint8_t)kind;
    e.perm = (uint8_t)perm;
    e.result = (int8_t)result;
    e.flags = flags;
    e.arg = arg;
    copy_app(e.app, app);
    e.count = 1;
    e.last_ms = ms;
    s_ops->event(s_ops->ctx, &e);
}

void purr_audit_perm(uint32_t ms, const char *app, int perm, int result, uint8_t flags) { emit(ms, PURR_AUDIT_PERM, app, perm, result, flags, 0); }
void purr_audit_grant(uint32_t ms, const char *app, int perm, uint8_t flags) { emit(ms, PURR_AUDIT_GRANT, app, perm, 0, flags, 0); }
void purr_audit_mic(uint32_t ms, const char *app, int perm, int result, uint8_t flags) { emit(ms, PURR_AUDIT_MIC, app, perm, result, flags, 0); }
void purr_audit_catcall(uint32_t ms, const char *app, int catcall, int op, uint8_t flags) { emit(ms, PURR_AUDIT_CATCALL, app, 0, 0, flags, (int32_t)(((uint32_t)catcall << 16) | ((uint32_t)op & 0xFFFFu))); }
void purr_audit_app(uint32_t ms, const char *app, int started, int stop_reason, uint8_t flags)
{
    emit(ms, started ? PURR_AUDIT_APP_START : PURR_AUDIT_APP_STOP, app, 0, 0, flags, started ? 0 : stop_reason);
}

/* ---- the ring ---- */

void purr_audit_ring_init(purr_audit_ring_t *r, purr_audit_event_t *buf, int cap, int sealed)
{
    r->buf = buf;
    r->cap = buf == NULL || cap < 1 ? 0 : cap;
    r->head = 0;
    r->count = 0;
    r->dropped = 0;
    r->sealed = sealed;
}

void purr_audit_ring_push(purr_audit_ring_t *r, const purr_audit_event_t *e)
{
    if (r->cap == 0) {
        r->dropped++;
        return;
    }
    purr_audit_event_t *slot;
    if (r->count == r->cap) {                    /* the oldest goes */
        slot = &r->buf[r->head];
        r->head = (r->head + 1) % r->cap;
        r->dropped++;
    } else {
        slot = &r->buf[(r->head + r->count) % r->cap];
        r->count++;
    }
    *slot = *e;
    if (slot->count == 0) {
        slot->count = 1;
        slot->last_ms = slot->ms;
    }
}

int purr_audit_ring_get(const purr_audit_ring_t *r, int i, purr_audit_event_t *out)
{
    if (i < 0 || i >= r->count) {
        return -1;
    }
    *out = r->buf[(r->head + i) % r->cap];
    return 0;
}

int purr_audit_ring_clear(purr_audit_ring_t *r)
{
    if (r->sealed) {
        return -1;
    }
    r->head = 0;
    r->count = 0;
    return 0;
}

#define REPEAT_LOOK 8           /* how far back an entry to add a repeat to is looked for */

/* Adds a repeated permission decision or catcall to the entry that already stands for it. The search stops at anything else the same app did in between
 * (a grant, the microphone, a start or a stop), so what happened after a grant is never counted into an entry from before it. */
static int ring_repeat(purr_audit_ring_t *r, const purr_audit_event_t *e)
{
    if (e->kind != PURR_AUDIT_PERM && e->kind != PURR_AUDIT_CATCALL) {
        return 0;
    }
    for (int back = 1; back <= r->count && back <= REPEAT_LOOK; back++) {
        purr_audit_event_t *p = &r->buf[(r->head + r->count - back) % r->cap];
        if (strncmp(p->app, e->app, PURR_AUDIT_APP_LEN) != 0) {
            continue;
        }
        if (p->kind != PURR_AUDIT_PERM && p->kind != PURR_AUDIT_CATCALL) {
            return 0;
        }
        if (p->kind == e->kind && p->perm == e->perm && p->result == e->result && p->flags == e->flags && p->arg == e->arg) {
            if (e->ms - p->ms >= PURR_AUDIT_REPEAT_MS || p->count >= UINT16_MAX) {
                return 0;
            }
            p->count++;
            p->last_ms = e->ms;
            return 1;
        }
    }
    return 0;
}

void purr_audit_ring_event(void *ctx, const purr_audit_event_t *e)
{
    if (!ring_repeat(ctx, e)) {
        purr_audit_ring_push(ctx, e);
    }
}

/* ---- the rules ---- */

const purr_audit_rules_t purr_audit_default_rules = {
    .window_ms = 60000,
    .flood_calls = 200,
    .denied_repeat = 3,
    .grant_use_ms = 2000,
    .crash_repeat = 3,
};

#define TALLY 16

typedef struct {
    char app[PURR_AUDIT_APP_LEN];
    uint8_t perm;
    int count;
    uint32_t last;
} tally_t;

/* Adds one to the entry for (app, perm), making it if there is room. */
static void tally_add(tally_t *t, int *n, const char *app, int perm, int count, uint32_t ms)
{
    for (int i = 0; i < *n; i++) {
        if (t[i].perm == perm && strncmp(t[i].app, app, PURR_AUDIT_APP_LEN) == 0) {
            t[i].count += count;
            t[i].last = ms;
            return;
        }
    }
    if (*n >= TALLY) {
        return;
    }
    memcpy(t[*n].app, app, PURR_AUDIT_APP_LEN);
    t[*n].perm = (uint8_t)perm;
    t[*n].count = count;
    t[*n].last = ms;
    (*n)++;
}

static void add_finding(purr_audit_finding_t *out, int *n, int max, int rule, int perm, const char *app, int count, uint32_t last, uint8_t flags)
{
    for (int i = 0; i < *n && i < max; i++) {
        if (out[i].rule == rule && out[i].perm == perm && strncmp(out[i].app, app, PURR_AUDIT_APP_LEN) == 0) {
            out[i].count += count;
            out[i].last_ms = last;
            out[i].flags |= flags;
            return;
        }
    }
    if (*n >= max) {
        return;
    }
    out[*n].rule = (uint8_t)rule;
    out[*n].perm = (uint8_t)perm;
    out[*n].flags = flags;
    out[*n].count = count;
    out[*n].last_ms = last;
    memcpy(out[*n].app, app, PURR_AUDIT_APP_LEN);
    (*n)++;
}

int purr_audit_scan(const purr_audit_ring_t *r, uint32_t now_ms, const purr_audit_rules_t *rules, purr_audit_finding_t *out, int max)
{
    if (rules == NULL) {
        rules = &purr_audit_default_rules;
    }
    int n = 0;
    tally_t calls[TALLY], denied[TALLY], crashes[TALLY];
    int nc = 0, nd = 0, nx = 0;
    for (int i = 0; i < r->count; i++) {
        purr_audit_event_t e = r->buf[(r->head + i) % r->cap];
        uint32_t age = now_ms - e.last_ms;                     /* unsigned: right across the wrap of the clock; an event from the future is far outside the window */
        if (age > rules->window_ms) {
            continue;
        }
        switch (e.kind) {
        case PURR_AUDIT_MIC:
            if (e.result == 1 && (!(e.flags & PURR_AUDIT_F_FOREGROUND) || (e.flags & PURR_AUDIT_F_SCREEN_OFF))) {
                add_finding(out, &n, max, PURR_AUDIT_R_MIC_BACKGROUND, e.perm, e.app, 1, e.ms, e.flags);
            }
            break;
        case PURR_AUDIT_CATCALL:
            tally_add(calls, &nc, e.app, 0, e.count, e.last_ms);
            break;
        case PURR_AUDIT_PERM:
            if (e.result == PURR_PERM_NO) {
                tally_add(denied, &nd, e.app, e.perm, e.count, e.last_ms);
            }
            break;
        case PURR_AUDIT_APP_STOP:
            if (e.arg != PURR_AUDIT_STOP_NORMAL) {
                tally_add(crashes, &nx, e.app, 0, e.count, e.last_ms);
            }
            break;
        case PURR_AUDIT_GRANT:
            for (int j = i + 1; j < r->count; j++) {                /* a use of that permission by that app soon after */
                const purr_audit_event_t *u = &r->buf[(r->head + j) % r->cap];
                int used = (u->kind == PURR_AUDIT_PERM && u->result == PURR_PERM_YES) || (u->kind == PURR_AUDIT_MIC && u->result == 1);
                if (used && u->perm == e.perm && strncmp(u->app, e.app, PURR_AUDIT_APP_LEN) == 0 && (uint32_t)(u->ms - e.ms) <= rules->grant_use_ms) {
                    add_finding(out, &n, max, PURR_AUDIT_R_GRANT_THEN_USE, e.perm, e.app, 1, u->ms, u->flags);
                    break;
                }
            }
            break;
        default:
            break;
        }
    }
    for (int i = 0; i < nc; i++) {
        if (calls[i].count > rules->flood_calls) {
            add_finding(out, &n, max, PURR_AUDIT_R_CATCALL_FLOOD, 0, calls[i].app, calls[i].count, calls[i].last, 0);
        }
    }
    for (int i = 0; i < nd; i++) {
        if (denied[i].count >= rules->denied_repeat) {
            add_finding(out, &n, max, PURR_AUDIT_R_DENIED_REPEATEDLY, denied[i].perm, denied[i].app, denied[i].count, denied[i].last, 0);
        }
    }
    for (int i = 0; i < nx; i++) {
        if (crashes[i].count >= rules->crash_repeat) {
            add_finding(out, &n, max, PURR_AUDIT_R_CRASH_LOOP, 0, crashes[i].app, crashes[i].count, crashes[i].last, 0);
        }
    }
    return n;
}

/* The order in which a permission says something about an app: the first of these it used is the one named on its line. */
static int telling(int perm)
{
    static const uint8_t order[] = {PURR_PERM_MIC, PURR_PERM_LOCATION, PURR_PERM_NETWORK, PURR_PERM_CONTACTS, PURR_PERM_RADIO, PURR_PERM_MESSAGING,
                                    PURR_PERM_SD_CARD, PURR_PERM_SHARED_STORAGE, PURR_PERM_SYSTEM_FILES, PURR_PERM_LINK, PURR_PERM_MANAGE_DEVICES,
                                    PURR_PERM_INSTALL_APPS, PURR_PERM_AUDIO, PURR_PERM_WAKE_ALARM, PURR_PERM_KEEP_AWAKE};
    for (int i = 0; i < (int)sizeof(order); i++) {
        if (order[i] == perm) {
            return i;
        }
    }
    return (int)sizeof(order);
}

static void newest_first(purr_audit_use_t *u, int n)
{
    for (int i = 1; i < n; i++) {
        purr_audit_use_t x = u[i];
        int j = i - 1;
        while (j >= 0 && (int32_t)(u[j].last_ms - x.last_ms) < 0) {
            u[j + 1] = u[j];
            j--;
        }
        u[j + 1] = x;
    }
}

int purr_audit_uses(const purr_audit_ring_t *r, const char *app, purr_audit_use_t *out, int max)
{
    char key[PURR_AUDIT_APP_LEN];
    copy_app(key, app);
    int n = 0;
    for (int i = 0; i < r->count; i++) {
        const purr_audit_event_t *e = &r->buf[(r->head + i) % r->cap];
        int used = (e->kind == PURR_AUDIT_MIC && e->result == 1) || (e->kind == PURR_AUDIT_PERM && e->result == PURR_PERM_YES && e->perm != PURR_PERM_MIC);
        if (!used || e->app[0] == '\0' || (app != NULL && strncmp(e->app, key, PURR_AUDIT_APP_LEN) != 0)) {
            continue;
        }
        int times = e->count > 1 ? e->count : 1;
        uint32_t last = e->count > 1 ? e->last_ms : e->ms;
        int k = 0;
        while (k < n && !(out[k].perm == e->perm && strncmp(out[k].app, e->app, PURR_AUDIT_APP_LEN) == 0)) {
            k++;
        }
        if (k < n) {
            out[k].count += times;
            out[k].last_ms = last;
        } else if (n < max) {
            memcpy(out[n].app, e->app, PURR_AUDIT_APP_LEN);
            out[n].perm = e->perm;
            out[n].count = times;
            out[n].last_ms = last;
            n++;
        }
    }
    newest_first(out, n);
    return n;
}

int purr_audit_summary(const purr_audit_ring_t *r, purr_audit_use_t *out, int max)
{
    int n = 0;
    for (int i = 0; i < r->count; i++) {                        /* the apps, then each one's most telling line */
        const purr_audit_event_t *e = &r->buf[(r->head + i) % r->cap];
        if (e->app[0] == '\0') {
            continue;
        }
        int k = 0;
        while (k < n && strncmp(out[k].app, e->app, PURR_AUDIT_APP_LEN) != 0) {
            k++;
        }
        if (k < n || n >= max) {
            continue;
        }
        purr_audit_use_t of[PURR_PERM_COUNT];
        int m = purr_audit_uses(r, e->app, of, PURR_PERM_COUNT);
        if (m == 0) {
            continue;
        }
        int best = 0;
        for (int j = 1; j < m; j++) {
            if (telling(of[j].perm) < telling(of[best].perm)) {
                best = j;
            }
        }
        out[n++] = of[best];
    }
    newest_first(out, n);
    return n;
}

uint32_t purr_audit_last_mic_ms(const purr_audit_ring_t *r, const char *app, uint32_t now_ms, uint32_t window_ms, int *times)
{
    uint32_t last = 0;
    int n = 0;
    char key[PURR_AUDIT_APP_LEN];
    copy_app(key, app);
    for (int i = 0; i < r->count; i++) {
        const purr_audit_event_t *e = &r->buf[(r->head + i) % r->cap];
        if (e->kind == PURR_AUDIT_MIC && e->result == 1 && strncmp(e->app, key, PURR_AUDIT_APP_LEN) == 0 && (uint32_t)(now_ms - e->ms) <= window_ms) {
            n++;
            last = e->ms;
        }
    }
    if (times != NULL) {
        *times = n;
    }
    return last;
}
