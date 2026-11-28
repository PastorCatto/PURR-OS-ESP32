/*
 * purr_ipod.h - the iPod Video shell for full PURR OS (plan7.md, "iPod Video build"). A loadable shell (id "ipod"): the same five entry points and 18 interface functions as
 * every shell (purr_shell_abi.h), implemented in purr_ipod.c; the module's entry file is shell_modules/purr_ipod_module.c.
 */
#ifndef PURR_IPOD_H
#define PURR_IPOD_H

#include "esp_err.h"
#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The d-pad layer for the sheets in front (Settings, the portal, the task manager, an app window): a ring over a control, arrows, Enter, Esc. In the built-in shell the kernel side supplies it
 * (purr_ipod_slot.c, from purr_wh_nav.c); a loadable shell has none and the sheets keep touch only. Set before purr_ipod_start. */
typedef struct {
    void (*init)(void);
    int (*key)(uint32_t key);                /* 1 if the sheet used it */
    void (*reset)(void);
    void (*layout)(void);
    int (*on_text)(void);                    /* 1 while the highlighted control is a text box */
} ipod_nav_t;
void ipod_set_nav(const ipod_nav_t *nav);
int ipod_signed_in(void);                    /* for the d-pad layer: it is idle until somebody is signed in */
int ipod_modal(void);                        /* ... and while the lock screen covers everything */

/* The pretend node of a virtual device answers view requests with this (built-in shell only). */
void ipod_set_demo_view(int (*fn)(const uint8_t *frame, int n, int (*send)(void *sctx, const uint8_t *f, int len), void *sctx));

esp_err_t purr_ipod_start(void);
esp_err_t purr_ipod_set_orientation(int degrees);
esp_err_t purr_ipod_lock(void);
esp_err_t purr_ipod_notify(const char *title, const char *text);
esp_err_t purr_ipod_refresh_apps(void);

void ipod_apply_orientation(int degrees);
void ipod_apps_changed(void);
void ipod_apps_changed_post(void);
void ipod_banner(const char *msg, int bad);
void ipod_banner_post(const char *msg, int bad);
void ipod_busy_begin(const char *msg);
void ipod_busy_end(void);
void ipod_dev_badge_update(void);
int ipod_disp_h(void);
int ipod_disp_w(void);
int ipod_get_brightness(void);
const lv_image_dsc_t *ipod_img(const char *name);
int ipod_is_locked(void);
void ipod_note_post(const char *title, const char *text);
void ipod_place_sheet(lv_obj_t *sheet);
void ipod_save_display(void);
void ipod_set_brightness(int level);
void ipod_shell_notified(const char *title, const char *text);

#ifdef __cplusplus
}
#endif

#endif
