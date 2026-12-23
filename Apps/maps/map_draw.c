/* map_draw.c - see map_draw.h. Painter's order: land, green, water, islands, road edges, roads, rail, buildings from far to near, labels. */
#include "map_draw.h"

#include "purr_tui_font.h"

#define PI_F 3.14159265f
#define RGB(r, g, b) ((uint16_t)((((r) & 0xF8) << 8) | (((g) & 0xFC) << 3) | ((b) >> 3)))

#define C_LAND      RGB(233, 229, 219)
#define C_ME        RGB(26, 115, 232)
#define C_ME_RING   RGB(255, 255, 255)
#define C_GREEN     RGB(194, 221, 167)
#define C_WATER     RGB(148, 195, 232)
#define C_EDGE      RGB(176, 170, 160)
#define C_RAIL      RGB(140, 140, 152)
#define C_ROOF      RGB(218, 210, 196)
#define C_ROOF_LINE RGB(160, 150, 136)
#define C_TEXT      RGB(44, 44, 56)
#define C_WHITE     RGB(255, 255, 255)

static const float ROAD_M[5] = {2.5f, 8.0f, 12.0f, 16.0f, 22.0f};      /* width in metres by class */
static const uint16_t ROAD_C[5] = {RGB(206, 198, 184), RGB(255, 255, 255), RGB(255, 230, 150), RGB(255, 196, 112), RGB(238, 146, 110)};

/* ---------------------------------------------------------------- maths (no libm) */

float md_sin(float a)
{
    float turns = a / (2 * PI_F) + 0.5f;
    int n = (int)turns;
    if ((float)n > turns) {
        n--;
    }
    a -= (float)n * 2 * PI_F;
    if (a > PI_F / 2) {
        a = PI_F - a;
    } else if (a < -PI_F / 2) {
        a = -PI_F - a;
    }
    float x = a * a;
    return a * (1 - x / 6 * (1 - x / 20 * (1 - x / 42 * (1 - x / 72))));
}

float md_cos(float a) { return md_sin(a + PI_F / 2); }

float md_sqrt(float v)
{
    if (!(v > 0)) {
        return 0;
    }
    union { float f; uint32_t u; } c = {v};
    c.u = 0x1fbd1df5u + (c.u >> 1);
    for (int i = 0; i < 3; i++) {
        c.f = 0.5f * (c.f + v / c.f);
    }
    return c.f;
}

static float m_exp(float x)
{
    int k = (int)(x / 0.69314718f + (x < 0 ? -0.5f : 0.5f));
    float r = x - (float)k * 0.69314718f;
    float p = 1 + r * (1 + r / 2 * (1 + r / 3 * (1 + r / 4 * (1 + r / 5))));
    union { float f; uint32_t u; } c;
    c.u = (uint32_t)(k + 127) << 23;
    return p * c.f;
}

static float m_ln(float v)
{
    union { float f; uint32_t u; } c = {v};
    int k = (int)((c.u >> 23) & 0xff) - 127;
    c.u = (c.u & 0x7fffffu) | 0x3f800000u;
    float t = (c.f - 1) / (c.f + 1), t2 = t * t;
    return (float)k * 0.69314718f + 2 * t * (1 + t2 * (1.0f / 3 + t2 * (1.0f / 5 + t2 * (1.0f / 7 + t2 / 9))));
}

float md_metres_per_unit(double y15)
{
    float m = PI_F * (1 - 2 * (float)(y15 / 32768.0));
    float e = m_exp(m);
    return 40075016.686f / 32768.0f * (2 / (e + 1 / e));       /* cos(latitude) = 1 / cosh(m) */
}

void md_world(double lat, double lon, double *x15, double *y15)
{
    float phi = (float)lat * PI_F / 180;
    if (phi > 1.48f) {
        phi = 1.48f;
    } else if (phi < -1.48f) {
        phi = -1.48f;
    }
    *x15 = (lon + 180.0) / 360.0 * 32768.0;
    *y15 = (1.0 - (double)(m_ln((1 + md_sin(phi)) / md_cos(phi)) / PI_F)) / 2.0 * 32768.0;
}

/* ---------------------------------------------------------------- tile bytes */

static uint16_t rd16(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static int16_t rds16(const uint8_t *p) { return (int16_t)rd16(p); }
static uint32_t rd32(const uint8_t *p) { return (uint32_t)rd16(p) | ((uint32_t)rd16(p + 2) << 16); }

int md_tile_check(const uint8_t *d, uint32_t len, int *z, uint32_t *x, uint32_t *y)
{
    if (len < 20 || d[0] != 'P' || d[1] != 'M' || d[2] != 'T' || d[3] != '1' || rd16(d + 6) != 4096 || (d[4] != 12 && d[4] != 15)) {
        return -1;
    }
    uint32_t off = 20;
    for (unsigned i = 0, n = rd16(d + 16); i < n; i++) {
        if (off + 4 > len || off + 4 + 4u * rd16(d + off + 2) > len) {
            return -1;
        }
        off += 4 + 4u * rd16(d + off + 2);
    }
    for (unsigned i = 0, n = rd16(d + 18); i < n; i++) {
        if (off + 6 > len || off + 6 + d[off + 5] > len) {
            return -1;
        }
        off += 6u + d[off + 5];
    }
    if (z != NULL) {
        *z = d[4];
        *x = rd32(d + 8);
        *y = rd32(d + 12);
    }
    return 0;
}

/* ---------------------------------------------------------------- screen */

void md_fill_rect(const md_target_t *t, int x, int y, int w, int h, uint16_t color)
{
    int x1 = x + w > t->w ? t->w : x + w, y1 = y + h > t->h ? t->h : y + h;
    for (int j = y < 0 ? 0 : y; j < y1; j++) {
        uint16_t *p = t->fb + j * t->w;
        for (int i = x < 0 ? 0 : x; i < x1; i++) {
            p[i] = color;
        }
    }
}

static void glyphs(const md_target_t *t, int x, int y, const char *s, uint16_t color)
{
    const purr_tui_font_t *f = &purr_tui_font_8x8;
    for (; *s != '\0'; s++, x += 8) {
        const uint8_t *g = f->glyphs + (size_t)(uint8_t)*s * (size_t)f->h;
        for (int row = 0; row < 8; row++) {
            int yy = y + row;
            if (yy < 0 || yy >= t->h) {
                continue;
            }
            for (int col = 0; col < 8; col++) {
                int xx = x + col;
                if ((g[row] & (0x80u >> col)) && xx >= 0 && xx < t->w) {
                    t->fb[yy * t->w + xx] = color;
                }
            }
        }
    }
}

void md_text(const md_target_t *t, int x, int y, const char *s, uint16_t color, uint16_t halo)
{
    if (halo != 0) {
        glyphs(t, x - 1, y, s, halo);
        glyphs(t, x + 1, y, s, halo);
        glyphs(t, x, y - 1, s, halo);
        glyphs(t, x, y + 1, s, halo);
    }
    glyphs(t, x, y, s, color);
}

/* Even-odd scanline fill of a screen polygon. */
static void fill_poly(const md_target_t *t, const float *px, const float *py, int n, uint16_t color)
{
    static float xs[MD_MAX_PTS + 8];
    if (n < 3) {
        return;
    }
    float lo = py[0], hi = py[0], left = px[0], right = px[0];
    for (int i = 1; i < n; i++) {
        lo = py[i] < lo ? py[i] : lo;
        hi = py[i] > hi ? py[i] : hi;
        left = px[i] < left ? px[i] : left;
        right = px[i] > right ? px[i] : right;
    }
    if (hi < 0 || lo >= (float)t->h || right < 0 || left >= (float)t->w) {
        return;
    }
    int y0 = lo < 0 ? 0 : (int)lo, y1 = hi >= (float)t->h - 1 ? t->h - 1 : (int)hi;
    for (int y = y0; y <= y1; y++) {
        float yc = (float)y + 0.5f;
        int k = 0;
        for (int i = 0, j = n - 1; i < n; j = i++) {
            if ((py[j] <= yc && py[i] > yc) || (py[i] <= yc && py[j] > yc)) {
                float x = px[j] + (yc - py[j]) / (py[i] - py[j]) * (px[i] - px[j]);
                int m = k++;
                while (m > 0 && xs[m - 1] > x) {
                    xs[m] = xs[m - 1];
                    m--;
                }
                xs[m] = x;
            }
        }
        uint16_t *row = t->fb + y * t->w;
        for (int i = 0; i + 1 < k; i += 2) {
            float a = xs[i], b = xs[i + 1];
            if (b < 0.5f || a >= (float)t->w - 0.5f) {
                continue;
            }
            int xa = a < 0.5f ? 0 : (int)(a + 0.5f);
            int xb = b >= (float)t->w - 0.5f ? t->w : (int)(b + 0.5f);
            for (int x = xa; x < xb; x++) {
                row[x] = color;
            }
        }
    }
}

/* A one-pixel line, clipped to the screen first (Liang-Barsky), so far-away ends cost nothing. */
static void line(const md_target_t *t, float x0, float y0, float x1, float y1, uint16_t color)
{
    float dx = x1 - x0, dy = y1 - y0, lo = 0, hi = 1;
    float p[4] = {-dx, dx, -dy, dy}, q[4] = {x0, (float)(t->w - 1) - x0, y0, (float)(t->h - 1) - y0};
    for (int i = 0; i < 4; i++) {
        if (p[i] == 0) {
            if (q[i] < 0) {
                return;
            }
            continue;
        }
        float r = q[i] / p[i];
        if (p[i] < 0) {
            lo = r > lo ? r : lo;
        } else {
            hi = r < hi ? r : hi;
        }
    }
    if (lo > hi) {
        return;
    }
    int ax = (int)(x0 + lo * dx + 0.5f), ay = (int)(y0 + lo * dy + 0.5f), bx = (int)(x0 + hi * dx + 0.5f), by = (int)(y0 + hi * dy + 0.5f);
    int sx = ax < bx ? 1 : -1, sy = ay < by ? 1 : -1, ex = sx * (bx - ax), ey = -sy * (by - ay), err = ex + ey;
    for (;;) {
        if (ax >= 0 && ax < t->w && ay >= 0 && ay < t->h) {
            t->fb[ay * t->w + ax] = color;
        }
        if (ax == bx && ay == by) {
            break;
        }
        int e2 = 2 * err;
        if (e2 >= ey) {
            err += ey;
            ax += sx;
        }
        if (e2 <= ex) {
            err += ex;
            ay += sy;
        }
    }
}

/* ---------------------------------------------------------------- camera */

typedef struct {
    const md_target_t *t;
    float f, cx, cy;                    /* focal length in pixels and the screen centre */
    float D, cp, sp, ch, sh, near;
    float xmax, ymin, ymax;             /* the ground rectangle worth drawing, rotated metres */
} cam_t;

typedef struct { float x, d, u; } cv_t; /* camera space: right, depth, up */

static cv_t to_cam(const cam_t *c, float xr, float yr, float z)
{
    cv_t v = {xr, yr * c->cp - z * c->sp + c->D, yr * c->sp + z * c->cp};
    return v;
}

static void project(const cam_t *c, const cv_t *v, float *sx, float *sy)
{
    float k = c->f / v->d;
    *sx = c->cx + v->x * k;
    *sy = c->cy - v->u * k;
}

/* Clips a camera-space polygon against the near plane, projects it and fills it. */
static void draw_cam_poly(const cam_t *c, const cv_t *v, int n, uint16_t color)
{
    static float px[MD_MAX_PTS + 8], py[MD_MAX_PTS + 8];
    int k = 0;
    for (int i = 0, j = n - 1; i < n && k < MD_MAX_PTS + 6; j = i++) {
        int in_i = v[i].d >= c->near, in_j = v[j].d >= c->near;
        if (in_i != in_j) {
            float s = (c->near - v[j].d) / (v[i].d - v[j].d);
            cv_t m = {v[j].x + s * (v[i].x - v[j].x), c->near, v[j].u + s * (v[i].u - v[j].u)};
            project(c, &m, &px[k], &py[k]);
            k++;
        }
        if (in_i) {
            project(c, &v[i], &px[k], &py[k]);
            k++;
        }
    }
    fill_poly(c->t, px, py, k, color);
}

/* ---------------------------------------------------------------- features */

typedef struct { float ox, oy, s; } place_t;       /* a tile's place in metres from the view's centre */

static place_t tile_place(const md_view_t *v, const md_tile_t *t, float mpu)
{
    double span = t->z == 15 ? 1.0 : 8.0;
    place_t p = {(float)((double)t->x * span - v->cx) * mpu, (float)(v->cy - (double)t->y * span) * mpu, (float)span * mpu / 4096.0f};
    return p;
}

/* The feature's points in rotated metres. Returns 0 when it is wholly outside what is drawn. */
static int ground(const cam_t *c, const place_t *p, const uint8_t *f, int n, float *x, float *y)
{
    float xl = 1e9f, xh = -1e9f, yl = 1e9f, yh = -1e9f;
    for (int i = 0; i < n; i++) {
        float wx = p->ox + (float)rds16(f + 4 + 4 * i) * p->s, wy = p->oy - (float)rds16(f + 6 + 4 * i) * p->s;
        x[i] = wx * c->ch - wy * c->sh;
        y[i] = wx * c->sh + wy * c->ch;
        xl = x[i] < xl ? x[i] : xl;
        xh = x[i] > xh ? x[i] : xh;
        yl = y[i] < yl ? y[i] : yl;
        yh = y[i] > yh ? y[i] : yh;
    }
    return !(xh < -c->xmax || xl > c->xmax || yh < c->ymin || yl > c->ymax);
}

static float s_x[MD_MAX_PTS], s_y[MD_MAX_PTS];
static cv_t s_v[MD_MAX_PTS];

static void ground_polygon(const cam_t *c, const place_t *p, const uint8_t *f, int n, uint16_t color)
{
    if (!ground(c, p, f, n, s_x, s_y)) {
        return;
    }
    for (int i = 0; i < n; i++) {
        s_v[i] = to_cam(c, s_x[i], s_y[i], 0);
    }
    draw_cam_poly(c, s_v, n, color);
}

/* A road as a strip of quads on the ground; thinner than a pixel it is a line. */
static void ground_line(const cam_t *c, const place_t *p, const uint8_t *f, int n, float width, uint16_t color)
{
    if (!ground(c, p, f, n, s_x, s_y)) {
        return;
    }
    float hw = width / 2;
    for (int i = 0; i + 1 < n; i++) {
        float dx = s_x[i + 1] - s_x[i], dy = s_y[i + 1] - s_y[i];
        float len = md_sqrt(dx * dx + dy * dy);
        if (len <= 0) {
            continue;
        }
        float ux = dx / len, uy = dy / len;
        cv_t a = to_cam(c, s_x[i], s_y[i], 0), b = to_cam(c, s_x[i + 1], s_y[i + 1], 0);
        if (a.d < c->near && b.d < c->near) {
            continue;
        }
        float md = (a.d + b.d) / 2;
        if (md > c->near && c->f * width / md < 1.3f) {
            if (a.d < c->near || b.d < c->near) {
                continue;
            }
            float ax, ay, bx, by;
            project(c, &a, &ax, &ay);
            project(c, &b, &bx, &by);
            line(c->t, ax, ay, bx, by, color);
            continue;
        }
        float ex = ux * hw * 0.7f, ey = uy * hw * 0.7f, nx = -uy * hw, ny = ux * hw;      /* a little past each end closes the joints */
        cv_t q[4] = {
            to_cam(c, s_x[i] - ex + nx, s_y[i] - ey + ny, 0), to_cam(c, s_x[i + 1] + ex + nx, s_y[i + 1] + ey + ny, 0),
            to_cam(c, s_x[i + 1] + ex - nx, s_y[i + 1] + ey - ny, 0), to_cam(c, s_x[i] - ex - nx, s_y[i] - ey - ny, 0),
        };
        draw_cam_poly(c, q, 4, color);
    }
}

typedef void (*feature_fn)(const cam_t *c, const place_t *p, const uint8_t *f, int type, int attr, int n, int pass);

static void each(const cam_t *c, const md_view_t *v, const md_tile_t *tiles, int ntiles, float mpu, feature_fn fn, int pass)
{
    for (int z = 12; z <= 15; z += 3) {
        for (int k = 0; k < ntiles; k++) {
            const md_tile_t *t = &tiles[k];
            if (t->z != z) {
                continue;
            }
            place_t p = tile_place(v, t, mpu);
            const uint8_t *f = t->data + 20;
            for (unsigned i = 0, nf = rd16(t->data + 16); i < nf; i++) {
                int n = rd16(f + 2);
                if (n >= 2 && n <= MD_MAX_PTS) {
                    fn(c, &p, f, f[0], f[1], n, pass);
                }
                f += 4 + 4 * n;
            }
        }
    }
}

static void draw_flat(const cam_t *c, const place_t *p, const uint8_t *f, int type, int attr, int n, int pass)
{
    static const int POLY[3] = {MD_GREEN, MD_WATER, MD_ISLAND};
    static const uint16_t COLOR[3] = {C_GREEN, C_WATER, C_LAND};
    int cls = attr > 4 ? 4 : attr;
    if (pass < 3) {
        if (type == POLY[pass] && n >= 3) {
            ground_polygon(c, p, f, n, COLOR[pass]);
        }
    } else if (pass == 3) {                                       /* road edges, all of them under all the road fills */
        if (type == MD_ROAD && cls >= 1) {
            ground_line(c, p, f, n, ROAD_M[cls] + c->D * 0.006f, C_EDGE);
        }
    } else if (pass < 9) {
        if (type == MD_ROAD && cls == pass - 4) {
            ground_line(c, p, f, n, ROAD_M[cls], ROAD_C[cls]);
        }
    } else if (type == MD_RAIL) {
        ground_line(c, p, f, n, 3.0f, C_RAIL);
    }
}

/* ---------------------------------------------------------------- buildings */

static uint16_t shade(float k)
{
    int r = (int)(196 * k), g = (int)(187 * k), b = (int)(174 * k);
    return RGB(r > 255 ? 255 : r, g > 255 ? 255 : g, b > 255 ? 255 : b);
}

static void draw_building(const cam_t *c, const place_t *p, const uint8_t *f)
{
    static float x[128], y[128], mid[128];
    static int face[128];
    static cv_t top[128];
    int n = rd16(f + 2);
    if (n > 3 && rd16(f + 4) == rd16(f + 4 + 4 * (n - 1)) && rd16(f + 6) == rd16(f + 6 + 4 * (n - 1))) {
        n--;                                                      /* a closed ring repeats its first point */
    }
    if (n < 3 || n > 128 || !ground(c, p, f, n, x, y)) {
        return;
    }
    float h = (float)f[1], cap = c->D * 0.22f;
    if (h > cap) {
        h = cap + (h - cap) * 0.12f;          /* towers are pressed down when seen close, so the streets stay in view */
    }
    float area = 0, ylo = y[0], xlo = x[0], xhi = x[0];
    for (int i = 0, j = n - 1; i < n; j = i++) {
        area += x[j] * y[i] - x[i] * y[j];
        ylo = y[i] < ylo ? y[i] : ylo;
        xlo = x[i] < xlo ? x[i] : xlo;
        xhi = x[i] > xhi ? x[i] : xhi;
    }
    float turn = area > 0 ? 1.0f : -1.0f;                         /* anticlockwise: the outward side of an edge is (dy, -dx) */
    float camy = -c->D * c->cp;
    float depth = ylo * c->cp + c->D;
    int tiny = depth > c->near && c->f * (xhi - xlo) / depth < 3.0f;
    int nf = 0;
    if (!tiny && c->sp < 0.995f) {                                /* straight down there are no walls to see */
        for (int i = 0; i < n; i++) {
            int j = i + 1 == n ? 0 : i + 1;
            float nx = turn * (y[j] - y[i]), ny = -turn * (x[j] - x[i]);
            if (nx * -x[i] + ny * (camy - y[i]) <= 0) {
                continue;
            }
            float m = y[i] + y[j];
            int k = nf++;
            while (k > 0 && mid[k - 1] < m) {                     /* farthest first */
                mid[k] = mid[k - 1];
                face[k] = face[k - 1];
                k--;
            }
            mid[k] = m;
            face[k] = i;
        }
    }
    for (int k = 0; k < nf; k++) {
        int i = face[k], j = i + 1 == n ? 0 : i + 1;
        float nx = turn * (y[j] - y[i]), ny = -turn * (x[j] - x[i]);
        float wx = nx * c->ch + ny * c->sh, wy = -nx * c->sh + ny * c->ch;          /* back to north-up: the sun stays in the north-west */
        float len = md_sqrt(wx * wx + wy * wy);
        float lit = len > 0 ? (-0.55f * wx + 0.83f * wy) / len : 0;
        cv_t q[4] = {to_cam(c, x[i], y[i], 0), to_cam(c, x[j], y[j], 0), to_cam(c, x[j], y[j], h), to_cam(c, x[i], y[i], h)};
        draw_cam_poly(c, q, 4, shade(0.80f + 0.20f * lit));
    }
    int ok = 1;
    for (int i = 0; i < n; i++) {
        top[i] = to_cam(c, x[i], y[i], h);
        ok &= top[i].d >= c->near;
    }
    draw_cam_poly(c, top, n, C_ROOF);
    if (ok && !tiny) {
        for (int i = 0, j = n - 1; i < n; j = i++) {
            float ax, ay, bx, by;
            project(c, &top[j], &ax, &ay);
            project(c, &top[i], &bx, &by);
            line(c->t, ax, ay, bx, by, C_ROOF_LINE);
        }
    }
}

static void sift(md_ref_t *r, int n, int i)               /* a min-heap on depth, so sorting leaves the farthest first */
{
    for (;;) {
        int m = i, a = 2 * i + 1, b = a + 1;
        if (a < n && r[a].depth < r[m].depth) {
            m = a;
        }
        if (b < n && r[b].depth < r[m].depth) {
            m = b;
        }
        if (m == i) {
            return;
        }
        md_ref_t tmp = r[i];
        r[i] = r[m];
        r[m] = tmp;
        i = m;
    }
}

static int buildings(const cam_t *c, const md_view_t *v, const md_tile_t *tiles, int ntiles, float mpu)
{
    md_ref_t *r = c->t->refs;
    int n = 0;
    for (int k = 0; k < ntiles && k < 65535; k++) {
        const md_tile_t *t = &tiles[k];
        place_t p = tile_place(v, t, mpu);
        const uint8_t *f = t->data + 20;
        for (unsigned i = 0, nf = rd16(t->data + 16); i < nf; i++) {
            int np = rd16(f + 2);
            if (f[0] == MD_BUILDING && np >= 3 && n < c->t->max_refs) {
                float wx = p.ox + (float)rds16(f + 4) * p.s, wy = p.oy - (float)rds16(f + 6) * p.s;     /* its first corner will do */
                float xr = wx * c->ch - wy * c->sh, yr = wx * c->sh + wy * c->ch;
                if (xr > -c->xmax && xr < c->xmax && yr > c->ymin && yr < c->ymax) {
                    md_ref_t ref = {yr * c->cp + c->D, f, (uint16_t)k};
                    r[n++] = ref;
                }
            }
            f += 4 + 4 * np;
        }
    }
    for (int i = n / 2 - 1; i >= 0; i--) {
        sift(r, n, i);
    }
    for (int m = n - 1; m > 0; m--) {
        md_ref_t tmp = r[0];
        r[0] = r[m];
        r[m] = tmp;
        sift(r, m, 0);
    }
    for (int i = 0; i < n; i++) {
        place_t p = tile_place(v, &tiles[r[i].tile], mpu);
        draw_building(c, &p, r[i].feat);
    }
    return n;
}

/* ---------------------------------------------------------------- labels */

typedef struct { int x, y, w; } box_t;

static void labels(const cam_t *c, const md_view_t *v, const md_tile_t *tiles, int ntiles, float mpu)
{
    box_t used[MD_MAX_LABELS];
    int n = 0;
    for (int kind = 0; kind <= 1; kind++) {                      /* place names before street names */
        for (int k = 0; k < ntiles && n < MD_MAX_LABELS; k++) {
            const md_tile_t *t = &tiles[k];
            place_t p = tile_place(v, t, mpu);
            const uint8_t *f = t->data + 20;
            for (unsigned i = 0, nf = rd16(t->data + 16); i < nf; i++) {
                f += 4 + 4 * rd16(f + 2);
            }
            for (unsigned i = 0, nl = rd16(t->data + 18); i < nl && n < MD_MAX_LABELS; i++, f += 6 + f[5]) {
                if (f[4] != kind || f[5] == 0 || f[5] > 30) {
                    continue;
                }
                float wx = p.ox + (float)rds16(f) * p.s, wy = p.oy - (float)rds16(f + 2) * p.s;
                cv_t a = to_cam(c, wx * c->ch - wy * c->sh, wx * c->sh + wy * c->ch, 0);
                if (a.d < c->near || a.d > c->D * 2.2f) {
                    continue;
                }
                char text[32];
                int len = f[5];
                for (int q = 0; q < len; q++) {
                    text[q] = f[6 + q] >= 0x20 && f[6 + q] < 0x7f ? (char)f[6 + q] : '?';
                }
                text[len] = '\0';
                float sx, sy;
                project(c, &a, &sx, &sy);
                box_t b = {(int)sx - len * 4, (int)sy - 4, len * 8};
                if (b.x < 2 || b.x + b.w > c->t->w - 2 || b.y < 12 || b.y > c->t->h - 22) {
                    continue;
                }
                int clash = 0;
                for (int q = 0; q < n; q++) {
                    clash |= b.x < used[q].x + used[q].w + 6 && used[q].x < b.x + b.w + 6 && b.y < used[q].y + 12 && used[q].y < b.y + 12;
                }
                if (clash) {
                    continue;
                }
                used[n++] = b;
                md_text(c->t, b.x, b.y, text, C_TEXT, C_WHITE);
            }
        }
    }
}

static cam_t cam_set(const md_target_t *t, const md_view_t *v)
{
    cam_t c;
    c.t = t;
    c.f = (float)t->w * 0.866f;                                  /* about 60 degrees across */
    c.cx = (float)t->w / 2;
    c.cy = (float)t->h / 2;
    c.D = v->dist;
    c.cp = md_cos(v->pitch);
    c.sp = md_sin(v->pitch);
    c.ch = md_cos(v->heading);
    c.sh = md_sin(v->heading);
    c.near = v->dist * 0.05f < 4 ? 4 : v->dist * 0.05f;
    c.xmax = v->dist * 1.3f + 40;
    c.ymin = -v->dist * 0.75f - 60;
    c.ymax = v->dist * 1.25f + 60;
    return c;
}

int md_render(const md_target_t *t, const md_view_t *v, const md_tile_t *tiles, int ntiles)
{
    cam_t c = cam_set(t, v);
    float mpu = md_metres_per_unit(v->cy);
    md_fill_rect(t, 0, 0, t->w, t->h, C_LAND);
    for (int pass = 0; pass <= 9; pass++) {
        each(&c, v, tiles, ntiles, mpu, draw_flat, pass);
    }
    int n = buildings(&c, v, tiles, ntiles, mpu);
    labels(&c, v, tiles, ntiles, mpu);
    return n;
}

/* ---------------------------------------------------------------- this device on the map */

/* The screen position of a world point: 0 when it is behind the camera or off the picture. */
static int point_on_screen(const cam_t *c, const md_view_t *v, double x15, double y15, int *sx, int *sy)
{
    float mpu = md_metres_per_unit(v->cy);
    float wx = (float)(x15 - v->cx) * mpu, wy = -(float)(y15 - v->cy) * mpu;
    cv_t p = to_cam(c, wx * c->ch - wy * c->sh, wx * c->sh + wy * c->ch, 0);
    if (p.d < c->near) {
        return 0;
    }
    float px, py;
    project(c, &p, &px, &py);
    if (px < -20 || py < -20 || px > (float)c->t->w + 20 || py > (float)c->t->h + 20) {
        return 0;
    }
    *sx = (int)px;
    *sy = (int)py;
    return 1;
}

static void disc(const md_target_t *t, int x, int y, int r, uint16_t color)
{
    for (int dy = -r; dy <= r; dy++) {
        int dx = 0;
        while ((dx + 1) * (dx + 1) + dy * dy <= r * r) {
            dx++;
        }
        md_fill_rect(t, x - dx, y + dy, 2 * dx + 1, 1, color);
    }
}

int md_marker(const md_target_t *t, const md_view_t *v, double x15, double y15, float course)
{
    cam_t c = cam_set(t, v);
    int x, y;
    if (!point_on_screen(&c, v, x15, y15, &x, &y)) {
        return 0;
    }
    if (course >= -6.3f) {                                              /* which way we are going: a few dots ahead, on the ground */
        float step = v->dist * 0.028f / md_metres_per_unit(v->cy);
        for (int i = 3; i >= 1; i--) {
            int ax, ay;
            if (point_on_screen(&c, v, x15 + (double)(md_sin(course) * step * (float)i), y15 - (double)(md_cos(course) * step * (float)i), &ax, &ay)) {
                disc(t, ax, ay, 4 - i, C_ME);
            }
        }
    }
    disc(t, x, y, 6, C_ME_RING);
    disc(t, x, y, 4, C_ME);
    return 1;
}
