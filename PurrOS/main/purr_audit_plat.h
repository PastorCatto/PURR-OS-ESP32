/* The Auditor's device side (D22): a ring of recent security events in PSRAM, and the report. */
#ifndef PURR_AUDIT_PLAT_H
#define PURR_AUDIT_PLAT_H

#include <stddef.h>
#include <stdint.h>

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

struct purr_cli;
int purr_audit_cmd(struct purr_cli *cli, int argc, char **argv);   /* audit [log [n] | clear] */

#endif
