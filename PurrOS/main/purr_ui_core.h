/*
 * purr_ui_core.h - the UI core's interface (plan1.md D19; was purr_w10m_priv.h). What the running shell and the shared screens (Settings, Developer
 * Portal, task manager, permission prompt, app windows) call on each other. UI service task only.
 *
 * The w10m_* names below are the shell ABI's exported names (purr_shell_exports.def): a loadable shell built for 1.1 links to them by name, so they keep
 * these names until the ABI level moves (step 2 renames them together with the ops table growing). Nothing new is named w10m_ here.
 */
#ifndef PURR_UI_CORE_H
#define PURR_UI_CORE_H

#include "lvgl.h"
#include "purr_ui_theme.h"
#include "sdkconfig.h"

/* What the shell reserves at the top (the status strip) and the bottom (the Android shell's key strip: Menu, Home, Back). Every sheet and
 * window sizes itself between them. */
#define W10M_STATUS_H purr_theme_status_h()
#define W10M_NAV_H    purr_theme_nav_h()
#define W10M_NAV_W    purr_theme_nav_w()      /* the key bar at the side (4.4-style shell, "navigation bar: side"): the content is this much narrower */

const lv_image_dsc_t *w10m_img(const char *name);   /* NULL when the asset is missing */
int w10m_disp_w(void);
int w10m_disp_h(void);
void w10m_apply_orientation(int degrees);
void w10m_set_brightness(int level);                /* 1..255 */
int w10m_get_brightness(void);
void w10m_save_display(void);                       /* remember the brightness (system.conf) */

/* Shows or hides the DEV badge in the status strip (developer mode, unsigned apps). UI task only. */
void w10m_dev_badge_update(void);

/* The status bar while something works (the Windows Phone look): the network and battery icons give way to a short message, five dots run along the
 * bar's lower edge, and when the work ends the message says "Done" for half a second and the icons come back. UI task only. A second begin while
 * one is running just changes the message; end without a begin does nothing. Long messages are cut off with "...". */
void w10m_busy_begin(const char *msg);
void w10m_busy_end(void);

/* Any status, error or new notification takes over the strip for 5 seconds (an error in amber); a second one replaces it, and work in progress
 * pauses behind it. w10m_banner is for the UI task, w10m_banner_post for any other task. */
void w10m_banner(const char *msg, int bad);
void w10m_banner_post(const char *msg, int bad);

/* A new notification (the notification shade and the strip) from any task. */
void w10m_note_post(const char *title, const char *text);

/* Puts an app window (a sheet over the start screen) at the right depth: above the other sheets, beneath the lock
 * screen and the status strip. UI task only. */
void w10m_place_sheet(lv_obj_t *sheet);

/* The permission prompt (purr_ui_perm.c): registers how the runtime asks the user. */
void w10m_perm_init(void);
int w10m_perm_is_open(void);                        /* a question is on screen: it has to be answered first */
int w10m_perm_key(uint32_t key);                    /* its keys for a board with no touch (d-pad moves, Enter answers, Esc denies); 1 while it is open */

/* Rebuilds the tiles and the app list from the installed apps. UI task only. */
void w10m_apps_changed(void);
/* The same from any task. */
void w10m_apps_changed_post(void);

/* The Developer Portal: its own app, a sheet over the start screen; opens only in developer mode. */
void w10m_devportal_build(void);
void w10m_devportal_layout(void);
void w10m_devportal_open(void);
int w10m_devportal_is_open(void);
lv_obj_t *w10m_devportal_root(void);
void w10m_devportal_back(void);                     /* up one page, or closes it (the Back key) */

/* The task manager (purr_ui_tasks.c): a list of every running app with its memory and an End button, opened from the control center's Tasks tile. UI task only. */
void w10m_tasks_open(void);                         /* a second call goes back; the 4.4-style shell shows Recents (the cards of the apps) */
void w10m_tasks_open_full(void);                    /* the full Task manager: memory numbers and the system services */
void w10m_tasks_close(void);
int w10m_tasks_is_open(void);
lv_obj_t *w10m_tasks_root(void);
/* The lock screen or the sign-in screen is up: nothing behind it may be opened. */
int w10m_is_locked(void);

/* The Settings app: a sheet over the start screen. */
void w10m_settings_build(void);
void w10m_settings_layout(void);
void w10m_settings_open(void);
int w10m_settings_open_page(const char *id);       /* "wifi", "display", "colours", "accounts", ...: straight onto a page; Back leaves Settings. 0, or -1 for an unknown page */
int w10m_settings_is_open(void);
lv_obj_t *w10m_settings_root(void);
void w10m_settings_back(void);                      /* up one page, or closes it from the first page (the Back key) */

#endif /* PURR_UI_CORE_H */
