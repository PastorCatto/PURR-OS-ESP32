/*
 * purr_fsscope.h - which parts of the file system an app may reach at all (plan6.md, the permissions phase; the GrapheneOS "storage scopes" idea).
 *
 * A permission opens a place; this says which places stay closed whatever was granted: other apps' data, the message store, the address book, the saved
 * permissions, the lock PIN and the other hidden settings, password hashes, Wi-Fi passwords, saved app state and other users' homes. Installed packages are
 * read-only. Plain C, no ESP-IDF, host-tested; the `files` catcall and the message export ask here first.
 */
#ifndef PURR_FSSCOPE_H
#define PURR_FSSCOPE_H

#ifdef __cplusplus
extern "C" {
#endif

#define PURR_FSSCOPE_DENY   (-1)    /* no app, whatever it was granted */
#define PURR_FSSCOPE_HOME   1       /* the signed-in user's own folder: needs "shared-storage" */
#define PURR_FSSCOPE_SYSTEM 2       /* everything else: needs "system-files", which only an administrator can give, and is read-only */

#define PURR_FSSCOPE_CARD   3       /* the SD card (/sd): needs "sd-card", which only an administrator can give; read and write. An app's own folder there
                                     * needs nothing (purr_fsscope_app_sd) */

#define PURR_FSSCOPE_PATH_MAX 127

/* A clean absolute path: begins with "/", no empty, "." or ".." part, no backslash or control character, no trailing slash (except "/" itself), at most
 * PURR_FSSCOPE_PATH_MAX characters. */
int purr_fsscope_path_ok(const char *path);

/* What an app needs for `path` as the signed-in `user` sees it (write = 1 to make, change, move or remove it): a PURR_FSSCOPE_ value. An unclean path is denied. */
int purr_fsscope_need(const char *path, const char *user, int write);

/* Whether the entry `name` of the folder `dir` is shown in a listing: what no app may read is not listed either. */
int purr_fsscope_visible(const char *dir, const char *name, const char *user);

/* Whether `path` is inside (or is) the calling app's own folder on the SD card, /sd/purr/<app>/ (the folder the Store puts an SD asset of that name in). An app
 * may read that folder without asking, like Android's app-specific directory, and nothing else on the card through this. Segments ending in '.' or ' ' are
 * refused: FAT drops them, so two spellings would reach one file. */
int purr_fsscope_app_sd(const char *path, const char *app);

#ifdef __cplusplus
}
#endif

#endif /* PURR_FSSCOPE_H */
