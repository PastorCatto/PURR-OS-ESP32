#include "purr_lvgl.h"

#include "purr_jpeg_info.h"

#include "sdkconfig.h"

#include <string.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lvgl.h"
#include "purr_ui_metrics.h"

#include "purr_display.h"
#include "purr_driver.h"
#include "purr_kernel.h"
#include "purr_power_plat.h"
#include "purr_ui_service.h"
#include "indev/lv_indev_private.h"
#include "misc/lv_timer_private.h"

static const char *TAG = "lvgl";

/* The remote display host (purr_rd_host.c) is built wherever the shells are (everything but the recovery profile, main/CMakeLists.txt). These are NOT weak stand-ins: a weak
 * definition satisfies the reference and the linker never pulls the real file out of the library (found for real, 2026-11-25). */
#if !CONFIG_PURR_PROFILE_RECOVERY
#include "purr_rd_host.h"
#include "purr_link.h"
#else
static inline void purr_rd_host_flush(int x, int y, int w, int h, const uint16_t *px) { (void)x; (void)y; (void)w; (void)h; (void)px; }
static inline void purr_rd_host_start(void) {}
static inline int purr_rd_host_key(char *c, uint32_t *lv_key) { (void)c; (void)lv_key; return 0; }
static inline void purr_rd_note_press(int remote) { (void)remote; }
static inline void purr_link_start(void) {}
#endif

/* purr_display_v2_t's blit()/fill() already do their own panel-specific chunking
 * internally (st7789.c's d_blit() loops over its own DMA buffer size) -- the flush
 * callback below can hand it any area in one call, no chunking of its own needed. */
static const purr_display_v2_t *s_display;
static lv_display_t *s_lv_display;
static lv_indev_t *s_lv_indev;
static volatile int s_critical_error;

/* LVGL 9 asks for the time instead of being told it (8.x's lv_tick_inc timer is gone). */
static uint32_t tick_get_cb(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

/* Rotation (purr_lvgl_set_rotation): LVGL renders into the buffer in the rotated orientation and
 * hands each area to the flush callback in logical coordinates. The panel only knows its own
 * orientation, so the area and its pixels are turned back before they go out. */
static uint8_t *s_rot_buf;
static size_t s_rot_buf_bytes;

/* How drawing and sending went since the last purr_lvgl_perf_take() (plan2.md A1). Added up without a lock: a lost sample only changes a log line. */
static purr_lvgl_perf_t s_perf;
static int64_t s_refr_start_us;

typedef struct {
    lv_area_t area;                     /* where it goes, in the panel's own orientation */
    const uint8_t *px;                  /* as LVGL drew it */
    int32_t src_w, src_h;               /* the size it was drawn at (before turning) */
    lv_display_rotation_t rot;          /* 0 when nothing has to be turned */
    lv_color_format_t cf;
} flush_job_t;

/* Turns (if it must), sends one area to the panel and hands the same rectangle to a connected remote display. */
static void send_area(const flush_job_t *j)
{
    const uint8_t *px = j->px;
    int w = lv_area_get_width(&j->area);
    int h = lv_area_get_height(&j->area);
    if (j->rot != LV_DISPLAY_ROTATION_0) {
        lv_draw_sw_rotate(px, s_rot_buf, j->src_w, j->src_h, lv_draw_buf_width_to_stride(j->src_w, j->cf), lv_draw_buf_width_to_stride(w, j->cf), j->rot, j->cf);
        px = s_rot_buf;
    }
    /* LVGL's RGB565 (LV_COLOR_FORMAT_RGB565, 16-bit colour depth) is laid out exactly like this
     * project's own host-endian RGB565 (purr_display.h's own convention): no conversion needed. */
    int64_t t0 = esp_timer_get_time();
    int e = s_display->blit(j->area.x1, j->area.y1, w, h, (const uint16_t *)px);
    s_perf.send_us += (uint32_t)(esp_timer_get_time() - t0);
    if (e != 0) {
        /* This callback used to ignore blit()'s result, so a failing flush left no trace at all
         * (found chasing a white screen, 2026-10-25 -- which turned out to be elsewhere, but the
         * silence cost a lot of time). */
        ESP_LOGW(TAG, "flush (%d,%d %dx%d): blit failed (%d)", (int)j->area.x1, (int)j->area.y1, w, h, e);
    }
    purr_rd_host_flush(j->area.x1, j->area.y1, w, h, (const uint16_t *)px);          /* a connected remote display gets the same rectangle */
}

/* ---------------------------------------------------------------- sending while the next picture is drawn (plan2.md A3)
 * A full screen takes about 37 ms to go out to the ST7789 (40 MHz SPI, the driver swapping bytes 16 lines at a time) and drawing a scrolled list takes about as
 * long again; done one after the other that gave about 17 frames a second. In the full OS there is a second draw buffer and a small task that sends one buffer
 * while LVGL draws into the other, so a frame costs about the longer of the two instead of their sum. The driver still holds the bus lock for each whole call,
 * so sleeping the panel or a card on the same bus waits its turn as before. The recovery profiles keep the plain path (no room to spare), and so does a unit
 * that cannot give the second buffer or the task. */
#if CONFIG_PURR_PROFILE_FULL
#define SENDER_STACK 4096
static flush_job_t s_job;               /* written by the UI task only while nothing is being sent */
static TaskHandle_t s_sender;
static SemaphoreHandle_t s_sent_one;
static uint32_t s_posted;               /* written by the UI task */
static uint32_t s_done;                 /* written by the sender */

static void sender_task(void *arg)
{
    (void)arg;
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        uint32_t n = __atomic_load_n(&s_posted, __ATOMIC_ACQUIRE);
        if (n != s_done) {
            send_area(&s_job);
            __atomic_store_n(&s_done, n, __ATOMIC_RELEASE);
            xSemaphoreGive(s_sent_one);
        }
    }
}

/* LVGL waits with this before it draws over a buffer (and then marks the flush done itself). */
static void flush_wait_cb(lv_display_t *disp)
{
    (void)disp;
    purr_lvgl_flush_wait();
}
#endif

void purr_lvgl_flush_wait(void)
{
#if CONFIG_PURR_PROFILE_FULL
    if (s_sender == NULL || __atomic_load_n(&s_done, __ATOMIC_ACQUIRE) == s_posted) {
        return;
    }
    int64_t t0 = esp_timer_get_time();
    while (__atomic_load_n(&s_done, __ATOMIC_ACQUIRE) != s_posted) {
        xSemaphoreTake(s_sent_one, pdMS_TO_TICKS(50));      /* a give left over from an earlier send only costs one more look */
    }
    s_perf.wait_us += (uint32_t)(esp_timer_get_time() - t0);
#endif
}

static void flush_cb(lv_display_t *disp, const lv_area_t *area, uint8_t *px_map)
{
    flush_job_t j = {.area = *area, .px = px_map, .src_w = lv_area_get_width(area), .src_h = lv_area_get_height(area),
                     .rot = lv_display_get_rotation(disp), .cf = lv_display_get_color_format(disp)};
    if (j.rot != LV_DISPLAY_ROTATION_0 && s_rot_buf != NULL) {
        lv_area_t turned = *area;
        lv_display_rotate_area(disp, &turned);
        if ((size_t)lv_draw_buf_width_to_stride(lv_area_get_width(&turned), j.cf) * lv_area_get_height(&turned) <= s_rot_buf_bytes) {
            j.area = turned;
        } else {
            j.rot = LV_DISPLAY_ROTATION_0;
        }
    } else {
        j.rot = LV_DISPLAY_ROTATION_0;
    }
#if CONFIG_PURR_PROFILE_FULL
    if (s_sender != NULL) {
        purr_lvgl_flush_wait();             /* LVGL has waited already (flush_wait_cb): this keeps s_job safe whoever calls */
        s_job = j;
        __atomic_store_n(&s_posted, s_posted + 1, __ATOMIC_RELEASE);
        xTaskNotifyGive(s_sender);
        return;                             /* no lv_display_flush_ready(): the sender never touches LVGL's state */
    }
#endif
    send_area(&j);
    lv_display_flush_ready(disp);
}

static void perf_event_cb(lv_event_t *e)
{
    if (lv_event_get_code(e) == LV_EVENT_REFR_START) {
        s_refr_start_us = esp_timer_get_time();
    } else {                                /* RENDER_READY: this refresh drew something */
        s_perf.frames++;
        s_perf.draw_us += (uint32_t)(esp_timer_get_time() - s_refr_start_us);
    }
}

void purr_lvgl_perf_take(purr_lvgl_perf_t *out)
{
    *out = s_perf;
    memset(&s_perf, 0, sizeof(s_perf));
#if CONFIG_PURR_PROFILE_FULL
    out->sender_stack_free = s_sender != NULL ? (uint32_t)uxTaskGetStackHighWaterMark(s_sender) : 0;
#endif
}

int purr_lvgl_set_rotation(int degrees)
{
    lv_display_rotation_t r;
    switch (degrees) {
    case 0:   r = LV_DISPLAY_ROTATION_0; break;
    case 90:  r = LV_DISPLAY_ROTATION_90; break;
    case 180: r = LV_DISPLAY_ROTATION_180; break;
    case 270: r = LV_DISPLAY_ROTATION_270; break;
    default:  return -1;
    }
    if (s_lv_display == NULL) {
        return -1;
    }
    lv_display_set_rotation(s_lv_display, r);
    lv_obj_invalidate(lv_screen_active());
    return 0;
}

int purr_lvgl_get_rotation(void)
{
    if (s_lv_display == NULL) {
        return 0;
    }
    return (int)lv_display_get_rotation(s_lv_display) * 90;
}

/* The first real input device this project has wired to LVGL -- every button built so far
 * (chunks B/F/G, memory/[[project_appruntime_fullstack_plan]]) could create a tap handler
 * but nothing could ever trigger one, since no touch driver existed at all until now.
 * purr_kernel_touch_read() already returns screen-pixel coordinates (purr_kernel.c's own
 * swap+mirror+rescale), so this callback is just a type conversion, no real logic of its
 * own. LVGL polls this on its own internal timer once registered -- nothing else to drive. */
static int s_touch_swallow;

/* ---------------------------------------------------------------- the bottom-edge swipe
 * Detected in the touch read, on the point as the user sees it (LVGL's own rotation transform, applied here to the raw point, which is what
 * indev_pointer_proc does next). When the swipe is recognised the press is cancelled (lv_indev_reset: the widget under the finger gets PRESS_LOST, not a
 * click), the finger is ignored until it lifts, and the view opens on the next tick, not from inside the input handler. */
#define EDGE_PX  18
#define SWIPE_PX 36
static void (*s_edge_cb)(void);
static int s_edge_down, s_edge_armed, s_edge_y0, s_edge_fired;

void purr_lvgl_set_edge_swipe(void (*cb)(void))
{
    s_edge_cb = cb;
}

static void edge_async(void *arg)
{
    (void)arg;
    if (s_edge_cb != NULL) {
        s_edge_cb();
    }
}

/* The raw panel point as the user sees it (the same transform LVGL applies after the read callback). */
static void screen_point(int raw_x, int raw_y, int *x, int *y)
{
    int ow = (int)lv_display_get_physical_horizontal_resolution(s_lv_display);
    int oh = (int)lv_display_get_physical_vertical_resolution(s_lv_display);
    lv_display_rotation_t rot = lv_display_get_rotation(s_lv_display);
    int px = raw_x, py = raw_y;
    if (rot == LV_DISPLAY_ROTATION_180 || rot == LV_DISPLAY_ROTATION_270) {
        px = ow - px - 1;
        py = oh - py - 1;
    }
    if (rot == LV_DISPLAY_ROTATION_90 || rot == LV_DISPLAY_ROTATION_270) {
        int tmp = py;
        py = px;
        px = oh - tmp - 1;
    }
    *x = px;
    *y = py;
}

/* Returns 1 while a bottom-edge swipe has taken over this touch (report it as released). */
static int edge_swipe(lv_indev_t *indev, int raw_x, int raw_y)
{
    int x, y;
    screen_point(raw_x, raw_y, &x, &y);
    if (!s_edge_down) {
        s_edge_down = 1;
        s_edge_armed = s_edge_cb != NULL && y >= (int)lv_display_get_vertical_resolution(s_lv_display) - EDGE_PX;
        s_edge_y0 = y;
        s_edge_fired = 0;
    }
    if (s_edge_armed && !s_edge_fired && s_edge_y0 - y >= SWIPE_PX) {
        s_edge_fired = 1;
        lv_indev_reset(indev, NULL);
        lv_indev_wait_release(indev);
        lv_async_call(edge_async, NULL);
    }
    return s_edge_fired;
}

static void touch_read_cb(lv_indev_t *indev, lv_indev_data_t *data)
{
    uint16_t x, y;
    if (purr_kernel_touch_read(&x, &y)) {
        if (purr_power_sys_activity()) {
            s_touch_swallow = 1;                /* this touch only woke the screen: it must not also tap something */
        }
        if (s_touch_swallow) {
            data->state = LV_INDEV_STATE_RELEASED;
            return;
        }
        if (edge_swipe(indev, x, y)) {
            data->state = LV_INDEV_STATE_RELEASED;
            return;
        }
        data->point.x = x;
        data->point.y = y;
        data->state = LV_INDEV_STATE_PRESSED;
        purr_rd_note_press(0);
    } else {
        s_touch_swallow = 0;
        s_edge_down = 0;
        s_edge_armed = 0;
        s_edge_fired = 0;
        data->state = LV_INDEV_STATE_RELEASED;
    }
}

/* The hardware keyboard. LVGL wants press and release as separate reads, so a key is reported as
 * pressed on one poll and released on the next. */
static lv_indev_t *s_lv_kbd;
static uint32_t s_kbd_key;
static int s_kbd_down;
static uint8_t s_kbd_remote;          /* the key being delivered was typed on a connected screen */

/* ---------------------------------------------------------------- the trackball
 * Sampled here, in the keypad's read (every 10 ms, see purr_lvgl_init), because the ball's sensors toggle a line per step and a step is a change of level
 * between two reads: a slower rate would drop steps. Each step becomes one arrow key; a click is Enter. Until the device is bound (the driver has to be
 * downloaded first) it is looked at once a second. */
static int (*s_scroll_cb)(int dy);
static int (*s_key_hook)(uint32_t key);
static lv_group_t *s_key_capture;                   /* purr_lvgl_set_key_capture() */
static uint32_t (*s_key_map)(uint32_t key);
static void (*s_tb_hold_cb)(void);
static int s_tb_hold_ms, s_tb_hold_fired;
static uint32_t s_tb_down_at;
static int s_tb_bound, s_tb_dx, s_tb_dy, s_tb_click, s_tb_click_prev;

void purr_lvgl_set_key_capture(struct lv_group_t *group)
{
    s_key_capture = (lv_group_t *)group;
    if (group != NULL && s_lv_kbd != NULL) {
        lv_indev_set_group(s_lv_kbd, (lv_group_t *)group);
    }
}

void purr_lvgl_set_key_hook(int (*cb)(uint32_t key))
{
    s_key_hook = cb;
}

void purr_lvgl_set_key_map(uint32_t (*fn)(uint32_t key))
{
    s_key_map = fn;
}

void purr_lvgl_set_trackball_hold(void (*cb)(void), int ms)
{
    s_tb_hold_cb = cb;
    s_tb_hold_ms = ms;
}
static uint32_t s_tb_check;

void purr_lvgl_set_scroll_handler(int (*cb)(int dy))
{
    s_scroll_cb = cb;
}

static void trackball_poll(void)
{
    if (!s_tb_bound) {
        if (s_tb_check != 0 && lv_tick_elaps(s_tb_check) < 1000) {
            return;
        }
        s_tb_check = lv_tick_get() | 1;
        s_tb_bound = purr_device_state("trackball") == PURR_DEV_BOUND;
        if (!s_tb_bound) {
            return;
        }
    }
    uint8_t b[4] = {0};
    if (purr_device_read("trackball", b, sizeof(b)) < 3) {
        return;
    }
    s_tb_dx += (int8_t)b[0];
    s_tb_dy += (int8_t)b[1];
    s_tb_dx = s_tb_dx > 8 ? 8 : (s_tb_dx < -8 ? -8 : s_tb_dx);          /* a long roll leaves no tail of keys */
    s_tb_dy = s_tb_dy > 8 ? 8 : (s_tb_dy < -8 ? -8 : s_tb_dy);
    if (s_tb_hold_cb == NULL) {
        if (b[2] && !s_tb_click_prev) {
            s_tb_click = 1;
        }
    } else if (b[2] && !s_tb_click_prev) {              /* pressed: a click is decided on release, a hold when the time is up */
        s_tb_down_at = lv_tick_get();
        s_tb_hold_fired = 0;
    } else if (b[2] && !s_tb_hold_fired && lv_tick_elaps(s_tb_down_at) >= (uint32_t)s_tb_hold_ms) {
        s_tb_hold_fired = 1;
        s_tb_hold_cb();
    } else if (!b[2] && s_tb_click_prev && !s_tb_hold_fired) {
        s_tb_click = 1;
    }
    s_tb_click_prev = b[2];
}

/* One pending trackball step as an LVGL key, or 0. A vertical roll scrolls the app window on screen unless a text field has focus. */
static uint32_t trackball_key(lv_indev_t *kbd)
{
    trackball_poll();
    if (s_tb_click) {
        s_tb_click = 0;
        return LV_KEY_ENTER;
    }
    if (s_tb_dy != 0) {
        int dy = s_tb_dy > 0 ? 1 : -1;
        s_tb_dy -= dy;
        lv_group_t *g = kbd != NULL ? lv_indev_get_group(kbd) : NULL;
        lv_obj_t *f = g != NULL ? lv_group_get_focused(g) : NULL;
        if (f == NULL || !lv_obj_check_type(f, &lv_textarea_class)) {
            if (s_scroll_cb != NULL && s_scroll_cb(dy * 24)) {
                return 0;
            }
        }
        return dy > 0 ? LV_KEY_DOWN : LV_KEY_UP;
    }
    if (s_tb_dx != 0) {
        int dx = s_tb_dx > 0 ? 1 : -1;
        s_tb_dx -= dx;
        return dx > 0 ? LV_KEY_RIGHT : LV_KEY_LEFT;
    }
    return 0;
}

static void kbd_read_cb(lv_indev_t *indev, lv_indev_data_t *data)
{
    if (s_kbd_down) {
        s_kbd_down = 0;
        data->state = LV_INDEV_STATE_RELEASED;
        data->key = s_kbd_key;
        return;
    }
    char c = purr_kernel_key();
    uint32_t tk = c == 0 ? trackball_key(indev) : 0;
    int remote = 0;
    if (c == 0 && tk == 0) {
        remote = purr_rd_host_key(&c, &tk);     /* typed on a connected remote screen (purr_rd_host.c); both stay 0 when there is nothing */
    }
    if (c == 0 && tk == 0) {
        data->state = LV_INDEV_STATE_RELEASED;
        data->key = s_kbd_key;
        return;
    }
    if (purr_power_sys_activity()) {            /* the key only woke the screen: it is not delivered */
        data->state = LV_INDEV_STATE_RELEASED;
        data->key = s_kbd_key;
        return;
    }
    uint32_t k = tk != 0 ? tk : (uint8_t)c;
    switch (tk != 0 ? 0 : c) {
    case '\r':
    case '\n': k = LV_KEY_ENTER; break;
    case 8:
    case 127: k = LV_KEY_BACKSPACE; break;
    case 27:  k = LV_KEY_ESC; break;
    case '\t': k = LV_KEY_NEXT; break;
    default: break;
    }
    if (s_key_capture != NULL) {                       /* only the captured screen hears this device's keys */
        if (remote) {
            data->state = LV_INDEV_STATE_RELEASED;
            data->key = s_kbd_key;
            return;
        }
        if (lv_indev_get_group(indev) != s_key_capture) {
            lv_indev_set_group(indev, s_key_capture);  /* whatever asked for the keyboard meanwhile */
        }
    }
    if (s_key_map != NULL && tk == 0 && s_key_capture == NULL) {
        k = s_key_map(k);                              /* a typed key a shell reads as a d-pad key (WASD) */
    }
    if (s_key_hook != NULL && s_key_capture == NULL && s_key_hook(k)) {         /* the shell took it (the Back key) */
        data->state = LV_INDEV_STATE_RELEASED;
        data->key = s_kbd_key;
        return;
    }
    s_kbd_remote = (uint8_t)remote;
    purr_rd_note_press(remote);
    s_kbd_key = k;
    s_kbd_down = 1;
    data->key = k;
    data->state = LV_INDEV_STATE_PRESSED;
}

int purr_lvgl_indev_is_remote_key(const struct lv_indev_t *in)
{
    return s_kbd_remote && s_lv_kbd != NULL && in == s_lv_kbd;
}

struct lv_indev_t *purr_lvgl_keypad(void)
{
    return s_lv_kbd;
}

esp_err_t purr_lvgl_init(void)
{
    s_critical_error = 0;
    s_display = purr_kernel_display();
    if (s_display == NULL) {
        ESP_LOGW(TAG, "no display");
        return ESP_FAIL;
    }
    purr_display_info_t info;
    if (s_display->get_info(&info) != ESP_OK) {
        ESP_LOGW(TAG, "get_info failed");
        return ESP_FAIL;
    }

    size_t pixels = (size_t)info.width * info.height;
    if (pixels > 320 * 240 * 4) {                    /* a big screen (the Studio's virtual 540x960): three screen-sized buffers would take 3 MB of the 8 MB of PSRAM */
        pixels = (size_t)info.width * (info.height / 8);
    }
    size_t bytes = pixels * sizeof(uint16_t);        /* RGB565 */
    uint8_t *buf = heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (buf == NULL) {
        ESP_LOGW(TAG, "draw buffer alloc failed (%u pixels)", (unsigned)pixels);
        return ESP_FAIL;
    }

    s_rot_buf = heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    s_rot_buf_bytes = s_rot_buf ? bytes : 0;     /* without it a rotation request just does nothing */

    lv_init();
    lv_tick_set_cb(tick_get_cb);
    if (purr_jpeg_info_install() != 0) {           /* before anything draws: see purr_jpeg_info.c */
        ESP_LOGE(TAG, "LVGL's JPEG decoder was not found: its 4 KB stack frame is still in the way");
    }

    s_lv_display = lv_display_create(info.width, info.height);
    lv_display_set_color_format(s_lv_display, LV_COLOR_FORMAT_RGB565);
    lv_display_set_flush_cb(s_lv_display, flush_cb);
#if CONFIG_PURR_UI_DENSITY16 > 12
    /* a dense screen (PURR Studio's): LVGL's own widgets scale with it, and text without a font of its own gets the larger face */
    lv_display_set_dpi(s_lv_display, LV_DPI_DEF * CONFIG_PURR_UI_DENSITY16 / 12);
    lv_theme_default_init(s_lv_display, lv_palette_main(LV_PALETTE_BLUE), lv_palette_main(LV_PALETTE_RED), LV_THEME_DEFAULT_DARK, PURR_FONT(14));
#endif
#if CONFIG_PURR_BOARD_STUDIO
    /* The boot screen is black, and so is what the shell paints this screen: black from the start, or what LVGL draws in between flashes white. */
    lv_obj_set_style_bg_color(lv_display_get_screen_active(s_lv_display), lv_color_black(), 0);
#endif
    /* Screen-sized buffers, partial render mode. One, as before; the full OS adds a second and the task that sends while the next one is drawn. */
    uint8_t *buf2 = NULL;
#if CONFIG_PURR_PROFILE_FULL
    buf2 = heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (buf2 != NULL && s_sender == NULL) {
        s_sent_one = xSemaphoreCreateBinary();
        if (s_sent_one == NULL || xTaskCreate(sender_task, "lcd_send", SENDER_STACK, NULL, 6, &s_sender) != pdPASS) {     /* above the UI task: a send starts at once and then waits for the bus */
            s_sender = NULL;
        }
    }
    if (s_sender == NULL) {
        heap_caps_free(buf2);
        buf2 = NULL;
    } else {
        lv_display_set_flush_wait_cb(s_lv_display, flush_wait_cb);
    }
#endif
    lv_display_set_buffers(s_lv_display, buf, buf2, bytes, LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_add_event_cb(s_lv_display, perf_event_cb, LV_EVENT_REFR_START, NULL);
    lv_display_add_event_cb(s_lv_display, perf_event_cb, LV_EVENT_RENDER_READY, NULL);

    s_lv_indev = lv_indev_create();
    lv_indev_set_type(s_lv_indev, LV_INDEV_TYPE_POINTER);
    lv_indev_set_read_cb(s_lv_indev, touch_read_cb);

    s_lv_kbd = lv_indev_create();
    lv_indev_set_type(s_lv_kbd, LV_INDEV_TYPE_KEYPAD);
    lv_indev_set_read_cb(s_lv_kbd, kbd_read_cb);
    lv_timer_set_period(lv_indev_get_read_timer(s_lv_kbd), 10);       /* the trackball needs a read at least every 10 ms */

    ESP_LOGI(TAG, "up: %ux%u, %d draw buffer(s) of %u bytes (PSRAM), LVGL %d.%d.%d",
             (unsigned)info.width, (unsigned)info.height, buf2 != NULL ? 2 : 1, (unsigned)bytes, LVGL_VERSION_MAJOR,
             LVGL_VERSION_MINOR, LVGL_VERSION_PATCH);

#if CONFIG_PURR_BOARD_PLAYTIME
    /* A gamepad and no touch screen: until a shell puts its own hook in (the Type shell does), the d-pad moves a highlight over whatever is on the screen
     * (purr_tp_nav.c). It is what makes KittenOS's recovery app, the internet loader and the setup wizard usable on this board. */
    purr_lvgl_set_key_hook(purr_dpad_key);
#endif

    /* The service task is what actually drives LVGL from here on (purr_ui_service.h's own
     * comment on why) -- started here, not left for the caller to remember, so the two can
     * never be paired wrong. */
    esp_err_t svc = purr_ui_service_start();
    purr_link_start();                               /* the proximity link's pump: does nothing until its driver is loaded */
    purr_rd_host_start();                            /* a stand-in unless this is a full build (purr_rd_host.c) */
    return svc;
}

void purr_lvgl_demo_screen(void)
{
    purr_ui_request_t req = {.op = PURR_UI_OP_CLEAR_SCREEN};
    purr_ui_service_request(&req, NULL);

    req = (purr_ui_request_t){.op = PURR_UI_OP_ADD_WIDGET};
    req.widget.type = PURR_UI_WIDGET_LABEL;
    snprintf(req.widget.text, sizeof(req.widget.text), "PURR OS\nLVGL is alive.");
    req.widget.color = PURR_UI_COLOR_UNSET;
    purr_ui_service_request(&req, NULL);
}

/* How often LVGL polls the keyboard, the touch panel and the trackball: ms > 0 sets it (the first time the normal periods are remembered), 0 puts them back. UI task only
 * (power: while the screen is off nothing needs the 30 ms rhythm, and every poll is an I2C transaction and a wake of the CPU). */
void purr_lvgl_set_input_period(uint32_t ms)
{
    static uint32_t s_normal[4];
    static int s_n, s_saved;
    int k = 0;
    for (lv_indev_t *i = lv_indev_get_next(NULL); i != NULL && k < 4; i = lv_indev_get_next(i), k++) {
        lv_timer_t *t = lv_indev_get_read_timer(i);
        if (t == NULL) {
            continue;
        }
        if (!s_saved) {
            s_normal[k] = t->period;
            s_n = k + 1;
        }
        lv_timer_set_period(t, ms != 0 ? ms : (k < s_n ? s_normal[k] : 30));
    }
    s_saved = 1;
}

/* The service task (purr_ui_service.c) now owns lv_timer_handler() -- these just wait for a
 * critical error to be reported, instead of driving LVGL themselves. */
void purr_lvgl_run(void)
{
    while (!s_critical_error) {
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    ESP_LOGW(TAG, "stopping: a critical error was reported");
}

void purr_lvgl_run_for_ms(uint32_t ms)
{
    int64_t until = esp_timer_get_time() + (int64_t)ms * 1000;
    while (esp_timer_get_time() < until && !s_critical_error) {
        vTaskDelay(pdMS_TO_TICKS(100));
    }
}

void purr_lvgl_report_critical_error(const char *why)
{
    ESP_LOGE(TAG, "critical error: %s", why ? why : "(no reason given)");
    s_critical_error = 1;
}

int purr_lvgl_critical_error_pending(void)
{
    return s_critical_error;
}


/* The guard against an overwritten read callback. In the emulator the keypad or pointer device's read_cb has been seen holding a code address inside lfs_crc (an
 * IllegalInstruction right after, plan7.md "Third occurrence"): the struct itself sits in the heap, so something wrote over it, probably a stack that ran past its end.
 * Until the writer is found this notices the damage before LVGL calls the pointer, writes the log line that names the bad value and the words around it (the next
 * occurrence then says what was written), puts the right callback back and carries on. One log line per second at most. */
int purr_lvgl_guard(void)
{
    static int s_hits;
    static int64_t s_last_log_us;
    struct { lv_indev_t *dev; lv_indev_read_cb_t good; const char *name; } g[2] = {
        {s_lv_indev, touch_read_cb, "touch"}, {s_lv_kbd, kbd_read_cb, "keyboard"},
    };
    for (int i = 0; i < 2; i++) {
        if (g[i].dev == NULL || g[i].dev->read_cb == g[i].good) {
            continue;
        }
        s_hits++;
        int64_t now = esp_timer_get_time();
        if (now - s_last_log_us > 1000000) {
            s_last_log_us = now;
            const uint32_t *w = (const uint32_t *)(const void *)g[i].dev;
            ESP_LOGE(TAG, "the %s device's read callback was overwritten: %p, should be %p (device at %p, hit %d)", g[i].name, (void *)g[i].dev->read_cb,
                     (void *)g[i].good, (void *)g[i].dev, s_hits);
            ESP_LOGE(TAG, "words at the device: %08x %08x %08x %08x %08x %08x %08x %08x", (unsigned)w[0], (unsigned)w[1], (unsigned)w[2], (unsigned)w[3],
                     (unsigned)w[4], (unsigned)w[5], (unsigned)w[6], (unsigned)w[7]);
        }
        g[i].dev->read_cb = g[i].good;
    }
    return s_hits;
}
