/* purr_userptr: the one place that decides whether a pointer and length an app handed to a catcall lies in memory that app may use (plan1.md D12).
 * The chip has no MMU, so without this check an app could pass a kernel address and have a catcall read or overwrite it.
 * An app's allowed set is a small list of ranges: its image, its task stack, and buffers a catcall granted it (a frame buffer, a shared page).
 * Pure code: the runtime fills the set when it loads the app, a catcall asks before it touches a buffer. Host-tested (test_userptr.c). */
#pragma once
#include <stddef.h>
#include <stdint.h>

#define PURR_UP_MAX 6                 /* image, stack, and a few grants */
#define PURR_UP_R 1                   /* range may be read */
#define PURR_UP_W 2                   /* range may be written */

typedef struct { uintptr_t lo, hi; uint8_t mode; } purr_up_range_t;     /* [lo, hi) */
typedef struct { purr_up_range_t r[PURR_UP_MAX]; uint8_t n; } purr_up_set_t;

void purr_up_init(purr_up_set_t *s);
/* Add [base, base+len). 0 on success; -1 when the set is full, len is 0, or base+len wraps. */
int purr_up_add(purr_up_set_t *s, const void *base, size_t len, uint8_t mode);
/* Remove a grant added with exactly this base. 0, or -1 when it is not there. */
int purr_up_remove(purr_up_set_t *s, const void *base);
/* 1 when [p, p+len) lies wholly inside ONE range that has every bit of `need` (PURR_UP_R / PURR_UP_W). len 0 still has to point into a range with the access (the check is the same for every length; NULL is never ok). NULL, wrap-around and ranges that span two adjacent ranges give 0 (a span is refused on purpose: two ranges may differ in mode). */
int purr_up_ok(const purr_up_set_t *s, const void *p, size_t len, uint8_t need);
/* 1 when a NUL-terminated string starting at p ends inside one readable range within max bytes (NUL included). Never reads outside the set. */
int purr_up_str_ok(const purr_up_set_t *s, const char *p, size_t max);
