/*
 * purr_ui_widgets.h - the Settings app's widget helpers, shared (plan7.md; the OOBE uses them too). Each builds one themed
 * LVGL widget on a parent: the look comes from purr_ui_theme.h, so everything made with them follows the accent, the
 * light or dark base and the transparency setting. UI service task only.
 */
#ifndef PURR_UI_WIDGETS_H
#define PURR_UI_WIDGETS_H

#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

lv_obj_t *purr_ui_text(lv_obj_t *parent, const char *text);                    /* 14 pt, normal */
lv_obj_t *purr_ui_dim(lv_obj_t *parent, const char *text);                     /* 12 pt, dim, wraps */
lv_obj_t *purr_ui_title(lv_obj_t *parent, const char *text);                   /* 16 pt, accent */
void purr_ui_space(lv_obj_t *parent, int h);
lv_obj_t *purr_ui_switch(lv_obj_t *parent, const char *text, int on, lv_event_cb_t cb);
lv_obj_t *purr_ui_slider(lv_obj_t *parent, int value, int min, int max, lv_event_code_t when, lv_event_cb_t cb);
lv_obj_t *purr_ui_dropdown(lv_obj_t *parent, const char *options, int selected, int width, lv_event_cb_t cb);
lv_obj_t *purr_ui_button(lv_obj_t *parent, const char *text, lv_event_cb_t cb, void *ud);
void purr_ui_button_text(lv_obj_t *b, const char *text);
/* The button (from purr_ui_button) that was pressed last, or NULL if it has since been deleted. UI task only. */
lv_obj_t *purr_ui_last_button(void);
/* A one-line text box; it joins `group` (the page's keypad group) so the hardware keyboard types into it. */
lv_obj_t *purr_ui_input(lv_obj_t *parent, lv_group_t *group, const char *placeholder, int secret);
/* A tappable row: title over a dim line. */
lv_obj_t *purr_ui_row(lv_obj_t *parent, const char *title, const char *sub, int enabled, lv_event_cb_t cb, void *ud);
/* A full-screen page in the look of the approved admin screens (purr_ui_widgets.c). Returns its scrolling column. */
lv_obj_t *purr_ui_page(lv_obj_t *parent, const char *title, const char *right, lv_obj_t **right_out, lv_event_cb_t back);

#ifdef __cplusplus
}
#endif

#endif /* PURR_UI_WIDGETS_H */
