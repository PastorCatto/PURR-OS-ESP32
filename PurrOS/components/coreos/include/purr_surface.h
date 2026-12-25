/* purr_surface.h - the full-screen draw surface of an app (plan6.md, "Full-screen apps and games"). The OS owns a frame buffer (RGB565, in PSRAM); the app draws into it with whatever engine it brings (Doom, an
 * emulator, a custom UI) and calls present() with the rectangle that changed. Where the picture goes is the OS's business, not the app's: the panel of this device (centred, or scaled down by two for a
 * source up to twice the panel), or a second display (VirtualGPU), placed the same way for its own size, so that moving a game there changes nothing in the game. This file is the plain-C part: the placement
 * and the copy, with the display behind a function, so it is tested on the computer (test_surface.c). */
#ifndef PURR_SURFACE_H
#define PURR_SURFACE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint16_t *px;                /* w * h pixels, row after row */
    int w, h;
} purr_surface_t;

typedef struct {
    int pw, ph;                  /* the display it goes to */
    int scale_down;              /* 1: one pixel to one pixel; 2: each 2 by 2 block averaged into one pixel */
    int off_x, off_y;            /* where the (scaled) surface starts on that display; negative = cropped at the top or left */
} purr_surface_view_t;

#define PURR_SURFACE_OK       0
#define PURR_SURFACE_BAD     -1  /* no surface, or a rectangle that is nothing */
#define PURR_SURFACE_SCRATCH -2  /* the scratch buffer holds less than one row of the rectangle */
#define PURR_SURFACE_SINK    -3  /* the display refused a block */

/* Chooses scale 1 when the surface fits the display, 2 when it fits at half size (Doom's 640 by 400 on a 320 by 240 panel), and 1 with a crop otherwise; centres it. */
void purr_surface_view(purr_surface_view_t *v, int sw, int sh, int pw, int ph);

/* A display writes a w by h block of RGB565 at x, y of the display (0 on success). */
typedef int (*purr_surface_blit_fn)(void *ctx, int x, int y, int w, int h, const uint16_t *px);

/* Copies the surface rectangle x, y, w, h (surface pixels, clipped to the surface) to the display through blit(), in blocks of as many rows as the scratch buffer holds. Returns the number of blocks
 * written (0 when the rectangle falls outside the display), or a PURR_SURFACE_* error. */
int purr_surface_present(const purr_surface_t *s, const purr_surface_view_t *v, int x, int y, int w, int h, uint16_t *scratch, size_t scratch_px, purr_surface_blit_fn blit, void *ctx);

/* Paints a dw by dh display black, in blocks of as many rows as the scratch buffer holds. The same results as purr_surface_present(). */
int purr_surface_blank(int dw, int dh, uint16_t *scratch, size_t scratch_px, purr_surface_blit_fn blit, void *ctx);

#ifdef __cplusplus
}
#endif

#endif
