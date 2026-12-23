/*
 * map_draw.h - draws PURR map tiles (made by tools/maps/maps.py from OpenStreetMap data) as a tilted low-poly 3D view into an RGB565 buffer. No OS calls and
 * no C library, so the app and the PC test build share it.
 *
 * A tile ("PMT1", little-endian): 20 bytes of header {"PMT1", u8 zoom (12 or 15), u8 0, u16 4096, u32 x, u32 y, u16 features, u16 labels}, then the features
 * {u8 type, u8 attr, u16 n, n x (i16 x, i16 y)} and the labels {i16 x, i16 y, u8 kind, u8 len, len ASCII bytes}. Coordinates run 0..4096 across the Web
 * Mercator tile, y downwards. World positions are in zoom-15 tile units.
 */
#ifndef MAP_DRAW_H
#define MAP_DRAW_H

#include <stddef.h>
#include <stdint.h>

#define MD_WATER    1           /* polygon */
#define MD_GREEN    2           /* polygon */
#define MD_ROAD     3           /* line; attr = class 0 path, 1 street, 2 secondary, 3 primary, 4 motorway */
#define MD_RAIL     4           /* line */
#define MD_BUILDING 5           /* polygon; attr = height in metres */
#define MD_ISLAND   6           /* polygon: land inside water */

#define MD_MAX_PTS  512         /* a feature with more points is not drawn (the tool splits lines and simplifies polygons well below this) */
#define MD_MAX_LABELS 14

typedef struct {
    const uint8_t *data;
    uint32_t len;
    uint32_t x, y;
    uint8_t z;
} md_tile_t;

typedef struct {
    double cx, cy;              /* the view's centre, zoom-15 tile units */
    float heading;              /* radians, clockwise from north: the way the camera looks */
    float pitch;                /* radians below the horizon: pi/2 looks straight down */
    float dist;                 /* metres from the camera to the centre */
} md_view_t;

typedef struct {
    float depth;
    const uint8_t *feat;
    uint16_t tile;
} md_ref_t;

typedef struct {
    uint16_t *fb;
    int w, h;
    md_ref_t *refs;             /* room to sort the buildings in view */
    int max_refs;
} md_target_t;

/* 0 when the bytes are a well-formed tile; fills the header fields. */
int  md_tile_check(const uint8_t *d, uint32_t len, int *z, uint32_t *x, uint32_t *y);
/* Draws the tiles (zoom 15 and zoom 12 may be mixed; the z12 ones are drawn first, under the others). Returns the number of buildings drawn. */
int  md_render(const md_target_t *t, const md_view_t *v, const md_tile_t *tiles, int ntiles);

/* Draws this device's place (a ringed dot, with dots ahead towards course, radians clockwise from north; a course below -2 pi for none) over a
 * rendered view. 0 when it is not on the picture. */
int  md_marker(const md_target_t *t, const md_view_t *v, double x15, double y15, float course);
/* Screen text in the 8 x 8 font, with a light edge when halo is not 0; used for labels and the app's own messages. */
void md_text(const md_target_t *t, int x, int y, const char *s, uint16_t color, uint16_t halo);
void md_fill_rect(const md_target_t *t, int x, int y, int w, int h, uint16_t color);

float md_sin(float a);
float md_cos(float a);
float md_sqrt(float v);
/* Metres per zoom-15 tile unit at this north-south position. */
float md_metres_per_unit(double y15);
/* Latitude and longitude in degrees to zoom-15 tile units. */
void  md_world(double lat, double lon, double *x15, double *y15);

#endif /* MAP_DRAW_H */
