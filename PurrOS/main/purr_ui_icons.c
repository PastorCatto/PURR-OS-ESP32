/* purr_ui_icons.c - see purr_ui_icons.h. */
#include "purr_ui_icons.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>


const lv_image_dsc_t *w10m_img(const char *name);       /* the running shell's picture lookup (purr_ui_core.h): the active pack, then the shell's default pack; NULL when missing */

/* spec/icons/vocabulary.toml, in the same order (tools/check_icons.py compares them). Names are only ever added at the end. */
static const char *const k_vocab[] = {
    "app", "settings", "files", "messages", "contacts", "photos", "camera", "music", "video", "browser",
    "store", "devices", "network", "notes", "clock", "calculator", "terminal", "games", "maps", "tools",
};
#define N_VOCAB ((int)(sizeof(k_vocab) / sizeof(k_vocab[0])))

/* Ids that mean a vocabulary name without being it (apps made before the manifest says what it is). Removed when every manifest has [display] icon. */
static const struct { const char *id, *generic; } k_id_alias[] = {
    {"sms", "messages"}, {"gallery", "photos"}, {"images", "photos"},
};

/* The names packs made before the vocabulary use. A generic name without a row here was "fr_<name>" (fr_clock, fr_contacts, fr_music ...). */
static const struct { const char *generic, *old; } k_old_name[] = {
    {"settings", "fr_settings"}, {"files", "fr_folder"}, {"photos", "fr_gallery"}, {"messages", "fr_messaging"},
    {"devices", "fr_settings"}, {"notes", "fr_app"}, {"store", "fr_app"},
};

int purr_ui_icon_count(void) { return N_VOCAB; }
const char *purr_ui_icon_name(int i) { return i >= 0 && i < N_VOCAB ? k_vocab[i] : NULL; }

int purr_ui_icon_known(const char *name)
{
    for (int i = 0; name != NULL && i < N_VOCAB; i++) {
        if (strcmp(name, k_vocab[i]) == 0) {
            return 1;
        }
    }
    return 0;
}

/* The id in lower case letters and digits only ("Click Wheel" -> "clickwheel"), as the shells' old tables read it. */
static void squash(const char *id, char *out, size_t cap)
{
    size_t n = 0;
    for (const char *s = id != NULL ? id : ""; *s != '\0' && n + 1 < cap; s++) {
        if (isalnum((unsigned char)*s)) {
            out[n++] = (char)tolower((unsigned char)*s);
        }
    }
    out[n] = '\0';
}

const char *purr_ui_icon_generic(const char *app_id)
{
    char k[32];
    squash(app_id, k, sizeof(k));
    for (size_t i = 0; i < sizeof(k_id_alias) / sizeof(k_id_alias[0]); i++) {
        if (strcmp(k, k_id_alias[i].id) == 0) {
            return k_id_alias[i].generic;
        }
    }
    for (int i = 0; i < N_VOCAB; i++) {
        if (strcmp(k, k_vocab[i]) == 0) {
            return k_vocab[i];
        }
    }
    return k_vocab[0];
}

const lv_image_dsc_t *purr_ui_app_icon(const char *app_id)
{
    char k[32], name[40];
    squash(app_id, k, sizeof(k));
    const char *g = purr_ui_icon_generic(app_id);
    const lv_image_dsc_t *d;

    snprintf(name, sizeof(name), "ic_%s", g);
    if ((d = w10m_img(name)) != NULL) {
        return d;
    }
    for (size_t i = 0; i < sizeof(k_old_name) / sizeof(k_old_name[0]); i++) {
        if (strcmp(g, k_old_name[i].generic) == 0 && (d = w10m_img(k_old_name[i].old)) != NULL) {
            return d;
        }
    }
    snprintf(name, sizeof(name), "fr_%s", strcmp(g, "app") == 0 ? k : g);   /* an id the vocabulary does not know keeps its own picture if a pack made one (fr_meshtastic) */
    if ((d = w10m_img(name)) != NULL) {
        return d;
    }
    if ((d = w10m_img("ic_app")) != NULL || (d = w10m_img("fr_app")) != NULL) {
        return d;
    }
    return NULL;
}
