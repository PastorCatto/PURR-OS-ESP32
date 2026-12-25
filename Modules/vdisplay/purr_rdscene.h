/*
 * purr_rdscene.h - the secondary GPU records (RemoteDisplay/SPEC.md section 7c): the host describes its second screen as a tree of nodes and the client draws it.
 * Plain C with no dependencies, tested on the host. These are message payloads; the framing and the sealed stream are the display protocol's (purr_rdisp.h).
 * All numbers are little-endian.
 */
#ifndef PURR_RDSCENE_H
#define PURR_RDSCENE_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PURR_RD_MODE_GPU 2                      /* the mode byte of HELLO and WELCOME, after mirror 0 and extend 1 */

#define PURR_RD_T_SCENE  0x60                   /* host: u16 width, height: start over */
#define PURR_RD_T_NODE   0x61                   /* host: one node record */
#define PURR_RD_T_DROP   0x62                   /* host: u16 id, that node and what is inside it */
#define PURR_RD_T_COMMIT 0x65                   /* host: u32 frame: draw now; acknowledged as PRESENT is */

#define PURR_SCENE_MAX_NODES  512
#define PURR_SCENE_MAX_TEXT   512
#define PURR_SCENE_NODE_FIXED 34
#define PURR_SCENE_NODE_MAX   (PURR_SCENE_NODE_FIXED + PURR_SCENE_MAX_TEXT)

enum { PURR_SCENE_BOX, PURR_SCENE_LABEL, PURR_SCENE_IMAGE, PURR_SCENE_BAR, PURR_SCENE_SWITCH, PURR_SCENE_CHECKBOX, PURR_SCENE_SLIDER, PURR_SCENE_BITMAP, PURR_SCENE_KINDS };

#define PURR_SCENE_HIDDEN    0x01
#define PURR_SCENE_CLICKABLE 0x02
#define PURR_SCENE_CHECKED   0x04
#define PURR_SCENE_SCROLLS   0x08
#define PURR_SCENE_FLAGS     0x0F

typedef struct {
    uint16_t id, parent, place;                 /* id 1 to 512; parent 0 is the screen; place is the drawing order among siblings */
    uint8_t kind, flags;
    int16_t x, y, w, h;                         /* on the screen, not inside the parent */
    uint16_t bg;                                /* RGB565 */
    uint8_t bg_opa, radius;
    uint16_t fg, border;                        /* text and border colour */
    uint8_t border_w, font;                     /* font: size in pixels, bit 7 bold */
    uint32_t image;                             /* content hash, 0 none */
    uint16_t value;                             /* bar and slider, 0 to 1000 */
    uint16_t text_len;
    const char *text;                           /* UTF-8, not ended by a zero */
} purr_scene_node_t;

/* The record of one node. A text that is too long or not UTF-8 is cut where it stops being valid. -1 when `out` is too small or the node is not one. */
int purr_scene_node_put(const purr_scene_node_t *n, uint8_t *out, int cap);
/* Strict: the whole of `len` must be one valid record. n->text points into `in`. 0 on success. */
int purr_scene_node_get(const uint8_t *in, int len, purr_scene_node_t *n);

/* ---- the host side: what the client has been told, so that only what changed is sent ---- */

typedef struct {
    uintptr_t key[PURR_SCENE_MAX_NODES];        /* the caller's name for the node (its object's address), 0 free; the id is the index + 1 */
    uint32_t sum[PURR_SCENE_MAX_NODES];         /* of the record the client has, 0 none */
    uint8_t seen[(PURR_SCENE_MAX_NODES + 7) / 8];
} purr_scene_host_t;

/* Takes a message for the client; -1 when there is no room for it now. */
typedef int (*purr_scene_emit_fn)(void *ctx, uint8_t type, const uint8_t *payload, int len);

void purr_scene_reset(purr_scene_host_t *h);    /* a new client: it has nothing */
void purr_scene_begin(purr_scene_host_t *h);    /* a walk of the screen starts */
uint16_t purr_scene_id(purr_scene_host_t *h, uintptr_t key);    /* this object's id, the same on every walk; 0 when there are too many */
/* One node of the walk: emits NODE if the client does not have it as it is. 1 emitted, 0 nothing to say, -1 refused (it goes on a later walk). */
int purr_scene_update(purr_scene_host_t *h, const purr_scene_node_t *n, purr_scene_emit_fn emit, void *ctx);
/* The walk is over: emits DROP for what was not met. Returns how many, or -1 when one was refused (it goes on a later walk). */
int purr_scene_end(purr_scene_host_t *h, purr_scene_emit_fn emit, void *ctx);

#ifdef __cplusplus
}
#endif

#endif /* PURR_RDSCENE_H */
