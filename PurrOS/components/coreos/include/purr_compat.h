/* purr_compat: the compatibility layer for older apps (plan1.md D25). One place that
 *   (1) turns an app's table of any supported app ABI (1, 2 or 3) into the one shape the runtime works with, so the core can change what it keeps for old apps without
 *       every caller knowing about three layouts;
 *   (2) states the floor: the oldest app ABI this release still loads (a release that raises it says so in a plan, and removes the shim in the same step);
 *   (3) counts which old interfaces running apps still use (app ABI levels, and the catcall versions an app asked for), so a removal is decided from data, not a guess.
 * Pure code, host-tested with recorded old tables (test_compat.c). The runtime calls purr_compat_app() at load and purr_compat_note_catcall() in catcall_get. */
#pragma once
#include <stddef.h>
#include <stdint.h>
#include "purr_app_abi.h"

#define PURR_COMPAT_APP_ABI_FLOOR 1u       /* the oldest app ABI loaded by this release */
#define PURR_COMPAT_V1_MEMORY 16384u       /* what an ABI 1 app is assumed to need (it has no field for it) */

typedef struct {
    uint8_t abi;                           /* the app's own ABI: 1, 2 or 3 */
    purr_app_table2_t t2;                  /* always filled: a v1 app gets the defaults (command-line kind, PURR_COMPAT_V1_MEMORY) */
    const purr_app_table3_t *t3;           /* the v3 table when the app has one, else NULL */
} purr_compat_app_t;

/* 0 and *out filled, or -1 for a NULL table or an ABI outside [PURR_COMPAT_APP_ABI_FLOOR, 3]. Counts the ABI level on success. */
int purr_compat_app(const purr_app_table_t *t1, purr_compat_app_t *out);

#define PURR_COMPAT_NOTES 16
void purr_compat_note_catcall(const char *name, uint32_t min_version);    /* an app asked for this catcall at this version */
uint32_t purr_compat_abi_count(uint8_t abi);                              /* apps loaded at each ABI level since start (1..3) */
/* A text report: one line per ABI level used and per (catcall, version) asked, with counts. Returns the length written (always NUL-terminated). */
size_t purr_compat_report(char *buf, size_t cap);
void purr_compat_reset(void);
