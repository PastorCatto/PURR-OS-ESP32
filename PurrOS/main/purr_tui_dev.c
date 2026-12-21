/* See purr_tui_dev.h. */
#include "purr_tui_dev.h"

#include <stdlib.h>
#include <string.h>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "purr_driver.h"
#include "purr_display.h"
#include "purr_kernel.h"
#include "purr_tui_font.h"
#include "purr_tui_panel.h"

static const char *TAG = "tui-dev";

static purr_tui_t s_t;
static purr_tui_panel_t s_panel;
static purr_tui_cell_t *s_front, *s_shown;
static uint16_t *s_scratch;
static const purr_display_v2_t *s_disp;
static int s_small;
static int s_tb_prev_click;
static int s_touch_down, s_touch_cx = -1, s_touch_cy = -1;

static int blit_cb(void *ctx, int x, int y, int w, int h, const uint16_t *px)
{
    (void)ctx;
    return s_disp->blit(x, y, w, h, px) == 0 ? 0 : -1;
}

int purr_tui_dev_open(int small_font)
{
    s_disp = purr_kernel_display();
    purr_display_info_t info;
    if (s_disp == NULL || s_disp->get_info == NULL || s_disp->blit == NULL || s_disp->get_info(&info) != 0) {
        return -1;
    }
    const purr_tui_font_t *font = small_font ? &purr_tui_font_8x8 : &purr_tui_font_8x16;
    int cols = info.width / font->w, rows = info.height / font->h;
    cols = cols > PURR_TUI_MAX_COLS ? PURR_TUI_MAX_COLS : cols;
    rows = rows > PURR_TUI_MAX_ROWS ? PURR_TUI_MAX_ROWS : rows;
    free(s_front);
    free(s_shown);
    free(s_scratch);
    s_front = calloc((size_t)cols * rows, sizeof(*s_front));
    s_shown = calloc((size_t)cols * rows, sizeof(*s_shown));
    s_scratch = malloc((size_t)cols * font->w * font->h * sizeof(uint16_t));
    if (s_front == NULL || s_shown == NULL || s_scratch == NULL) {
        ESP_LOGE(TAG, "no memory for the %dx%d grid", cols, rows);
        return -1;
    }
    purr_tui_init(&s_t, cols, rows, s_front, s_shown);
    int x0 = (info.width - cols * font->w) / 2, y0 = (info.height - rows * font->h) / 2;
    purr_tui_panel_init(&s_panel, blit_cb, NULL, font, &purr_tui_theme_dos, x0, y0, info.max_chunk_pixels, s_scratch, cols * font->w * font->h);
    s_small = small_font;
    ESP_LOGI(TAG, "text UI %dx%d cells on %dx%d", cols, rows, info.width, info.height);
    return 0;
}

int purr_tui_dev_cols(void) { return s_t.cols; }
int purr_tui_dev_rows(void) { return s_t.rows; }
int purr_tui_dev_small(void) { return s_small; }

/* ---- input ---- */

static int map_char(char c)
{
    switch (c) {
    case '\r':
    case '\n': return PURR_TUI_K_ENTER;
    case 8:
    case 127: return PURR_TUI_K_BACKSPACE;
    case 27: return PURR_TUI_K_ESC;
    case '\t': return PURR_TUI_K_TAB;
    default: return (unsigned char)c >= 32 && (unsigned char)c < 127 ? (unsigned char)c : 0;
    }
}

/* One pending event, or 0. The trackball rolls are arrows and its click is Enter; touch is a pointer over the cell under the finger. */
static int next_event(purr_tui_event_t *ev)
{
    memset(ev, 0, sizeof(*ev));
    char c = purr_kernel_key();
    if (c != 0) {
        ESP_LOGI(TAG, "key 0x%02x", (unsigned char)c);
        int k = map_char(c);
        if (k != 0) {
            ev->type = PURR_TUI_EV_KEY;
            ev->key = k;
            return 1;
        }
    }
    if (purr_device_state("trackball") == PURR_DEV_BOUND) {
        uint8_t b[4] = {0};
        if (purr_device_read("trackball", b, sizeof(b)) >= 3) {
            int dx = (int8_t)b[0], dy = (int8_t)b[1], click = b[2] != 0;
            int k = 0;
            if (dx != 0 || dy != 0 || click) {
                ESP_LOGI(TAG, "trackball %d %d click %d", dx, dy, click);
            }
            if (click && !s_tb_prev_click) {
                k = PURR_TUI_K_ENTER;
            } else if (abs(dy) >= abs(dx) && dy != 0) {
                k = dy > 0 ? PURR_TUI_K_DOWN : PURR_TUI_K_UP;
            } else if (dx != 0) {
                k = dx > 0 ? PURR_TUI_K_RIGHT : PURR_TUI_K_LEFT;
            }
            s_tb_prev_click = click;
            if (k != 0) {
                ev->type = PURR_TUI_EV_KEY;
                ev->key = k;
                return 1;
            }
        }
    }
    uint16_t x, y;
    if (purr_kernel_touch_read(&x, &y)) {
        const purr_tui_font_t *f = s_small ? &purr_tui_font_8x8 : &purr_tui_font_8x16;
        int cx = ((int)x - s_panel.x0) / f->w, cy = ((int)y - s_panel.y0) / f->h;
        if (cx >= 0 && cx < s_t.cols && cy >= 0 && cy < s_t.rows) {
            ev->type = s_touch_down ? PURR_TUI_EV_PTR_MOVE : PURR_TUI_EV_PTR_DOWN;
            if (s_touch_down && cx == s_touch_cx && cy == s_touch_cy) {
                return 0;                                    /* the finger has not left its cell */
            }
            ESP_LOGI(TAG, "touch cell %d,%d", cx, cy);
            ev->cx = s_touch_cx = cx;
            ev->cy = s_touch_cy = cy;
            s_touch_down = 1;
            return 1;
        }
    } else if (s_touch_down) {
        ev->type = PURR_TUI_EV_PTR_UP;
        ev->cx = s_touch_cx;
        ev->cy = s_touch_cy;
        s_touch_down = 0;
        return 1;
    }
    return 0;
}

void purr_tui_dev_run(const purr_tui_dev_screen_t *s)
{
    ESP_LOGI(TAG, "input loop up: keyboard device %d, trackball device %d", (int)purr_device_state("keyboard"), (int)purr_device_state("trackball"));
    uint32_t last = xTaskGetTickCount(), drawn = 0;
    purr_tui_invalidate(&s_t);
    for (;;) {
        purr_tui_event_t ev;
        int n = 0;
        while (n++ < 8 && next_event(&ev)) {
            s->event(s->ctx, &ev);
        }
        uint32_t now = xTaskGetTickCount();
        uint32_t dt = (now - last) * portTICK_PERIOD_MS;
        last = now;
        if (s->tick != NULL) {
            s->tick(s->ctx, dt);
        }
        if (s->done != NULL && s->done(s->ctx)) {
            return;
        }
        if ((now - drawn) * portTICK_PERIOD_MS >= 30 || drawn == 0) {
            drawn = now;
            s->draw(s->ctx, &s_t);
            if (purr_tui_panel_flush(&s_panel, &s_t) < 0) {
                ESP_LOGW(TAG, "a blit failed (%d); sending everything again", s_panel.err);
            }
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}
