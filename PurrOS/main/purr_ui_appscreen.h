/*
 * purr_ui_appscreen.h - the screens of an app that serves views (ABI v3), painted from its description. Shell-neutral; see purr_ui_appscreen.c. UI task only, except
 * purr_appscreen_view_changed (any task: it only sets a flag).
 */
#ifndef PURR_UI_APPSCREEN_H
#define PURR_UI_APPSCREEN_H

#ifdef __cplusplus
extern "C" {
#endif

void purr_appscreen_open(const char *app);          /* shows the app's home screen (or the screen it was on, when it is the app already open) */
int purr_appscreen_back(void);                      /* one screen back; from the first it leaves the app (not closed). 1 when it did something */
void purr_appscreen_close(void);
int purr_appscreen_is_open(void);
const char *purr_appscreen_app(void);               /* the app on screen, or NULL */
void purr_appscreen_layout(void);                   /* after a relayout (orientation, scale, navigation bar) */
void purr_appscreen_view_changed(const char *app);  /* the app said a view changed (any task) */
/* The open screen on another display (purr_ui_move.c), or back with screen NULL (then closed). UI task. 1 when it moved.
 * gone: an app was opened on this device while the screen was away; back: its first screen was left over there. Only read when
 * moving out. */
struct lv_obj_t;
struct lv_group_t;
int purr_appscreen_move(struct lv_obj_t *screen, void (*gone)(const char *app), void (*back)(void));
struct lv_group_t *purr_appscreen_group(void);
struct lv_obj_t *purr_appscreen_head(void);

#ifdef __cplusplus
}
#endif
#endif
