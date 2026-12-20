/* purr_util.h - CRC-32, SHA-256 and version helpers. Plain C, no dependencies. */
#ifndef PURR_UTIL_H
#define PURR_UTIL_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* CRC-32 (IEEE 802.3, reflected, polynomial 0xEDB88320), same as zlib crc32. */
uint32_t purr_crc32(uint32_t crc, const void *data, size_t len);

/* SHA-256, streaming. */
typedef struct {
    uint32_t state[8];
    uint64_t bitlen;
    uint8_t  buf[64];
    uint32_t buflen;
} purr_sha256_t;

void purr_sha256_init(purr_sha256_t *ctx);
void purr_sha256_update(purr_sha256_t *ctx, const void *data, size_t len);
void purr_sha256_final(purr_sha256_t *ctx, uint8_t out[32]);
void purr_sha256(const void *data, size_t len, uint8_t out[32]);

/*
 * Versions are text such as "1.2.3" or "1.0.0-dp10". Only the leading
 * major.minor.patch counts for ordering. A missing part is 0.
 * Packed form: major<<24 | minor<<16 | patch (each 0..255).
 * Returns 0 on success, -1 if the text is not a version.
 */
int purr_version_parse(const char *text, size_t max_len, uint32_t *out);

/*
 * Small field readers in place of sscanf (which pulls about 17 KB of libc into the image for two call sites). Each skips leading white space, reads one field at *pp and
 * moves *pp past it. They return 0, or -1 when the field is missing or malformed (*pp is then left where the field started).
 *   purr_scan_int: a signed integer in base 10, or base 0 (0x.. hex, 0.. octal) with base 0, like "%d" and "%i"; the value must fit a long.
 *   purr_scan_uint: an unsigned decimal, no sign (like "%u", but a minus sign is refused, not wrapped).
 *   purr_scan_word: a run of non-blank characters into out (cap bytes); a word that does not fit is refused, not cut (a stricter "%31s").
 *   purr_scan_lit: the literal text, which must follow exactly (after white space).
 */
int purr_scan_int(const char **pp, int base, long *out);
int purr_scan_uint(const char **pp, unsigned long *out);
int purr_scan_word(const char **pp, char *out, size_t cap);
int purr_scan_lit(const char **pp, const char *lit);

#define PURR_VERSION(maj, min, pat) \
    (((uint32_t)(maj) << 24) | ((uint32_t)(min) << 16) | (uint32_t)(pat))

/*
 * documentation/FINDINGS.md F-11: a name (account or app) is safe to paste into a path
 * component -- letters, digits, '-', '_' only, non-empty, shorter than max_len. This alone
 * rules out "/", "..", and the separators a path join would misread; callers add their own
 * extra rules on top (an account name additionally can't be "root", Users/SPEC.md).
 */
int purr_name_is_safe(const char *name, size_t max_len);

#ifdef __cplusplus
}
#endif

#endif /* PURR_UTIL_H */
