/* The Auditor's device side (D22): a ring of recent security events in PSRAM, and the report. */
#ifndef PURR_AUDIT_PLAT_H
#define PURR_AUDIT_PLAT_H

#include <stddef.h>
#include <stdint.h>

#include "purr_audit.h"

/* Start recording. Does nothing (and the hooks stay off) on a device with no PSRAM. Safe to call twice. */
void purr_audit_plat_start(void);

/* The flags for the app that is calling now: foreground, screen off, hardened. */
uint8_t purr_audit_plat_flags(const char *app);

/* A monotonic millisecond clock. */
uint32_t purr_audit_plat_ms(void);

/* The log (newest last) and the findings, as text. Returns the bytes written. */
size_t purr_audit_plat_log(char *out, size_t cap, int last_n);
size_t purr_audit_plat_report(char *out, size_t cap);
int purr_audit_plat_clear(void);      /* -1 on a hardened device: the log is append-only */

/* For the privacy screen (administrators). The findings since the log began, newest first; a flood of calls only while it is going on, and not the
 * "used right after it was allowed" rule, which is what allowing something normally looks like. */
int purr_audit_plat_findings(purr_audit_finding_t *out, int max);
int purr_audit_plat_summary(purr_audit_use_t *out, int max);                       /* one line per app */
int purr_audit_plat_uses(const char *app, purr_audit_use_t *out, int max);         /* everything one app was allowed */
uint32_t purr_audit_plat_since_ms(void);        /* when the log begins (the oldest event it still holds), 0 = since the device started */

struct purr_cli;
int purr_audit_cmd(struct purr_cli *cli, int argc, char **argv);   /* audit [log [n] | clear] */

#endif
