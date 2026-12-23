/*
 * host.c - runs the Doom app on a PC: the app's own code (engine, platform layer and its C library, built by render.sh with every symbol prefixed app_) on a fake
 * PURR with a simulated clock. A script presses the game buttons; screenshots are written as PNG and the sound as a WAV file.
 *   host SCENARIO WAD OUTDIR        SCENARIO: play (start a game, fight, save, load, quit), lowmem (the same with 4 MB of memory), nowad (no game file)
 *                                   or badwad (a damaged one)
 * Fails (exit 1) when a step does not happen as expected.
 */
#include <setjmp.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "purr_app_abi.h"
#include "purr_catcalls.h"

extern const purr_app_table_t *app_doom_entry(void);

#define W 320
#define H 200

static uint32_t s_now;                  /* the simulated clock, ms */
static const char *s_scenario, *s_wadfile, *s_out;
static uint16_t s_fb[W * H], s_screen[W * H];
static int s_owner, s_quit, s_after_quit, s_frames, s_timer_on, s_perm_due = -1, s_asked;
static uint32_t s_timer_due;
static jmp_buf s_dead;
static FILE *s_log;
static int s_fail;

#define CHECK(c, msg) do { if (!(c)) { printf("FAIL: %s\n", msg); s_fail = 1; } else { printf("  ok: %s\n", msg); } } while (0)

/* ---------------------------------------------------------------- PNG and WAV */

static uint32_t crc(const uint8_t *p, size_t n, uint32_t c)
{
    for (size_t i = 0; i < n; i++) {
        c ^= p[i];
        for (int k = 0; k < 8; k++) {
            c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
        }
    }
    return c;
}

static void be32(FILE *f, uint32_t v)
{
    uint8_t b[4] = {v >> 24, v >> 16, v >> 8, v};
    fwrite(b, 1, 4, f);
}

static void chunk(FILE *f, const char *type, const uint8_t *d, uint32_t n)
{
    be32(f, n);
    uint32_t c = crc((const uint8_t *)type, 4, 0xFFFFFFFFu);
    fwrite(type, 1, 4, f);
    if (n) {
        fwrite(d, 1, n, f);
        c = crc(d, n, c);
    }
    be32(f, c ^ 0xFFFFFFFFu);
}

/* The screen at twice the size, stored (uncompressed) deflate blocks. */
static void shot(const char *name)
{
    int w = W * 2, h = H * 2;
    size_t raw = (size_t)h * (1 + (size_t)w * 3);
    uint8_t *img = malloc(raw), *z = malloc(raw + raw / 65535 * 5 + 16);
    size_t n = 0;
    for (int y = 0; y < h; y++) {
        img[n++] = 0;
        for (int x = 0; x < w; x++) {
            uint16_t c = s_screen[(y / 2) * W + x / 2];
            img[n++] = (uint8_t)((c >> 11) * 255 / 31);
            img[n++] = (uint8_t)(((c >> 5) & 63) * 255 / 63);
            img[n++] = (uint8_t)((c & 31) * 255 / 31);
        }
    }
    size_t o = 0;
    z[o++] = 0x78;
    z[o++] = 0x01;
    for (size_t at = 0; at < raw;) {
        size_t len = raw - at > 65535 ? 65535 : raw - at;
        z[o++] = at + len == raw;
        z[o++] = len & 0xFF;
        z[o++] = len >> 8;
        z[o++] = ~len & 0xFF;
        z[o++] = (~len >> 8) & 0xFF;
        memcpy(z + o, img + at, len);
        o += len;
        at += len;
    }
    uint32_t a = 1, b = 0;
    for (size_t i = 0; i < raw; i++) {
        a = (a + img[i]) % 65521;
        b = (b + a) % 65521;
    }
    uint32_t ad = b << 16 | a;
    z[o++] = ad >> 24;
    z[o++] = ad >> 16;
    z[o++] = ad >> 8;
    z[o++] = ad;
    char path[600];
    snprintf(path, sizeof(path), "%s/%s.png", s_out, name);
    FILE *f = fopen(path, "wb");
    if (f) {
        fwrite("\x89PNG\r\n\x1a\n", 1, 8, f);
        uint8_t ihdr[13] = {0, 0, w >> 8, w & 0xFF, 0, 0, h >> 8, h & 0xFF, 8, 2, 0, 0, 0};
        chunk(f, "IHDR", ihdr, 13);
        chunk(f, "IDAT", z, (uint32_t)o);
        chunk(f, "IEND", NULL, 0);
        fclose(f);
    }
    free(img);
    free(z);
}

static int16_t *s_pcm;
static size_t s_npcm, s_pcm_cap;

static void wav(void)
{
    char path[600];
    snprintf(path, sizeof(path), "%s/sound.wav", s_out);
    FILE *f = fopen(path, "wb");
    if (!f) {
        return;
    }
    uint32_t data = (uint32_t)s_npcm * 2, v32;
    uint16_t v16;
    fwrite("RIFF", 1, 4, f);
    v32 = 36 + data;
    fwrite(&v32, 4, 1, f);
    fwrite("WAVEfmt ", 1, 8, f);
    v32 = 16;
    fwrite(&v32, 4, 1, f);
    v16 = 1;
    fwrite(&v16, 2, 1, f);
    fwrite(&v16, 2, 1, f);
    v32 = 11025;
    fwrite(&v32, 4, 1, f);
    v32 = 22050;
    fwrite(&v32, 4, 1, f);
    v16 = 2;
    fwrite(&v16, 2, 1, f);
    v16 = 16;
    fwrite(&v16, 2, 1, f);
    fwrite("data", 1, 4, f);
    fwrite(&data, 4, 1, f);
    fwrite(s_pcm, 2, s_npcm, f);
    fclose(f);
}

/* ---------------------------------------------------------------- the script */

typedef struct {
    uint32_t at;
    uint32_t mask;              /* held for `held` ms from `at` */
    uint32_t held;
    const char *shot;           /* a screenshot taken at `at` (mask 0) */
} step_t;

#define TAP(t, m) {t, m, 150, NULL}
#define SHOT(t, n) {t, 0, 0, n}

static const step_t k_play[] = {
    SHOT(2600, "1-title"),
    TAP(3000, PURR_GBTN_SELECT), SHOT(3500, "2-menu"),
    TAP(3700, PURR_GBTN_SELECT), TAP(4100, PURR_GBTN_SELECT), SHOT(4500, "3-skill"),
    TAP(4700, PURR_GBTN_SELECT), SHOT(8000, "4-e1m1"),
    {8200, PURR_GBTN_UP, 1500, NULL}, SHOT(9750, "5-walked"),
    {9900, PURR_GBTN_LEFT, 250, NULL}, {10300, PURR_GBTN_A, 120, NULL}, SHOT(10500, "6-fire"), {10800, PURR_GBTN_A, 600, NULL},
    {11600, PURR_GBTN_UP, 900, NULL}, TAP(12700, PURR_GBTN_START), SHOT(13000, "7-after"),
    TAP(13200, PURR_GBTN_B), SHOT(13500, "8-menu-ingame"),
    TAP(13700, PURR_GBTN_DOWN), TAP(14000, PURR_GBTN_DOWN), TAP(14300, PURR_GBTN_DOWN),
    TAP(14600, PURR_GBTN_SELECT), TAP(15000, PURR_GBTN_SELECT), SHOT(15300, "9-save-name"), TAP(15500, PURR_GBTN_SELECT), SHOT(16000, "10-saved"),
    {16200, PURR_GBTN_DOWN, 700, NULL},
    TAP(17200, PURR_GBTN_B), TAP(17500, PURR_GBTN_UP), TAP(17800, PURR_GBTN_SELECT), SHOT(18100, "11-load-list"), TAP(18300, PURR_GBTN_SELECT),
    SHOT(21000, "12-loaded"),
    TAP(21200, PURR_GBTN_OPTION), SHOT(21600, "13-map"), TAP(21800, PURR_GBTN_OPTION),
    TAP(22200, PURR_GBTN_B), TAP(22500, PURR_GBTN_DOWN), TAP(22800, PURR_GBTN_DOWN), TAP(23100, PURR_GBTN_DOWN), TAP(23400, PURR_GBTN_SELECT),
    SHOT(23800, "14-quit-ask"), TAP(24000, PURR_GBTN_SELECT),
};
static const step_t k_fail[] = {SHOT(1500, "screen"), TAP(2000, PURR_GBTN_A)};

static const step_t *s_script;
static int s_nsteps, s_next_shot;

static uint32_t buttons_now(void)
{
    uint32_t m = 0;
    for (int i = 0; i < s_nsteps; i++) {
        if (s_script[i].mask && s_now >= s_script[i].at && s_now < s_script[i].at + s_script[i].held) {
            m |= s_script[i].mask;
        }
    }
    return m;
}

static void take_shots(void)
{
    while (s_next_shot < s_nsteps && s_script[s_next_shot].at <= s_now) {
        if (s_script[s_next_shot].shot) {
            char name[64];
            snprintf(name, sizeof(name), "%s-%s", s_scenario, s_script[s_next_shot].shot);
            shot(name);
        }
        s_next_shot++;
    }
}

static void advance(uint32_t ms)
{
    while (ms > 0) {
        uint32_t step = ms > 10 ? 10 : ms;
        s_now += step;
        ms -= step;
        take_shots();
        if (s_now > 120000) {
            printf("FAIL: the app never closed (2 simulated minutes)\n");
            exit(1);
        }
    }
}

/* ---------------------------------------------------------------- the fake catcalls */

static int g_lcd_write(int x, int y, int w, int h, const uint16_t *p)
{
    (void)x;
    (void)y;
    (void)w;
    (void)h;
    (void)p;
    return -1;
}
static uint32_t g_buttons(void) { return s_owner ? buttons_now() : 0; }
static uint64_t g_ticks(void) { return (uint64_t)s_now * 1000; }
static void g_quit(void) { s_quit = 1; }
static uint16_t *g_surface(int w, int h) { return w == W && h == H ? s_fb : NULL; }
static int g_present(int x, int y, int w, int h)
{
    (void)x;
    (void)y;
    (void)w;
    (void)h;
    if (!s_owner) {
        return -1;
    }
    memcpy(s_screen, s_fb, sizeof(s_screen));
    s_frames++;
    return 0;
}
static int g_display(void) { return 0; }
static void *g_memory(uint32_t n)
{
    static void *m;
    if (n > PURR_GAME_MEMORY_MAX || (strcmp(s_scenario, "lowmem") == 0 && n > 4u << 20)) {
        return NULL;
    }
    if (!m) {
        m = aligned_alloc(16, n);
        if (m) {
            memset(m, 0, n);
        }
    }
    return m;
}
static const purr_cc_game_t s_game = {.version = 3, .width = 320, .height = 240, .lcd_write = g_lcd_write, .buttons = g_buttons, .ticks_us = g_ticks,
                                      .quit = g_quit, .surface = g_surface, .present = g_present, .display = g_display, .memory = g_memory};

static uint32_t t_uptime(void) { return s_now; }
static void t_sleep(uint32_t ms)
{
    if (s_quit && ++s_after_quit > 20) {
        longjmp(s_dead, 1);             /* the OS deletes a task that does not come back */
    }
    advance(ms ? ms : 1);
}
static int t_start(uint32_t ms, int repeat)
{
    if (repeat) {
        printf("FAIL: a repeating timer\n");
        s_fail = 1;
    }
    s_timer_on = 1;
    s_timer_due = s_now + ms;
    return 1;
}
static void t_cancel(int id) { (void)id; s_timer_on = 0; }
static const purr_cc_sched_t s_sched = {.version = 1, .uptime_ms = t_uptime, .sleep_ms = t_sleep, .timer_start = t_start, .timer_cancel = t_cancel};

#define WAD_PATH "/sd/purr/doom/doom1.wad"
static long wad_size(void)
{
    FILE *f = fopen(s_wadfile, "rb");
    if (!f) {
        return -1;
    }
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fclose(f);
    return n;
}
static int f_stat(const char *p, uint32_t *size, int *dir)
{
    if (strcmp(p, WAD_PATH) != 0 || strcmp(s_scenario, "nowad") == 0 || wad_size() < 0) {
        return PURR_FILES_BAD;
    }
    if (size) {
        *size = (uint32_t)wad_size();
    }
    if (dir) {
        *dir = 0;
    }
    return 0;
}
static int f_read(const char *p, uint32_t off, void *buf, size_t len)
{
    if (strcmp(p, WAD_PATH) != 0) {
        return PURR_FILES_BAD;
    }
    FILE *f = fopen(s_wadfile, "rb");
    if (!f) {
        return PURR_FILES_BAD;
    }
    fseek(f, off, SEEK_SET);
    size_t n = fread(buf, 1, len, f);
    fclose(f);
    return (int)n;
}
static const purr_cc_files_t s_files = {.version = 1, .stat = f_stat, .read = f_read};

/* The app's own folder, held in memory, with the OS's rules for names and the per-file limit a game has. */
#define NFILES 8
#define FILE_MAX_BYTES (256 * 1024)
static struct {
    char path[64];
    uint8_t data[FILE_MAX_BYTES];
    uint32_t len;
    int used;
} s_fs[NFILES];
static struct {
    int file, flags, used;
    uint32_t pos;
} s_h[4];
static int s_bad_names;

static int name_ok(const char *p)
{
    int ok = p && p[0] && p[0] != '/' && strlen(p) <= 48;
    for (const char *q = p; ok && *q;) {
        const char *e = strchr(q, '/');
        size_t n = e ? (size_t)(e - q) : strlen(q);
        ok = n && !(n == 1 && q[0] == '.') && !(n == 2 && !strncmp(q, "..", 2));
        q += n + (e ? 1 : 0);
    }
    if (!ok) {
        printf("  the app asked for a name the OS refuses: %s\n", p ? p : "(null)");
        s_bad_names++;
    }
    return ok;
}
static int find(const char *p)
{
    for (int i = 0; i < NFILES; i++) {
        if (s_fs[i].used && !strcmp(s_fs[i].path, p)) {
            return i;
        }
    }
    return -1;
}
static int st_open(const char *p, int flags)
{
    if (!name_ok(p)) {
        return -1;
    }
    int i = find(p);
    if (i < 0) {
        if (!(flags & PURR_CC_O_CREATE)) {
            return -1;
        }
        for (i = 0; i < NFILES && s_fs[i].used; i++) {
        }
        if (i == NFILES) {
            return -1;
        }
        s_fs[i].used = 1;
        snprintf(s_fs[i].path, sizeof(s_fs[i].path), "%s", p);
        s_fs[i].len = 0;
    }
    if (flags & PURR_CC_O_TRUNC) {
        s_fs[i].len = 0;
    }
    for (int h = 0; h < 4; h++) {
        if (!s_h[h].used) {
            s_h[h].used = 1;
            s_h[h].file = i;
            s_h[h].flags = flags;
            s_h[h].pos = flags & PURR_CC_O_APPEND ? s_fs[i].len : 0;
            return h;
        }
    }
    return -1;
}
static int st_read(int h, void *b, size_t n)
{
    int i = s_h[h].file;
    size_t left = s_h[h].pos < s_fs[i].len ? s_fs[i].len - s_h[h].pos : 0;
    if (n > left) {
        n = left;
    }
    memcpy(b, s_fs[i].data + s_h[h].pos, n);
    s_h[h].pos += n;
    return (int)n;
}
static int st_write(int h, const void *b, size_t n)
{
    int i = s_h[h].file;
    if (s_h[h].pos + n > FILE_MAX_BYTES) {
        return -1;
    }
    memcpy(s_fs[i].data + s_h[h].pos, b, n);
    s_h[h].pos += n;
    if (s_h[h].pos > s_fs[i].len) {
        s_fs[i].len = s_h[h].pos;
    }
    return (int)n;
}
static int st_seek(int h, long off, int whence)
{
    long base = whence == 1 ? (long)s_h[h].pos : whence == 2 ? (long)s_fs[s_h[h].file].len : 0;
    if (base + off < 0 || base + off > FILE_MAX_BYTES) {
        return -1;
    }
    s_h[h].pos = (uint32_t)(base + off);
    return 0;
}
static int st_close(int h) { s_h[h].used = 0; return 0; }
static int st_mkdir(const char *p) { return name_ok(p) ? 0 : -1; }
static int st_remove(const char *p)
{
    int i = name_ok(p) ? find(p) : -1;
    if (i < 0) {
        return -1;
    }
    s_fs[i].used = 0;
    return 0;
}
static int st_stat(const char *p, uint32_t *size, int *dir)
{
    int i = name_ok(p) ? find(p) : -1;
    if (i < 0) {
        return -1;
    }
    if (size) {
        *size = s_fs[i].len;
    }
    if (dir) {
        *dir = 0;
    }
    return 0;
}
static const purr_cc_storage_t s_store = {.version = 1, .open = st_open, .read = st_read, .write = st_write, .seek = st_seek, .close = st_close,
                                          .mkdir = st_mkdir, .remove = st_remove, .stat = st_stat};

/* The speaker: 768 frames of buffer that drain at the stream's rate. */
static int s_stream_open, s_queued, s_opens;
static uint32_t s_drained_at;
static int a_count(void) { return 1; }
static int a_open(uint32_t rate, int ch)
{
    if (rate != 11025 || ch != 1) {
        return PURR_AUDIO_BAD;
    }
    if (!s_asked) {
        s_asked = 1;
        s_perm_due = (int)s_now + 800;
        return PURR_AUDIO_ASK;
    }
    s_stream_open = 1;
    s_opens++;
    s_queued = 0;
    s_drained_at = s_now;
    return PURR_AUDIO_OK;
}
static int a_write(const int16_t *pcm, uint32_t frames, uint32_t timeout_ms)
{
    (void)timeout_ms;
    if (!s_stream_open) {
        return PURR_AUDIO_LOST;
    }
    uint32_t drained = (s_now - s_drained_at) * 11025 / 1000;
    if (drained > 0) {
        s_queued = s_queued > (int)drained ? s_queued - (int)drained : 0;
        s_drained_at = s_now;
    }
    uint32_t room = 768 - (uint32_t)s_queued;
    if (frames > room) {
        frames = room;
    }
    if (s_npcm + frames > s_pcm_cap) {
        s_pcm_cap = (s_npcm + frames) * 2;
        s_pcm = realloc(s_pcm, s_pcm_cap * 2);
    }
    memcpy(s_pcm + s_npcm, pcm, frames * 2);
    s_npcm += frames;
    s_queued += (int)frames;
    return (int)frames;
}
static void a_close(void) { s_stream_open = 0; }
static int a_volume(int p) { return p < 0 ? 60 : p; }
static const purr_cc_audio_t s_audio = {.version = 1, .count = a_count, .open = a_open, .write = a_write, .close = a_close, .volume = a_volume};

static void c_write(const char *b, size_t n) { fwrite(b, 1, n, s_log); }
static void c_print(const char *s) { fputs(s, s_log); }
static int c_read(char *b, size_t cap, int t)
{
    (void)b;
    (void)cap;
    (void)t;
    return 0;
}
static const purr_cc_console_t s_console = {.version = 1, .write = c_write, .print = c_print, .read_line = c_read};

static const void *cc_get(const char *name, uint32_t v)
{
    if (!strcmp(name, "game") && v <= 3) {
        return &s_game;
    }
    if (!strcmp(name, "sched") && v <= 1) {
        return &s_sched;
    }
    if (!strcmp(name, "files") && v <= 1) {
        return &s_files;
    }
    if (!strcmp(name, "storage") && v <= 1) {
        return &s_store;
    }
    if (!strcmp(name, "audio") && v <= 1) {
        return &s_audio;
    }
    if (!strcmp(name, "console") && v <= 1) {
        return &s_console;
    }
    return NULL;
}

/* ---------------------------------------------------------------- the run */

int main(int argc, char **argv)
{
    if (argc != 4) {
        fprintf(stderr, "host SCENARIO WAD OUTDIR\n");
        return 2;
    }
    s_scenario = argv[1];
    s_wadfile = argv[2];
    s_out = argv[3];
    mkdir(s_out, 0755);
    int play = !strcmp(s_scenario, "play") || !strcmp(s_scenario, "lowmem");
    s_script = play ? k_play : k_fail;
    s_nsteps = play ? (int)(sizeof(k_play) / sizeof(k_play[0])) : (int)(sizeof(k_fail) / sizeof(k_fail[0]));
    char path[600];
    snprintf(path, sizeof(path), "%s/%s-console.txt", s_out, s_scenario);
    s_log = fopen(path, "w");

    static purr_app_env_t env;
    env.catcall_get = cc_get;
    const purr_app_table_t *t = app_doom_entry();
    const purr_app_table2_t *t2 = (const purr_app_table2_t *)t;
    if (t->on_create(&env, NULL, 0) != 0) {
        printf("FAIL: on_create\n");
        return 1;
    }
    t2->on_resume();
    s_owner = 1;                        /* the OS hands over the screen after on_resume returns */

    int paused = 0;
    if (setjmp(s_dead) == 0) {
        while (!s_quit) {
            if (play && !paused && s_now >= 5200) {         /* leave for the home screen for half a second and come back */
                t2->on_pause();
                s_owner = 0;
                advance(500);
                t2->on_resume();
                s_owner = 1;
                paused = 1;
            }
            if (s_perm_due >= 0 && (int)s_now >= s_perm_due) {
                s_perm_due = -1;
                purr_app_event_t ev = {.type = PURR_APPEV_PERM, .arg = 1, .name = "audio"};
                t2->on_event(&ev);
            }
            if (s_timer_on && s_now >= s_timer_due) {
                s_timer_on = 0;
                purr_app_event_t ev = {.type = PURR_APPEV_TIMER, .arg = 1};
                t2->on_event(&ev);
                continue;
            }
            if (!s_timer_on && s_perm_due < 0) {
                printf("FAIL: the app stopped arming its timer\n");
                s_fail = 1;
                break;
            }
            advance(5);
        }
    }
    printf("closed at %u ms after %d frames\n", s_now, s_frames);
    CHECK(s_quit, "the app closed itself");
    CHECK(s_bad_names == 0, "every file name it used is one the OS accepts");
    if (play) {
        int i = find(".savegame/doomsav0.dsg");
        CHECK(i >= 0 && s_fs[i].len > 1000, "a saved game was written to the app's folder");
        if (i >= 0) {
            printf("      the save is %u bytes\n", s_fs[i].len);
        }
        CHECK(s_frames > 300, "the game drew frames");
        CHECK(s_opens >= 2, "sound was opened after the answer and again after coming back");
        int peak = 0;
        for (size_t k = 0; k < s_npcm; k++) {
            int v = s_pcm[k] < 0 ? -s_pcm[k] : s_pcm[k];
            peak = v > peak ? v : peak;
        }
        CHECK(peak > 3000, "sound effects were played");
        printf("      %.1f s of sound, loudest sample %d\n", (double)s_npcm / 11025, peak);
        wav();
    }
    fclose(s_log);
    return s_fail;
}
