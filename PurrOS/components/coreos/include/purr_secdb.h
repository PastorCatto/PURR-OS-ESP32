/*
 * The security database: which apps this device must not run, and what the audit counts as too much.
 *
 * It can only restrict and report. Nothing written in it lets an app do anything it could not do without it. One copy is built into the
 * kernel; a newer one can arrive over Wi-Fi as a signed image (PURR_MOD_SECDB), and the one with the higher serial is used.
 *
 *   purrsecdb 1                                     the first line, exactly
 *   serial 3                                        higher is newer
 *   issued 2026-12-24
 *   block cheattool * It sends your files away.     an app name, a version or * for every version, then why (shown to the person)
 *   blockhash <64 hex> It drains the battery.       SHA-256 of the image's payload: catches a renamed or re-signed copy
 *   limit flood 400                                 audit: catcalls in a minute before a burst is reported (50..2000)
 *   limit denied 5                                  audit: refusals before repeated ones are reported (2..20)
 *
 * Blank lines and lines starting with '#' are ignored, and so is a directive this build does not know (a later database may say more).
 * A bad line of a directive it does know rejects the whole database: a damaged file never half-applies.
 */
#ifndef PURR_SECDB_H
#define PURR_SECDB_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PURR_SECDB_MAX_BYTES 8192
#define PURR_SECDB_MAX_LINE  200
#define PURR_SECDB_DATE_LEN  11         /* "YYYY-MM-DD" and its terminator */

typedef struct {
    const char *text;                   /* the caller's, kept: every question scans it */
    size_t len;
    uint32_t serial;
    char issued[PURR_SECDB_DATE_LEN];
    int blocks;                         /* block and blockhash lines */
    int hashes;                         /* blockhash lines: a payload is hashed only when there are some */
    uint32_t flood, denied;             /* audit limits; 0 = the built-in value */
} purr_secdb_t;

/* 0 and *db filled, or -1 and a reason in `why`. `text` need not end in a NUL, and must outlive *db. */
int purr_secdb_parse(purr_secdb_t *db, const char *text, size_t len, char *why, size_t cap);

/* 1 when the database blocks this app, with the reason it gives. `version` and `payload_sha256` may be NULL. */
int purr_secdb_blocks(const purr_secdb_t *db, const char *app, const char *version, const uint8_t *payload_sha256, char *reason, size_t cap);

/* The same for a whole image: the name and version from its header, and the hash of the payload bytes that are really there. 0 for
 * anything that is not a well-formed image (the verifier refuses those anyway). */
int purr_secdb_blocks_image(const purr_secdb_t *db, const void *image, size_t len, char *reason, size_t cap);

/* Which copy to use: `update` only when it is newer than the built-in one and not older than the newest ever installed (`floor`). */
const purr_secdb_t *purr_secdb_choose(const purr_secdb_t *builtin, const purr_secdb_t *update, uint32_t floor);

#ifdef __cplusplus
}
#endif

#endif /* PURR_SECDB_H */
