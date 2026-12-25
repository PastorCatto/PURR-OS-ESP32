/*
 * The security database on the device (purr_secdb.h): the copy built into the kernel, a newer one downloaded as a signed image and kept at
 * /etc/security/secdb.cat, and the check for newer ones. The app manager and the app loader ask it before they install or open anything.
 */
#ifndef PURR_SECDB_PLAT_H
#define PURR_SECDB_PLAT_H

#include <stddef.h>

#include "purr_audit.h"
#include "purr_secdb.h"

/* Once the file system is mounted: reads the built-in copy and a newer downloaded one. */
void purr_secdb_plat_init(void);

/* The database in use. Never freed while the device runs, so a caller may keep the pointer. */
const purr_secdb_t *purr_secdb_plat_db(void);

/* The audit's rules, with the limits the database sets. */
void purr_secdb_plat_rules(purr_audit_rules_t *out);

/* The date of the database in use ("YYYY-MM-DD"); returns 1 when it was downloaded, 0 when it is the one built into PURR OS. */
int purr_secdb_plat_info(char *issued, size_t cap);

/* "Update it over Wi-Fi": off unless switched on (AUTO_DEFAULT in purr_secdb_plat.c). */
int purr_secdb_plat_auto(void);
void purr_secdb_plat_set_auto(int on);

/* Asks the official server, and with ask_dev the developer server too, for a newer database. Waits for the network: call it from a worker.
 * 1 = a newer one is now in use, 0 = up to date, -1 = could not ask. `msg` says which, for the person. */
int purr_secdb_plat_update(int ask_dev, char *msg, size_t cap);

/* The automatic check, when it is on: a few minutes after the network comes up, then once a day. */
void purr_secdb_plat_watch(void);

#endif /* PURR_SECDB_PLAT_H */
