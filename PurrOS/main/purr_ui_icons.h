/*
 * purr_ui_icons.h - the one place an app's picture is chosen (plan1.md D19, "Icons"; the vocabulary is spec/icons/vocabulary.toml).
 *
 * A UI pack carries app pictures under generic names, "ic_<name>" (name from the vocabulary: app, settings, files, messages, ...). An app is one of those
 * names; no shell maps an app's NAME to a picture any more. UI service task only.
 *
 * Order (the first that exists wins): the app's own picture (not wired yet: it needs the package to carry it, see the plan), the active pack's ic_<generic>,
 * the pack's pictures under the names packs made before the vocabulary use (fr_folder for files, and so on, kept until those packs are rebuilt), ic_app.
 */
#ifndef PURR_UI_ICONS_H
#define PURR_UI_ICONS_H

#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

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
