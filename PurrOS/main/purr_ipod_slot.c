/*
 * purr_ipod_slot.c - the built-in shell's entry points, for the iPod Video shell (plan7.md, "iPod Video build").
 *
 * The shell dispatcher (purr_shell.c) calls the built-in shell by five fixed names and its share of the shared interface by the `<name>_droid` names (purr_shell_names.h). An
 * image built with CONFIG_PURR_SHELL_IPOD has the iPod Video shell in that place: this file is the whole of the glue, so neither the dispatcher nor the shell's own source needed a
 * change (the same source is also the loadable shell, shell_modules/purr_ipod_module.c).
 */
#include "purr_shell_headers.h"

#include "purr_android.h"
#include "purr_ipod.h"
#include "purr_wh_priv.h"

/* What purr_wh_nav.c asks of the shell that runs it (it was written for the Click Wheel shell). A board with a keyboard: Enter on a text box is the box's own. */
int tp_signed_in(void) { return ipod_signed_in(); }
int tp_modal_up(void) { return ipod_modal(); }
int tp_nav_osk_wanted(void) { return 0; }

static const ipod_nav_t s_nav = {tp_nav_init, tp_nav_key, tp_nav_reset, tp_nav_layout, tp_nav_on_text};

int purr_demo_node_view(const uint8_t *frame, int n, int (*send)(void *sctx, const uint8_t *f, int len), void *sctx);   /* purr_demo_node.c (generated) */

esp_err_t purr_android_start(void)
{
    ipod_set_nav(&s_nav);
    ipod_set_demo_view(purr_demo_node_view);       /* what the pretend node of a VM serves */
    purr_theme_set_skin(PURR_SKIN_W10M);            /* the shared screens (Settings, windows) in the flat, square look until the iPod skin exists; a loaded shell gets this from the loader */
    return purr_ipod_start();
}
esp_err_t purr_android_set_orientation(int degrees) { return purr_ipod_set_orientation(degrees); }
esp_err_t purr_android_lock(void) { return purr_ipod_lock(); }
esp_err_t purr_android_notify(const char *title, const char *text) { return purr_ipod_notify(title, text); }
esp_err_t purr_android_refresh_apps(void) { return purr_ipod_refresh_apps(); }

void w10m_apply_orientation_droid(int degrees) { ipod_apply_orientation(degrees); }
void w10m_apps_changed_droid(void) { ipod_apps_changed(); }
void w10m_apps_changed_post_droid(void) { ipod_apps_changed_post(); }
void w10m_banner_droid(const char *msg, int bad) { ipod_banner(msg, bad); }
void w10m_banner_post_droid(const char *msg, int bad) { ipod_banner_post(msg, bad); }
void w10m_busy_begin_droid(const char *msg) { ipod_busy_begin(msg); }
void w10m_busy_end_droid(void) { ipod_busy_end(); }
void w10m_dev_badge_update_droid(void) { ipod_dev_badge_update(); }
int w10m_disp_h_droid(void) { return ipod_disp_h(); }
int w10m_disp_w_droid(void) { return ipod_disp_w(); }
int w10m_get_brightness_droid(void) { return ipod_get_brightness(); }
const lv_image_dsc_t *w10m_img_droid(const char *name) { return ipod_img(name); }
int w10m_is_locked_droid(void) { return ipod_is_locked(); }
void w10m_note_post_droid(const char *title, const char *text) { ipod_note_post(title, text); }
void w10m_place_sheet_droid(lv_obj_t *sheet) { ipod_place_sheet(sheet); }
void w10m_save_display_droid(void) { ipod_save_display(); }
void w10m_set_brightness_droid(int level) { ipod_set_brightness(level); }
void purr_shell_notified_droid(const char *title, const char *text) { ipod_shell_notified(title, text); }

/* purr_catrt_ui.c asks the Android shell for an app's launcher icon (only when the skin is Android, which this shell never sets): none here. */
const lv_image_dsc_t *and_app_icon(const char *app)
{
    (void)app;
    return NULL;
}
