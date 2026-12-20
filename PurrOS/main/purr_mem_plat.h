/* purr_mem_plat: the device's one allocator front (purr_mem.h) on heap_caps. FAST = internal, BULK = PSRAM (or, on a board without it, fast RAM up to 4 KB), DMA = internal DMA-capable.
 * The fast floor is the 16 KB the app loader keeps for the system's own tasks. Thread-safe (one mutex around the accounting; the heap has its own locks). Use for buffers of 256 bytes and up. */
#pragma once
#include <stddef.h>
#include "purr_mem.h"

/* NULL on refusal (the reason goes to the log at debug level). `tag` is a string literal that names the owner ("store", "systasks"). */
void *purr_mem_sys_alloc(purr_mem_class_t cls, size_t n, const char *tag);
void purr_mem_sys_free(void *p);
void purr_mem_sys_limit(const char *tag, size_t limit);            /* a per-tag cap in bytes, 0 = none */
size_t purr_mem_sys_report(char *buf, size_t cap);
/* The streaming window to use for a buffer that wants `want` bytes and cannot do with less than `min` (purr_mem_window). */
size_t purr_mem_sys_window(size_t want, size_t min);
