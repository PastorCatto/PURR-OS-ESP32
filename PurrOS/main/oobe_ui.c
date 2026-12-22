/* oobe_ui.c - see oobe_ui.h. */
#include "oobe_ui.h"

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
 * as in the loader. When the install ends well the device restarts; when it fails or wants a network the wizard's LVGL page takes over from this task. */
typedef struct {
    purr_finish_t f;
    const purr_oobe_ops_t *ops;
    int part;
} fin_t;
static fin_t s_fin;

static int fin_poll(void *c, char *msg, size_t cap)
{
    fin_t *x = c;
    return x->ops->background != NULL ? x->ops->background(msg, cap) : -2;
}
static void fin_draw(void *c, purr_tui_t *t) { purr_finish_draw(&((fin_t *)c)->f, t); }
static void fin_event(void *c, const purr_tui_event_t *ev) { (void)c; (void)ev; }
static void fin_tick(void *c, uint32_t dt_ms) { purr_finish_tick(&((fin_t *)c)->f, dt_ms); }
static int fin_done(void *c) { return purr_finish_state(&((fin_t *)c)->f) != PURR_FINISH_RUNNING; }

static void fin_task(void *arg)
{
    fin_t *x = arg;
    const purr_tui_dev_screen_t scr = {fin_draw, fin_event, fin_tick, fin_done, x};
    purr_tui_dev_run(&scr);
    if (purr_finish_state(&x->f) == PURR_FINISH_OK) {
        vTaskDelay(pdMS_TO_TICKS(800));                 /* the full bar is seen */
        x->ops->finish();
    } else {
        ESP_LOGW(TAG, "the text screen saw the install fail or stop; the wizard's page takes over");
        lvgl_run(x->part, x->ops, 0, 0);                 /* the main task keeps hosting the jobs */
    }
    vTaskDelete(NULL);
}
#endif

int oobe_ui_run(int part, const purr_oobe_ops_t *ops, int start_page)
{
#if CONFIG_PURR_TUI_FINISHING
    if (part == PURR_OOBE_PART_FINISHING && purr_tui_dev_open(0) == 0) {
        s_fin.ops = ops;
        s_fin.part = part;
        purr_finish_init(&s_fin.f, &purr_bk_style_dos, fin_poll, &s_fin, purr_tui_dev_small());
        if (xTaskCreatePinnedToCore(fin_task, "fin-ui", 6144, &s_fin, 4, NULL, 1) == pdPASS) {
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
