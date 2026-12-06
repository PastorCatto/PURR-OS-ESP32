#include "epd_present.h"
#include "fast_display.h"
#include "esp_log.h"
#include "esp_timer.h"
#include <inttypes.h>

esp_err_t epd_present_full_refresh(epd_present_t *p, ssd1681_handle_t d)
{
    const epd_present_mode_t config = p->config.mode();
    if (config.mode == DISPLAY_DITHERED) {
        esp_err_t error = fast_display_set_dither_pulses(config.dither_black, config.dither_white);
        if (error) return error;
    }
    return fast_display_full(d, p->config.frame, config.mode);
}

unsigned epd_present_partial_activations(const epd_present_t *p)
{
    const display_mode_t mode = p->config.mode().mode;
    if (mode == DISPLAY_STANDARD) return fast_display_standard_last_scans();
    return mode == DISPLAY_GRAYSCALE ? fast_display_gray_last_scans() : 1;
}

bool epd_present_lifetime_reached(const epd_present_t *p)
{
    return p->updates >= EPD_PRESENT_MAX_UPDATES;
}

unsigned epd_present_updates(const epd_present_t *p) { return p->updates; }
unsigned epd_present_pending(const epd_present_t *p) { return fast_display_pending(p->display); }
void epd_present_wait_slot(const epd_present_t *p, int64_t image_deadline) { fast_display_wait_slot(p->display, image_deadline); }
void epd_present_set_gray_source(epd_present_t *p, const uint8_t *packed) { epd_present_set_gray_view(p, packed, GAME_VIEW_CLASSIC); }
void epd_present_set_gray_view(epd_present_t *p, const uint8_t *packed, game_view_t view) { p->gray_source = packed; p->gray_view = view; }

bool epd_present_close(epd_present_t *p)
{
    esp_err_t error = ssd1681_destroy(p->display);
    p->display = NULL; p->analog = false; p->updates = p->settling = 0;
    if (error) p->config.on_fail();
    return error == ESP_OK;
}

bool epd_present_take(epd_present_t *p, ssd1681_handle_t display, unsigned updates, bool analog)
{
    if (p->display || !display) return false;
    const epd_present_mode_t config = p->config.mode();
    p->display = display; p->mode = config.mode;
    p->dither_black = config.dither_black; p->dither_white = config.dither_white;
    /* Gameplay is continuous; start the menu's bounded refresh counter anew. */
    p->updates = 0; p->analog = analog;
    ESP_LOGI(p->config.log_tag,"PLAYER_MENU_HANDOVER,game_updates,%u",updates);
    p->settling = fast_display_pending(display);
    p->last_drive = esp_timer_get_time();
    p->gray_source = NULL;
    p->gray_view = GAME_VIEW_CLASSIC;
    return true;
}

bool epd_present(epd_present_t *p, bool changed)
{
    fast_display_set_gray_game_view(p->gray_source, p->gray_view);
    const epd_present_mode_t config = p->config.mode();
    int64_t started = esp_timer_get_time();
    esp_err_t error = ESP_OK;
    bool initial = !p->display || epd_present_lifetime_reached(p);
    if (initial) {
        if (!epd_present_close(p)) return false;
        error = ssd1681_create(NULL, &p->display);
        if (!error) error = ssd1681_power_on(p->display);
    }
    bool mode_changed = p->mode != config.mode ||
        (config.mode == DISPLAY_DITHERED && (p->dither_black != config.dither_black || p->dither_white != config.dither_white));
    if (!error && (initial || mode_changed)) {
        /* RAM contents and timing differ per mode, so a mode change establishes a clean reference. */
        error = epd_present_full_refresh(p, p->display); ++p->updates;
        /* A full refresh only reaches black and white; grays are still to be driven. */
        p->analog = false; p->settling = error ? 0 : epd_present_pending(p); p->mode = config.mode;
        p->dither_black = config.dither_black; p->dither_white = config.dither_white;
    } else if (!error) {
        error = fast_display_update(p->display, p->config.frame); p->updates += epd_present_partial_activations(p);
        if (!error) p->analog = config.mode != DISPLAY_STANDARD;
        p->settling = fast_display_pending(p->display);
    }
    p->last_drive = esp_timer_get_time();
    if (changed) ESP_LOGI(p->config.log_tag, "PLAYER_MENU_DRAW,initial,%u,mode,%u,total_us,%" PRId64,
                         initial, p->mode, p->last_drive-started);
    if (error) {
        ESP_LOGE(p->config.log_tag,"PLAYER_MENU_ERROR,initial,%u,mode,%u,error,%s",initial,config.mode,esp_err_to_name(error));
        epd_present_close(p); p->config.on_fail();
    }
    return error == ESP_OK;
}

bool epd_present_once(epd_present_t *p, const char *label)
{
    ssd1681_handle_t d = NULL;
    esp_err_t error = ssd1681_create(NULL, &d);
    if (error == ESP_OK) error = ssd1681_power_on(d);
    if (error == ESP_OK) error = epd_present_full_refresh(p, d);
    esp_err_t off = ssd1681_destroy(d);
    if (error == ESP_OK) error = off;
    ESP_LOGI(p->config.log_tag, "PLAYER_SCREEN,%s,result,%d", label, error);
    if (error != ESP_OK) p->config.on_fail();
    return error == ESP_OK;
}

int64_t epd_present_service_deadline(const epd_present_t *p)
{
    if (p->settling) return 0;
    return p->analog ? p->last_drive + EPD_PRESENT_ANALOG_IDLE_US : INT64_MAX;
}

int epd_present_service(epd_present_t *p)
{
    if (p->settling) {
        if (!epd_present(p, false)) return -1;
    } else if (p->analog && esp_timer_get_time() >= epd_present_service_deadline(p)) {
        ssd1681_timing_t timing;
        esp_err_t error = ssd1681_analog_power(p->display, false, &timing);
        p->analog = false;
        if (error) { epd_present_close(p); p->config.on_fail(); return -1; }
    }
    return p->settling != 0;
}

esp_err_t epd_present_clean(epd_present_t *p)
{
    fast_display_set_gray_game_view(p->gray_source, p->gray_view);
    const epd_present_mode_t config = p->config.mode();
    esp_err_t error = epd_present_full_refresh(p, p->display);
    ++p->updates;
    p->analog = false; p->settling = error ? 0 : epd_present_pending(p); p->mode = config.mode;
    p->dither_black = config.dither_black; p->dither_white = config.dither_white;
    return error;
}
