/* purr_share_rx.c - an app handed over by a paired device (plan1.md "Status 2026-12-23", the frames in coreos purr_share.h).
 *
 * Nothing is taken unless a person opened it (Settings, Connectivity, "Receive an app"), for two minutes. The package is checked by the Store's installer (purr_apps_check_shared:
 * never unsigned, the right chip, not older than what is installed), then a person says yes to the name and signer it carries, and only then is it installed for the signed-in
 * user. One transfer at a time. Called from the link task (purr_link.c); the question is drawn on the UI task; checking and installing run on a task of their own, whose stack
 * is in internal RAM (signature and flash work). */
#include "sdkconfig.h"

#if CONFIG_PURR_PROFILE_FULL

#include <stdio.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lvgl.h"

#include "commands.h"
#include "services/accounts.h"
#include "purr_link.h"
#include "purr_rd_host.h"
#include "purr_px_pair.h"
#include "purr_share.h"
#include "purr_share_rx.h"
#include "purr_shell.h"
#include "purr_ui_core.h"
#include "purr_ui_service.h"
#include "purr_ui_theme.h"

static const char *TAG = "share";

#define OPEN_MAX_S   600
#define SHARE_MAX    (512u * 1024u)    /* the largest package taken (the installer's own buffer) */
#define ASK_WAIT_MS  60000u
#define DLG_ARM_MS   700               /* a tap already on its way is not an approval */
#define WORKER_STACK 12288

typedef enum { SH_NONE = 0, SH_CHECK, SH_ASK, SH_INSTALL } stage_t;

static purr_share_rx_t s_rx;
static uint8_t s_session;              /* the sender's session it was accepted in */
static volatile int s_stale;           /* just opened: what was waiting unread from before is not an offer to this opening */
static uint8_t *s_buf;                 /* PSRAM: the package as it arrives, kept until it is installed or dropped */
static stage_t s_stage;
static volatile uint32_t s_open_until;  /* milliseconds; 0: closed (set from the UI task) */
static uint32_t s_asked_at;
static volatile int s_answer;          /* 0 none yet, 1 yes, -1 no (set on the UI task) */
static volatile int s_working;         /* the worker task is using s_buf */
static int s_rc;
static char s_why[64];
static purr_app_entry_t s_info;
static char s_from[20];
static lv_obj_t *s_dlg;
static uint32_t s_dlg_since;

static uint32_t now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

void purr_share_open(int seconds)
{
    if (seconds <= 0) {
        s_open_until = 0;
        return;
    }
    uint32_t until = now_ms() + (uint32_t)(seconds > OPEN_MAX_S ? OPEN_MAX_S : seconds) * 1000u;
    if (purr_share_open_left() == 0) {
        s_stale = 1;
    }
    s_open_until = until != 0 ? until : 1;
}

int purr_share_open_left(void)
{
    uint32_t until = s_open_until;
    if (until == 0) {
        return 0;
    }
    int32_t left = (int32_t)(until - now_ms());
    return left > 0 ? (int)((left + 999) / 1000) : 0;
}

int purr_share_listening(void)
{
    return purr_share_open_left() > 0 || s_rx.state != PURR_SHARE_RX_IDLE || s_working;
}

static void reply(const uint8_t id[8], uint8_t type, uint8_t code, const char *text)
{
    uint8_t out[80];
    int n = purr_share_reply_put(type, code, text, out, sizeof(out));
    for (int i = 0; n > 0 && i < 50 && purr_link_send(id, PURR_PX_CH_SHARE, out, (size_t)n) != 0; i++) {
        purr_link_pump();                                   /* the queue still holds the last one: wait for it to be taken */
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}

static void note(const char *title, const char *text)
{
    ESP_LOGI(TAG, "%s: %s", title, text);
    purr_shell_notify(title, text);
}

/* ---------------------------------------------------------------- the question */

static const char *signer_text(uint8_t role)
{
    switch (role) {
    case PURR_ROLE_BOOT:
    case PURR_ROLE_SYSTEM:    return "Signed by PurrOS.";
    case PURR_ROLE_OWNER:     return "Signed with your own key.";
    case PURR_ROLE_DEVELOPER: return "Signed with a developer key.";
    case PURR_ROLE_VENDOR:    return "Signed by its maker.";
    default:                  return "Signed.";
    }
}

static void answer_cb(lv_event_t *e)
{
    int yes = (int)(intptr_t)lv_event_get_user_data(e);
    if (yes && (lv_tick_elaps(s_dlg_since) < DLG_ARM_MS || purr_rd_refused_remote(e))) {
        return;                                             /* a paired display may look, but installing is approved on the device */
    }
    s_answer = yes ? 1 : -1;
}

static void row(lv_obj_t *parent, const char *text, int primary, int y, int w, int h, int answer)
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
}

static lv_obj_t *line(const char *text, const lv_font_t *font, uint32_t color, int y, int w)
{
    lv_obj_t *l = lv_label_create(s_dlg);
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(l, w);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_text(l, text);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
    lv_obj_align(l, LV_ALIGN_TOP_MID, 0, y);
    return l;
}

/* the same look as the pairing question (purr_link.c) */
static void *show_cb(void *arg)
{
    (void)arg;
    if (s_dlg != NULL) {
        lv_obj_del(s_dlg);
    }
    int sw = (int)lv_display_get_horizontal_resolution(NULL), sh = (int)lv_display_get_vertical_resolution(NULL), top = W10M_STATUS_H;
    s_dlg = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(s_dlg);
    lv_obj_set_size(s_dlg, sw, sh - top);
    lv_obj_set_pos(s_dlg, 0, top);
    lv_obj_set_style_bg_color(s_dlg, lv_color_white(), 0);
    lv_obj_set_style_bg_opa(s_dlg, LV_OPA_COVER, 0);
    lv_obj_clear_flag(s_dlg, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(s_dlg, LV_OBJ_FLAG_CLICKABLE);                  /* nothing under it can be touched while it is open */

    char t[64];
    const char *kind = s_rx.offer.kind == PURR_SHARE_KIND_THEME ? "the theme " : s_rx.offer.kind == PURR_SHARE_KIND_DRIVER ? "the driver " : "";
    snprintf(t, sizeof(t), "Install %s%s?", kind, s_info.name);
    line(t, &lv_font_montserrat_16, 0x15171C, 22, sw - 16);
    snprintf(t, sizeof(t), "Version %s, %u KB", s_info.version, (unsigned)((s_info.size + 1023) / 1024));
    line(t, &lv_font_montserrat_14, 0x15171C, 58, sw - 16);
    snprintf(t, sizeof(t), "From %s", s_from);
    line(t, &lv_font_montserrat_12, 0x4A515D, 92, sw - 16);
    line(signer_text(s_info.signer_role), &lv_font_montserrat_12, 0x4A515D, 112, sw - 16);
    if (s_rx.offer.kind == PURR_SHARE_KIND_DRIVER) {
        line("A driver runs inside the system.", &lv_font_montserrat_12, 0xB05021, 132, sw - 16);
    }

    int rh = 27, hh = sh - top;
    row(s_dlg, "Install", 1, hh - 2 * rh, sw, rh, 1);
    row(s_dlg, "Cancel", 0, hh - rh, sw, rh, 0);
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

/* ---------------------------------------------------------------- the transfer */

static void finish(void)
{
    if (s_stage == SH_ASK) {
        purr_ui_service_run(hide_cb, NULL, NULL);
    }
    heap_caps_free(s_buf);
    s_buf = NULL;
    s_stage = SH_NONE;
    s_answer = 0;
    purr_share_rx_reset(&s_rx);
}

static void worker(void *arg)
{
    if ((stage_t)(intptr_t)arg == SH_CHECK) {
        s_rc = purr_share_check(s_rx.offer.kind, s_buf, s_rx.got, &s_info, s_why, sizeof(s_why));
    } else {
        s_rc = purr_share_install(s_rx.offer.kind, s_buf, s_rx.got, s_from, s_why, sizeof(s_why));
    }
    __sync_synchronize();                                   /* the results are written before the link task is told (it runs on either core) */
    s_working = 0;
    vTaskDelete(NULL);
}

static int start_work(stage_t stage)
{
    s_stage = stage;
    s_working = 1;
    if (xTaskCreate(worker, "share", WORKER_STACK, (void *)(intptr_t)stage, 3, NULL) != pdPASS) {
        s_working = 0;
        return -1;
    }
    return 0;
}

/* the sender's name, for what is shown */
static void name_of(const uint8_t id[8])
{
    static purr_link_peer_t pr[8];                         /* only the link task comes here */
    int n = purr_link_paired(pr, 8);
    snprintf(s_from, sizeof(s_from), "a paired device");
    for (int i = 0; i < n && i < 8; i++) {
        if (memcmp(pr[i].id, id, 8) == 0 && pr[i].name[0] != '\0') {
            snprintf(s_from, sizeof(s_from), "%s", pr[i].name);
        }
    }
}

static void offered(const uint8_t id[8], uint8_t session)
{
    const char *why = NULL;
    uint8_t code = PURR_SHARE_REFUSED;
    heap_caps_free(s_buf);                                  /* an unfinished one of the same device, if any */
    s_buf = NULL;
    if (purr_share_open_left() <= 0) {
        why = "not waiting for one: open Receive an app on the device";
    } else if (w10m_is_locked()) {
        why = "the device is locked";
    } else if (s_rx.offer.kind < PURR_SHARE_KIND_APP || s_rx.offer.kind > PURR_SHARE_KIND_DRIVER) {
        why = "this device takes apps, themes and drivers";
    } else if (s_rx.offer.kind != PURR_SHARE_KIND_APP && !is_admin()) {
        why = "only an administrator can receive that";
    } else {
        s_buf = heap_caps_malloc(s_rx.offer.size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (s_buf == NULL) {
            why = "not enough memory";
            code = PURR_SHARE_FAILED;
        }
    }
    if (why != NULL) {
        reply(id, PURR_SHARE_ANSWER, code, why);
        purr_share_rx_reset(&s_rx);
        return;
    }
    name_of(id);
    s_session = session;
    purr_share_rx_accept(&s_rx, now_ms());
    reply(id, PURR_SHARE_ANSWER, PURR_SHARE_OK, "");
    char t[64];
    snprintf(t, sizeof(t), "%s from %s", s_rx.offer.name, s_from);
    note("Receiving", t);
}

void purr_share_session(const uint8_t id[8], uint8_t session)
{
    if (s_rx.state == PURR_SHARE_RX_DATA && !s_working && memcmp(s_rx.peer, id, 8) == 0 && session != s_session) {
        finish();                                           /* its connection is gone: what was arriving with it */
    }
}

void purr_share_drained(void)
{
    s_stale = 0;
}

void purr_share_message(const uint8_t id[8], uint8_t session, const uint8_t *msg, int len)
{
    if (len < 1 || s_stale) {
        return;
    }
    if (s_working) {                                        /* the package is being checked or installed: nothing changes it now */
        if (msg[0] == PURR_SHARE_OFFER) {
            reply(id, PURR_SHARE_ANSWER, PURR_SHARE_BUSY, "another one is being installed");
        }
        return;
    }
    switch (purr_share_rx_feed(&s_rx, id, msg, len, SHARE_MAX, s_buf, now_ms())) {
    case PURR_SHARE_EV_OFFER:
        offered(id, session);
        break;
    case PURR_SHARE_EV_BUSY:
        reply(id, PURR_SHARE_ANSWER, PURR_SHARE_BUSY, "another one is on its way");
        break;
    case PURR_SHARE_EV_TOO_BIG:
        reply(id, PURR_SHARE_ANSWER, PURR_SHARE_TOO_BIG, "too big: 512 KB at most");
        break;
    case PURR_SHARE_EV_COMPLETE:
        if (start_work(SH_CHECK) != 0) {
            reply(id, PURR_SHARE_RESULT, PURR_SHARE_FAILED, "not enough memory");
            finish();
        }
        break;
    case PURR_SHARE_EV_ENDED:
        note("Not received", "The transfer was stopped.");
        finish();
        break;
    default:
        break;
    }
}

static void refused(uint8_t code, const char *why)
{
    reply(s_rx.peer, PURR_SHARE_RESULT, code, why);
    note("Not installed", why);
    finish();
}

void purr_share_poll(void)
{
    uint32_t now = now_ms();
    if (s_open_until != 0 && s_rx.state == PURR_SHARE_RX_IDLE && purr_share_open_left() <= 0) {
        s_open_until = 0;
    }
    if (purr_share_rx_timed_out(&s_rx, now)) {
        refused(PURR_SHARE_FAILED, "it stopped arriving");
        return;
    }
    if (s_working) {
        return;
    }
    if (s_stage == SH_CHECK) {
        if (s_rc != 0) {
            refused(PURR_SHARE_REFUSED, s_why);
        } else if (w10m_is_locked()) {
            refused(PURR_SHARE_REFUSED, "the device is locked");
        } else {
            s_stage = SH_ASK;
            s_answer = 0;
            s_asked_at = now;
            purr_ui_service_run(show_cb, NULL, NULL);
        }
    } else if (s_stage == SH_ASK) {
        if (w10m_is_locked() || s_answer < 0 || (s_answer == 0 && now - s_asked_at >= ASK_WAIT_MS)) {
            s_open_until = 0;                               /* no is no: nothing more is taken until it is opened again */
            refused(PURR_SHARE_REFUSED, w10m_is_locked() ? "the device was locked" : s_answer < 0 ? "declined on the device" : "nobody answered");
        } else if (s_answer > 0) {
            purr_ui_service_run(hide_cb, NULL, NULL);
            if (start_work(SH_INSTALL) != 0) {
                refused(PURR_SHARE_FAILED, "not enough memory");
            }
        }
    } else if (s_stage == SH_INSTALL) {
        if (s_rc != 0) {
            refused(PURR_SHARE_FAILED, s_why);
        } else {
            reply(s_rx.peer, PURR_SHARE_RESULT, PURR_SHARE_OK, "installed");
            char t[96];
            snprintf(t, sizeof(t), "%s %s%s", s_info.name, s_info.version,
                     s_rx.offer.kind == PURR_SHARE_KIND_THEME ? ". Choose it in Settings, Display." :
                     s_rx.offer.kind == PURR_SHARE_KIND_DRIVER ? ". It loads after a restart." : "");
            note("Installed", t);
            s_open_until = 0;                               /* one app per opening */
            finish();
            w10m_apps_changed_post();                       /* its icon appears without a restart */
        }
    }
}

#endif
