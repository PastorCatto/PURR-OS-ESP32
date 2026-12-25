/* purr_rd_extend.h - the second screen of a remote display (RemoteDisplay/SPEC.md "Modes"): a display of the viewer's size that exists only while it is connected, drawn by this
 * device, carrying a companion screen (clock, date, battery, Wi-Fi, notifications). The device's own screen goes on as before. */
#ifndef PURR_RD_EXTEND_H
#define PURR_RD_EXTEND_H

#include <stdint.h>
#include "lvgl.h"

#include "purr_rdscene.h"

#ifdef __cplusplus
extern "C" {
#endif

/* What the second screen drew: the display session copies it, exactly as it does for the mirrored screen. */
typedef void (*purr_rd_push_fn)(int x, int y, int w, int h, const uint16_t *px);

/* Both run the work on the UI task and wait for it, so call them from another task. start: 0, or -1 (no memory). */
int purr_rd_extend_start(int width, int height, purr_rd_push_fn push);
void purr_rd_extend_stop(void);
/* A second screen with its own content (the remote administrator's desktop): custom() draws it, with `keys` as its keyboard group; the
 * local lock does not apply to it. */
typedef void (*purr_rd_build_fn)(lv_obj_t *screen, lv_group_t *keys);
int purr_rd_extend_start_with(int width, int height, purr_rd_push_fn push, purr_rd_build_fn custom);
/* A key from the viewer (PURR_RD_KEY_* or a character). Safe from any task. */
void purr_rd_extend_key(uint16_t key);
/* UI task: the companion screen while one is connected (else NULL), and the keyboard group its keys go to (NULL: its own). */
lv_obj_t *purr_rd_extend_screen(void);
void purr_rd_extend_set_keys(lv_group_t *group);
/* Draws the whole second screen again (from another task). */
void purr_rd_extend_redraw(void);

/* The secondary GPU (RemoteDisplay/SPEC.md 7c): walks the second screen on the UI task and hands `emit` what changed since the last walk (NODE and DROP records). 0 on
 * success. */
int purr_rd_extend_describe(purr_scene_host_t *h, purr_scene_emit_fn emit, void *ctx);

/* The viewer's finger. Safe from any task. */
void purr_rd_extend_touch(int down, int x, int y);

#ifdef __cplusplus
}
#endif

#endif
