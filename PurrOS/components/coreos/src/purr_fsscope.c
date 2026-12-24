/* purr_fsscope.c - see purr_fsscope.h. */
#include "purr_fsscope.h"
#include "purr_util.h"

#include <stdio.h>
#include <string.h>

int purr_fsscope_path_ok(const char *path)
{
    if (path == NULL || path[0] != '/') {
        return 0;
    }
    size_t len = 0;
    while (path[len] != '\0') {
        unsigned char c = (unsigned char)path[len];
        if (c < 0x20 || c == 0x7f || c == '\\' || ++len > PURR_FSSCOPE_PATH_MAX) {
            return 0;
        }
    }
    if (len == 1) {
        return 1;                                   /* the root */
    }
    for (const char *q = path + 1;;) {
        const char *e = strchr(q, '/');
        size_t n = e != NULL ? (size_t)(e - q) : strlen(q);
        if (n == 0 || (n == 1 && q[0] == '.') || (n == 2 && q[0] == '.' && q[1] == '.')) {
            return 0;                               /* a double or trailing slash, "." or ".." */
        }
        if (e == NULL) {
            return 1;
        }
        q = e + 1;
    }
}

/* The path below `root` ("" for root itself), or NULL if it is not inside it. */
static const char *below(const char *path, const char *root)
{
    size_t n = strlen(root);
    if (strncmp(path, root, n) != 0) {
        return NULL;
    }
    return path[n] == '\0' ? path + n : path[n] == '/' ? path + n + 1 : NULL;
}

/* One path part against a name: exactly it, or a kept copy of it ("contacts.txt.bak"). */
static int is_file(const char *part, size_t n, const char *name)
{
    size_t len = strlen(name);
    return n >= len && memcmp(part, name, len) == 0 && (n == len || part[len] == '.');
}

static int is_part(const char *part, size_t n, const char *name)
{
    return strlen(name) == n && memcmp(part, name, n) == 0;
}

/* Inside the user's own folder: `rel` is the part below it ("" = the folder itself). */
static int home_need(const char *rel, int write)
{
    if (rel[0] == '\0') {
        return write ? PURR_FSSCOPE_DENY : PURR_FSSCOPE_HOME;     /* the home itself can be listed, never moved or removed */
    }
    const char *e = strchr(rel, '/');
    size_t n = e != NULL ? (size_t)(e - rel) : strlen(rel);
    if (rel[0] == '.') {
        return PURR_FSSCOPE_DENY;                   /* the hidden settings (.config holds the lock PIN) */
    }
    if (is_part(rel, n, "appdata") || is_part(rel, n, "messages")) {
        return PURR_FSSCOPE_DENY;                   /* apps' own data (the `storage` catcall gives an app its own), and the message store (`messaging`) */
    }
    if (is_file(rel, n, "contacts.txt") || is_file(rel, n, "messages.limit") || is_file(rel, n, "permissions.conf")) {
        return PURR_FSSCOPE_DENY;                   /* the address book (`contacts`), and what the apps have been allowed */
    }
    if (is_part(rel, n, "apps") || is_part(rel, n, "devapps")) {
        return write ? PURR_FSSCOPE_DENY : PURR_FSSCOPE_HOME;     /* installed packages: the Store changes them, nothing else */
    }
    return PURR_FSSCOPE_HOME;
}

int purr_fsscope_need(const char *path, const char *user, int write)
{
    if (!purr_fsscope_path_ok(path)) {
        return PURR_FSSCOPE_DENY;
    }
    const char *rel = below(path, "/home");
    if (rel != NULL && rel[0] != '\0') {                          /* inside /home */
        if (user == NULL || user[0] == '\0' || strchr(user, '/') != NULL || strlen(user) > 24) {
            return PURR_FSSCOPE_DENY;
        }
        const char *mine = below(rel, user);
        return mine != NULL ? home_need(mine, write) : PURR_FSSCOPE_DENY;      /* another user's home is closed to every app */
    }
    if (below(path, "/sd") != NULL) {
        return write && strcmp(path, "/sd") == 0 ? PURR_FSSCOPE_DENY : PURR_FSSCOPE_CARD;       /* the card itself is never moved or removed */
    }
    if (write) {
        return PURR_FSSCOPE_DENY;                   /* apps change nothing else outside the user's own folder */
    }
    const char *etc = below(path, "/etc");
    if (etc != NULL && (strncmp(etc, "shadow", 6) == 0 || strncmp(etc, "wifi", 4) == 0)) {
        return PURR_FSSCOPE_DENY;                   /* password hashes and Wi-Fi passwords, and their kept copies */
    }
    if (below(path, "/var/state") != NULL) {
        return PURR_FSSCOPE_DENY;                   /* apps' saved state */
    }
    return PURR_FSSCOPE_SYSTEM;
}

int purr_fsscope_visible(const char *dir, const char *name, const char *user)
{
    char child[PURR_FSSCOPE_PATH_MAX + 1];
    if (dir == NULL || name == NULL || strchr(name, '/') != NULL) {
        return 0;
    }
    int n = snprintf(child, sizeof(child), "%s%s%s", dir, strcmp(dir, "/") == 0 ? "" : "/", name);
    return n > 0 && (size_t)n < sizeof(child) && purr_fsscope_need(child, user, 0) != PURR_FSSCOPE_DENY;
}

int purr_fsscope_app_sd(const char *path, const char *app)
{
    if (!purr_fsscope_path_ok(path) || app == NULL || !purr_name_is_safe(app, 32)) {      /* FAT would take "doom." or a short name for another folder */
        return 0;
    }
    const char *rel = below(path, "/sd/purr");
    const char *mine = rel != NULL ? below(rel, app) : NULL;
    if (mine == NULL) {
        return 0;
    }
    for (const char *q = mine; *q != '\0'; q++) {
        if ((*q == '.' || *q == ' ') && (q[1] == '/' || q[1] == '\0')) {
            return 0;
        }
    }
    return 1;
}
