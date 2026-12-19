/* purr_link.c - see purr_link.h. */
#include "purr_link.h"

#include <stdio.h>
#include <string.h>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#if CONFIG_PURR_BOARD_COLOR_LCD
#include "lvgl.h"
#endif
#include "sdkconfig.h"

#include "purr_driver.h"
#if CONFIG_PURR_BOARD_COLOR_LCD
#include "purr_shell.h"
#include "purr_ui_service.h"
#include "purr_ui_core.h"
#include "purr_ui_theme.h"
#else
#include "driver/gpio.h"
#include "esp_wifi.h"
#include "purr_board.h"
#include "purr_console.h"
#include "purr_display.h"
#include "purr_kernel.h"
#endif

static const char *TAG = "link";

static SemaphoreHandle_t s_lock;
static const purr_link_ops_t *s_ops;
static void *s_h;

/* The driver, found by class each time it might have changed (it can be loaded after boot, or replaced by an update). */
static int find_driver(void)
{
    void *h = NULL;
    const purr_link_ops_t *ops = purr_class_ops(PURR_DRV_CLASS_LINK, &h);
    if (ops != s_ops || h != s_h) {
        s_ops = ops;
        s_h = h;
        if (ops != NULL) {
            ESP_LOGI(TAG, "proximity driver found");
        }
    }
    return s_ops != NULL;
}

static int take(void)
{
    if (s_lock == NULL || xSemaphoreTake(s_lock, pdMS_TO_TICKS(300)) != pdTRUE) {
        return 0;
    }
    if (!find_driver()) {
        xSemaphoreGive(s_lock);
        return 0;
    }
    return 1;
}

static void give(void)
{
    xSemaphoreGive(s_lock);
}

int purr_link_present(void)
{
    if (!take()) {
        return 0;
    }
    give();
    return 1;
}

#define CALL(expr)                \
    do {                          \
        if (!take()) {            \
            return -1;            \
        }                         \
        int r_ = (expr);          \
        give();                   \
        return r_;                \
    } while (0)

int purr_link_self(uint8_t id[8], char name[17]) { CALL(s_ops->self(s_h, id, name)); }
int purr_link_nearby(purr_link_peer_t *out, int max) { CALL(s_ops->nearby(s_h, out, max)); }
int purr_link_paired(purr_link_peer_t *out, int max) { CALL(s_ops->paired(s_h, out, max)); }
int purr_link_pair(const uint8_t id[8]) { CALL(s_ops->pair(s_h, id)); }
int purr_link_forget(const uint8_t id[8]) { CALL(s_ops->forget(s_h, id)); }
int purr_link_nets(char ssid[][33], int max) { CALL(s_ops->nets(s_h, ssid, max)); }
int purr_link_forget_net(const char *ssid) { CALL(s_ops->forget_net(s_h, ssid)); }
int purr_link_option(int opt, int value) { CALL(s_ops->option(s_h, opt, value)); }
int purr_link_connect(const uint8_t id[8]) { CALL(s_ops->connect(s_h, id)); }
int purr_link_send(const uint8_t id[8], uint8_t channel, const uint8_t *data, size_t len) { CALL(s_ops->send(s_h, id, channel, data, len)); }
int purr_link_recv(const uint8_t id[8], uint8_t *channel, uint8_t *buf, size_t cap) { CALL(s_ops->recv(s_h, id, channel, buf, cap)); }
int purr_link_share_wifi(const uint8_t id[8], const char *ssid) { CALL(s_ops->share_wifi(s_h, id, ssid)); }

int purr_link_has_peers(void) { CALL(s_ops->version >= 2 ? s_ops->has_peers(s_h) : 0); }
int purr_link_stream_accept(const uint8_t *hello1, size_t n, uint8_t *hello2, size_t cap, uint8_t peer_id[8]) { CALL(s_ops->version >= 2 ? s_ops->stream_accept(s_h, hello1, n, hello2, cap, peer_id) : -1); }
int purr_link_stream_seal(int stream, uint8_t channel, const uint8_t *pt, size_t n, uint8_t *out, size_t cap) { CALL(s_ops->version >= 2 ? s_ops->stream_seal(s_h, stream, channel, pt, n, out, cap) : -1); }
int purr_link_stream_open(int stream, const uint8_t *rec, size_t n, uint8_t *channel, uint8_t *pt, size_t cap) { CALL(s_ops->version >= 2 ? s_ops->stream_open(s_h, stream, rec, n, channel, pt, cap) : -1); }

void purr_link_stream_close(int stream)
{
    if (take()) {
        if (s_ops->version >= 2) {
            s_ops->stream_close(s_h, stream);
        }
        give();
    }
}

#if CONFIG_PURR_BOARD_COLOR_LCD
/* ---------------------------------------------------------------- the pairing question */

/* A modal on the top layer, in every shell the same: it says who, shows the six digits, and asks. Both devices show the same digits; a person checks they match. */
static lv_obj_t *s_dlg;
static volatile int s_dlg_shown;
static uint8_t s_dlg_id[8];
static int s_dlg_code = -2;                 /* the digits the open question shows (-1: not known yet): it is drawn again when they arrive */

static void answer_cb(lv_event_t *e)
{
    int yes = (int)(intptr_t)lv_event_get_user_data(e);
    if (take()) {
        s_ops->answer(s_h, yes);
        give();
    }
    if (s_dlg != NULL) {
        lv_obj_del(s_dlg);
        s_dlg = NULL;
    }
    s_dlg_shown = 0;
}

/* One of the two rows of the pairing question: Pair in the accent gradient, Cancel plain (the "Pair" board of the iPod Video drafts). */
static lv_obj_t *dlg_row(lv_obj_t *parent, const char *text, int primary, int y, int w, int h, int answer)
{
    lv_obj_t *r = lv_obj_create(parent);
    lv_obj_remove_style_all(r);
    lv_obj_set_size(r, w, h);
    lv_obj_set_pos(r, 0, y);
    lv_obj_set_style_bg_opa(r, LV_OPA_COVER, 0);
    if (primary) {
        lv_color_t a = purr_theme_accent_color();
        lv_obj_set_style_bg_color(r, lv_color_lighten(a, 90), 0);
        lv_obj_set_style_bg_grad_color(r, a, 0);
        lv_obj_set_style_bg_grad_dir(r, LV_GRAD_DIR_VER, 0);
    } else {
        lv_obj_set_style_bg_color(r, lv_color_white(), 0);
        lv_obj_set_style_border_width(r, 1, 0);
        lv_obj_set_style_border_color(r, lv_color_hex(0xE3E6EA), 0);
        lv_obj_set_style_border_side(r, LV_BORDER_SIDE_TOP | LV_BORDER_SIDE_BOTTOM, 0);
    }
    lv_obj_add_flag(r, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_clear_flag(r, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(r, answer_cb, LV_EVENT_CLICKED, (void *)(intptr_t)answer);
    lv_obj_t *l = lv_label_create(r);
    lv_label_set_text(l, text);
    lv_obj_set_style_text_font(l, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(l, primary ? lv_color_white() : lv_color_hex(0x15171C), 0);
    lv_obj_center(l);
    return r;
}

static void *show_cb(void *arg)
{
    const purr_link_prompt_t *p = arg;
    if (s_dlg != NULL) {
        lv_obj_del(s_dlg);
    }
    int sw = (int)lv_display_get_horizontal_resolution(NULL), sh = (int)lv_display_get_vertical_resolution(NULL), top = W10M_STATUS_H;
    s_dlg = lv_obj_create(lv_layer_top());                           /* white, under the shell's strip, as the iPod Video drafts show it */
    lv_obj_remove_style_all(s_dlg);
    lv_obj_set_size(s_dlg, sw, sh - top);
    lv_obj_set_pos(s_dlg, 0, top);
    lv_obj_set_style_bg_color(s_dlg, lv_color_white(), 0);
    lv_obj_set_style_bg_opa(s_dlg, LV_OPA_COVER, 0);
    lv_obj_clear_flag(s_dlg, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(s_dlg, LV_OBJ_FLAG_CLICKABLE);                   /* nothing under it can be touched while the question is open */

    char line[64];
    snprintf(line, sizeof(line), "Pair with %s?", p->name);
    lv_obj_t *t = lv_label_create(s_dlg);
    lv_label_set_text(t, line);
    lv_obj_set_style_text_font(t, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(t, lv_color_hex(0x15171C), 0);
    lv_obj_align(t, LV_ALIGN_TOP_MID, 0, 22);

    char code[16];
    if (p->code >= 0) {
        snprintf(code, sizeof(code), "%03d %03d", p->code / 1000, p->code % 1000);
    } else {
        snprintf(code, sizeof(code), "...");
    }
    lv_obj_t *c = lv_label_create(s_dlg);
    lv_label_set_text(c, code);
    lv_obj_set_style_text_font(c, &lv_font_montserrat_40, 0);
    lv_obj_set_style_text_color(c, lv_color_hex(0x15171C), 0);
    lv_obj_set_style_text_letter_space(c, 3, 0);                     /* the digits are what the person compares */
    lv_obj_align(c, LV_ALIGN_TOP_MID, 0, 62);

    lv_obj_t *n = lv_label_create(s_dlg);
    lv_label_set_text(n, p->code >= 0 ? "The same six digits must show on the other device." : "Waiting for the other device...");
    lv_obj_set_style_text_font(n, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(n, lv_color_hex(0x4A515D), 0);
    lv_obj_align(n, LV_ALIGN_TOP_MID, 0, 122);

    int rh = 27, hh = sh - top;
    if (p->code >= 0) {                                              /* before the digits are known there is only Cancel */
        dlg_row(s_dlg, "Pair", 1, hh - 2 * rh, sw, rh, 1);
        dlg_row(s_dlg, "Cancel", 0, hh - rh, sw, rh, 0);
    } else {
        dlg_row(s_dlg, "Cancel", 0, hh - rh, sw, rh, 0);
    }
    memcpy(s_dlg_id, p->id, 8);
    s_dlg_code = p->code;
    return NULL;
}

static void *hide_cb(void *arg)
{
    (void)arg;
    if (s_dlg != NULL) {
        lv_obj_del(s_dlg);
        s_dlg = NULL;
    }
    return NULL;
}

/* ---------------------------------------------------------------- the pump */

#else
/* ---------------------------------------------------------------- the pairing question, on a board with a small screen and one button (the Heltec V3 node) */

static volatile int s_setup_want;           /* purr_link_setup_mode(): applied to the driver as soon as there is one */
static int s_setup_applied;

void purr_link_setup_mode(int on)
{
    s_setup_want = on ? 1 : 0;
    s_setup_applied = 0;
}

int purr_link_setup_active(void) { return s_setup_want; }

extern int purr_node_console_on;                                  /* purr_node_logo.c */

static void say(const char *line)
{
    static int con_on;
    if (!con_on) {                                              /* the console takes the screen over from the boot logo, the first time something is said */
        const purr_display_v2_t *d = purr_kernel_display();
        if (d != NULL) {
            purr_console_init(d);
            con_on = 1;
            purr_node_console_on = 1;
        }
    }
    for (const char *c = line; *c; c++) {
        purr_console_put(NULL, *c);
    }
    purr_console_put(NULL, '\n');
    purr_console_flush();
}

/* The one button (PRG): a short press says yes, a press held for two seconds says no. Waits up to `ms` for a press; 1 yes, 0 no, -1 nothing. */
static int button_answer(int ms)
{
    int pin = purr_board()->btn_boot_pin;
    if (pin == PURR_PIN_NONE) {
        return -1;
    }
    for (int t = 0; t < ms; t += 20) {
        if (gpio_get_level((gpio_num_t)pin) == 0) {
            int held = 0;
            while (gpio_get_level((gpio_num_t)pin) == 0 && held < 3000) {
                vTaskDelay(pdMS_TO_TICKS(20));
                held += 20;
            }
            return held >= 2000 ? 0 : 1;
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    return -1;
}

static void headless_prompt(const purr_link_prompt_t *p)
{
    static uint8_t shown_id[8];
    static int shown_code = -2, answered;
    if (p->code < 0) {
        return;                                                 /* the digits are not known yet */
    }
    if (memcmp(shown_id, p->id, 8) != 0 || shown_code != p->code) {
        memcpy(shown_id, p->id, 8);
        shown_code = p->code;
        answered = 0;
        char l[48];
        say("Pair with:");
        snprintf(l, sizeof(l), "%.16s", p->name);
        say(l);
        snprintf(l, sizeof(l), "code %03d %03d", p->code / 1000, p->code % 1000);
        say(l);
        say("PRG: yes. Hold 2 s: no");
    }
    if (answered) {
        return;
    }
    int a = button_answer(40);
    if (a >= 0 && take()) {
        s_ops->answer(s_h, a);
        give();
        answered = 1;
        say(a ? "paired (yes)" : "refused");
    }
}
#endif

static void link_task(void *arg)
{
    (void)arg;
    uint32_t last_notice = 0;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(30));
        if (!take()) {
            vTaskDelay(pdMS_TO_TICKS(500));                 /* no driver (yet): look again in a moment */
            continue;
        }
        uint32_t now = (uint32_t)(xTaskGetTickCount() * portTICK_PERIOD_MS);
        s_ops->tick(s_h, now);
#if !CONFIG_PURR_BOARD_COLOR_LCD
        if (s_setup_want && !s_setup_applied) {
            s_ops->option(s_h, PURR_LINK_OPT_SETUP, 1);
            esp_wifi_set_channel(1, WIFI_SECOND_CHAN_NONE);     /* the channel setup is found on: a node and the device that sets it up meet on channel 1, not on a router's */
            s_setup_applied = 1;
        }
#endif
        purr_link_prompt_t p;
        memset(&p, 0, sizeof(p));
        int has = s_ops->prompt(s_h, &p);
        char note[64] = "";
        int got_note = 0;
        if (now - last_notice > 2000) {
            last_notice = now;
            got_note = s_ops->notice(s_h, note);
        }
        give();

#if CONFIG_PURR_BOARD_COLOR_LCD
        if (has && p.kind == PURR_LINK_PROMPT_PAIR) {
            if (!s_dlg_shown || memcmp(s_dlg_id, p.id, 8) != 0 || p.code != s_dlg_code) {
                s_dlg_shown = 1;
                purr_ui_service_run(show_cb, &p, NULL);
            }
        } else if (s_dlg_shown && s_dlg != NULL) {
            /* the question is gone (the other person said no, or it timed out) */
            purr_ui_service_run(hide_cb, NULL, NULL);
            s_dlg_shown = 0;
        }
#else
        if (has && p.kind == PURR_LINK_PROMPT_PAIR) {
            headless_prompt(&p);
        }
        purr_node_setup_poll();
#endif
#if CONFIG_PURR_BOARD_COLOR_LCD
        if (got_note > 0) {
            purr_shell_notify("Wi-Fi added", note);
        }
#else
        (void)got_note;
#endif
    }
}

/* The pump is a task with a 6 KB internal stack, and on a board with no proximity driver (the T-Deck Plus has none) it would do nothing for ever. It is created when there is a driver to pump:
 * at purr_link_start() if one is bound already, otherwise when one binds (purr_driver_bound, below). 2026-12-18: the first 6 KB handed back to the 18 KB of internal RAM the owner saw free. */
static portMUX_TYPE s_spawn_mux = portMUX_INITIALIZER_UNLOCKED;
static int s_wanted;
static int s_spawned;

static void spawn_pump(void)
{
    int go = 0;
    taskENTER_CRITICAL(&s_spawn_mux);
    if (!s_spawned) {
        s_spawned = 1;
        go = 1;
    }
    taskEXIT_CRITICAL(&s_spawn_mux);
    if (go) {
        /* An internal stack, not PSRAM: the driver saves its pairings to NVS from this task, and a flash write turns the cache off, which a PSRAM stack cannot survive (found on the device, 2026-11-25). */
        if (xTaskCreate(link_task, "purr_link", 6144, NULL, 3, NULL) != pdPASS) {
            s_spawned = 0;
        }
    }
}

void purr_link_start(void)
{
    if (s_lock == NULL) {
        s_lock = xSemaphoreCreateMutex();
    }
    s_wanted = 1;
    if (purr_class_ops(PURR_DRV_CLASS_LINK, NULL) != NULL) {
        spawn_pump();
    }
}

void purr_driver_bound(const purr_driver_t *drv)
{
    if (s_wanted && purr_driver_class_id(drv) == PURR_DRV_CLASS_LINK) {
        spawn_pump();
    }
}
