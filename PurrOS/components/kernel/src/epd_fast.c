/*
 * epd_fast.c - the Waveshare ESP32-S3-ePaper-1.54 screen on the fast driver (plan3.md, Release 1.2, W2). It stands in for epd1in54.c (the stock driver, kept for a build
 * without CONFIG_PURR_EPD_FAST) and answers the same `display` catcall; everything below the catcall is esp32-ws154 by kuslota (MIT), vendored unchanged in
 * components/third_party/esp32-ws154 (UPSTREAM.md, PURR-PATCHES.md): the SSD1681 driver, the presenter and the planner. What is PURR's here is only the glue:
 *
 *  - a shadow of the screen as a packed two-bit image (purr_epd_quant.c: four shades, host-tested). blit() and fill() change it and return at once; nothing waits for the panel.
 *  - one display task. It takes a copy of the shadow when something changed, makes the picture the mode needs (a black and white bitmap, the dithered bitmap, or the packed
 *    image for the grayscale planner), hands it to the presenter, and keeps to the driver's 30 updates a second (33.3 ms slots). Many small draws inside a slot become one update:
 *    the stock driver refreshed the whole panel at every blit.
 *  - safety: a key held at power-up (BOOT, GPIO 0) forces the standard mode for that start; a driver error (the panel stops answering, a frame fails) drops to the standard mode
 *    on its own, and gives up after three, leaving the panel powered off.
 */
#include <stdint.h>
#include <string.h>

#include "driver/gpio.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "epd_present.h"
#include "fast_display.h"
#include "game_view.h"

#include "purr_board.h"
#include "purr_display.h"
#include "purr_driver.h"
#include "purr_epd.h"
#include "purr_epd_quant.h"
#include "purr_kernel.h"

static const char *TAG = "epd_fast";

#define BOOT_KEY_PIN 0
#define MAX_ERRORS   3

static struct {
    const purr_epd_cfg_t *cfg;
    uint8_t *packed;                /* the shadow: what the UI has drawn */
    uint8_t *snap;                  /* the copy the display task presents: stable while a picture settles */
    uint8_t *frame;                 /* the black and white bitmap, DMA capable */
    SemaphoreHandle_t lock;
    TaskHandle_t task;
    volatile int mode;              /* PURR_EPD_MODE_* wanted (set from any task) */
    int latched;                    /* the mode of the picture being presented: read once per picture, so the frame and the presenter always agree */
    int shown_mode;                 /* the mode the panel was last initialised for (-1: not yet) */
    volatile int invert;
    volatile int dirty;
    volatile int clean;
    volatile int forced;            /* see purr_epd_forced_standard() */
    int errors;
    epd_present_t pres;
} s;

/* ------------------------------------------------------------------ callbacks of the presenter */

static epd_present_mode_t mode_cb(void)
{
    epd_present_mode_t m = {.mode = (display_mode_t)s.latched, .dither_black = DITHER_PULSES_DEFAULT, .dither_white = DITHER_PULSES_DEFAULT};
    return m;
}

static void fail_cb(void)
{
    s.errors++;
    if (s.errors >= MAX_ERRORS) {
        s.forced = 2;
        ESP_LOGE(TAG, "the panel failed %d times: giving up, it stays powered off", s.errors);
    } else {
        s.mode = PURR_EPD_MODE_STANDARD;
        s.forced = 2;
        ESP_LOGE(TAG, "the panel failed: standard mode from now on (%d of %d)", s.errors, MAX_ERRORS);
        s.dirty = 1;                /* try once more, in the standard mode */
    }
}

/* ------------------------------------------------------------------ the display task */

static void present_now(void)
{
    xSemaphoreTake(s.lock, portMAX_DELAY);
    memcpy(s.snap, s.packed, PURR_EPD_PACKED_BYTES);
    s.dirty = 0;
    xSemaphoreGive(s.lock);

    const int mode = s.mode;
    s.latched = mode;
    if (s.pres.display != NULL && s.shown_mode != mode) {
        /* A mode change starts the panel again (power off, hardware reset, full refresh in the new mode): the controller is never left in the state the old mode's waveform
         * put it in. Owner's test: standard to fast left chunks of the screen wrong until a reboot. */
        epd_present_close(&s.pres);
    }
    s.shown_mode = mode;
    epd_present_set_gray_view(&s.pres, mode == PURR_EPD_MODE_GRAY ? s.snap : NULL, GAME_VIEW_FULL);
    if (mode == PURR_EPD_MODE_FAST) {
        game_view_convert_fast_view(s.snap, s.frame, GAME_VIEW_FULL);
    } else {
        purr_epd_to_mono(s.snap, s.frame, 0);
    }
    if (s.clean && s.pres.display != NULL) {
        s.clean = 0;
        if (epd_present_clean(&s.pres) != ESP_OK) {
            epd_present_close(&s.pres);
            fail_cb();
        }
        return;
    }
    epd_present(&s.pres, true);      /* a failure calls fail_cb through the presenter */
}

static void epd_task(void *arg)
{
    (void)arg;
    int64_t next_slot = 0;
    for (;;) {
        if (s.errors >= MAX_ERRORS) {
            ulTaskNotifyTake(pdTRUE, portMAX_DELAY);      /* given up: nothing more is sent to the panel */
            continue;
        }
        int64_t now = esp_timer_get_time();
        int settling = 0;
        if (s.dirty || s.clean) {
            if (now < next_slot) {
                vTaskDelay(pdMS_TO_TICKS((next_slot - now + 999) / 1000));       /* draws inside one slot are one update */
            }
            present_now();
            next_slot = esp_timer_get_time() + FAST_DISPLAY_IMAGE_PERIOD_US;
            settling = 1;
        } else {
            int r = epd_present_service(&s.pres);
            if (r < 0) {
                fail_cb();
            }
            settling = r > 0;
        }
        now = esp_timer_get_time();
        if (s.dirty || s.clean) {
            continue;
        }
        if (settling) {
            int64_t wait = next_slot - now;
            if (wait > 0) {
                ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS((wait + 999) / 1000));
            }
            continue;
        }
        int64_t deadline = epd_present_service_deadline(&s.pres);
        if (deadline == INT64_MAX) {
            ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        } else if (deadline > now) {
            ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS((deadline - now + 999) / 1000));
        }
    }
}

static void wake(void)
{
    if (s.task != NULL) {
        xTaskNotifyGive(s.task);
    }
}

/* ------------------------------------------------------------------ purr_epd.h */

void purr_epd_set_mode(int mode)
{
    if (mode < PURR_EPD_MODE_FAST || mode > PURR_EPD_MODE_STANDARD || s.forced == 1) {
        return;                                       /* a forced start stays standard until the next one */
    }
    s.mode = mode;
    s.dirty = 1;
    wake();
}
int purr_epd_mode(void) { return s.mode; }
int purr_epd_forced_standard(void) { return s.forced; }
int purr_epd_dead(void) { return s.errors >= MAX_ERRORS; }
void purr_epd_set_invert(int on) { s.invert = on != 0; }
void purr_epd_clean(void)
{
    s.clean = 1;
    wake();
}

/* ------------------------------------------------------------------ purr_display_v2_t */

static esp_err_t d_get_info(purr_display_info_t *out)
{
    memset(out, 0, sizeof(*out));
    out->width = PURR_EPD_WIDTH;
    out->height = PURR_EPD_HEIGHT;
    out->max_chunk_pixels = PURR_EPD_WIDTH * PURR_EPD_HEIGHT;
    out->bits_per_pixel = 2;                          /* four shades; callers still pass RGB565 */
    strncpy(out->name, "epd_fast", sizeof(out->name) - 1);
    return ESP_OK;
}

static esp_err_t d_blit(int x, int y, int w, int h, const uint16_t *px)
{
    xSemaphoreTake(s.lock, portMAX_DELAY);
    int changed = 0;
    if (s.invert) {
        for (int row = 0; row < h; row++) {
            for (int col = 0; col < w; col++) {
                int level = 3 - purr_epd_level(px[row * w + col]);
                if (purr_epd_pack_get(s.packed, x + col, y + row) != level && (unsigned)(x + col) < PURR_EPD_WIDTH && (unsigned)(y + row) < PURR_EPD_HEIGHT) {
                    purr_epd_pack_set(s.packed, x + col, y + row, level);
                    changed = 1;
                }
            }
        }
    } else {
        changed = purr_epd_pack_blit(s.packed, x, y, w, h, px);
    }
    if (changed) {
        s.dirty = 1;
    }
    xSemaphoreGive(s.lock);
    if (changed) {
        wake();
    }
    return ESP_OK;
}

static esp_err_t d_fill(int x, int y, int w, int h, uint16_t color)
{
    int level = purr_epd_level(color);
    xSemaphoreTake(s.lock, portMAX_DELAY);
    int changed = purr_epd_pack_fill(s.packed, x, y, w, h, s.invert ? 3 - level : level);
    if (changed) {
        s.dirty = 1;
    }
    xSemaphoreGive(s.lock);
    if (changed) {
        wake();
    }
    return ESP_OK;
}

static purr_display_v2_t s_ops = {
    .struct_size = sizeof(purr_display_v2_t),
    .major = PURR_DISPLAY_MAJOR,
    .minor = PURR_DISPLAY_MINOR,
    .features = 0,
    .get_info = d_get_info,
    .blit = d_blit,
    .fill = d_fill,
    .set_brightness = NULL,
    .set_power = NULL,
};

/* ------------------------------------------------------------------ driver registry */

int purr_epd1in54_probe(const purr_device_t *dev, const purr_board_t *board, void **out_handle)
{
    (void)board;
    memset(&s, 0, sizeof(s));
    s.cfg = (const purr_epd_cfg_t *)dev->cfg;
    /* the library's default wiring is this board's (power 6, busy 8, rst 9, dc 10, cs 11, clk 12, mosi 13, SPI2): say so if the board file ever differs */
    if (s.cfg->pwr != 6 || s.cfg->busy != 8 || s.cfg->rst != 9 || s.cfg->dc != 10 || s.cfg->cs != 11) {
        ESP_LOGW(TAG, "the board file's pins differ from the library's Waveshare wiring: the library's are used");
    }
    s.packed = heap_caps_malloc(PURR_EPD_PACKED_BYTES, MALLOC_CAP_8BIT | MALLOC_CAP_INTERNAL);
    s.snap = heap_caps_malloc(PURR_EPD_PACKED_BYTES, MALLOC_CAP_8BIT | MALLOC_CAP_INTERNAL);
    s.frame = heap_caps_malloc(PURR_EPD_MONO_BYTES, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    s.lock = xSemaphoreCreateMutex();
    if (s.packed == NULL || s.snap == NULL || s.frame == NULL || s.lock == NULL) {
        ESP_LOGE(TAG, "no memory for the screen");
        return -1;
    }
    memset(s.packed, 0xFF, PURR_EPD_PACKED_BYTES);   /* all white */
    memset(s.snap, 0xFF, PURR_EPD_PACKED_BYTES);
    memset(s.frame, 0xFF, PURR_EPD_MONO_BYTES);
    s.mode = PURR_EPD_MODE_FAST;                     /* the default (owner, 2026-12-06); Settings > Display and the OOBE change it */
    s.invert = 0;                                    /* a UI drawn black on white (the home); purr_epd_set_invert(1) draws a white-on-black console as black on white */

    /* the boot key, held at power-up, forces the standard mode for this start */
    gpio_config_t key = {.pin_bit_mask = 1ULL << BOOT_KEY_PIN, .mode = GPIO_MODE_INPUT, .pull_up_en = GPIO_PULLUP_ENABLE};
    gpio_config(&key);
    if (gpio_get_level(BOOT_KEY_PIN) == 0) {
        s.mode = PURR_EPD_MODE_STANDARD;
        s.forced = 1;
        ESP_LOGW(TAG, "the boot key is held: standard mode for this start");
    }

    s.latched = s.mode;
    s.shown_mode = s.mode;
    s.pres.config = (epd_present_config_t){.frame = s.frame, .mode = mode_cb, .on_fail = fail_cb, .log_tag = TAG};
    s.dirty = 1;                                     /* the first picture: a clean full refresh of the white screen */
    if (xTaskCreatePinnedToCore(epd_task, "epd", 6144, NULL, 5, &s.task, 1) != pdPASS) {
        ESP_LOGE(TAG, "no task for the screen");
        return -1;
    }
    *out_handle = (void *)&s_ops;
    ESP_LOGI(TAG, "epd up %dx%d, %s mode, fast driver esp32-ws154 (kuslota, MIT)", PURR_EPD_WIDTH, PURR_EPD_HEIGHT,
             s.mode == PURR_EPD_MODE_FAST ? "fast" : s.mode == PURR_EPD_MODE_GRAY ? "gray" : "standard");
    return 0;
}

void purr_epd1in54_remove(void *handle)
{
    (void)handle;
    if (s.task != NULL) {
        vTaskDelete(s.task);
        s.task = NULL;
    }
    if (s.pres.display != NULL) {
        epd_present_close(&s.pres);                  /* powers the panel off */
    }
}
