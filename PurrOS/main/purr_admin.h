/*
 * purr_admin.h - a remote administrator signs in in place of the local user (plan9.md "Remote administrator sessions"): the device side.
 * The rules are in coreos purr_takeover.c. Here: the warning and "in use" screens, the change of session, and the administrator's desktop,
 * which is drawn on the remote's second screen. It all runs on the UI task; the calls for the display host may be made from its task.
 */
#ifndef PURR_ADMIN_H
#define PURR_ADMIN_H

#include <stdint.h>
#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum { PURR_ADMIN_IDLE = 0, PURR_ADMIN_WARNING, PURR_ADMIN_ACTIVE, PURR_ADMIN_ENDED } purr_admin_state_t;

int purr_admin_allowed(void);                   /* chosen at setup; off until then */
void purr_admin_set_allowed(int on);            /* setup turns it on; Settings can only turn it off */

/* The paired device `peer` asks with an administrator account's name and password. NULL: the warning has begun (or this device's own
 * session is resumed after its connection dropped). Otherwise why not. */
const char *purr_admin_ask(const uint8_t peer[8], const char *user, const char *password);
/* Call a few times a second while the remote is connected. heard: something arrived from it since the last call. *seconds: left of the warning. */
purr_admin_state_t purr_admin_poll(const uint8_t peer[8], int heard, uint32_t *seconds);
/* The remote ended it on purpose. A dropped connection is not an end: a silent session ends by itself. */
void purr_admin_remote_end(const uint8_t peer[8]);
/* The administrator's desktop, for purr_rd_extend_start_with(). */
void purr_admin_build_desktop(lv_obj_t *screen, lv_group_t *keys);

#ifdef __cplusplus
}
#endif

#endif
