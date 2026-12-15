#include "purr_userptr.h"
#include <string.h>

void purr_up_init(purr_up_set_t *s) { memset(s, 0, sizeof *s); }

int purr_up_add(purr_up_set_t *s, const void *base, size_t len, uint8_t mode)
{
    uintptr_t lo = (uintptr_t)base;
    if (!s || !base || !len || !(mode & (PURR_UP_R | PURR_UP_W)) || lo + len < lo || s->n >= PURR_UP_MAX) return -1;
    s->r[s->n].lo = lo;
    s->r[s->n].hi = lo + len;
    s->r[s->n].mode = mode;
    s->n++;
    return 0;
}

int purr_up_remove(purr_up_set_t *s, const void *base)
{
    for (unsigned i = 0; s && i < s->n; i++)
        if (s->r[i].lo == (uintptr_t)base) {
            s->r[i] = s->r[s->n - 1];
            s->n--;
            return 0;
        }
    return -1;
}

int purr_up_ok(const purr_up_set_t *s, const void *p, size_t len, uint8_t need)
{
    uintptr_t lo = (uintptr_t)p;
    if (!s || !p || lo + len < lo) return 0;
    for (unsigned i = 0; i < s->n; i++)
        if (lo >= s->r[i].lo && lo + len <= s->r[i].hi && (s->r[i].mode & need) == need) return 1;
    return 0;
}

int purr_up_str_ok(const purr_up_set_t *s, const char *p, size_t max)
{
    uintptr_t lo = (uintptr_t)p;
    if (!s || !p || !max) return 0;
    for (unsigned i = 0; i < s->n; i++) {
        if (lo < s->r[i].lo || lo >= s->r[i].hi || !(s->r[i].mode & PURR_UP_R)) continue;
        size_t room = (size_t)(s->r[i].hi - lo);
        size_t lim = room < max ? room : max;
        return memchr(p, 0, lim) != NULL;
    }
    return 0;
}
