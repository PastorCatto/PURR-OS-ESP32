/*
 * purr_ui_move.h - one app's screen on another display (the remote's second screen, or the remote administrator's desktop): its window, or
 * its painted description. One at a time. UI task. A game is not moved: its buttons are this device's, so it draws there instead.
 */
#ifndef PURR_UI_MOVE_H
#define PURR_UI_MOVE_H

#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Start the app if need be and show it on `screen`; this device goes home. menu: a long press on its title there offers to bring it back.
 * failed (may be NULL) is told why when it cannot. */
void purr_ui_move_open(const char *app, lv_obj_t *screen, int menu, void (*failed)(const char *why));
void purr_ui_move_return(void);                      /* bring it back to this device (in the background there) */
void purr_ui_move_gone(const char *app);             /* its window or screen is already back, or deleted: forget it */
const char *purr_ui_move_current(void);              /* the app on the other display, or NULL */
/* The long-press menu of an app (Recents, and its title on the second screen): show on the second screen or bring back, app info, close. */
void purr_ui_move_menu(lv_obj_t *parent, const char *app, int game);
void purr_ui_move_menu_close(void);

#ifdef __cplusplus
}
#endif

#endif
