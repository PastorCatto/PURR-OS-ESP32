/*
 * purr_catrt_game.c - the `game` catcall: the screen and the buttons for an app of kind `game`.
 *
 * Ownership follows the app's place in the runtime, not a call the game makes: when the game is brought to the front the shell stops drawing (LVGL
 * is paused) and the keyboard controller goes into raw mode so the game can see which keys are held; when it leaves the front, or stops, both are
 * handed back and the shell repaints. A game that is frozen or in the background can therefore never draw over the shell. A watchdog independent of
 * the game watches the menu button: held for a second, the game is sent back to the start screen, so a game that hangs can always be left.
 */
#include "purr_catrt_game.h"

#include <string.h>

#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "sdkconfig.h"

#include "esp_heap_caps.h"
#include "purr_catcalls.h"
#include "purr_surface.h"
#include "purr_catrt.h"
#include "purr_catrt_power.h"
#include "purr_display.h"
#include "purr_driver.h"
#include "purr_kernel.h"
#include "purr_power.h"
#include "purr_power_plat.h"
#include "purr_runtime.h"
#include "purr_ui_service.h"

static const char *TAG = "game";

#define RAW_DEV "kbdraw"
#define MENU_HOLD_MS 1000
#define WATCH_MS 50

static int s_owner = -1;                        /* the slot that owns the screen, or -1 */
static int s_raw;                               /* the keyboard is in raw mode */
static int s_menu_ms;
static esp_timer_handle_t s_watch;
static purr_surface_t s_surf;                   /* the game's frame buffer (PSRAM), px == NULL when it has none */
static uint16_t *s_scratch;                     /* blocks of the picture on their way to the display */
#define SCRATCH_PX (320 * 12)
static volatile purr_surface_blit_fn s_remote;  /* a second display that takes the game's picture, or NULL */
static volatile int s_rw, s_rh;                 /* and its size */
static void (*volatile s_left)(void);           /* told when a game that drew there gives the screen back */
static volatile uint32_t s_gen = 1;             /* counts changes of display */
static int s_surf_slot = -1;                    /* the game the buffer belongs to: it lives as long as that game does, not while it is in front */
static void *s_mem;                             /* a game's working memory (memory(), version 3): the same lifetime as its buffer */
static uint32_t s_mem_len;
static int s_mem_slot = -1;
static uint32_t s_boxed;                        /* the display (s_gen) whose bars were blacked out for this turn in front, 0 none */
static int s_pw, s_ph;                          /* the panel, read once at init */

/* The T-Deck and the T-Deck Plus: which bit of the keyboard controller's raw bitmap is which button (from sdk/boards/tdeck_plus.toml [game.keys]; Retro-Go's target
 * uses the same numbers). A board without a table has no buttons yet. TODO: generate this table from the board file with the rest of the board. */
#if CONFIG_PURR_BOARD_TDECK_PLUS || CONFIG_PURR_BOARD_TDECK      /* the original T-Deck has the same keyboard controller and trackball */
#define MENU_GPIO 0                             /* the BOOT button, which the trackball's click shares */
static const struct { uint8_t num; uint32_t btn; } k_keys[] = {
    {18, PURR_GBTN_UP}, {17, PURR_GBTN_RIGHT}, {20, PURR_GBTN_DOWN}, {19, PURR_GBTN_LEFT},
    {7, PURR_GBTN_SELECT}, {30, PURR_GBTN_START}, {31, PURR_GBTN_OPTION},
    {1, PURR_GBTN_A}, {3, PURR_GBTN_B}, {0, PURR_GBTN_X}, {21, PURR_GBTN_Y}, {24, PURR_GBTN_L}, {14, PURR_GBTN_R},
};
#else
#define MENU_GPIO (-1)
static const struct { uint8_t num; uint32_t btn; } k_keys[] = {{0, 0}};
#endif

static int menu_down(void)
{
    return MENU_GPIO >= 0 && gpio_get_level((gpio_num_t)MENU_GPIO) == 0;
}

static int raw_mode(int on)
{
    uint8_t b[2] = {0xB1, (uint8_t)on};
    if (purr_device_state(RAW_DEV) != PURR_DEV_BOUND || purr_device_read(RAW_DEV, b, sizeof(b)) != 1) {
        return -1;
    }
    return 0;
}

static void watch_cb(void *arg)
{
    (void)arg;
    if (s_owner < 0) {
        return;
    }
    s_menu_ms = menu_down() ? s_menu_ms + WATCH_MS : 0;
    if (s_menu_ms >= MENU_HOLD_MS) {
        s_menu_ms = 0;
        ESP_LOGI(TAG, "menu held: back to the start screen");
        purr_catrt_home();
    }
}

static void take(int slot)
{
    if (s_owner == slot) {
        return;
    }
    purr_ui_service_pause(1);
    s_owner = slot;
    /* A game's keys never pass through the shell's input path, so the idle timeout would turn the screen off under it (and with the shell paused nothing
     * could wake it: it looks like a hard lock). While a game has the screen, the screen stays on; the lock is dropped in release(). */
    purr_power_sys_hold(slot, PURR_WAKE_SCREEN, 0);
    s_raw = raw_mode(1) == 0;
    if (!s_raw) {
        ESP_LOGW(TAG, "no raw keyboard (the kbd-raw driver is not loaded): this game has no buttons");
    }
    s_menu_ms = 0;
    if (s_watch == NULL) {
        const esp_timer_create_args_t a = {.callback = watch_cb, .name = "game-menu"};
        if (esp_timer_create(&a, &s_watch) != ESP_OK) {
            s_watch = NULL;
        }
    }
    if (s_watch != NULL) {
        esp_timer_start_periodic(s_watch, WATCH_MS * 1000);
    }
    ESP_LOGI(TAG, "slot %d has the screen", slot);
}

static void surface_free(void)
{
    heap_caps_free(s_surf.px);
    heap_caps_free(s_scratch);
    s_surf.px = NULL;
    s_scratch = NULL;
    s_surf_slot = -1;
}

static void memory_free(void)
{
    heap_caps_free(s_mem);
    s_mem = NULL;
    s_mem_len = 0;
    s_mem_slot = -1;
}

static void release(void)
{
    if (s_owner < 0) {
        return;
    }
    if (s_watch != NULL) {
        esp_timer_stop(s_watch);
    }
    if (s_raw) {
        raw_mode(0);
        s_raw = 0;
    }
    int was = s_owner;
    int was_far = s_remote != NULL && s_boxed == s_gen;
    s_owner = -1;
    s_boxed = 0;
    purr_power_sys_release(was, PURR_WAKE_SCREEN);
    purr_ui_service_pause(0);
    if (was_far && s_left != NULL) {
        s_left();                                        /* the second display shows what it showed before */
    }
    ESP_LOGI(TAG, "slot %d gave the screen back", was);
}

/* Called by the runtime after a game's RESUME or PAUSE callback returned, and when it is torn down. A permission prompt is drawn by the shell, so while
 * one is up no game has the screen: sync() gives it back once the user has answered. */
static void lifecycle(int slot, int ev)
{
    if (ev == PURR_RT_EV_RESUME) {
        if (!purr_catrt_perm_prompt_up()) {
            take(slot);
        }
    } else if (s_owner == slot) {
        release();
    }
    if (ev == PURR_RT_EV_DESTROY && s_surf_slot == slot) {
        surface_free();                                  /* the game is gone: its buffer goes (a pause keeps it) */
    }
    if (ev == PURR_RT_EV_DESTROY && s_mem_slot == slot) {
        memory_free();
    }
}

/* The manager's safety net: `want` is the game in front (-1 none). */
static void sync(int want)
{
    if (want >= 0 && purr_catrt_perm_prompt_up()) {
        want = -1;
    }
    if (s_owner != want) {
        if (s_owner >= 0) {
            release();
        }
        if (want >= 0) {
            take(want);
        }
    }
}

/* ---------------------------------------------------------------- the catcall */

static int cc_lcd_write(int x, int y, int w, int h, const uint16_t *pixels)
{
    if (w < 0 || h < 0 || (pixels != NULL && w > 0 && h > 0 && !purr_catrt_ptr_ok(pixels, (size_t)w * (size_t)h * 2, 0))) {
        return -1;
    }
    if (pixels == NULL || purr_catrt_caller(NULL, 0) != s_owner || s_owner < 0) {
        return -1;
    }
    const purr_display_v2_t *d = purr_kernel_display();
    return d != NULL && d->blit(x, y, w, h, pixels) == ESP_OK ? 0 : -1;
}

static uint32_t cc_buttons(void)
{
    if (purr_catrt_caller(NULL, 0) != s_owner || s_owner < 0) {
        return 0;
    }
    uint32_t mask = menu_down() ? PURR_GBTN_MENU : 0;
    uint8_t b[6] = {0xB2};
    if (s_raw && purr_device_read(RAW_DEV, b, sizeof(b)) == 5) {
        /* Retro-Go's layout of the five bytes: 32 bits, a bit per key number. */
        uint32_t word = ((uint32_t)b[1] << 25) | ((uint32_t)b[2] << 18) | ((uint32_t)b[3] << 11) | ((uint32_t)(b[4] & 0xF8) << 4) | b[5];
        for (size_t i = 0; i < sizeof(k_keys) / sizeof(k_keys[0]); i++) {
            if (k_keys[i].btn != 0 && (word & (1u << k_keys[i].num)) != 0) {
                mask |= k_keys[i].btn;
            }
        }
    }
    return mask;
}

static int panel_blit(void *ctx, int x, int y, int w, int h, const uint16_t *px)
{
    (void)ctx;
    const purr_display_v2_t *d = purr_kernel_display();
    return d != NULL && d->blit(x, y, w, h, px) == ESP_OK ? 0 : -1;
}

static uint16_t *cc_surface(int w, int h)
{
    int me = purr_catrt_caller(NULL, 0);
    if (me < 0 || w <= 0 || h <= 0 || w > 800 || h > 600) {
        return NULL;
    }
    if (s_surf.px != NULL) {
        if (s_surf_slot != me) {
            return NULL;                                              /* another game has it */
        }
        return s_surf.w == w && s_surf.h == h ? s_surf.px : NULL;     /* one buffer per game */
    }
    s_surf.px = heap_caps_calloc((size_t)w * (size_t)h, sizeof(uint16_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    s_scratch = heap_caps_malloc(SCRATCH_PX * sizeof(uint16_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (s_surf.px == NULL || s_scratch == NULL) {
        surface_free();
        ESP_LOGW(TAG, "no memory for a %dx%d surface", w, h);
        return NULL;
    }
    s_surf.w = w;
    s_surf.h = h;
    s_surf_slot = me;
    purr_surface_view_t view;
    purr_surface_view(&view, w, h, s_pw, s_ph);
    ESP_LOGI(TAG, "surface %dx%d, shown %s on a %dx%d panel", w, h, view.scale_down == 2 ? "halved" : "one to one", s_pw, s_ph);
    return s_surf.px;
}

static int cc_present(int x, int y, int w, int h)
{
    if (purr_catrt_caller(NULL, 0) != s_owner || s_owner < 0 || s_surf.px == NULL) {
        return -1;
    }
    uint32_t gen = s_gen;                                /* read before the display: a change made meanwhile is picked up by the next frame */
    purr_surface_blit_fn blit = s_remote;
    int tw = s_rw, th = s_rh;
    if (blit == NULL) {
        blit = panel_blit;
        tw = s_pw;
        th = s_ph;
    }
    if (s_boxed != gen) {                                /* the game owns this whole display: what was on it around the picture goes black */
        if (blit != panel_blit) {
            purr_surface_blank(s_pw, s_ph, s_scratch, SCRATCH_PX, panel_blit, NULL);   /* the picture is not on this panel now */
        }
        purr_surface_blank(tw, th, s_scratch, SCRATCH_PX, blit, NULL);
        s_boxed = gen;
        x = 0;
        y = 0;
        w = s_surf.w;
        h = s_surf.h;                                    /* and the first frame goes whole */
    }
    purr_surface_view_t view;
    purr_surface_view(&view, s_surf.w, s_surf.h, tw, th);
    if (purr_surface_present(&s_surf, &view, x, y, w, h, s_scratch, SCRATCH_PX, blit, NULL) < 0) {
        s_boxed = 0;                                     /* a piece did not arrive: the whole picture goes again with the next frame */
        return -1;
    }
    return 0;
}

static int cc_display(void)
{
    return s_remote != NULL ? 1 : 0;
}

void purr_catrt_game_set_remote(purr_surface_blit_fn blit, int width, int height, void (*left)(void))
{
    s_remote = NULL;                                     /* a reader sees no second display, or a complete one */
    s_rw = width;
    s_rh = height;
    s_left = left;
    s_remote = blit;
    s_gen++;
}

int purr_catrt_game_on_remote(void)
{
    return s_owner >= 0 && s_remote != NULL;
}

static uint64_t cc_ticks_us(void)
{
    return (uint64_t)esp_timer_get_time();
}

static void cc_quit(void)
{
    int slot = purr_catrt_caller(NULL, 0);
    if (slot >= 0) {
        purr_catrt_close_slot(slot);
    }
}

static void *cc_memory(uint32_t bytes)
{
    int me = purr_catrt_caller(NULL, 0);
    if (me < 0 || bytes == 0 || bytes > PURR_GAME_MEMORY_MAX) {
        return NULL;
    }
    if (s_mem != NULL) {
        return s_mem_slot == me && bytes <= s_mem_len ? s_mem : NULL;
    }
    void *p = heap_caps_calloc(1, bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (p == NULL) {
        return NULL;
    }
    if (purr_catrt_grant(p, bytes) != 0) {
        heap_caps_free(p);
        return NULL;
    }
    s_mem = p;
    s_mem_len = bytes;
    s_mem_slot = me;
    ESP_LOGI(TAG, "slot %d: %u bytes of game memory", me, (unsigned)bytes);
    return p;
}

static purr_cc_game_t s_cc_game = {
    .version = 3, .lcd_write = cc_lcd_write, .buttons = cc_buttons, .ticks_us = cc_ticks_us, .quit = cc_quit,
    .surface = cc_surface, .present = cc_present, .display = cc_display, .memory = cc_memory,
};

void purr_catrt_game_init(void)
{
    const purr_display_v2_t *d = purr_kernel_display();
    purr_display_info_t info;
    if (d != NULL && d->get_info(&info) == ESP_OK) {
        s_cc_game.width = info.width;
        s_cc_game.height = info.height;
        s_pw = info.width;
        s_ph = info.height;
    }
    purr_catrt_set_game(&s_cc_game, lifecycle, sync);
}
