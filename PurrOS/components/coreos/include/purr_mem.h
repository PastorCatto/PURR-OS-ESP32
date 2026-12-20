/* purr_mem: one allocator front for every large buffer, by memory class (plan1.md D23, D25).
 * FAST  = internal RAM (scarce, ~55-60 KB free on a T-Deck Plus after boot), BULK = PSRAM when the board has it, DMA = internal and DMA-capable.
 * A buffer asks for a class and a tag (who it is for); the front keeps used/peak per class and per tag, enforces a per-tag limit and a floor of fast RAM that is
 * never given away, and on a board without PSRAM (tier B) serves BULK from fast RAM only up to a stated size, so big buffers become streaming windows.
 * Pure code: the platform supplies the raw allocator (heap_caps on the device, malloc in the host test). Host-tested (test_mem.c).
 * Each block carries a 16-byte header (size, class, tag); use it for buffers of 256 bytes and up, not for small objects. */
#pragma once
#include <stddef.h>
#include <stdint.h>

typedef enum { PURR_MEM_FAST = 0, PURR_MEM_BULK = 1, PURR_MEM_DMA = 2, PURR_MEM_CLASSES = 3 } purr_mem_class_t;

#define PURR_MEM_TAGS 24
#define PURR_MEM_HDR 16

typedef struct {
    void *(*alloc)(purr_mem_class_t cls, size_t n);   /* raw, 16-byte aligned; NULL when the heap has no room. cls is what the block really is (FAST, BULK or DMA) */
    void (*free)(void *p);
    size_t (*avail)(purr_mem_class_t cls);            /* free bytes of that class right now (0 for BULK without PSRAM) */
    int has_bulk;                                     /* 1 when the board has PSRAM */
} purr_mem_ops_t;

typedef struct {
    size_t fast_floor;           /* a FAST or DMA request is refused when it would leave less than this free (the 16 KB app reserve, for example) */
    size_t bulk_fallback_max;    /* no PSRAM: a BULK request up to this size is served from FAST, a bigger one is refused (the caller must stream); 0 = never */
} purr_mem_policy_t;

typedef struct { const char *name; size_t limit; size_t used, peak; uint32_t fails; } purr_mem_tag_t;   /* limit 0 = none */
typedef struct { size_t used, peak; uint32_t allocs, frees, fails; } purr_mem_stat_t;

typedef struct {
    purr_mem_ops_t ops;
    purr_mem_policy_t pol;
    purr_mem_tag_t tag[PURR_MEM_TAGS];
    int ntags;
    purr_mem_stat_t cls[PURR_MEM_CLASSES];
} purr_mem_t;

typedef enum { PURR_MEM_OK = 0, PURR_MEM_E_ARG = -1, PURR_MEM_E_LIMIT = -2, PURR_MEM_E_FLOOR = -3, PURR_MEM_E_NOBULK = -4, PURR_MEM_E_HEAP = -5 } purr_mem_err_t;

void purr_mem_init(purr_mem_t *m, const purr_mem_ops_t *ops, const purr_mem_policy_t *pol);
/* The id of a tag, adding it when new (the name pointer must stay valid). -1 when the table is full. */
int purr_mem_tag(purr_mem_t *m, const char *name);
void purr_mem_set_limit(purr_mem_t *m, int tag, size_t limit);
/* Allocate n bytes (n > 0). NULL on refusal; *err (may be NULL) says why. A BULK request on a board without PSRAM is counted and served as FAST (see policy). */
void *purr_mem_alloc(purr_mem_t *m, purr_mem_class_t cls, size_t n, int tag, int *err);
void purr_mem_free(purr_mem_t *m, void *p);           /* NULL is fine; the header says what to give back */
/* How big a streaming window to use: `want` when the board has bulk memory, else the most fast RAM that can be spared (never below `min`, never above want). 0 when even `min` does not fit. */
size_t purr_mem_window(const purr_mem_t *m, size_t want, size_t min);
const char *purr_mem_err_str(int err);
/* A text report: one line per class (used, peak, allocs, frees, fails) and one per tag that has been used (used, peak, limit, fails). Returns the length written (NUL-terminated). */
size_t purr_mem_report(const purr_mem_t *m, char *buf, size_t cap);
