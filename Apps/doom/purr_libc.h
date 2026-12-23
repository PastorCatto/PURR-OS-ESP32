/* The small C library Doom gets on PURR (apps are freestanding): see purr_libc.c. GPL-2.0-or-later, like the engine. */
#ifndef PURR_DOOM_LIBC_H
#define PURR_DOOM_LIBC_H

#include <stddef.h>
#include <stdint.h>

#include "purr_catcalls.h"

/* The catcalls behind FILE and printf. Any may be NULL: the calls that need it then fail. */
void purr_libc_init(const purr_cc_files_t *files, const purr_cc_storage_t *store, const purr_cc_console_t *con);

/* The allocator works in this block and nowhere else. Call before the first malloc. */
void purr_heap_init(void *block, size_t size);

/* The end of what was written to stderr: the engine's reason when it gives up. */
const char *purr_libc_errtext(void);

/* Provided by the platform: exit(0) asks to close and returns, any other code never returns. */
void purr_doom_exit(int code);

#endif
