/* services/drvguard.h - the driver crash/quarantine bookkeeping that used to sit in commands.c (plan1.md, D25 order f). */
#ifndef PURR_SVC_DRVGUARD_H
#define PURR_SVC_DRVGUARD_H

#include <stdint.h>

#include "purr_cli.h"

#define DRIVER_TRY_FILE    "/boot/drivers.trying"
#define DRIVER_CRASHED_DIR "/boot/drivers.crashed"
#define DRIVER_BAD_FILE   "/boot/drivers.bad"
#define DRIVER_RETRY_FILE "/boot/drivers.retrying"
#define DRIVER_SETTLE_FILE "/boot/drivers.settling"

extern int s_drv_mode;   /* 0 = load every driver, 1 = the input drivers only, 2 = the rest (see the comment at its definition) */

void note_driver_file(const char *drv_name, const char *path);
int builtin_driver_file(const char *file);
int driver_is_bad(const char *file);
void driver_mark_bad(const char *file);
void blame_retried_driver(purr_cli_t *cli, const char *dir);
void quarantine_crashed_driver(purr_cli_t *cli, const char *dir);
void quarantine_all_drivers(purr_cli_t *cli, const char *dir);
int core_driver_file(const char *file);
void purr_driver_guard(const char *name, int begin);

#endif
