/* purr_rd_extend.h - the second screen of a remote display (RemoteDisplay/SPEC.md "Modes"): a display of the viewer's size that exists only while it is connected, drawn by this
 * device, carrying a companion screen (clock, date, battery, Wi-Fi, notifications). The device's own screen goes on as before. */
#ifndef PURR_RD_EXTEND_H
#define PURR_RD_EXTEND_H

#include <stdint.h>

#include "purr_rdscene.h"

#ifdef __cplusplus
extern "C" {
#endif

/* What the second screen drew: the display session copies it, exactly as it does for the mirrored screen. */
typedef void (*purr_rd_push_fn)(int x, int y, int w, int h, const uint16_t *px);

/* Both run the work on the UI task and wait for it, so call them from another task. start: 0, or -1 (no memory). */
int purr_rd_extend_start(int width, int height, purr_rd_push_fn push);
void purr_rd_extend_stop(void);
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
