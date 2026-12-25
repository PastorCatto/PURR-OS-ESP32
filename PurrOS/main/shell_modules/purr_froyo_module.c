/*
 * purr_froyo_module.c - the Android 2.2 ("Froyo") style shell as a loadable module (plan7.md, "Shells as installable items").
 *
 * Built by `purrstrap shells build` together with purr_android.c, purr_android_home.c, purr_android_lock.c and purr_android_shade.c, with the Froyo
 * picture pack (UI/android-assets) carried inside; NOT part of the kernel's source list. The loader calls purr_shell_module_main() once and gets the
 * ops table the kernel's shell dispatch (purr_shell.c) forwards to. The same sources are the built-in shell of an image built without the 4.4 or
 * iPod looks, so the names get their _droid suffix here as well (purr_shell_names.h): the module's own functions never clash with the dispatch's.
 */
#define PURR_SHELL_IMPL_ANDROID
#include "purr_shell_names.h"

#include "purr_shell_headers.h"
#include "purr_shell_abi.h"

#include "purr_android.h"
#include "purr_ui_core.h"

#define SHELL_LAYOUT(name, expr) {PURR_SHELL_LAYOUT_##name, (uint32_t)(expr)},
__attribute__((section(".shelldata"), used)) const purr_shell_layout_t purr_shell_layout[] = {          /* read by purrstrap into the shell's header, never by the running shell */
#include "purr_shell_layout.def"
};
#undef SHELL_LAYOUT
__attribute__((section(".shelldata"), used)) const size_t purr_shell_layout_count = sizeof(purr_shell_layout) / sizeof(purr_shell_layout[0]);

static const purr_shell_ops_t s_ops = {
    .size = sizeof(purr_shell_ops_t),
    .abi_version = PURR_SHELL_ABI_VERSION,
    .skin = PURR_SHELL_SKIN_ANDROID,
    .id = "froyo",
    .start = purr_android_start,
    .set_orientation = purr_android_set_orientation,
    .lock = purr_android_lock,
    .notify = purr_android_notify,
    .refresh_apps = purr_android_refresh_apps,
    .apply_orientation = w10m_apply_orientation,
    .apps_changed = w10m_apps_changed,
    .apps_changed_post = w10m_apps_changed_post,
    .banner = w10m_banner,
    .banner_post = w10m_banner_post,
    .busy_begin = w10m_busy_begin,
    .busy_end = w10m_busy_end,
    .dev_badge_update = w10m_dev_badge_update,
    .disp_h = w10m_disp_h,
    .disp_w = w10m_disp_w,
    .get_brightness = w10m_get_brightness,
    .img = w10m_img,
    .is_locked = w10m_is_locked,
    .note_post = w10m_note_post,
    .place_sheet = w10m_place_sheet,
    .save_display = w10m_save_display,
    .set_brightness = w10m_set_brightness,
    .shell_notified = purr_shell_notified,
};

const purr_shell_ops_t *purr_shell_module_main(void)
{
    return &s_ops;
}
