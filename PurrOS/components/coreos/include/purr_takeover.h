/* purr_takeover.h - a remote administrator signs in in place of the local user (plan9.md "Remote administrator sessions"): the rules, with no screen, link or
 * account code. The device may only be taken when its owner allowed it at setup, by a paired device that shows an administrator account's password; the local
 * user is warned for 30 seconds and only an administrator of this device can stop it. */
#ifndef PURR_TAKEOVER_H
#define PURR_TAKEOVER_H

#include <stdint.h>

#define PURR_TAKE_WARNING_MS  30000u            /* the warning before the local user is signed out */
#define PURR_TAKE_SILENT_MS   120000u           /* a session whose remote says nothing this long ends */
#define PURR_TAKE_GONE_MS     15000u            /* a remote silent this long when the warning ends gets no session */
#define PURR_TAKE_TRIES       5                 /* wrong passwords, then */
#define PURR_TAKE_WAIT_MS     300000u           /* no more for this long */

typedef enum { PURR_TAKE_IDLE = 0, PURR_TAKE_WARNING, PURR_TAKE_ACTIVE } purr_take_state_t;

typedef enum {
    PURR_TAKE_NOTHING = 0,
    PURR_TAKE_NOW,                              /* the warning ran out: sign the local user out and the administrator in */
    PURR_TAKE_END,                              /* the session is over: sign the administrator out, back to the sign-in screen */
    PURR_TAKE_GONE,                             /* the warning ran out with nobody there: nobody is signed out */
} purr_take_event_t;

typedef struct {
    purr_take_state_t state;
    uint8_t peer[8];                            /* the paired device that asked */
    uint32_t since_ms;                          /* when the warning began */
    uint32_t heard_ms;                          /* the last word from the remote */
    int wrong;                                  /* wrong passwords in a row */
    uint32_t wrong_ms;                          /* when the last one was */
} purr_takeover_t;

void purr_takeover_init(purr_takeover_t *t);

/* Before the password is checked: NULL to go on, or why not (the setting is off, not paired, busy, too many wrong tries). */
const char *purr_takeover_may_ask(purr_takeover_t *t, const uint8_t peer[8], int allowed_at_setup, int paired, uint32_t now_ms);

/* The password's answer, after may_ask said yes. admin_ok: an administrator account of this device and its password. 1: the warning starts. */
int purr_takeover_answer(purr_takeover_t *t, const uint8_t peer[8], int admin_ok, uint32_t now_ms);

/* The local "Cancel" or "End it": local_admin_ok is an administrator of this device who just showed their password. 1: stopped (PURR_TAKE_END is due). */
int purr_takeover_stop_here(purr_takeover_t *t, int local_admin_ok, purr_take_event_t *ev);

/* The remote ends its own session (or gives up the request). PURR_TAKE_END when there was a session to end. */
purr_take_event_t purr_takeover_stop_there(purr_takeover_t *t, const uint8_t peer[8]);

/* Anything from the remote: a client waiting out the warning, or in a session, says something at least every few seconds. */
void purr_takeover_heard(purr_takeover_t *t, const uint8_t peer[8], uint32_t now_ms);

/* Call often. */
purr_take_event_t purr_takeover_tick(purr_takeover_t *t, uint32_t now_ms);

/* Seconds left of the warning, rounded up; 0 when there is none. */
uint32_t purr_takeover_seconds_left(const purr_takeover_t *t, uint32_t now_ms);

#endif
