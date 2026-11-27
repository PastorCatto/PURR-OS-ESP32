/*
 * surfdemo.c - the model of a full-screen game (plan6.md, "Full-screen apps and games"). It asks the OS for a 320 x 200 frame buffer, draws the whole frame into it every tick (a moving gradient, a
 * checkerboard and a square: what Doom does with its screen buffer) and presents it. It never says where the picture goes: on this panel it is centred (200 rows on 240), on a second display
 * the OS sends the whole buffer. Nothing here is specific to a board. No libc.
 */
#include <stddef.h>
#include <stdint.h>

#include "purr_app_abi.h"
#include "purr_catcalls.h"

#define NO_OPT __attribute__((noinline, optimize("no-tree-loop-distribute-patterns")))
#define W 320
#define H 200
#define FRAME_MS 40

static const purr_cc_game_t *gm;
static const purr_cc_sched_t *sc;
static uint16_t *fb;
static int s_timer = -1;
static uint32_t s_t;

NO_OPT static void draw(uint32_t t)
{
    for (int y = 0; y < H; y++) {
        for (int x = 0; x < W; x++) {
            uint16_t c = (uint16_t)(((y * 31 / H) << 11) | (((x + (int)t) & 63) << 5) | 12);              /* a gradient that slides */
            if ((((x + (int)(t / 2)) >> 4) + (y >> 4)) & 1) {
                c = (uint16_t)(c ^ 0x39E7u);                                                           /* a checkerboard on top */
            }
            fb[y * W + x] = c;
        }
    }
    int sx = (int)(t * 3 % (W - 24)), sy = (int)(t * 2 % (H - 24));
    for (int y = 0; y < 24; y++) {
        for (int x = 0; x < 24; x++) {
            fb[(sy + y) * W + sx + x] = 0xFFFFu;
        }
    }
}

static int on_create(const purr_app_env_t *env, const void *state, uint32_t len)
{
    (void)state;
    (void)len;
    if (env == NULL || env->catcall_get == NULL) {
        return -1;
    }
    gm = (const purr_cc_game_t *)env->catcall_get("game", 2);
    sc = (const purr_cc_sched_t *)env->catcall_get("sched", 1);
    return gm != NULL && sc != NULL ? 0 : -1;
}

static void on_resume(void)
{
    fb = gm->surface(W, H);                                 /* in front now: the OS gives the buffer (the same one on every resume) */
    if (s_timer < 0 && fb != NULL) {
        s_timer = sc->timer_start(FRAME_MS, 1);
    }
}

static void on_pause(void)
{
    if (s_timer >= 0) {
        sc->timer_cancel(s_timer);
        s_timer = -1;
    }
}

static void on_event(const purr_app_event_t *ev)
{
    if (gm == NULL || fb == NULL || ev->type != PURR_APPEV_TIMER) {
        return;
    }
    draw(s_t++);
    gm->present(0, 0, W, H);
}

static void on_destroy(int reason)
{
    (void)reason;
}

static const purr_app_table2_t s_table = {
    .base = {.abi_version = PURR_APP_ABI_VERSION_2, .on_create = on_create, .on_destroy = on_destroy},
    .on_resume = on_resume, .on_pause = on_pause, .on_event = on_event,
    .memory_needed = 16384, .kind = 3, .flags = 0,
};

__attribute__((used))
const purr_app_table_t *surfdemo_entry(void)
{
    return &s_table.base;
}
