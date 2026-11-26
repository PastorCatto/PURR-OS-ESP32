/* hal_mini.c - the MiniWin hardware layer of PURR OS Mini: the panel (mini_lcd), the touch panel (mini_touch, already calibrated to screen pixels by the Mini's own four-cross calibration),
 * a 20 ms tick, a delay, and the settings in NVS. Replaces MiniWin/hal/<board>/. */
#include <stdint.h>
#include <stdlib.h>

#include "esp_rom_sys.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/timers.h"
#include "nvs.h"
#include "nvs_flash.h"

#include "hal/hal_delay.h"
#include "hal/hal_lcd.h"
#include "hal/hal_non_vol.h"
#include "hal/hal_timer.h"
#include "hal/hal_touch.h"
#include "miniwin_config.h"

#include "mini_board.h"
#include "mini_lcd.h"
#include "mini_touch.h"

/* ---------------------------------------------------------------- delay */

void mw_hal_delay_init(void) {}
void mw_hal_delay_ms(uint16_t ms) { vTaskDelay(pdMS_TO_TICKS(ms)); }
void mw_hal_delay_us(uint32_t us) { esp_rom_delay_us(us); }

/* ---------------------------------------------------------------- the 20 ms tick */

volatile uint32_t mw_tick_counter = 0;
static TimerHandle_t s_timer;

static void tick_cb(TimerHandle_t t)
{
    (void)t;
    mw_tick_counter++;
}

void mw_hal_timer_init(void)
{
    s_timer = xTimerCreate("mw_tick", (TickType_t)(configTICK_RATE_HZ / MW_TICKS_PER_SECOND), pdTRUE, NULL, tick_cb);
    if (s_timer != NULL) {
        xTimerStart(s_timer, 0);
    }
}

void mw_hal_timer_fired(void) {}

/* ---------------------------------------------------------------- settings in NVS */

#define NVS_NS "miniwin"
#define NVS_KEY "settings"

void mw_hal_non_vol_init(void) {}

void mw_hal_non_vol_load(uint8_t *data, uint16_t length)
{
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READONLY, &h) != ESP_OK) {
        return;
    }
    size_t sz = length;
    nvs_get_blob(h, NVS_KEY, data, &sz);
    nvs_close(h);
}

void mw_hal_non_vol_save(uint8_t *data, uint16_t length)
{
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) != ESP_OK) {
        return;
    }
    nvs_set_blob(h, NVS_KEY, data, length);
    nvs_commit(h);
    nvs_close(h);
}

/* ---------------------------------------------------------------- touch */

static bool s_down;
static uint16_t s_x, s_y;

void mw_hal_touch_init(void) {}

bool mw_hal_touch_is_recalibration_required(void)
{
    return false;                           /* the Mini calibrates in its own settings; MiniWin's three-point calibration is never asked for */
}

mw_hal_touch_state_t mw_hal_touch_get_state(void)
{
    mini_touch_t t;
    mini_touch_read(&t);
    s_down = t.down;
    if (t.down) {
        s_x = (uint16_t)(t.x < 0 ? 0 : t.x);
        s_y = (uint16_t)(t.y < 0 ? 0 : t.y);
    }
    return s_down ? MW_HAL_TOUCH_STATE_DOWN : MW_HAL_TOUCH_STATE_UP;
}

bool mw_hal_touch_get_point(uint16_t *x, uint16_t *y)
{
    if (mw_hal_touch_get_state() == MW_HAL_TOUCH_STATE_UP) {
        return false;
    }
    *x = s_x;
    *y = s_y;
    return true;
}

/* ---------------------------------------------------------------- the panel */

void mw_hal_lcd_init(void) {}
int16_t mw_hal_lcd_get_display_width(void) { return MINI_W; }
int16_t mw_hal_lcd_get_display_height(void) { return MINI_H; }

static inline uint16_t rgb565(mw_hal_lcd_colour_t c)
{
    return (uint16_t)((((c >> 16) & 0xF8u) << 8) | (((c >> 8) & 0xFCu) << 3) | ((c & 0xF8u) >> 3));
}

void mw_hal_lcd_pixel(int16_t x, int16_t y, mw_hal_lcd_colour_t colour)
{
    mini_lcd_fill(x, y, 1, 1, rgb565(colour));
}

void mw_hal_lcd_filled_rectangle(int16_t x, int16_t y, int16_t w, int16_t h, mw_hal_lcd_colour_t colour)
{
    if (w > 0 && h > 0) {
        mini_lcd_fill(x, y, w, h, rgb565(colour));
    }
}

/* One row at a time through a small buffer: MiniWin hands bitmaps over as 1 bit a pixel or 24 bits a pixel and clips them itself. */
static uint16_t s_row[MINI_W];

void mw_hal_lcd_monochrome_bitmap_clip(int16_t ix, int16_t iy, uint16_t bw, uint16_t bh, int16_t cx, int16_t cy, int16_t cw, int16_t ch,
                                       mw_hal_lcd_colour_t fg, mw_hal_lcd_colour_t bg, const uint8_t *data)
{
    uint16_t f = rgb565(fg), b = rgb565(bg);
    int row_bytes = (bw + 7) / 8;
    for (int y = 0; y < bh; y++) {
        int sy = iy + y;
        if (sy < cy || sy >= cy + ch || sy < 0 || sy >= MINI_H) {
            continue;
        }
        int x0 = ix < cx ? cx - ix : 0, x1 = (ix + bw > cx + cw) ? cx + cw - ix : bw, n = 0;
        for (int x = x0; x < x1 && n < MINI_W; x++) {
            int sx = ix + x;
            if (sx < 0 || sx >= MINI_W) {
                continue;
            }
            s_row[n++] = ((data[y * row_bytes + x / 8] >> (7 - (x % 8))) & 1u) ? f : b;
        }
        if (n > 0) {
            mini_lcd_write(ix + x0 < 0 ? 0 : ix + x0, sy, n, 1, s_row);
        }
    }
}

void mw_hal_lcd_colour_bitmap_clip(int16_t ix, int16_t iy, uint16_t bw, uint16_t bh, int16_t cx, int16_t cy, int16_t cw, int16_t ch, const uint8_t *data)
{
    for (int y = 0; y < bh; y++) {
        int sy = iy + y;
        if (sy < cy || sy >= cy + ch || sy < 0 || sy >= MINI_H) {
            continue;
        }
        int x0 = ix < cx ? cx - ix : 0, x1 = (ix + bw > cx + cw) ? cx + cw - ix : bw, n = 0;
        for (int x = x0; x < x1 && n < MINI_W; x++) {
            int sx = ix + x;
            if (sx < 0 || sx >= MINI_W) {
                continue;
            }
            const uint8_t *p = data + ((size_t)y * bw + x) * 3;
            s_row[n++] = rgb565(((uint32_t)p[2] << 16) | ((uint32_t)p[1] << 8) | p[0]);
        }
        if (n > 0) {
            mini_lcd_write(ix + x0 < 0 ? 0 : ix + x0, sy, n, 1, s_row);
        }
    }
}

/* The old PURR glue left a few breadcrumb calls in miniwin.c (to find where the UI hung); here they do nothing. */
void purr_kernel_ui_breadcrumb(const char *step) { (void)step; }
