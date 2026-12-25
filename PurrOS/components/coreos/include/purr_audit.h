/*
 * purr_audit.h - the hook for the Auditor (plan1.md D22). Plain C, no ESP-IDF, no heap, host-tested.
 *
 * The core calls one of the purr_audit_* functions at the places where an app touches something that matters: a permission decision, the microphone
 * opening or closing, an app starting or stopping, a catcall. With no auditor loaded the pointer is NULL and each call costs one compare. An auditor (a
 * privileged signed module, later) installs a table with purr_audit_set(); the reference one in this file is a ring of events and a set of rules that read it.
 *
 * What it is, stated plainly (D22): a DETECTOR at the catcall boundary and a resource accountant, not a sandbox. Apps share one address space and the S3 has no
 * MMU, so a hostile signed app can write memory directly; signing and the install checks stay the first defence.
 *
 * Whether findings only notify or act is the caller's policy (D22 decisions: notify on a normal device, act only on a hardened one or when the person opted in);
 * this file reports, it never acts.
 */
#ifndef PURR_AUDIT_H
#define PURR_AUDIT_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PURR_AUDIT_APP_LEN 24           /* an app id is cut to this */

typedef enum {
    PURR_AUDIT_NONE = 0,
    PURR_AUDIT_CATCALL,             /* arg = (catcall id << 16) | operation */
    PURR_AUDIT_PERM,                /* a permission decision: perm, result (PURR_PERM_YES / NO / PROMPT) */
    PURR_AUDIT_GRANT,               /* the person granted a permission: perm */
    PURR_AUDIT_MIC,                 /* result 1 = opened, 0 = closed, -1 = refused */
    PURR_AUDIT_APP_START,
    PURR_AUDIT_APP_STOP             /* arg = a PURR_AUDIT_STOP_* reason */
} purr_audit_kind_t;

/* The catcalls an app's calls are counted under: the high half of a CATCALL event's arg. The low half is the operation. */
#define PURR_AUDIT_CAT_FILES 1          /* operation 1 = read, 2 = write */

#define PURR_AUDIT_STOP_NORMAL 0
#define PURR_AUDIT_STOP_CRASH  1
#define PURR_AUDIT_STOP_KILLED 2        /* ended by the system (memory, the Task Manager) */

/* The state of the device at the event: what a rule needs to tell "expected" from "odd". */
#define PURR_AUDIT_F_FOREGROUND 0x01    /* the app is the one in front */
#define PURR_AUDIT_F_SCREEN_OFF 0x02
#define PURR_AUDIT_F_HARDENED   0x04    /* a DEV_LOCKED device */

/* A permission decision or a catcall that repeats within this long is kept as one entry with a count, so that an app asking hundreds of times a second
 * cannot push the microphone and grant records out of the log. */
#define PURR_AUDIT_REPEAT_MS 10000

typedef struct {
    uint32_t ms;                        /* a monotonic time in milliseconds: when the entry began */
    uint8_t kind;
    uint8_t perm;                       /* a PURR_PERM_* number, for PERM, GRANT and MIC */
    int8_t result;
    uint8_t flags;
    int32_t arg;
    char app[PURR_AUDIT_APP_LEN];
    uint16_t count;                     /* how many identical events the entry stands for (0 is read as 1) */
    uint32_t last_ms;                   /* when the latest of them happened */
} purr_audit_event_t;

/* The installed auditor. */
typedef struct {
    void (*event)(void *ctx, const purr_audit_event_t *e);
    void *ctx;
} purr_audit_ops_t;

void purr_audit_set(const purr_audit_ops_t *ops);         /* NULL removes it. The table must outlive the registration. */
int purr_audit_active(void);

/* What the core calls. Each returns at once when nothing is installed; app may be NULL (the system). */
void purr_audit_perm(uint32_t ms, const char *app, int perm, int result, uint8_t flags);
void purr_audit_grant(uint32_t ms, const char *app, int perm, uint8_t flags);
void purr_audit_mic(uint32_t ms, const char *app, int perm, int result, uint8_t flags);
void purr_audit_catcall(uint32_t ms, const char *app, int catcall, int op, uint8_t flags);
void purr_audit_app(uint32_t ms, const char *app, int started, int stop_reason, uint8_t flags);

/* ---- the reference auditor: a ring of events and the rules over it ---- */

typedef struct {
    purr_audit_event_t *buf;            /* caller-owned: PSRAM, never internal RAM */
    int cap;
    int head, count;
    uint32_t dropped;                   /* events pushed out by newer ones */
    int sealed;                         /* an append-only log (a hardened device): it cannot be cleared */
} purr_audit_ring_t;

void purr_audit_ring_init(purr_audit_ring_t *r, purr_audit_event_t *buf, int cap, int sealed);
void purr_audit_ring_push(purr_audit_ring_t *r, const purr_audit_event_t *e);
int purr_audit_ring_get(const purr_audit_ring_t *r, int i, purr_audit_event_t *out);          /* 0 = the oldest kept event; 0 or -1 */
int purr_audit_ring_clear(purr_audit_ring_t *r);                                              /* -1 when sealed */
/* An event callback for purr_audit_ops_t (ctx is the ring): a repeated permission decision or catcall is added to its entry, anything else is pushed. */
void purr_audit_ring_event(void *ctx, const purr_audit_event_t *e);

typedef enum {
    PURR_AUDIT_R_MIC_BACKGROUND = 1,    /* the microphone opened while the app was not in front, or the screen was off */
    PURR_AUDIT_R_CATCALL_FLOOD,         /* more catcalls in the window than a human-driven app makes */
    PURR_AUDIT_R_DENIED_REPEATEDLY,     /* the same permission refused again and again */
    PURR_AUDIT_R_GRANT_THEN_USE,        /* a grant used within moments of being given */
    PURR_AUDIT_R_CRASH_LOOP             /* an app that keeps ending badly */
} purr_audit_rule_t;

typedef struct {
    uint32_t window_ms;                 /* how far back the counting rules look */
    int flood_calls;                    /* catcalls from one app in the window above which it is a flood */
    int denied_repeat;                  /* refusals of one permission by one app in the window */
    uint32_t grant_use_ms;              /* a use this soon after a grant is reported */
    int crash_repeat;                   /* bad stops of one app in the window */
} purr_audit_rules_t;

extern const purr_audit_rules_t purr_audit_default_rules;

typedef struct {
    uint8_t rule;                       /* a purr_audit_rule_t */
    uint8_t perm;
    uint8_t flags;                      /* PURR_AUDIT_F_* of the events counted, or-ed together */
    int count;                          /* how many times it happened in the window (1 for the single-event rules) */
    uint32_t last_ms;
    char app[PURR_AUDIT_APP_LEN];
} purr_audit_finding_t;

/* Reads the ring as it stands at `now_ms` and fills up to `max` findings, one per (rule, app, permission); returns how many were found. */
int purr_audit_scan(const purr_audit_ring_t *r, uint32_t now_ms, const purr_audit_rules_t *rules, purr_audit_finding_t *out, int max);

/* What one app was allowed to do, summed up over the whole ring, for the privacy screen. A microphone opening counts as one use of the microphone (its
 * permission check does not); every other use is a permission check that answered yes. */
typedef struct {
    char app[PURR_AUDIT_APP_LEN];
    uint8_t perm;                       /* a PURR_PERM_* number */
    int count;
    uint32_t last_ms;
} purr_audit_use_t;

/* Every (app, permission) used, or only those of `app` when it is not NULL. Returns how many (at most max), newest first. */
int purr_audit_uses(const purr_audit_ring_t *r, const char *app, purr_audit_use_t *out, int max);

/* One line per app: the most telling thing it used (the microphone before the location before the network...). Returns how many, newest first. */
int purr_audit_summary(const purr_audit_ring_t *r, purr_audit_use_t *out, int max);

/* The privacy question: when did this app last use the microphone (opened it), and how many times in the window? 0 = never in the ring. */
uint32_t purr_audit_last_mic_ms(const purr_audit_ring_t *r, const char *app, uint32_t now_ms, uint32_t window_ms, int *times);

#ifdef __cplusplus
}
#endif

#endif /* PURR_AUDIT_H */
