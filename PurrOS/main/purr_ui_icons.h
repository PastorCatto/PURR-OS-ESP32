/*
 * purr_ui_icons.h - the one place an app's picture is chosen (plan1.md D19, "Icons"; the vocabulary is spec/icons/vocabulary.toml).
 *
 * A UI pack carries app pictures under generic names, "ic_<name>" (name from the vocabulary: app, settings, files, messages, ...). An app is one of those
 * names; no shell maps an app's NAME to a picture any more. UI service task only.
 *
 * Order (the first that exists wins): the app's own picture (the package's app-meta footer, purr_appmeta.h: owner's rule, the app's own picture beats a pack's),
 * the active pack's ic_<generic> (the generic name is the footer's, else the one the app's id means), the pack's pictures under the names packs made before the
 * vocabulary use (fr_folder for files, and so on, kept until those packs are rebuilt), ic_app.
 */
#ifndef PURR_UI_ICONS_H
#define PURR_UI_ICONS_H

#include "lvgl.h"

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Where the package of an installed app is read from (the device's reader looks in the signed-in user's apps folder; the host test gives its own). Reads `len` bytes at
 * `off` of the app's package into buf and returns 0, or -1; *file_len is the package's size. NULL source = no app has a picture of its own. */
typedef int (*purr_ui_icon_source_fn)(const char *app, uint32_t off, void *buf, uint32_t len, uint32_t *file_len);
void purr_ui_icons_set_source(purr_ui_icon_source_fn fn);

/* The generic name for an app id ("Messages", "sms", "gallery" -> "messages", "photos"); "app" for an id the vocabulary does not know. Never NULL. */
const char *purr_ui_icon_generic(const char *app_id);

/* The picture for an app, or NULL when the active pack has none at all (the caller draws its own tile). */
const lv_image_dsc_t *purr_ui_app_icon(const char *app_id);

/* 1 when `name` is in the vocabulary (the host test and tools/check_icons.py compare this list with spec/icons/vocabulary.toml). */
int purr_ui_icon_known(const char *name);
int purr_ui_icon_count(void);
const char *purr_ui_icon_name(int index);

#ifdef __cplusplus
}
#endif

#endif /* PURR_UI_ICONS_H */
