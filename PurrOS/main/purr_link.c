/* purr_link.c - see purr_link.h. */
#include "purr_link.h"
#include "purr_node_update.h"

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
#include "purr_settings.h"
#if CONFIG_PURR_BOARD_COLOR_LCD
#include "purr_rd_host.h"                 /* the pairing dialog refuses a connected screen (minimal profile too) */
#endif
#if CONFIG_PURR_BOARD_COLOR_LCD && CONFIG_PURR_PROFILE_FULL
#include "esp_heap_caps.h"
#include "purr_node_term.h"
#include "purr_prox.h"
#include "purr_px_pair.h"
#include "purr_rdterm.h"
#include "purr_share.h"
#include "purr_share_rx.h"
#include "purr_share_tx.h"
#define PURR_LINK_INBOX 1           /* a device with a screen reads the sessions' messages first: a shell (the network shell's rules) and apps handed over (purr_share_rx.c) */
#endif
#if CONFIG_PURR_BOARD_COLOR_LCD
#include "purr_shell.h"
#include "purr_ui_service.h"
#include "purr_ui_core.h"
#include "purr_ui_theme.h"
#include "purr_ui_metrics.h"
#else
#include "driver/gpio.h"
#include "esp_wifi.h"
#include "purr_board.h"
#include "purr_console.h"
#include "purr_display.h"
#include "purr_kernel.h"
#if CONFIG_PURR_EPD_FAST && CONFIG_PURR_PROFILE_FULL
#include "purr_epd_home.h"
#endif
#endif

static const char *TAG = "link";

static SemaphoreHandle_t s_lock;
static const purr_link_ops_t *s_ops;
static void *s_h;
static volatile int s_rename;       /* the saved name may differ from the one the driver shows: the pump hands it over */

void purr_link_rename(void)
{
    s_rename = 1;
}

/* The driver, found by class each time it might have changed (it can be loaded after boot, or replaced by an update). */
static int find_driver(void)
{
    void *h = NULL;
    const purr_link_ops_t *ops = purr_class_ops(PURR_DRV_CLASS_LINK, &h);
    if (ops != s_ops || h != s_h) {
        s_ops = ops;
        s_h = h;
        if (ops != NULL) {
            s_rename = 1;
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

int purr_link_answer(int yes)
{
    int taken = 0;
    if (take()) {
        taken = s_ops->answer(s_h, yes) == 0;
        give();
    }
    return taken;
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
#if PURR_LINK_INBOX
/* The driver hands each session's messages out one at a time to whoever reads. The shell's requests are taken by the kernel (only while remote.shell is on), and so is the
 * share channel (while the shell is on or "Receive an app" is open); anything else it reads on the way is held here for the app it was meant for, which gets it first. One is held at a time; one nobody takes for 5 s is dropped. Under the link's lock. */
#define HELD_MAX_AGE_MS 5000
static struct { int used; uint8_t id[8]; uint8_t ch; int len; uint32_t at; } s_held;
static uint8_t *s_held_buf, *s_rx_buf;          /* PURR_PX_MSG_MAX each, in PSRAM, made when the shell is first on */

static void held_drop(void)
{
    if (s_held.used) {
        memset(s_held_buf, 0, (size_t)s_held.len);
        s_held.used = 0;
    }
}
#endif

int purr_link_recv(const uint8_t id[8], uint8_t *channel, uint8_t *buf, size_t cap)
{
    if (!take()) {
        return -1;
    }
    int r;
#if PURR_LINK_INBOX
    if (s_held.used && memcmp(s_held.id, id, 8) == 0) {
        r = (size_t)s_held.len <= cap ? s_held.len : -1;        /* as the driver does: too long for the reader is lost */
        if (r > 0) {
            memcpy(buf, s_held_buf, (size_t)r);
            *channel = s_held.ch;
        }
        held_drop();
    } else
#endif
    {
        r = s_ops->recv(s_h, id, channel, buf, cap);
    }
    give();
    return r;
}
void purr_link_pump(void)
{
    if (take()) {
        s_ops->tick(s_h, (uint32_t)(xTaskGetTickCount() * portTICK_PERIOD_MS));
        give();
    }
}
int purr_link_share_wifi(const uint8_t id[8], const char *ssid) { CALL(s_ops->share_wifi(s_h, id, ssid)); }

int purr_link_has_peers(void) { CALL(s_ops->version >= 2 ? s_ops->has_peers(s_h) : 0); }
int purr_link_stream_accept(const uint8_t *hello1, size_t n, uint8_t *hello2, size_t cap, uint8_t peer_id[8]) { CALL(s_ops->version >= 2 ? s_ops->stream_accept(s_h, hello1, n, hello2, cap, peer_id) : -1); }
int purr_link_stream_start(const uint8_t server_id[8], uint8_t *hello1, size_t cap) { CALL(s_ops->version >= 2 ? s_ops->stream_start(s_h, server_id, hello1, cap) : -1); }
int purr_link_stream_finish(int stream, const uint8_t *hello2, size_t n) { CALL(s_ops->version >= 2 ? s_ops->stream_finish(s_h, stream, hello2, n) : -1); }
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
static uint32_t s_dlg_since;                /* when the Pair row went up */
#define DLG_ARM_MS 700                      /* a tap already on its way somewhere else when the question pops up is not an approval */

static void answer_cb(lv_event_t *e)
{
    int yes = (int)(intptr_t)lv_event_get_user_data(e);
    if (yes && (lv_tick_elaps(s_dlg_since) < DLG_ARM_MS || purr_rd_refused_remote(e))) {
        return;                                             /* "Cancel" is taken at once; "Pair" only once it could have been read, and only on the device */
    }
    if (take()) {
        s_ops->answer(s_h, yes);
        if (yes) {
            s_ops->option(s_h, PURR_LINK_OPT_PAIR_WINDOW, 0);   /* one new device per opening */
        }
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
        lv_obj_set_style_border_width(r, PURR_PX(1), 0);
        lv_obj_set_style_border_color(r, lv_color_hex(0xE3E6EA), 0);
        lv_obj_set_style_border_side(r, LV_BORDER_SIDE_TOP | LV_BORDER_SIDE_BOTTOM, 0);
    }
    lv_obj_add_flag(r, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_clear_flag(r, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(r, answer_cb, LV_EVENT_CLICKED, (void *)(intptr_t)answer);
    lv_obj_t *l = lv_label_create(r);
    lv_label_set_text(l, text);
    lv_obj_set_style_text_font(l, PURR_FONT(14), 0);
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
    lv_obj_set_style_text_font(t, PURR_FONT(16), 0);
    lv_obj_set_style_text_color(t, lv_color_hex(0x15171C), 0);
    lv_obj_align(t, LV_ALIGN_TOP_MID, 0, PURR_PX(22));

    char code[16];
    if (p->code >= 0) {
        snprintf(code, sizeof(code), "%03d %03d", p->code / 1000, p->code % 1000);
    } else {
        snprintf(code, sizeof(code), "...");
    }
    lv_obj_t *c = lv_label_create(s_dlg);
    lv_label_set_text(c, code);
    lv_obj_set_style_text_font(c, PURR_FONT(40), 0);
    lv_obj_set_style_text_color(c, lv_color_hex(0x15171C), 0);
    lv_obj_set_style_text_letter_space(c, PURR_PX(3), 0);                     /* the digits are what the person compares */
    lv_obj_align(c, LV_ALIGN_TOP_MID, 0, PURR_PX(62));

    lv_obj_t *n = lv_label_create(s_dlg);
    lv_label_set_text(n, p->code >= 0 ? "The same six digits must show on the other device." : "Waiting for the other device...");
    lv_obj_set_style_text_font(n, PURR_FONT(12), 0);
    lv_obj_set_style_text_color(n, lv_color_hex(0x4A515D), 0);
    lv_obj_align(n, LV_ALIGN_TOP_MID, 0, PURR_PX(122));

    int rh = PURR_PX(27), hh = sh - top;
    if (p->code >= 0) {                                              /* before the digits are known there is only Cancel */
        dlg_row(s_dlg, "Pair", 1, hh - 2 * rh, sw, rh, 1);
        dlg_row(s_dlg, "Cancel", 0, hh - rh, sw, rh, 0);
    } else {
        dlg_row(s_dlg, "Cancel", 0, hh - rh, sw, rh, 0);
    }
    memcpy(s_dlg_id, p->id, 8);
    s_dlg_code = p->code;
    s_dlg_since = lv_tick_get();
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

#if !(CONFIG_PURR_EPD_FAST && CONFIG_PURR_PROFILE_FULL)       /* the e-paper board asks on its home instead (purr_epd_home.c) */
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

#define ASK_ARM_MS 1000     /* a "yes" counts only for a press that begins this long after the digits were shown */

/* The one button (PRG): a short press says yes, a press held for two seconds says no. Waits up to `ms` for a press; 1 yes, 0 no, -1 nothing. A short press counts only if
 * the button has been seen up since the digits went up (`*armed`): the node's shell types with this button, so a press already under way must not approve. "No" always counts. */
static int button_answer(int ms, uint32_t shown_ms, int *armed)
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
            if (held >= 2000) {
                return 0;
            }
            return *armed ? 1 : -1;
        }
        if ((uint32_t)(xTaskGetTickCount() * portTICK_PERIOD_MS) - shown_ms >= ASK_ARM_MS) {
            *armed = 1;
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    return -1;
}

static void headless_prompt(const purr_link_prompt_t *p)
{
    static uint8_t shown_id[8];
    static int shown_code = -2, answered, armed;
    static uint32_t shown_ms;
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
        armed = 0;
        shown_ms = (uint32_t)(xTaskGetTickCount() * portTICK_PERIOD_MS);
    }
    if (answered) {
        return;
    }
    int a = button_answer(40, shown_ms, &armed);
    if (a >= 0 && take()) {
        s_ops->answer(s_h, a);
        if (a) {
            s_ops->option(s_h, PURR_LINK_OPT_PAIR_WINDOW, 0);   /* one new device per opening */
        }
        give();
        answered = 1;
        say(a ? "paired (yes)" : "refused");
    }
}
#endif
#endif

#if PURR_LINK_INBOX
/* Takes the shell's requests and offered apps from the paired devices that have a session, and answers them (purr_node_term.c, purr_share_rx.c). With remote.shell off and
 * nothing waiting to be received, nothing is read. */
static void inbox_poll(uint32_t now)
{
    static uint32_t looked;
    static int on;
    static purr_link_peer_t pr[8];                              /* only the link task runs this; off its small stack */
    if (s_held.used && take()) {                                /* nobody came for it */
        if (s_held.used && now - s_held.at >= HELD_MAX_AGE_MS) {
            held_drop();
        }
        give();
    }
    if (now - looked >= 1000) {                                 /* the setting is a file: once a second is often enough */
        looked = now;
        on = purr_rd_shell_enabled();
    }
    int listening = purr_share_listening();                     /* looked at before reading: see purr_share_drained */
    int sending = purr_share_sending();                         /* its answers come on the same channel */
    if (!on) {
        purr_node_term_drop();                                  /* switching the shell off ends the sign-in */
        if (!listening && !sending) {
            return;
        }
    }
    if (s_rx_buf == NULL) {
        s_held_buf = heap_caps_malloc(PURR_PX_MSG_MAX, MALLOC_CAP_SPIRAM);
        s_rx_buf = s_held_buf != NULL ? heap_caps_malloc(PURR_PX_MSG_MAX, MALLOC_CAP_SPIRAM) : NULL;
        if (s_rx_buf == NULL) {
            heap_caps_free(s_held_buf);
            s_held_buf = NULL;
            return;
        }
    }
    int n = purr_link_paired(pr, 8);
    for (int i = 0; i < n && i < 8; i++) {
        purr_node_term_session(pr[i].id, pr[i].session);        /* a sign-in ends with its session */
        purr_share_session(pr[i].id, pr[i].session);            /* so does a transfer under way */
        if (!pr[i].session || !take()) {
            continue;
        }
        if (s_held.used) {                                      /* something waits for its reader: nothing more is read until it has it */
            give();
            return;
        }
        uint8_t ch = 0;
        int m = s_ops->recv(s_h, pr[i].id, &ch, s_rx_buf, PURR_PX_MSG_MAX);
        int request = on && m > 0 && ch == PURR_PX_CH_TERMINAL && (s_rx_buf[0] == PURR_RDT_LOGIN || s_rx_buf[0] == PURR_RDT_LINE || s_rx_buf[0] == PURR_RDT_CLOSE);
        int share = m > 0 && ch == PURR_PX_CH_SHARE;
        if (m > 0 && !request && !share) {
            memcpy(s_held_buf, s_rx_buf, (size_t)m);
            s_held.used = 1;
            memcpy(s_held.id, pr[i].id, 8);
            s_held.ch = ch;
            s_held.len = m;
            s_held.at = now;
            memset(s_rx_buf, 0, (size_t)m);
        }
        give();
        if (request) {
            purr_node_term_handle(pr[i].id, pr[i].session, s_rx_buf, m);
            memset(s_rx_buf, 0, (size_t)m);                     /* a sign-in carries the password */
        } else if (share && sending && (s_rx_buf[0] == PURR_SHARE_ANSWER || s_rx_buf[0] == PURR_SHARE_RESULT)) {
            purr_share_send_message(pr[i].id, s_rx_buf, m);
        } else if (share) {
            purr_share_message(pr[i].id, pr[i].session, s_rx_buf, m);
        }
    }
    if (listening) {
        purr_share_drained();                                   /* what waited from before the window opened has been read and dropped */
    }
}
#endif

static void link_task(void *arg)
{
    (void)arg;
    uint32_t last_notice = 0;
    for (;;) {
#if CONFIG_PURR_NODE_SERVICE_SESSION
        vTaskDelay(pdMS_TO_TICKS(purr_node_update_busy() ? 10 : 30));   /* an update's pieces are taken one at a time: look again sooner */
#else
        vTaskDelay(pdMS_TO_TICKS(30));
#endif
        char name[32] = "";
        int rename = s_rename;
        if (rename) {
            s_rename = 0;
            purr_settings_kv_get("device.name", name, sizeof(name));    /* outside the lock: it reads the file system */
        }
        if (!take()) {
            s_rename |= rename;
            vTaskDelay(pdMS_TO_TICKS(500));                 /* no driver (yet): look again in a moment */
            continue;
        }
        uint32_t now = (uint32_t)(xTaskGetTickCount() * portTICK_PERIOD_MS);
        s_ops->tick(s_h, now);
        if (rename && s_ops->version >= 3 && s_ops->set_name != NULL) {
            s_ops->set_name(s_h, name);
        }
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
        int ask_here = has && p.kind == PURR_LINK_PROMPT_PAIR;
        static uint8_t waiting_id[8];                       /* the request told about while the device was locked */
        if (ask_here && w10m_is_locked()) {                 /* as on a phone: a locked device lets nobody new in (the question waits for the unlock) */
            if (memcmp(waiting_id, p.id, 8) != 0) {
                memcpy(waiting_id, p.id, 8);
                purr_shell_notify("Pairing request", "Unlock to answer it.");
            }
            ask_here = 0;
        } else if (!has) {
            memset(waiting_id, 0, sizeof(waiting_id));
        }
        if (ask_here) {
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
        int ask = has && p.kind == PURR_LINK_PROMPT_PAIR && p.code >= 0;
        purr_kernel_buttons_claim(ask);                     /* the question takes the buttons: a press must not type into the shell as well */
#if CONFIG_PURR_EPD_FAST && CONFIG_PURR_PROFILE_FULL
        purr_epd_home_prompt(ask ? p.name : NULL, ask ? p.code : -1);      /* the e-paper home owns the screen and the buttons, so it asks */
#else
        if (ask) {
            headless_prompt(&p);
        }
#endif
        purr_node_setup_poll();
#endif
#if PURR_LINK_INBOX
        inbox_poll(now);
        purr_share_poll();
        purr_share_send_step();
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
