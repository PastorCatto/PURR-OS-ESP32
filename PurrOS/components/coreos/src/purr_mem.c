/* purr_mem: see purr_mem.h. */
#include "purr_mem.h"
#include <string.h>

typedef struct { uint32_t size; uint8_t cls, tag, served, pad; uint32_t magic, pad2; } hdr_t;   /* 16 bytes */
#define MAGIC 0x4d454d31u

_Static_assert(sizeof(hdr_t) == PURR_MEM_HDR, "header size");

void purr_mem_init(purr_mem_t *m, const purr_mem_ops_t *ops, const purr_mem_policy_t *pol)
{
    memset(m, 0, sizeof(*m));
    m->ops = *ops;
    if (pol) {
        m->pol = *pol;
    }
}

int purr_mem_tag(purr_mem_t *m, const char *name)
{
    if (!name) {
        return -1;
    }
    for (int i = 0; i < m->ntags; i++) {
        if (strcmp(m->tag[i].name, name) == 0) {
            return i;
        }
    }
    if (m->ntags >= PURR_MEM_TAGS) {
        return -1;
    }
    m->tag[m->ntags].name = name;
    return m->ntags++;
}

void purr_mem_set_limit(purr_mem_t *m, int tag, size_t limit)
{
    if (tag >= 0 && tag < m->ntags) {
        m->tag[tag].limit = limit;
    }
}

static void fail(purr_mem_t *m, purr_mem_class_t cls, int tag, int *err, int why)
{
    m->cls[cls].fails++;
    if (tag >= 0 && tag < m->ntags) {
        m->tag[tag].fails++;
    }
    if (err) {
        *err = why;
    }
}

void *purr_mem_alloc(purr_mem_t *m, purr_mem_class_t cls, size_t n, int tag, int *err)
{
    if (err) {
        *err = PURR_MEM_OK;
    }
    if (!m || n == 0 || (unsigned)cls >= PURR_MEM_CLASSES || n > 0x7fffffffu - PURR_MEM_HDR || tag >= m->ntags) {
        if (m && (unsigned)cls < PURR_MEM_CLASSES) {
            fail(m, cls, tag, err, PURR_MEM_E_ARG);
        } else if (err) {
            *err = PURR_MEM_E_ARG;
        }
        return NULL;
    }
    size_t total = n + PURR_MEM_HDR;
    purr_mem_class_t real = cls;            /* what the block really is */
    if (cls == PURR_MEM_BULK && !m->ops.has_bulk) {
        if (m->pol.bulk_fallback_max == 0 || n > m->pol.bulk_fallback_max) {
            fail(m, cls, tag, err, PURR_MEM_E_NOBULK);
            return NULL;
        }
        real = PURR_MEM_FAST;
    }
    if (tag >= 0 && m->tag[tag].limit && m->tag[tag].used + n > m->tag[tag].limit) {
        fail(m, cls, tag, err, PURR_MEM_E_LIMIT);
        return NULL;
    }
    if (real != PURR_MEM_BULK && m->pol.fast_floor) {
        size_t av = m->ops.avail(real);
        if (av < total + m->pol.fast_floor) {
            fail(m, cls, tag, err, PURR_MEM_E_FLOOR);
            return NULL;
        }
    }
    hdr_t *h = m->ops.alloc(real, total);
    if (!h) {
        fail(m, cls, tag, err, PURR_MEM_E_HEAP);
        return NULL;
    }
    h->size = (uint32_t)n;
    h->cls = (uint8_t)cls;
    h->served = (uint8_t)real;
    h->tag = (uint8_t)(tag < 0 ? 255 : tag);
    h->magic = MAGIC;
    purr_mem_stat_t *s = &m->cls[cls];
    s->used += n;
    s->allocs++;
    if (s->used > s->peak) {
        s->peak = s->used;
    }
    if (tag >= 0) {
        purr_mem_tag_t *t = &m->tag[tag];
        t->used += n;
        if (t->used > t->peak) {
            t->peak = t->used;
        }
    }
    return (uint8_t *)h + PURR_MEM_HDR;
}

void purr_mem_free(purr_mem_t *m, void *p)
{
    if (!m || !p) {
        return;
    }
    hdr_t *h = (hdr_t *)((uint8_t *)p - PURR_MEM_HDR);
    if (h->magic != MAGIC) {
        return;                              /* not ours: leave it alone rather than corrupt the heap */
    }
    purr_mem_stat_t *s = &m->cls[h->cls];
    s->used -= h->size;
    s->frees++;
    if (h->tag != 255 && h->tag < m->ntags) {
        m->tag[h->tag].used -= h->size;
    }
    h->magic = 0;
    m->ops.free(h);
}

size_t purr_mem_window(const purr_mem_t *m, size_t want, size_t min)
{
    if (m->ops.has_bulk) {
        return want;
    }
    size_t av = m->ops.avail(PURR_MEM_FAST);
    size_t spare = av > m->pol.fast_floor + PURR_MEM_HDR ? av - m->pol.fast_floor - PURR_MEM_HDR : 0;
    if (m->pol.bulk_fallback_max && spare > m->pol.bulk_fallback_max) {
        spare = m->pol.bulk_fallback_max;
    }
    size_t w = spare < want ? spare : want;
    return w >= min ? w : 0;
}

const char *purr_mem_err_str(int err)
{
    switch (err) {
    case PURR_MEM_OK: return "ok";
    case PURR_MEM_E_ARG: return "bad argument";
    case PURR_MEM_E_LIMIT: return "over the tag's limit";
    case PURR_MEM_E_FLOOR: return "would leave too little fast RAM";
    case PURR_MEM_E_NOBULK: return "no bulk memory and too big to serve from fast RAM";
    case PURR_MEM_E_HEAP: return "the heap has no room";
    }
    return "?";
}
