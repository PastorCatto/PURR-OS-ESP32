/* purr_ui_icons.c - see purr_ui_icons.h. */
#include "purr_ui_icons.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "purr_appmeta.h"
#include "purr_util.h"

#ifdef ESP_PLATFORM
#include "esp_heap_caps.h"
#include "commands.h"
#include "login.h"
#include "purr_fs.h"
#endif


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

/* ---------------------------------------------------------------- what the app's package says (purr_appmeta.h) */

#ifdef ESP_PLATFORM
/* The device's source: /home/<signed-in user>/apps/<app>/package.cat, read at an offset (purr_fs_read_at), so a 64-byte footer costs one short read. */
static int device_source(const char *app, uint32_t off, void *buf, uint32_t len, uint32_t *file_len)
{
    const purr_user_t *u = purr_login_current();
    purr_fs_t *fs = purr_login_fs();
    if (u == NULL || fs == NULL || !purr_name_is_safe(app, 32) || !purr_name_is_safe(u->name, 32)) {
        return -1;
    }
    char path[96];
    snprintf(path, sizeof(path), "/home/%s/apps/%s/package.cat", u->name, app);
    uint32_t got = 0, total = 0;
    if (purr_fs_read_at(fs, path, off, buf, len, &got, &total) != 0 || got != len) {
        return -1;
    }
    if (file_len != NULL) {
        *file_len = total;
    }
    return 0;
}
static purr_ui_icon_source_fn s_source = device_source;
#else
static purr_ui_icon_source_fn s_source;
#endif

void purr_ui_icons_set_source(purr_ui_icon_source_fn fn) { s_source = fn; }

typedef struct { const char *app; uint32_t *len; } rd_ctx_t;
static int rd_pkg(void *ctx, uint32_t off, void *buf, uint32_t len)
{
    rd_ctx_t *c = ctx;
    return s_source(c->app, off, buf, len, NULL);
}

/* One picture per app, kept while the package's picture hash is the same one (a package that was replaced has another hash, so the cache needs no "apps changed" signal). */
#define ICON_CACHE 32                     /* PURR_APP_MAX: every app can have one, so a slot is never taken from an app whose row is on screen */
static struct {
    char app[32];
    uint8_t sha[32];
    lv_image_dsc_t dsc;
    uint8_t *px;
} s_cache[ICON_CACHE];
static int s_next;

static uint8_t *px_alloc(size_t n)
{
#ifdef ESP_PLATFORM
    return heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
#else
    return malloc(n);
#endif
}

/* The footer of the app's package: 1 and *m when it has one that checks out, else 0 (no source, an older app, a hostile footer). */
static int app_meta(const char *app, purr_appmeta_t *m)
{
    if (s_source == NULL || app == NULL || app[0] == '\0') {
        return 0;
    }
    purr_image_header_t hd;
    uint32_t flen = 0;
    if (s_source(app, 0, &hd, sizeof(hd), &flen) != 0 || hd.magic != PURR_IMAGE_MAGIC || hd.image_type != PURR_IMG_APP) {
        return 0;
    }
    rd_ctx_t c = {app, NULL};
    return purr_appmeta_read(rd_pkg, &c, &hd, flen, m) == PURR_APPMETA_OK;
}

static const lv_image_dsc_t *own_picture(const char *app, const purr_appmeta_t *m)
{
    if (m->icon_format != PURR_APPMETA_FMT_RGB565A8 || m->icon_size == 0) {
        return NULL;
    }
    for (int i = 0; i < ICON_CACHE; i++) {
        if (s_cache[i].px != NULL && strcmp(s_cache[i].app, app) == 0 && memcmp(s_cache[i].sha, m->icon_sha256, 32) == 0) {
            return &s_cache[i].dsc;
        }
    }
    uint8_t *px = px_alloc(m->icon_size);
    if (px == NULL) {
        return NULL;
    }
    rd_ctx_t c = {app, NULL};
    if (purr_appmeta_read_icon(rd_pkg, &c, m, px, m->icon_size) != PURR_APPMETA_OK) {      /* unreadable or not the picture the signed footer names: ignored */
        free(px);
        return NULL;
    }
    int slot = s_next;
    for (int i = 0; i < ICON_CACHE; i++) {                                                  /* the app's own slot (an older picture of it), else the next one in turn */
        if (s_cache[i].px != NULL && strcmp(s_cache[i].app, app) == 0) {
            slot = i;
            break;
        }
    }
    if (slot == s_next) {
        s_next = (s_next + 1) % ICON_CACHE;
    }
    free(s_cache[slot].px);                                                                 /* (a picture a widget still shows would dangle: lists are rebuilt, not patched) */
    memset(&s_cache[slot], 0, sizeof(s_cache[slot]));
    snprintf(s_cache[slot].app, sizeof(s_cache[slot].app), "%s", app);
    memcpy(s_cache[slot].sha, m->icon_sha256, 32);
    s_cache[slot].px = px;
    s_cache[slot].dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
    s_cache[slot].dsc.header.cf = LV_COLOR_FORMAT_RGB565A8;
    s_cache[slot].dsc.header.w = m->icon_w;
    s_cache[slot].dsc.header.h = m->icon_h;
    s_cache[slot].dsc.header.stride = (uint32_t)m->icon_w * 2u;
    s_cache[slot].dsc.data_size = m->icon_size;
    s_cache[slot].dsc.data = px;
    return &s_cache[slot].dsc;
}

const lv_image_dsc_t *purr_ui_app_icon(const char *app_id)
{
    char k[32], name[40];
    squash(app_id, k, sizeof(k));
    const char *g = purr_ui_icon_generic(app_id);
    const lv_image_dsc_t *d;

    purr_appmeta_t meta;
    if (app_meta(app_id, &meta)) {                          /* the package says what the app is, and may bring its own picture, which wins */
        if ((d = own_picture(app_id, &meta)) != NULL) {
            return d;
        }
        if (purr_ui_icon_known(meta.generic)) {
            g = meta.generic;
        }
    }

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
