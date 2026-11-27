/* purr_uidesc.c - see purr_uidesc.h. */
#include "purr_uidesc.h"

#include <string.h>

static uint16_t rd16(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static uint32_t rd32(const uint8_t *p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }

int purr_uid_open(purr_uid_t *d, const uint8_t *blob, uint32_t n)
{
    if (n < PURR_UID_HDR) {
        return PURR_UID_E_SHORT;
    }
    if (rd32(blob) != PURR_UID_MAGIC) {
        return PURR_UID_E_MAGIC;
    }
    if (rd16(blob + 4) != PURR_UID_VERSION) {
        return PURR_UID_E_VERSION;
    }
    uint16_t ns = rd16(blob + 6);
    uint32_t so = rd32(blob + 8), sz = rd32(blob + 12);
    if (ns > PURR_UID_MAX_SCREENS || (uint64_t)PURR_UID_HDR + (uint64_t)ns * PURR_UID_REC > n || so < PURR_UID_HDR + (uint32_t)ns * PURR_UID_REC || (uint64_t)so + sz > n) {
        return PURR_UID_E_BOUNDS;
    }
    d->b = blob;
    d->n = n;
    d->nscreens = ns;
    d->soff = so;
    d->ssize = sz;
    return PURR_UID_OK;
}

/* A string offset to a pointer, checked: inside the table and ending inside it. NULL for "none"; *bad set for a broken one. */
static const char *str_at(const purr_uid_t *d, uint16_t off, int *bad)
{
    if (off == PURR_UID_NONE) {
        return NULL;
    }
    if (off >= d->ssize) {
        *bad = PURR_UID_E_BOUNDS;
        return NULL;
    }
    const char *s = (const char *)d->b + d->soff + off;
    uint32_t room = d->ssize - off;
    if (memchr(s, '\0', room) == NULL) {
        *bad = PURR_UID_E_UNTERMINATED;
        return NULL;
    }
    return s;
}

int purr_uid_screen(const purr_uid_t *d, int i, purr_uid_screen_t *out)
{
    if (i < 0 || i >= d->nscreens) {
        return PURR_UID_E_BOUNDS;
    }
    const uint8_t *r = d->b + PURR_UID_HDR + (uint32_t)i * PURR_UID_REC;
    int bad = 0;
    memset(out, 0, sizeof(*out));
    out->id = str_at(d, rd16(r), &bad);
    out->kind = r[2];
    out->flags = r[3];
    const char **dst[13] = {&out->title, &out->source, &out->row_title, &out->row_sub, &out->row_badge, &out->row_icon, &out->row_value, &out->tap, &out->actions, &out->send, &out->hint, &out->back, &out->links};
    for (int k = 0; k < 13; k++) {
        *dst[k] = str_at(d, rd16(r + 4 + 2 * k), &bad);
    }
    if (bad == 0 && out->id == NULL) {
        bad = PURR_UID_E_BOUNDS;                          /* a screen without a name cannot be found */
    }
    return bad;
}

int purr_uid_find(const purr_uid_t *d, const char *id, purr_uid_screen_t *out)
{
    for (int i = 0; i < d->nscreens; i++) {
        purr_uid_screen_t s;
        if (purr_uid_screen(d, i, &s) == 0 && strcmp(s.id, id) == 0) {
            if (out != NULL) {
                *out = s;
            }
            return i;
        }
    }
    return -1;
}

size_t purr_uid_expand(const char *tpl, purr_uid_field_fn get, void *ctx, char *out, size_t cap)
{
    size_t k = 0;
    if (cap == 0) {
        return 0;
    }
    if (tpl == NULL) {
        out[0] = '\0';
        return 0;
    }
    for (const char *p = tpl; *p != '\0' && k + 1 < cap;) {
        if (p[0] == '{' && p[1] == '{') {
            out[k++] = '{';
            p += 2;
        } else if (p[0] == '}' && p[1] == '}') {
            out[k++] = '}';
            p += 2;
        } else if (p[0] == '{') {
            const char *e = strchr(p, '}');
            char name[24];
            if (e == NULL || (size_t)(e - p - 1) >= sizeof(name)) {
                out[k++] = *p++;                          /* not a mark: kept as text */
                continue;
            }
            memcpy(name, p + 1, (size_t)(e - p - 1));
            name[e - p - 1] = '\0';
            char val[96];
            val[0] = '\0';
            if (get != NULL && get(ctx, name, val, sizeof(val)) == 0) {
                for (const char *v = val; *v != '\0' && k + 1 < cap; v++) {
                    out[k++] = *v;
                }
            }
            p = e + 1;
        } else {
            out[k++] = *p++;
        }
    }
    out[k] = '\0';
    return k;
}

int purr_uid_tap(const char *tap, char *target, size_t tcap, char *args, size_t acap)
{
    int kind;
    const char *rest;
    if (target != NULL && tcap > 0) {
        target[0] = '\0';
    }
    if (args != NULL && acap > 0) {
        args[0] = '\0';
    }
    if (tap == NULL || tap[0] == '\0') {
        return PURR_UID_TAP_NONE;
    }
    if (strncmp(tap, "open:", 5) == 0) {
        kind = PURR_UID_TAP_OPEN;
        rest = tap + 5;
    } else if (strncmp(tap, "action:", 7) == 0) {
        kind = PURR_UID_TAP_ACTION;
        rest = tap + 7;
    } else {
        return -1;
    }
    const char *q = strchr(rest, '?');
    size_t tl = q != NULL ? (size_t)(q - rest) : strlen(rest);
    if (tl == 0 || tl >= tcap) {
        return -1;
    }
    memcpy(target, rest, tl);
    target[tl] = '\0';
    if (q != NULL && args != NULL && acap > 0) {
        size_t al = strlen(q + 1);
        if (al >= acap) {
            return -1;
        }
        memcpy(args, q + 1, al + 1);
    }
    return kind;
}
