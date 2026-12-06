#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "display_mode.h"
#include "esp_err.h"
#include "game_view.h"
#include "ssd1681_fast.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Not thread-safe: one task owns a presenter and its panel handle. */

#define EPD_PRESENT_MAX_UPDATES (SSD1681_MAX_UPDATES - 4)
#define EPD_PRESENT_ANALOG_IDLE_US 750000

typedef struct {
    display_mode_t mode;
    uint8_t dither_black, dither_white;
} epd_present_mode_t;

typedef struct {
    uint8_t *frame; /* 1bpp panel bitmap the app draws into; DMA-capable */
    epd_present_mode_t (*mode)(void); /* read on every present and full refresh */
    void (*on_fail)(void); /* unrecoverable panel error */
    const char *log_tag;
} epd_present_config_t;

/* Define statically with only .config set; the rest is private state that starts zeroed. */
typedef struct {
    epd_present_config_t config;
    ssd1681_handle_t display;
    bool analog;
    display_mode_t mode;
    uint8_t dither_black, dither_white;
    unsigned updates, settling;
    int64_t last_drive;
    const uint8_t *gray_source;
    game_view_t gray_view;
} epd_present_t;

/* Full refresh of config.frame into the current mode on any handle, including a game's. */
esp_err_t epd_present_full_refresh(epd_present_t *p, ssd1681_handle_t d);
/* Physical activations of the last fast update in the current mode. */
unsigned epd_present_partial_activations(const epd_present_t *p);

/* Presents config.frame; false after an error, which also closes and calls on_fail. */
bool epd_present(epd_present_t *p, bool changed);
/* Adopts a game's powered handle without refreshing; false if one is already held. */
bool epd_present_take(epd_present_t *p, ssd1681_handle_t display, unsigned updates, bool analog);
/* Destroys the handle (powering the panel off); false and on_fail if that fails. */
bool epd_present_close(epd_present_t *p);
/* With the presenter closed: create, full refresh of config.frame, destroy. label is logged. */
bool epd_present_once(epd_present_t *p, const char *label);

/* Settling updates, then analog power-down EPD_PRESENT_ANALOG_IDLE_US after the last drive.
 * Returns -1 on error, 1 while settling, else 0. */
int epd_present_service(epd_present_t *p);
/* When service next has work: 0 while settling, the analog power-down time, else INT64_MAX. */
int64_t epd_present_service_deadline(const epd_present_t *p);
/* Full refresh of config.frame on the held handle in the current mode; leaves nothing settling. */
esp_err_t epd_present_clean(epd_present_t *p);

/* Borrowed, not copied: the image must stay valid until cleared with NULL or a take. */
void epd_present_set_gray_source(epd_present_t *p, const uint8_t *packed);
/* The same for an image laid out as `view` (see fast_display_set_gray_game_view), for example
 * gray areas of a menu frame in grayscale mode. */
void epd_present_set_gray_view(epd_present_t *p, const uint8_t *packed, game_view_t view);
bool epd_present_lifetime_reached(const epd_present_t *p);
unsigned epd_present_updates(const epd_present_t *p);
unsigned epd_present_pending(const epd_present_t *p);
void epd_present_wait_slot(const epd_present_t *p, int64_t image_deadline);

#ifdef __cplusplus
}
#endif
