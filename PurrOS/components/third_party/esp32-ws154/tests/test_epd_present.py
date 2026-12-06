#!/usr/bin/env python3
"""Check the epd_fast presenter's renewal, analog-off, handover, mode-change and failure rules."""
from host_build import run

CODE = r'''
#include <assert.h>
#include <string.h>
#include "epd_present.h"
#include "fast_display.h"
#include "host_fakes.h"

static unsigned creates, destroys, powers, fulls, updates, analog_offs, fails, gray_scans = 1, pending;
static esp_err_t update_error;
static display_mode_t full_mode;
static const uint8_t *gray_game;
static ssd1681_handle_t live;

esp_err_t ssd1681_create(const ssd1681_config_t *config, ssd1681_handle_t *d)
{ assert(!config && !live); ++creates; *d = live = (ssd1681_handle_t)(uintptr_t)(0x100 + creates); return ESP_OK; }
esp_err_t ssd1681_power_on(ssd1681_handle_t d) { assert(d == live); ++powers; return ESP_OK; }
esp_err_t ssd1681_destroy(ssd1681_handle_t d) { if (d) { assert(d == live); ++destroys; live = NULL; } return ESP_OK; }
esp_err_t ssd1681_analog_power(ssd1681_handle_t d, bool on, ssd1681_timing_t *t)
{ (void)t; assert(d == live && !on); ++analog_offs; return ESP_OK; }
esp_err_t fast_display_set_dither_pulses(unsigned black, unsigned white) { (void)black; (void)white; return ESP_OK; }
esp_err_t fast_display_full(ssd1681_handle_t d, const uint8_t *frame, display_mode_t mode)
{ (void)frame; assert(d == live); ++fulls; full_mode = mode; return ESP_OK; }
esp_err_t fast_display_update(ssd1681_handle_t d, const uint8_t *frame)
{ (void)frame; assert(d == live); ++updates; return update_error; }
unsigned fast_display_pending(ssd1681_handle_t d) { return d == live ? pending : 0; }
unsigned fast_display_gray_last_scans(void) { return gray_scans; }
unsigned fast_display_standard_last_scans(void) { return 1; }
static game_view_t gray_view;
void fast_display_set_gray_game_view(const uint8_t *packed, game_view_t view) { gray_game = packed; gray_view = view; }
void fast_display_wait_slot(ssd1681_handle_t d, int64_t deadline) { (void)d; (void)deadline; }

static epd_present_mode_t current = {.mode = DISPLAY_DITHERED, .dither_black = 8, .dither_white = 8};
static epd_present_mode_t mode(void) { return current; }
static void failed(void) { ++fails; }
static uint8_t frame[SSD1681_FRAME_BYTES];

static epd_present_t fresh(void)
{
    creates = destroys = powers = fulls = updates = analog_offs = fails = pending = 0;
    gray_scans = 1; update_error = ESP_OK; live = NULL; host_clock_us = 1000;
    current = (epd_present_mode_t){.mode = DISPLAY_DITHERED, .dither_black = 8, .dither_white = 8};
    return (epd_present_t){.config = {.frame = frame, .mode = mode, .on_fail = failed, .log_tag = "test"}};
}

static void renewal(void)
{
    assert(SSD1681_MAX_UPDATES == 2402 && EPD_PRESENT_MAX_UPDATES == 2398);
    epd_present_t p = fresh();
    assert(epd_present(&p, true) && creates == 1 && powers == 1 && fulls == 1 && epd_present_updates(&p) == 1);
    while (epd_present_updates(&p) < EPD_PRESENT_MAX_UPDATES) {
        assert(!epd_present_lifetime_reached(&p));
        assert(epd_present(&p, true));
    }
    assert(creates == 1 && destroys == 0 && fulls == 1 && updates == EPD_PRESENT_MAX_UPDATES - 1);
    assert(epd_present_lifetime_reached(&p));
    assert(epd_present(&p, true));
    assert(destroys == 1 && creates == 2 && powers == 2 && fulls == 2 && epd_present_updates(&p) == 1);

    p = fresh();
    current.mode = DISPLAY_GRAYSCALE; gray_scans = 2;
    assert(epd_present(&p, true) && epd_present(&p, true));
    assert(epd_present_updates(&p) == 3 && epd_present_partial_activations(&p) == 2);
}

static void analog_off(void)
{
    assert(EPD_PRESENT_ANALOG_IDLE_US == 750000);
    epd_present_t p = fresh();
    assert(epd_present(&p, true));
    assert(epd_present_service_deadline(&p) == INT64_MAX);
    host_clock_us = 5000;
    pending = 3;
    assert(epd_present(&p, true));
    assert(epd_present_service_deadline(&p) == 0);
    pending = 0;
    host_clock_us = 9000;
    assert(epd_present_service(&p) == 0 && updates == 2);
    assert(epd_present_service_deadline(&p) == 9000 + EPD_PRESENT_ANALOG_IDLE_US);
    host_clock_us = 9000 + EPD_PRESENT_ANALOG_IDLE_US - 1;
    assert(epd_present_service(&p) == 0 && analog_offs == 0);
    host_clock_us = 9000 + EPD_PRESENT_ANALOG_IDLE_US;
    assert(epd_present_service(&p) == 0 && analog_offs == 1);
    assert(epd_present_service_deadline(&p) == INT64_MAX);
    host_clock_us += 10 * EPD_PRESENT_ANALOG_IDLE_US;
    assert(epd_present_service(&p) == 0 && analog_offs == 1);
}

static void handover(void)
{
    static const uint8_t game[4];
    epd_present_t p = fresh();
    ssd1681_handle_t game_display = (ssd1681_handle_t)(uintptr_t)0x42;
    live = game_display; pending = 7;
    epd_present_set_gray_source(&p, game);
    assert(!epd_present_take(&p, NULL, 1, true));
    host_clock_us = 20000;
    assert(epd_present_take(&p, game_display, 900, true));
    assert(!epd_present_take(&p, game_display, 900, true));
    assert(epd_present_updates(&p) == 0 && epd_present_pending(&p) == 7);
    assert(epd_present_service_deadline(&p) == 0);
    pending = 0;
    assert(epd_present_service(&p) == 0);
    assert(creates == 0 && fulls == 0 && updates == 1 && !gray_game);
    assert(epd_present_service_deadline(&p) == host_clock_us + EPD_PRESENT_ANALOG_IDLE_US);
    assert(epd_present_close(&p) && destroys == 1 && epd_present_service_deadline(&p) == INT64_MAX);

    p = fresh();
    live = game_display;
    assert(epd_present_take(&p, game_display, 5, false));
    assert(epd_present_service_deadline(&p) == INT64_MAX);
    current.dither_white = 4;
    assert(epd_present(&p, true) && creates == 0 && fulls == 1 && updates == 0);
    current.mode = DISPLAY_GRAYSCALE;
    assert(epd_present(&p, true) && fulls == 2 && full_mode == DISPLAY_GRAYSCALE);
    current.dither_white = 8;
    assert(epd_present(&p, true) && fulls == 2 && updates == 1);
}

static void clean(void)
{
    epd_present_t p = fresh();
    assert(epd_present(&p, true));
    pending = 5;
    assert(epd_present(&p, true) && epd_present_service_deadline(&p) == 0);
    current.mode = DISPLAY_STANDARD;
    pending = 0;
    assert(epd_present_clean(&p) == ESP_OK && fulls == 2 && full_mode == DISPLAY_STANDARD);
    assert(epd_present_service_deadline(&p) == INT64_MAX);
    const unsigned before = updates;
    assert(epd_present_service(&p) == 0 && updates == before);
    assert(epd_present(&p, true) && fulls == 2 && updates == before + 1);
}

static void gray_view_reaches_display(void)
{
    static const uint8_t image[GAME_VIEW_MAX_BYTES];
    epd_present_t p = fresh();
    epd_present_set_gray_view(&p, image, (game_view_t){0, 0, 200, 200});
    assert(epd_present(&p, true) && gray_game == image && gray_view.width == 200 && gray_view.height == 200);
    epd_present_set_gray_source(&p, image);
    assert(epd_present(&p, true) && game_view_equal(gray_view, GAME_VIEW_CLASSIC));
    epd_present_set_gray_view(&p, NULL, (game_view_t){0});
    assert(epd_present(&p, true) && !gray_game);
}

/* A full refresh only reaches black and white; the planner still has to drive the grays. */
static void gray_continues_after_a_full_refresh(void)
{
    static const uint8_t image[GAME_VIEW_MAX_BYTES];
    const game_view_t whole = {0, 0, 200, 200};
    epd_present_t p = fresh();
    current.mode = DISPLAY_GRAYSCALE;
    epd_present_set_gray_view(&p, image, whole);
    pending = 4;
    assert(epd_present(&p, true) && fulls == 1 && epd_present_service_deadline(&p) == 0);
    pending = 0;
    assert(epd_present_service(&p) == 0 && updates == 1);

    epd_present_set_gray_view(&p, NULL, whole);
    assert(epd_present(&p, true) && !gray_game);
    epd_present_set_gray_view(&p, image, whole);
    pending = 4;
    assert(epd_present_clean(&p) == ESP_OK && fulls == 2 && gray_game == image);
    assert(epd_present_service_deadline(&p) == 0);
}

static void failure(void)
{
    epd_present_t p = fresh();
    assert(epd_present(&p, true));
    update_error = ESP_FAIL;
    assert(!epd_present(&p, true));
    assert(fails == 1 && destroys == 1 && !live && epd_present_updates(&p) == 0);
    update_error = ESP_OK;
    assert(epd_present_once(&p, "MESSAGE") && creates == 2 && destroys == 2 && !live && fails == 1);
}

int main(void)
{
    renewal();
    analog_off();
    handover();
    clean();
    gray_view_reaches_display();
    gray_continues_after_a_full_refresh();
    failure();
    return 0;
}
'''

run(CODE, modules=['epd_present.c'])
print('PASS: presenter renews the panel at the update cap, powers analog off 750 ms after the last drive, '
      'adopts a game handle, refreshes fully on mode or pulse change, settles on a clean, and closes on errors')
