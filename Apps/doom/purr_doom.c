/*
 * purr_doom.c - Doom on PURR: the app the OS runs and doomgeneric's platform functions. The engine runs one frame per timer event on the 320 x 200 game
 * surface, reads the game buttons, reads its data from the app's own folder on the SD card (/sd/purr/doom/, readable without a permission), saves games in the
 * app's private folder and plays the sound effects through the audio catcall (asked once, with the shell's prompt). No music.
 * GPL-2.0-or-later, like the engine.
 */
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "doomgeneric.h"
#include "doomkeys.h"
#include "i_sound.h"
#include "i_video.h"
#include "m_controls.h"
#include "w_wad.h"
#include "z_zone.h"

#include "purr_app_abi.h"
#include "purr_catcalls.h"
#include "purr_libc.h"
#include "purr_tui_font.h"

#define SCREEN_W 320
#define SCREEN_H 200
#define TICK_MS 28              /* the engine runs at 35 tics a second */
#define MIX_RATE 11025          /* the rate of the game's own sound effects */
#define MIX_CHANNELS 16
#define MIX_BLOCK 128
#define KEY_NEXT_WEAPON 'j'     /* any code the engine has not bound */

static const purr_cc_game_t *gm;
static const purr_cc_sched_t *sc;
static const purr_cc_audio_t *au;

enum { ST_SPLASH, ST_LOAD, ST_RUN, ST_ENDED };
enum { AU_NONE, AU_ASKING, AU_OPEN, AU_CLOSED };

static int s_state = ST_SPLASH;
static int s_audio = AU_CLOSED;
static int s_timer = -1;
static int s_front;
static int s_quit;
static uint32_t s_asked_ms;
static uint16_t *s_fb;
static uint16_t s_pal[256];
static char s_wad[48];

static const char *const k_wads[] = {"/sd/purr/doom/doom1.wad", "/sd/purr/doom/doom.wad", "/sd/purr/doom/doom2.wad", "/sd/purr/doom/freedoom1.wad",
                                     "/sd/purr/doom/freedoom2.wad"};
static const purr_cc_files_t *s_files;

/* ---------------------------------------------------------------- text on the screen (loading and errors) */

static void clear_screen(void)
{
    memset(s_fb, 0, SCREEN_W * SCREEN_H * 2);
}

static void text(int x, int y, const char *s, uint16_t color, int scale)
{
    const purr_tui_font_t *f = &purr_tui_font_8x8;
    int cx = x;
    for (; *s != '\0' && y + 8 * scale <= SCREEN_H; s++) {
        if (*s == '\n' || cx + 8 * scale > SCREEN_W) {
            cx = x;
            y += 10 * scale;
            if (*s == '\n') {
                continue;
            }
            if (y + 8 * scale > SCREEN_H) {
                break;
            }
        }
        const uint8_t *g = f->glyphs + (size_t)(uint8_t)*s * (size_t)f->h;
        for (int row = 0; row < 8; row++) {
            for (int col = 0; col < 8; col++) {
                if (!(g[row] & (0x80u >> col))) {
                    continue;
                }
                for (int i = 0; i < scale * scale; i++) {
                    s_fb[(y + row * scale + i / scale) * SCREEN_W + cx + col * scale + i % scale] = color;
                }
            }
        }
        cx += 8 * scale;
    }
}

static int show(const char *title, const char *body)
{
    if (s_fb == NULL) {
        return -1;
    }
    clear_screen();
    text(16, 24, title, 0xF800, 3);
    text(16, 72, body, 0xFFFF, 1);
    return gm->present(0, 0, SCREEN_W, SCREEN_H);
}

/* Holds the message until a button is pressed (or the time is up), for the moment before the app closes. */
static void wait_for_button(uint32_t limit_ms)
{
    uint32_t start = sc->uptime_ms();
    while (gm->buttons() != 0 && sc->uptime_ms() - start < limit_ms) {
        sc->sleep_ms(30);
    }
    while (gm->buttons() == 0 && sc->uptime_ms() - start < limit_ms) {
        sc->sleep_ms(30);
    }
}

/* ---------------------------------------------------------------- sound effects */

typedef struct {
    const uint8_t *data;        /* NULL when the channel is free */
    uint32_t len, at, part, step;       /* the position in samples and 65536ths, and the step per output sample */
    int vol;
} voice_t;

static voice_t s_voice[MIX_CHANNELS];
static int16_t s_block[MIX_BLOCK];
static int s_off, s_left;

static void audio_close(void)
{
    if (s_audio == AU_OPEN) {
        au->close();
        s_audio = AU_CLOSED;
    }
    s_left = 0;
}

static void audio_open(void)
{
    if (au == NULL || s_audio == AU_NONE || s_audio == AU_OPEN || au->count() <= 0) {
        return;
    }
    int r = au->open(MIX_RATE, 1);
    if (r == PURR_AUDIO_OK) {
        s_audio = AU_OPEN;
    } else if (r == PURR_AUDIO_ASK) {
        s_audio = AU_ASKING;
        s_asked_ms = sc->uptime_ms();
    } else if (r != PURR_AUDIO_BUSY) {
        s_audio = AU_NONE;              /* refused, or no speaker: play on without sound */
    }
}

static int mix(int16_t *out, int frames)
{
    int any = 0;
    for (int i = 0; i < MIX_CHANNELS; i++) {
        any |= s_voice[i].data != NULL;
    }
    if (!any) {
        return 0;
    }
    for (int i = 0; i < frames; i++) {
        int32_t sum = 0;
        for (int c = 0; c < MIX_CHANNELS; c++) {
            voice_t *v = &s_voice[c];
            if (v->data == NULL) {
                continue;
            }
            sum += ((int)v->data[v->at] - 128) * v->vol;
            v->part += v->step;
            v->at += v->part >> 16;
            v->part &= 0xFFFFu;
            if (v->at >= v->len) {
                v->data = NULL;
            }
        }
        sum *= 2;
        out[i] = (int16_t)(sum > 32767 ? 32767 : sum < -32768 ? -32768 : sum);
    }
    return 1;
}

/* Feeds the speaker's buffer (about 70 ms at this rate) until it is full; called every frame and while the engine waits. */
static void pump(void)
{
    if (s_audio != AU_OPEN) {
        return;
    }
    for (int i = 0; i < 8; i++) {
        if (s_left == 0) {
            if (!mix(s_block, MIX_BLOCK)) {
                return;
            }
            s_off = 0;
            s_left = MIX_BLOCK;
        }
        int w = au->write(s_block + s_off, (uint32_t)s_left, 0);
        if (w == PURR_AUDIO_LOST) {
            s_audio = AU_CLOSED;
            s_left = 0;
            audio_open();
            return;
        }
        if (w <= 0) {
            return;
        }
        s_off += w;
        s_left -= w;
        if (s_left > 0) {
            return;                     /* full */
        }
    }
}

static boolean snd_prefix;

static boolean snd_init(boolean use_sfx_prefix)
{
    snd_prefix = use_sfx_prefix;
    return true;
}

static void snd_shutdown(void)
{
    memset(s_voice, 0, sizeof(s_voice));
    audio_close();
}

static int snd_lump(sfxinfo_t *sfx)
{
    char name[10];
    if (sfx->link != NULL) {
        sfx = sfx->link;
    }
    snprintf(name, sizeof(name), "%s%.6s", snd_prefix ? "ds" : "", sfx->name);
    return W_CheckNumForName(name);
}

static void snd_update(void) { pump(); }

static void snd_params(int channel, int vol, int sep)
{
    (void)sep;
    if (channel >= 0 && channel < MIX_CHANNELS) {
        s_voice[channel].vol = vol;
    }
}

/* A DS lump: two bytes 3 0, the sample rate, the sample count, 16 bytes of padding, unsigned 8-bit samples and 16 more bytes of padding. It stays in the
 * zone once loaded (the effects together are a few hundred KB). */
static int snd_start(sfxinfo_t *sfx, int channel, int vol, int sep)
{
    (void)sep;
    if (channel < 0 || channel >= MIX_CHANNELS || sfx->lumpnum < 0) {
        return -1;
    }
    int len = W_LumpLength((unsigned)sfx->lumpnum);
    if (len < 8) {
        return -1;
    }
    const uint8_t *d = W_CacheLumpNum(sfx->lumpnum, PU_STATIC);
    if (d[0] != 3 || d[1] != 0) {
        return -1;
    }
    uint32_t rate = d[2] | (uint32_t)d[3] << 8;
    uint32_t n = d[4] | (uint32_t)d[5] << 8 | (uint32_t)d[6] << 16 | (uint32_t)d[7] << 24;
    if (n > (uint32_t)len - 8 || n <= 32 || rate == 0) {
        return -1;
    }
    voice_t *v = &s_voice[channel];
    v->data = NULL;
    v->len = n - 32;
    v->at = 0;
    v->part = 0;
    v->step = (rate << 16) / MIX_RATE;
    v->vol = vol;
    v->data = d + 8 + 16;
    return channel;
}

static void snd_stop(int channel)
{
    if (channel >= 0 && channel < MIX_CHANNELS) {
        s_voice[channel].data = NULL;
    }
}

static boolean snd_playing(int channel)
{
    return channel >= 0 && channel < MIX_CHANNELS && s_voice[channel].data != NULL;
}

static void snd_cache(sfxinfo_t *sounds, int count)
{
    (void)sounds;
    (void)count;
}

static snddevice_t s_devices[] = {SNDDEVICE_SB, SNDDEVICE_PAS, SNDDEVICE_GUS, SNDDEVICE_WAVEBLASTER, SNDDEVICE_SOUNDCANVAS, SNDDEVICE_AWE32};

sound_module_t DG_sound_module = {s_devices, sizeof(s_devices) / sizeof(s_devices[0]), snd_init, snd_shutdown, snd_lump, snd_update,
                                  snd_params, snd_start, snd_stop, snd_playing, snd_cache};

/* No music: the engine still calls these. */
static boolean mus_init(void) { return true; }
static void mus_none(void) {}
static void mus_volume(int volume) { (void)volume; }
static void *mus_register(void *data, int len)
{
    (void)data;
    (void)len;
    return NULL;
}
static void mus_unregister(void *handle) { (void)handle; }
static void mus_play(void *handle, boolean looping)
{
    (void)handle;
    (void)looping;
}
static boolean mus_playing(void) { return false; }

music_module_t DG_music_module = {s_devices, sizeof(s_devices) / sizeof(s_devices[0]), mus_init, mus_none, mus_volume, mus_none, mus_none,
                                  mus_register, mus_unregister, mus_play, mus_none, mus_playing, mus_none};

/* Read by the engine's sound settings; only its SDL module uses them. */
int use_libsamplerate = 0;
float libsamplerate_scale = 0.65f;

/* ---------------------------------------------------------------- the engine's platform functions */

static const struct {
    uint32_t button;
    uint8_t key;
} k_keys[] = {
    {PURR_GBTN_UP, KEY_UPARROW},        {PURR_GBTN_DOWN, KEY_DOWNARROW},        {PURR_GBTN_LEFT, KEY_LEFTARROW},    {PURR_GBTN_RIGHT, KEY_RIGHTARROW},
    {PURR_GBTN_A, KEY_FIRE},            {PURR_GBTN_START, KEY_USE},             {PURR_GBTN_SELECT, KEY_ENTER},      {PURR_GBTN_B, KEY_ESCAPE},
    {PURR_GBTN_L, KEY_STRAFE_L},        {PURR_GBTN_R, KEY_STRAFE_R},            {PURR_GBTN_X, KEY_RSHIFT},          {PURR_GBTN_Y, KEY_NEXT_WEAPON},
    {PURR_GBTN_OPTION, KEY_TAB},
};
#define NKEYS (sizeof(k_keys) / sizeof(k_keys[0]))

static uint32_t s_held;         /* the buttons the engine has been told are down */

void DG_Init(void) {}

void DG_DrawFrame(void)
{
    if (s_fb == NULL) {
        return;
    }
    if (palette_changed) {
        for (int i = 0; i < 256; i++) {
            s_pal[i] = (uint16_t)(((colors[i].r & 0xF8u) << 8) | ((colors[i].g & 0xFCu) << 3) | (colors[i].b >> 3));
        }
        palette_changed = false;
    }
    const uint8_t *src = DG_ScreenBuffer;
    uint16_t *dst = s_fb;
    for (int i = 0; i < SCREEN_W * SCREEN_H; i += 4) {
        dst[i] = s_pal[src[i]];
        dst[i + 1] = s_pal[src[i + 1]];
        dst[i + 2] = s_pal[src[i + 2]];
        dst[i + 3] = s_pal[src[i + 3]];
    }
    gm->present(0, 0, SCREEN_W, SCREEN_H);
    pump();
}

void DG_SleepMs(uint32_t ms)
{
    pump();
    sc->sleep_ms(ms);
}

uint32_t DG_GetTicksMs(void) { return sc->uptime_ms(); }

int DG_GetKey(int *pressed, unsigned char *key)
{
    uint32_t now = gm->buttons();
    uint32_t changed = now ^ s_held;
    for (size_t i = 0; i < NKEYS; i++) {
        if (changed & k_keys[i].button) {
            s_held ^= k_keys[i].button;
            *pressed = (now & k_keys[i].button) != 0;
            *key = k_keys[i].key;
            return 1;
        }
    }
    return 0;
}

void DG_SetWindowTitle(const char *title) { (void)title; }

/* ---------------------------------------------------------------- the end */

static void stop_timer(void)
{
    if (s_timer >= 0) {
        sc->timer_cancel(s_timer);
        s_timer = -1;
    }
}

static void finish(void)
{
    s_state = ST_ENDED;
    stop_timer();
    audio_close();
    gm->quit();
}

static void fail(const char *title, const char *body)
{
    static char msg[256];
    snprintf(msg, sizeof(msg), "%s\n\nPress the trackball or menu button\nto close.", body);  /* 38 characters fit a line */
    audio_close();
    show(title, msg);
    wait_for_button(15000);
    finish();
}

void purr_doom_exit(int code)
{
    if (code == 0) {
        s_quit = 1;             /* "quit game": the engine finishes this frame, then the app closes */
        return;
    }
    fail("Doom stopped", purr_libc_errtext());
    for (;;) {                  /* the engine must not go on: the OS closes the app while it waits here */
        sc->sleep_ms(100);
    }
}

/* ---------------------------------------------------------------- loading */

static void load(void)
{
    static const uint32_t sizes[] = {5u << 20, 4608u << 10, 4u << 20};
    void *mem = NULL;
    uint32_t size = 0;
    for (size_t i = 0; i < sizeof(sizes) / sizeof(sizes[0]) && mem == NULL; i++) {
        size = sizes[i];
        mem = gm->memory(size);
    }
    if (mem == NULL) {
        fail("No memory", "Doom needs 4 MB of free memory.\nRestart the device and open it\nfirst.");
        return;
    }
    purr_heap_init(mem, size);
    s_wad[0] = '\0';
    for (size_t i = 0; i < sizeof(k_wads) / sizeof(k_wads[0]) && s_wad[0] == '\0'; i++) {
        uint32_t len = 0;
        int dir = 0;
        if (s_files->stat(k_wads[i], &len, &dir) == 0 && !dir && len > 0) {
            snprintf(s_wad, sizeof(s_wad), "%s", k_wads[i]);
        }
    }
    if (s_wad[0] == '\0') {
        fail("No game data", "Put doom1.wad on the SD card in\n\n  /sd/purr/doom/\n\nand open Doom again.");
        return;
    }
    static char mb[2];
    mb[0] = size >= (5u << 20) ? '4' : '3';
    static char arg0[] = "doom", a_iwad[] = "-iwad", a_mb[] = "-mb", a_nomusic[] = "-nomusic";
    static char *argv[] = {arg0, a_iwad, s_wad, a_mb, mb, a_nomusic, NULL};
    doomgeneric_Create(6, argv);
    key_nextweapon = KEY_NEXT_WEAPON;
    key_menu_confirm = KEY_ENTER;       /* no Y or N among the game buttons */
    key_menu_abort = KEY_ESCAPE;
    s_state = ST_RUN;
}

static void step(void)
{
    uint32_t start = sc->uptime_ms();
    if (s_audio == AU_ASKING && start - s_asked_ms < 60000) {
        s_timer = sc->timer_start(200, 0);         /* the prompt is up: start once it is answered */
        return;
    }
    if (s_state == ST_SPLASH) {
        if (show("DOOM", "Loading...") == 0) {     /* fails until the screen is ours */
            s_state = ST_LOAD;
        }
    } else if (s_state == ST_LOAD) {
        load();
    } else if (s_state == ST_RUN) {
        doomgeneric_Tick();
        if (s_quit) {
            finish();
        }
    }
    if (s_state != ST_ENDED && s_front) {
        uint32_t took = sc->uptime_ms() - start;
        s_timer = sc->timer_start(took + 2 < TICK_MS ? TICK_MS - took : 2, 0);
    }
}

/* ---------------------------------------------------------------- the app */

static int on_create(const purr_app_env_t *env, const void *state, uint32_t len)
{
    (void)state;
    (void)len;
    if (env == NULL || env->catcall_get == NULL) {
        return -1;
    }
    gm = (const purr_cc_game_t *)env->catcall_get("game", 3);
    sc = (const purr_cc_sched_t *)env->catcall_get("sched", 1);
    s_files = (const purr_cc_files_t *)env->catcall_get("files", 1);
    au = (const purr_cc_audio_t *)env->catcall_get("audio", 1);
    const purr_cc_storage_t *store = (const purr_cc_storage_t *)env->catcall_get("storage", 1);
    const purr_cc_console_t *con = (const purr_cc_console_t *)env->catcall_get("console", 1);
    if (gm == NULL || sc == NULL || s_files == NULL) {
        return -1;
    }
    purr_libc_init(s_files, store, con);
    return 0;
}

static void on_resume(void)
{
    s_front = 1;
    s_fb = gm->surface(SCREEN_W, SCREEN_H);
    if (s_fb == NULL) {
        gm->quit();
        return;
    }
    if (s_audio == AU_CLOSED) {
        audio_open();
    }
    s_held = 0;
    if (s_timer < 0 && s_state != ST_ENDED) {
        s_timer = sc->timer_start(10, 0);
    }
}

static void on_pause(void)
{
    s_front = 0;
    stop_timer();
    audio_close();
}

static void on_event(const purr_app_event_t *ev)
{
    if (ev->type == PURR_APPEV_PERM && ev->name != NULL && strcmp(ev->name, "audio") == 0 && s_audio == AU_ASKING) {
        s_audio = AU_CLOSED;
        if (ev->arg) {
            audio_open();
        } else {
            s_audio = AU_NONE;
        }
        return;
    }
    if (ev->type == PURR_APPEV_TIMER && s_front && s_fb != NULL) {
        stop_timer();                             /* a fired one-shot still holds one of the app's few timers */
        step();
    }
}

static void on_destroy(int reason)
{
    (void)reason;
    audio_close();
}

static const purr_app_table2_t s_table = {
    .base = {.abi_version = PURR_APP_ABI_VERSION_2, .on_create = on_create, .on_destroy = on_destroy},
    .on_resume = on_resume, .on_pause = on_pause, .on_event = on_event,
    .memory_needed = 16384, .kind = 3, .flags = 0,
};

__attribute__((used))
const purr_app_table_t *doom_entry(void)
{
    return &s_table.base;
}
