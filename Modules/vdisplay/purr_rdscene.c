/* purr_rdscene.c - see purr_rdscene.h. */
#include "purr_rdscene.h"

#include <string.h>

static void w16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static uint16_t r16(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }

/* How many of the n bytes are whole, valid UTF-8 characters with no zero among them. */
static int utf8_good(const char *s, int n)
{
    const uint8_t *p = (const uint8_t *)s;
    int i = 0;
    while (i < n) {
        uint8_t c = p[i];
        int len;
        uint32_t cp, low;
        if (c == 0) {
            break;
        } else if (c < 0x80) {
            i++;
            continue;
        } else if ((c & 0xE0) == 0xC0) {
            len = 2;
            cp = c & 0x1Fu;
            low = 0x80;
        } else if ((c & 0xF0) == 0xE0) {
            len = 3;
            cp = c & 0x0Fu;
            low = 0x800;
        } else if ((c & 0xF8) == 0xF0) {
            len = 4;
            cp = c & 0x07u;
            low = 0x10000;
        } else {
            break;
        }
        if (i + len > n) {
            break;
        }
        int k = 1;
        while (k < len && (p[i + k] & 0xC0) == 0x80) {
            cp = (cp << 6) | (p[i + k] & 0x3Fu);
            k++;
        }
        if (k != len || cp < low || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) {
            break;
        }
        i += len;
    }
    return i;
}

static int node_ok(const purr_scene_node_t *n)
{
    return n->id >= 1 && n->id <= PURR_SCENE_MAX_NODES && n->parent <= PURR_SCENE_MAX_NODES && n->parent != n->id && n->kind < PURR_SCENE_KINDS &&
           (n->flags & ~PURR_SCENE_FLAGS) == 0 && n->value <= 1000;
}

int purr_scene_node_put(const purr_scene_node_t *n, uint8_t *out, int cap)
{
    if (n == NULL || out == NULL || !node_ok(n) || (n->text_len != 0 && n->text == NULL)) {
        return -1;
    }
    int max = n->text_len < PURR_SCENE_MAX_TEXT ? n->text_len : PURR_SCENE_MAX_TEXT;
    int tl = max > 0 ? utf8_good(n->text, max) : 0;
    if (cap < PURR_SCENE_NODE_FIXED + tl) {
        return -1;
    }
    w16(out, n->id);
    w16(out + 2, n->parent);
    w16(out + 4, n->place);
    out[6] = n->kind;
    out[7] = n->flags;
    w16(out + 8, (uint16_t)n->x);
    w16(out + 10, (uint16_t)n->y);
    w16(out + 12, (uint16_t)n->w);
    w16(out + 14, (uint16_t)n->h);
    w16(out + 16, n->bg);
    out[18] = n->bg_opa;
    out[19] = n->radius;
    w16(out + 20, n->fg);
    w16(out + 22, n->border);
    out[24] = n->border_w;
    out[25] = n->font;
    w16(out + 26, (uint16_t)n->image);
    w16(out + 28, (uint16_t)(n->image >> 16));
    w16(out + 30, n->value);
    w16(out + 32, (uint16_t)tl);
    if (tl > 0) {
        memcpy(out + PURR_SCENE_NODE_FIXED, n->text, (size_t)tl);
    }
    return PURR_SCENE_NODE_FIXED + tl;
}

int purr_scene_node_get(const uint8_t *in, int len, purr_scene_node_t *n)
{
    if (in == NULL || n == NULL || len < PURR_SCENE_NODE_FIXED) {
        return -1;
    }
    int tl = r16(in + 32);
    if (tl > PURR_SCENE_MAX_TEXT || len != PURR_SCENE_NODE_FIXED + tl) {
        return -1;
    }
    n->id = r16(in);
    n->parent = r16(in + 2);
    n->place = r16(in + 4);
    n->kind = in[6];
    n->flags = in[7];
    n->x = (int16_t)r16(in + 8);
    n->y = (int16_t)r16(in + 10);
    n->w = (int16_t)r16(in + 12);
    n->h = (int16_t)r16(in + 14);
    n->bg = r16(in + 16);
    n->bg_opa = in[18];
    n->radius = in[19];
    n->fg = r16(in + 20);
    n->border = r16(in + 22);
    n->border_w = in[24];
    n->font = in[25];
    n->image = (uint32_t)r16(in + 26) | ((uint32_t)r16(in + 28) << 16);
    n->value = r16(in + 30);
    n->text_len = (uint16_t)tl;
    n->text = (const char *)in + PURR_SCENE_NODE_FIXED;
    return node_ok(n) && utf8_good(n->text, tl) == tl ? 0 : -1;
}

void purr_scene_reset(purr_scene_host_t *h)
{
    memset(h, 0, sizeof(*h));
}

void purr_scene_begin(purr_scene_host_t *h)
{
    memset(h->seen, 0, sizeof(h->seen));
}

static void mark(purr_scene_host_t *h, int i) { h->seen[i / 8] |= (uint8_t)(1u << (i % 8)); }
static int marked(const purr_scene_host_t *h, int i) { return (h->seen[i / 8] >> (i % 8)) & 1; }

uint16_t purr_scene_id(purr_scene_host_t *h, uintptr_t key)
{
    int free_at = -1;
    if (key == 0) {
        return 0;
    }
    for (int i = 0; i < PURR_SCENE_MAX_NODES; i++) {
        if (h->key[i] == key) {
            mark(h, i);
            return (uint16_t)(i + 1);
        }
        if (free_at < 0 && h->key[i] == 0) {
            free_at = i;                            /* an id is freed only at the end of a walk, so it is not reused before the client dropped it */
        }
    }
    if (free_at < 0) {
        return 0;
    }
    h->key[free_at] = key;
    h->sum[free_at] = 0;
    mark(h, free_at);
    return (uint16_t)(free_at + 1);
}

static uint32_t fnv(const uint8_t *p, int n)
{
    uint32_t h = 2166136261u;
    for (int i = 0; i < n; i++) {
        h = (h ^ p[i]) * 16777619u;
    }
    return h != 0 ? h : 1;
}

int purr_scene_update(purr_scene_host_t *h, const purr_scene_node_t *n, purr_scene_emit_fn emit, void *ctx)
{
    uint8_t rec[PURR_SCENE_NODE_MAX];
    int len = purr_scene_node_put(n, rec, sizeof(rec));
    if (len < 0) {
        return -1;
    }
    uint32_t sum = fnv(rec, len);
    if (h->sum[n->id - 1] == sum) {
        return 0;
    }
    if (emit(ctx, PURR_RD_T_NODE, rec, len) != 0) {
        return -1;
    }
    h->sum[n->id - 1] = sum;
    return 1;
}

int purr_scene_end(purr_scene_host_t *h, purr_scene_emit_fn emit, void *ctx)
{
    int dropped = 0;
    for (int i = 0; i < PURR_SCENE_MAX_NODES; i++) {
        if (h->key[i] == 0 || marked(h, i)) {
            continue;
        }
        if (h->sum[i] != 0) {                       /* the client was told of it */
            uint8_t id[2];
            w16(id, (uint16_t)(i + 1));
            if (emit(ctx, PURR_RD_T_DROP, id, 2) != 0) {
                return -1;
            }
            dropped++;
        }
        h->key[i] = 0;
        h->sum[i] = 0;
    }
    return dropped;
}
