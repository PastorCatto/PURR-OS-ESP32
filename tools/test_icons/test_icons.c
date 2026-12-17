/* Host test for purr_ui_icons.c: a fake pack (the names the Android pack has) against what the four old per-shell tables chose. */
#include <ctype.h>
#include <stdio.h>
#include <string.h>
#include "purr_ui_icons.h"
#include "appmeta_fixture.h"

static const char *pack[] = {"fr_app", "fr_browser", "fr_camera", "fr_clock", "fr_contacts", "fr_folder", "fr_gallery", "fr_meshtastic", "fr_messaging", "fr_music", "fr_settings", "fr_video", 0};
static const char *extra[8];
static lv_image_dsc_t pics[40];
static unsigned char tampered[sizeof am_with_picture];
/* a fake installed-apps folder: "messages" has its own picture, "clock" names itself only, "old" is an app made before the footer, anything else is not installed */
static int source(const char *app, uint32_t off, void *buf, uint32_t len, uint32_t *flen)
{
    const unsigned char *f = NULL; uint32_t n = 0;
    if (!strcmp(app, "messages")) { f = am_with_picture; n = sizeof am_with_picture; }
    else if (!strcmp(app, "bad")) { f = tampered; n = sizeof tampered; }
    else if (!strcmp(app, "clock")) { f = am_name_only; n = sizeof am_name_only; }
    else if (!strcmp(app, "old")) { static unsigned char o[300]; f = o; n = sizeof o; }
    if (!f || (uint64_t)off + len > n) return -1;
    memcpy(buf, f + off, len);
    if (flen) *flen = n;
    return 0;
}

const lv_image_dsc_t *w10m_img(const char *name)
{
    int i = 0;
    for (; pack[i]; i++) if (!strcmp(pack[i], name)) return &pics[i];
    for (int j = 0; extra[j]; j++) if (!strcmp(extra[j], name)) return &pics[20 + j];
    return NULL;
}
static const char *name_of(const lv_image_dsc_t *d)
{
    if (!d) return "(none)";
    int i = (int)(d - pics);
    return i >= 20 ? extra[i - 20] : pack[i];
}
/* the old rule, as purr_android_home.c wrote it (system apps are not reachable by name there) */
static const char *old_icon(const char *app, char *buf)
{
    static const struct { const char *app, *icon; } alias[] = {{"files", "fr_folder"}, {"devices", "fr_settings"}, {"notes", "fr_app"}, {"store", "fr_app"},
        {"photos", "fr_gallery"}, {"gallery", "fr_gallery"}, {"messages", "fr_messaging"}, {"sms", "fr_messaging"}};
    size_t n = sprintf(buf, "fr_");
    for (const char *s = app; *s; s++) if (isalnum((unsigned char)*s)) buf[n++] = (char)tolower((unsigned char)*s);
    buf[n] = 0;
    for (unsigned i = 0; i < sizeof(alias) / sizeof(alias[0]); i++) if (!strcmp(buf + 3, alias[i].app)) return alias[i].icon;
    return w10m_img(buf) ? buf : "fr_app";
}
int main(void)
{
    int bad = 0, n = 0;
    const char *apps[] = {"files", "Files", "Messages", "sms", "photos", "Gallery", "devices", "notes", "store", "clock", "Clock", "contacts", "calculator", "Settings",
                          "meshtastic", "hello", "Click Wheel", "browser", "music", "terminal", "beacon", "images", 0};
    for (int i = 0; apps[i]; i++, n++) {
        char b[40];
        const char *want = old_icon(apps[i], b), *got = name_of(purr_ui_app_icon(apps[i]));
        if (strcmp(want, got) && !(!strcmp(apps[i], "images") || !strcmp(apps[i], "settings") || !strcmp(apps[i], "Settings"))) {
            printf("DIFFERENT %-12s old %-14s new %s\n", apps[i], want, got); bad++;
        }
    }
    /* the two ids the old rule did not know: images was fr_app, now photos (the vocabulary); settings was fr_settings through fr_<name> */
    if (strcmp(name_of(purr_ui_app_icon("Settings")), "fr_settings")) { printf("settings\n"); bad++; }
    if (strcmp(name_of(purr_ui_app_icon("images")), "fr_gallery")) { printf("images\n"); bad++; }
    /* a pack with generic names wins over the old names */
    extra[0] = "ic_files"; extra[1] = "ic_app";
    if (strcmp(name_of(purr_ui_app_icon("files")), "ic_files")) { printf("ic_files first\n"); bad++; }
    if (strcmp(name_of(purr_ui_app_icon("hello")), "ic_app")) { printf("ic_app before fr_app\n"); bad++; }
    if (!purr_ui_icon_known("music") || purr_ui_icon_known("hello") || purr_ui_icon_count() != 20) { printf("vocab\n"); bad++; }
    if (strcmp(purr_ui_icon_generic("SMS"), "messages") || strcmp(purr_ui_icon_generic("zzz"), "app")) { printf("generic\n"); bad++; }
    /* the app's own picture wins over the pack (the owner's rule), from a package purrstrap wrote */
    purr_ui_icons_set_source(source);
    const lv_image_dsc_t *own = purr_ui_app_icon("messages");
    if (!own || own->header.w != 48 || own->header.h != 48 || own->data_size != 48 * 48 * 3 || own->data[100] != (uint8_t)(100 * 11 + 7)) { printf("own picture\n"); bad++; }
    if (purr_ui_app_icon("messages") != own) { printf("cached\n"); bad++; }
    /* a name only: the footer's generic name picks the pack picture ("clock" would be fr_clock anyway, so check through the app id "Clock App": not known by id) */
    if (strcmp(name_of(purr_ui_app_icon("clock")), "fr_clock")) { printf("name only\n"); bad++; }
    /* an app made before the footer: the lookup by id, as before */
    if (strcmp(name_of(purr_ui_app_icon("old")), "ic_app")) { printf("old app\n"); bad++; }
    /* a picture that is not the one the footer's hash names is ignored: the pack answers (app "bad": the same footer, one changed bit in the picture) */
    memcpy(tampered, am_with_picture, sizeof tampered); tampered[sizeof tampered - 10] ^= 1;
    if (strcmp(name_of(purr_ui_app_icon("bad")), "fr_messaging")) { printf("tampered picture\n"); bad++; }
    purr_ui_icons_set_source(NULL);
    /* no pack at all: NULL, the caller draws its tile */
    pack[0] = 0; extra[0] = 0;
    if (purr_ui_app_icon("files") != NULL) { printf("no pack\n"); bad++; }
    printf("%d old names compared, %d problem(s)\n", n, bad);
    return bad != 0;
}
