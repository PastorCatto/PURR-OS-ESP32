/*
 * purr_ipod_module.c - the iPod Video shell as a loadable module (plan7.md, "iPod Video build"). Built by `purrstrap shells build` with purr_ipod.c (and the remote setup wizard);
 * NOT part of the kernel's source list. The loader calls purr_shell_module_main() once and gets the ops table the kernel's shell dispatch (purr_shell.c) forwards to.
 */
#include "purr_shell_headers.h"
#include "purr_shell_abi.h"

#include "purr_ipod.h"

#define SHELL_LAYOUT(name, expr) {PURR_SHELL_LAYOUT_##name, (uint32_t)(expr)},
__attribute__((section(".shelldata"), used)) const purr_shell_layout_t purr_shell_layout[] = {          /* read by purrstrap into the shell's header, compared with the kernel's by the loader */
#include "purr_shell_layout.def"
};
#undef SHELL_LAYOUT
__attribute__((section(".shelldata"), used)) const size_t purr_shell_layout_count = sizeof(purr_shell_layout) / sizeof(purr_shell_layout[0]);

static const purr_shell_ops_t s_ops = {
    .size = sizeof(purr_shell_ops_t),
    .abi_version = PURR_SHELL_ABI_VERSION,
    .skin = PURR_SHELL_SKIN_W10M,                   /* the shared screens (Settings, windows) keep the Windows skin until the iPod skin exists (plan7.md) */
    .id = "ipod",
    .start = purr_ipod_start,
    .set_orientation = purr_ipod_set_orientation,
    .lock = purr_ipod_lock,
    .notify = purr_ipod_notify,
    .refresh_apps = purr_ipod_refresh_apps,
    .apply_orientation = ipod_apply_orientation,
    .apps_changed = ipod_apps_changed,
    .apps_changed_post = ipod_apps_changed_post,
    .banner = ipod_banner,
    .banner_post = ipod_banner_post,
    .busy_begin = ipod_busy_begin,
    .busy_end = ipod_busy_end,
    .dev_badge_update = ipod_dev_badge_update,
    .disp_h = ipod_disp_h,
    .disp_w = ipod_disp_w,
    .get_brightness = ipod_get_brightness,
    .img = ipod_img,
    .is_locked = ipod_is_locked,
    .note_post = ipod_note_post,
    .place_sheet = ipod_place_sheet,
    .save_display = ipod_save_display,
    .set_brightness = ipod_set_brightness,
    .shell_notified = ipod_shell_notified,
};

const purr_shell_ops_t *purr_shell_module_main(void)
{
    return &s_ops;
}
