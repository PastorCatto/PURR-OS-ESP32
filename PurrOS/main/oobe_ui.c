/* oobe_ui.c - see oobe_ui.h. */
#include "oobe_ui.h"
#include <string.h>

#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sdkconfig.h"

#if CONFIG_PURR_BOARD_COLOR_LCD

#include "lvgl.h"

#include "oobe_job.h"
#include "purr_lvgl.h"
#include "purr_ui_service.h"
#if CONFIG_PURR_TUI_FINISHING
#include "purr_bk.h"
#include "purr_finish.h"
#include "purr_tui_dev.h"
#endif
#if CONFIG_PURR_BOARD_PLAYTIME
#include "purr_tp_priv.h"
#endif
#include "purr_ui_theme.h"

static const char *TAG = "oobe";

int oobe_ui_available(void) { return 1; }

typedef struct {
    int part, start_page;
    const purr_oobe_ops_t *ops;
} start_t;

static void *build_cb(void *arg)
{
    start_t *s = arg;
#if CONFIG_PURR_SHELL_HOLO
    purr_theme_set_skin(PURR_SKIN_ANDROID);         /* the built-in shell is the 4.4 (Holo) one: the wizard wears the same look, not the Froyo default (owner, 2026-12-21) */
    purr_theme_set_holo_look(1);
#endif
    purr_theme_init();                              /* the same theme as the shell and Settings */
    purr_oobe_start(s->part, s->ops, s->start_page);
#if CONFIG_PURR_BOARD_PLAYTIME
    tp_nav_init();                                  /* the d-pad: purr_lvgl_init() installed the key hook; this starts the highlight */
#endif
    return NULL;
}

/* The wizard asks for its page's text boxes to receive the hardware keyboard. */
static void use_keypad(void *group)
{
    lv_indev_t *kb = (lv_indev_t *)purr_lvgl_keypad();
    if (kb != NULL) {
        lv_indev_set_group(kb, (lv_group_t *)group);
    }
}

/* The LVGL setup wizard. host = 1: this task then runs the install jobs (oobe_job_host_run) and does not return; 0 when another task already does. */
static int lvgl_run(int part, const purr_oobe_ops_t *ops, int start_page, int host)
{
    if (purr_lvgl_init() != ESP_OK) {
        ESP_LOGW(TAG, "LVGL did not start; staying with the text screens");
        return -1;
    }
    static purr_oobe_ops_t s_ops;
    s_ops = *ops;
    s_ops.use_keypad = use_keypad;
    start_t s = {part, start_page, &s_ops};
    if (purr_ui_service_run(build_cb, &s, NULL) != ESP_OK) {
        return -1;
    }
    ESP_LOGI(TAG, "setup wizard part %d is up; internal RAM free %u bytes, largest block %u", part,
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
    if (host) {
        oobe_job_host_run();                        /* the main task has nothing else to do: it runs the install jobs */
    }
    return 0;
}

#if CONFIG_PURR_TUI_FINISHING
/* The second stage in the loader's look: one text-UI dialog over the install job. The job runs on the main task (oobe_job_host_run), the screen on a task of its own,
 * as in the loader. When the install needs a network, Broken Kitty's Wi-Fi screens take the dialog's place, as they do in KittenOS; when it fails otherwise, Enter
 * tries again. It stays in the text UI all the way, and restarts the device when the install has ended well. */
typedef struct {
    purr_finish_t f;
    purr_bk_t net;                      /* Broken Kitty's Wi-Fi screens, while in_net */
    int in_net;
    int net_offered;                    /* they came up by themselves for this attempt: if left, only Enter brings them back */
    const purr_oobe_ops_t *ops;
} fin_t;
static EXT_RAM_BSS_ATTR fin_t s_fin;

static int fin_poll(void *c, char *msg, size_t cap)
{
    fin_t *x = c;
    return x->ops->background != NULL ? x->ops->background(msg, cap) : -2;
}

static int fin_wants_net(const fin_t *x) { return x->ops->need_wifi != NULL && x->ops->need_wifi(); }

/* Broken Kitty's Wi-Fi screens, on the wizard's own scan and connect jobs. */
static int net_wired(void *c) { (void)c; return 0; }
static const char *net_reason(void *c) { (void)c; return NULL; }

static int net_scan_results(void *c, purr_bk_ap_t *out, int max)
{
    static EXT_RAM_BSS_ATTR purr_oobe_ap_t ap[PURR_BK_MAX_AP];
    int n = ((fin_t *)c)->ops->scan_results(ap, max < PURR_BK_MAX_AP ? max : PURR_BK_MAX_AP);
    for (int i = 0; i < n; i++) {
        memcpy(out[i].ssid, ap[i].ssid, sizeof(out[i].ssid));
        out[i].ssid[sizeof(out[i].ssid) - 1] = '\0';
        out[i].rssi = ap[i].rssi;
        out[i].secure = ap[i].secure;
    }
    return n;
}

static int net_job_start(void *c, purr_bk_job_t kind, const char *a, const char *b)
{
    if (kind != PURR_BK_JOB_SCAN && kind != PURR_BK_JOB_CONNECT) {
        return -1;                      /* nothing else is offered from here */
    }
    return ((fin_t *)c)->ops->job_start(kind == PURR_BK_JOB_SCAN ? PURR_OOBE_JOB_SCAN : PURR_OOBE_JOB_CONNECT, a, b);
}

static int net_job_poll(void *c, purr_bk_job_t kind, char *msg, size_t cap, int *per_mille)
{
    return ((fin_t *)c)->ops->job_poll(kind == PURR_BK_JOB_SCAN ? PURR_OOBE_JOB_SCAN : PURR_OOBE_JOB_CONNECT, msg, cap, per_mille);
}

static const purr_bk_ops_t k_net_ops = {
    .reason = net_reason, .wired = net_wired, .scan_results = net_scan_results, .job_start = net_job_start, .job_poll = net_job_poll,
};

static void fin_show(fin_t *x)          /* the progress dialog, watching the install from its start */
{
    purr_finish_init(&x->f, &purr_bk_style_dos, fin_poll, x, purr_tui_dev_small());
    x->in_net = 0;
    x->net_offered = 0;
}

static void net_open(fin_t *x)
{
    purr_bk_init(&x->net, &k_net_ops, x, &purr_bk_style_dos, purr_tui_dev_cols(), purr_tui_dev_rows(), purr_tui_dev_small());
    x->net.app_title = "PURR OS";
    purr_bk_open_wifi(&x->net);
    x->in_net = 1;
}

static void net_check(fin_t *x)
{
    if (x->net.screen == PURR_BK_DONE) {            /* connected: the connect job has started the install again */
        fin_show(x);
    } else if (x->net.exited) {
        x->in_net = 0;                              /* back to "did not finish": Enter asks for a network again */
    }
}

static void fin_draw(void *c, purr_tui_t *t)
{
    fin_t *x = c;
    if (x->in_net) {
        purr_bk_draw(&x->net, t);
    } else {
        purr_finish_draw(&x->f, t);
    }
}

static void fin_event(void *c, const purr_tui_event_t *ev)
{
    fin_t *x = c;
    if (x->in_net) {
        purr_bk_event(&x->net, ev);
        net_check(x);
        return;
    }
    int press = (ev->type == PURR_TUI_EV_KEY && ev->key == PURR_TUI_K_ENTER) || ev->type == PURR_TUI_EV_PTR_UP;
    if (!press || purr_finish_state(&x->f) != PURR_FINISH_FAILED) {
        return;
    }
    if (fin_wants_net(x)) {
        net_open(x);
    } else if (x->ops->retry != NULL) {
        x->ops->retry();
        fin_show(x);
    }
}

static void fin_tick(void *c, uint32_t dt_ms)
{
    fin_t *x = c;
    if (x->in_net) {
        purr_bk_tick(&x->net, dt_ms);
        net_check(x);
        return;
    }
    purr_finish_tick(&x->f, dt_ms);
    if (purr_finish_state(&x->f) == PURR_FINISH_FAILED) {
        x->f.hint = fin_wants_net(x) ? "Enter: choose Wi-Fi" : "Enter: try again";
        if (!x->net_offered && fin_wants_net(x)) {
            x->net_offered = 1;
            net_open(x);
        }
    }
}

static int fin_done(void *c)
{
    fin_t *x = c;
    return !x->in_net && purr_finish_state(&x->f) == PURR_FINISH_OK;
}

static void fin_task(void *arg)
{
    fin_t *x = arg;
    const purr_tui_dev_screen_t scr = {fin_draw, fin_event, fin_tick, fin_done, x};
    purr_tui_dev_run(&scr);             /* returns once the install is done */
    vTaskDelay(pdMS_TO_TICKS(800));     /* the full bar is seen */
    x->ops->finish();
    vTaskDelete(NULL);
}
#endif

int oobe_ui_run(int part, const purr_oobe_ops_t *ops, int start_page)
{
#if CONFIG_PURR_TUI_FINISHING
    if (part == PURR_OOBE_PART_FINISHING && purr_tui_dev_open(0) == 0) {
        s_fin.ops = ops;
        fin_show(&s_fin);
        if (xTaskCreatePinnedToCore(fin_task, "fin-ui", 8192, &s_fin, 4, NULL, 1) == pdPASS) {
            oobe_job_host_run();                        /* the main task runs the install jobs; never returns */
        }
    }
#endif
    return lvgl_run(part, ops, start_page, 1);
}

#else  /* not a colour T-Deck */

int oobe_ui_available(void) { return 0; }
int oobe_ui_run(int part, const purr_oobe_ops_t *ops, int start_page) { (void)part; (void)ops; (void)start_page; return -1; }

#endif
