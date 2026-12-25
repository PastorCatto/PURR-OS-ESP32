/*
 * purr_ui_move.c - see purr_ui_move.h. The long-press menu follows the owner's mock-up (2026-12-24, "Second screens"): "Show on <name>",
 * "App info", "Close"; on the second screen the first row says "Bring back".
 */
#include "purr_ui_move.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "purr_catrt.h"
#include "purr_catrt_ui.h"
#include "purr_rd_extend.h"
#include "purr_rd_host.h"
#include "purr_runtime.h"
#include "purr_ui_appscreen.h"
#include "purr_ui_core.h"
#include "purr_ui_service.h"
#include "purr_ui_theme.h"
#include "purr_ui_widgets.h"

enum { MOVED_NONE, MOVED_WINDOW, MOVED_PAINTED };

static struct {
    char app[PURR_RT_NAME_LEN];
    int kind;
    int busy;
    lv_obj_t *head;                  /* the moved screen's title, while it offers the menu */
    lv_obj_t *menu;
} s_m;

typedef struct {
    char app[PURR_RT_NAME_LEN];
    lv_obj_t *screen;
    int menu;
    void (*failed)(const char *why);
    int rc, painted;
    char why[160];
} job_t;

const char *purr_ui_move_current(void) { return s_m.kind != MOVED_NONE ? s_m.app : NULL; }

void purr_ui_move_menu_close(void)
{
    if (s_m.menu != NULL && lv_obj_is_valid(s_m.menu)) {
        lv_obj_delete(s_m.menu);
    }
    s_m.menu = NULL;
}

static void head_held(lv_event_t *e)
{
    (void)e;
    lv_indev_wait_release(lv_indev_active());          /* the release is not also a tap on the title (back) */
    if (s_m.kind != MOVED_NONE && s_m.head != NULL) {
        purr_ui_move_menu(lv_obj_get_screen(s_m.head), s_m.app, 0);
    }
}

void purr_ui_move_gone(const char *app)
{
    if (s_m.kind == MOVED_NONE || strcmp(app, s_m.app) != 0) {
        return;
    }
    int kind = s_m.kind;
    s_m.kind = MOVED_NONE;
    if (s_m.head != NULL && lv_obj_is_valid(s_m.head)) {
        lv_obj_remove_event_cb(s_m.head, head_held);
    }
    s_m.head = NULL;
    purr_ui_move_menu_close();
    if (kind == MOVED_WINDOW) {
        purr_catrt_away(purr_catrt_slot_of(app), 0);
    }
    purr_rd_extend_set_keys(NULL);
}

void purr_ui_move_return(void)
{
    if (s_m.kind == MOVED_NONE) {
        return;
    }
    char app[PURR_RT_NAME_LEN];
    snprintf(app, sizeof(app), "%s", s_m.app);
    if (s_m.kind == MOVED_WINDOW) {
        purr_catrt_ui_return(app);
    } else {
        (void)purr_appscreen_move(NULL, NULL, NULL);
    }
    purr_ui_move_gone(app);
}

static void *move_cb(void *arg)
{
    job_t *j = arg;
    s_m.busy = 0;
    const char *why = j->rc != 0 ? j->why : NULL;
    lv_group_t *keys = NULL;
    lv_obj_t *head = NULL;
    if (why == NULL && lv_obj_is_valid(j->screen)) {
        purr_ui_move_return();                         /* one app at a time */
        if (j->painted) {
            purr_appscreen_open(j->app);
            if (purr_appscreen_move(j->screen, purr_ui_move_gone, purr_ui_move_return)) {
                s_m.kind = MOVED_PAINTED;
                keys = purr_appscreen_group();
                head = purr_appscreen_head();
            }
        } else if (purr_catrt_ui_move(j->app, j->screen)) {
            purr_catrt_away(purr_catrt_slot_of(j->app), 1);
            s_m.kind = MOVED_WINDOW;
            keys = purr_catrt_ui_group(j->app);
            head = purr_catrt_ui_head(j->app);
        }
        if (s_m.kind == MOVED_NONE) {
            why = "It has no screen of its own to show there.";
        } else {
            snprintf(s_m.app, sizeof(s_m.app), "%s", j->app);
            purr_catrt_home();                          /* this device goes home; the app stays open there */
            purr_rd_extend_set_keys(keys);
            if (j->menu && head != NULL) {
                lv_obj_add_event_cb(head, head_held, LV_EVENT_LONG_PRESSED, NULL);
                s_m.head = head;
            }
        }
    }
    if (why != NULL && j->failed != NULL) {
        j->failed(why);
    }
    free(j);
    return NULL;
}

static void *has_window_cb(void *arg)
{
    return purr_catrt_ui_group(arg) != NULL ? arg : NULL;
}

/* The app is started (or brought to the front) from a task of its own: the runtime calls back into the UI task while it does. */
static void move_task(void *arg)
{
    job_t *j = arg;
    char line[PURR_RT_NAME_LEN + 8], out[160];
    snprintf(line, sizeof(line), "%s %s", purr_catrt_slot_of(j->app) >= 0 ? "focus" : "open", j->app);
    out[0] = '\0';
    j->rc = purr_catrt_dispatch(line, out, sizeof(out));
    if (j->rc != 0) {
        snprintf(j->why, sizeof(j->why), "%s", out[0] != '\0' ? out : "It could not start.");
    } else {
        for (int i = 0; i < 20; i++) {                  /* a description app serves its views a moment after it opens */
            void *window = NULL;
            (void)purr_ui_service_run(has_window_cb, j->app, &window);
            if (window != NULL || purr_catrt_serves_views(j->app)) {
                break;
            }
            vTaskDelay(pdMS_TO_TICKS(100));
        }
        j->painted = purr_catrt_serves_views(j->app);
        if (j->painted) {
            snprintf(line, sizeof(line), "focus %s", j->app);
            (void)purr_catrt_dispatch(line, out, sizeof(out));
        }
    }
    (void)purr_ui_service_run(move_cb, j, NULL);        /* frees j */
    vTaskDelete(NULL);
}

void purr_ui_move_open(const char *app, lv_obj_t *screen, int menu, void (*failed)(const char *why))
{
    if (s_m.busy) {
        return;
    }
    job_t *j = calloc(1, sizeof(*j));
    if (j != NULL) {
        snprintf(j->app, sizeof(j->app), "%s", app);
        j->screen = screen;
        j->menu = menu;
        j->failed = failed;
        s_m.busy = 1;
        if (xTaskCreate(move_task, "ui-move", 6144, j, 3, NULL) == pdPASS) {
            return;
        }
        s_m.busy = 0;
        free(j);
    }
    if (failed != NULL) {
        failed("Not enough memory.");
    }
}

/* ---------------------------------------------------------------- the long-press menu */

typedef struct {
    char app[PURR_RT_NAME_LEN];
    int game;
} menu_t;

static menu_t s_for;

static void show_clicked(lv_event_t *e)
{
    (void)e;
    purr_ui_move_menu_close();
    lv_obj_t *screen = purr_rd_extend_screen();
    if (screen == NULL) {
        return;                                        /* the second screen went away meanwhile */
    }
    if (s_for.game) {
        purr_rd_host_show_game();                      /* its pixels go there; the buttons stay here */
        purr_catrt_focus_slot(purr_catrt_slot_of(s_for.app));
    } else {
        purr_ui_move_open(s_for.app, screen, 1, NULL);
    }
    w10m_tasks_close();
}

static void back_clicked(lv_event_t *e)
{
    (void)e;
    purr_ui_move_menu_close();
    purr_ui_move_return();
}

static void info_clicked(lv_event_t *e)
{
    (void)e;
    purr_ui_move_menu_close();
    w10m_tasks_close();
    (void)w10m_settings_open_page("apps");
}

static void end_clicked(lv_event_t *e)
{
    (void)e;
    purr_ui_move_menu_close();
    if (s_m.kind != MOVED_NONE && strcmp(s_m.app, s_for.app) == 0) {
        purr_ui_move_return();
    }
    purr_catrt_close_slot(purr_catrt_slot_of(s_for.app));
}

static void dismiss_clicked(lv_event_t *e)
{
    (void)e;
    purr_ui_move_menu_close();
}

static void menu_gone(lv_event_t *e)
{
    if (lv_event_get_target(e) == s_m.menu) {
        s_m.menu = NULL;
    }
}

void purr_ui_move_menu(lv_obj_t *parent, const char *app, int game)
{
    purr_ui_move_menu_close();
    snprintf(s_for.app, sizeof(s_for.app), "%s", app);
    s_for.game = game;
    char title[PURR_RT_NAME_LEN];
    snprintf(title, sizeof(title), "%s", app);
    title[0] = (char)toupper((unsigned char)title[0]);
    lv_obj_t *b = purr_ui_page(parent, title, NULL, NULL, NULL);
    s_m.menu = lv_obj_get_parent(b);
    lv_obj_add_flag(s_m.menu, LV_OBJ_FLAG_IGNORE_LAYOUT);    /* over whatever the parent lays out */
    lv_obj_set_pos(s_m.menu, 0, 0);
    lv_obj_add_event_cb(s_m.menu, menu_gone, LV_EVENT_DELETE, NULL);
    lv_obj_t *head = lv_obj_get_child(s_m.menu, 0);
    lv_obj_add_flag(head, LV_OBJ_FLAG_CLICKABLE);      /* a tap on the title closes the menu */
    lv_obj_add_event_cb(head, dismiss_clicked, LV_EVENT_CLICKED, NULL);
    lv_obj_set_style_pad_row(b, 0, 0);

    int there = s_m.kind != MOVED_NONE && strcmp(s_m.app, app) == 0;
    char name[24];
    int w = 0, h = 0, other = 0;
    if (there) {
        purr_ui_row(b, "Bring back", "It comes back to this device's screen", 1, back_clicked, NULL);
    } else if ((other = purr_rd_host_screen(name, sizeof(name), &w, &h)) != 0 && !(game && other == 2)) {
        char row[40];
        snprintf(row, sizeof(row), "Show on %s", name);
        purr_ui_row(b, row, game ? "It draws there; the buttons stay here" : "It stays open there; this screen goes home", 1, show_clicked, NULL);
    }
    purr_ui_row(b, "App info", "Permissions and storage", 1, info_clicked, NULL);
    purr_ui_row(b, "Close", NULL, 1, end_clicked, NULL);
}
