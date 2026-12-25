/*
 * files.c - Files as a daemon (plan6.md, "apps as daemons with a UI description"). It draws nothing: it serves the places, the entries of a folder, one entry, and the first lines of a text file, and does
 * what the shell tells it (new folder, rename, copy, paste, delete). How it looks is in the toml files of ui/. A row's `go` field is the whole tap ("open:dir?path=..." for a folder, "open:item?path=..."
 * for a file), so one row template serves both. The old version that drew its own windows is legacy/files_v2.c. No libc. Paths with an "&" in them are not reachable (the screens' arguments are
 * "name=value&name=value") and a path is cut at 90 characters (a field of a row is that long).
 */
#include <stddef.h>
#include <stdint.h>

#include "purr_app_abi.h"
#include "purr_catcalls.h"
#include "purr_runtime.h"

extern const purr_app_uidesc_t purr_app_ui_descs[];          /* ui_blobs.c, generated */
extern const unsigned purr_app_ui_desc_count;

#define NO_OPT __attribute__((noinline, optimize("no-tree-loop-distribute-patterns")))
#define MAX_ENTRIES 40
#define SHOWN 20
#define NAME_LEN 28
#define PATH_LEN 96
#define TEXT_LINES 16
#define LINE_LEN 60
#define VIEW_MAX 1200

static const purr_app_env_t *s_env;
static const purr_cc_files_t *fl;
static char s_home[48];
static int s_admin, s_ok;
static char s_clip[PATH_LEN];                       /* the copied file, to paste */

static char s_name[MAX_ENTRIES][NAME_LEN];
static uint8_t s_dir[MAX_ENTRIES];
static uint32_t s_size[MAX_ENTRIES];
static int s_n;
static char s_listed[PATH_LEN];                     /* the folder s_name holds */
static char s_txt[VIEW_MAX + 1];
static int s_txt_n;                                 /* lines of the file in s_txt */

NO_OPT static int slen(const char *s) { int n = 0; while (s[n]) n++; return n; }
NO_OPT static int same(const char *a, const char *b) { while (*a && *a == *b) { a++; b++; } return *a == *b; }

NO_OPT static int lower(int c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }

NO_OPT static int cmp_ci(const char *a, const char *b)
{
    while (*a && lower((unsigned char)*a) == lower((unsigned char)*b)) {
        a++;
        b++;
    }
    return lower((unsigned char)*a) - lower((unsigned char)*b);
}

NO_OPT static void put(char *dst, const char *src, int cap)
{
    int i = 0;
    while (src && src[i] && i < cap - 1) {
        dst[i] = src[i];
        i++;
    }
    dst[i] = '\0';
}

NO_OPT static void append(char *dst, const char *src, int cap) { int n = slen(dst); put(dst + n, src, cap - n); }

NO_OPT static void arg_get(const char *args, const char *name, char *out, int cap)
{
    int nl = slen(name);
    out[0] = '\0';
    for (const char *p = args; *p;) {
        int k = 0;
        while (k < nl && p[k] == name[k]) {
            k++;
        }
        if (k == nl && p[nl] == '=') {
            int i = 0;
            for (const char *v = p + nl + 1; *v && *v != '&' && i < cap - 1; v++) {
                out[i++] = *v;
            }
            out[i] = '\0';
            return;
        }
        while (*p && *p != '&') {
            p++;
        }
        if (*p == '&') {
            p++;
        }
    }
}

NO_OPT static void line(char *out, int cap, const char *key, const char *val)
{
    append(out, key, cap);
    append(out, "=", cap);
    append(out, val, cap);
    append(out, "\n", cap);
}

/* dir + "/" + name into out ("/" + name for the root). */
NO_OPT static void join(char *out, const char *dir, const char *name, int cap)
{
    put(out, dir, cap);
    if (!same(dir, "/")) {
        append(out, "/", cap);
    }
    append(out, name, cap);
}

NO_OPT static const char *base_of(const char *p)
{
    const char *b = p;
    for (; *p; p++) {
        if (*p == '/' && p[1]) {
            b = p + 1;
        }
    }
    return b;
}

NO_OPT static void append_num(char *out, uint32_t v, int cap)
{
    char tmp[12];
    int t = 0;
    do {
        tmp[t++] = (char)('0' + v % 10);
        v /= 10;
    } while (v > 0 && t < 10);
    int o = slen(out);
    while (t > 0 && o < cap - 1) {
        out[o++] = tmp[--t];
    }
    out[o] = '\0';
}

/* a number of tenths as "4.0", with its unit */
NO_OPT static void append_tenths(char *out, uint32_t tenths, const char *unit, int cap)
{
    append_num(out, tenths / 10, cap);
    append(out, ".", cap);
    append_num(out, tenths % 10, cap);
    append(out, unit, cap);
}

/* "212 bytes", "12 KB", "4.0 MB": out holds 24. Binary units, cut rather than rounded. No 64-bit division: there is no libgcc here. */
NO_OPT static void fmt_size(char *out, uint32_t b)
{
    out[0] = '\0';
    if (b >= 1024u * 1024u * 1024u) {
        append_tenths(out, (b >> 20) * 10 / 1024, " GB", 24);
    } else if (b >= 1024u * 1024u) {
        append_tenths(out, (b >> 10) * 10 / 1024, " MB", 24);
    } else if (b >= 1024u) {
        append_num(out, b / 1024, 24);
        append(out, " KB", 24);
    } else {
        append_num(out, b, 24);
        append(out, " bytes", 24);
    }
}

/* "28.9 GB free" */
NO_OPT static void fmt_free(char *out, uint64_t bytes)
{
    uint32_t mib = (uint32_t)(bytes >> 20);
    out[0] = '\0';
    if (mib >= 1024) {
        append_tenths(out, mib * 10 / 1024, " GB free", 24);
    } else {
        append_num(out, mib, 24);
        append(out, " MB free", 24);
    }
}

/* ---------------------------------------------------------------- listing */

NO_OPT static void list_cb(const char *name, int is_dir, uint32_t size, void *ctx)
{
    (void)ctx;
    if (s_n < MAX_ENTRIES) {
        put(s_name[s_n], name, NAME_LEN);
        s_dir[s_n] = (uint8_t)(is_dir != 0);
        s_size[s_n] = size;
        s_n++;
    }
}

/* folders first, then by name without regard to case */
NO_OPT static void sort_entries(void)
{
    for (int i = 1; i < s_n; i++) {
        char nm[NAME_LEN];
        put(nm, s_name[i], NAME_LEN);
        uint8_t d = s_dir[i];
        uint32_t sz = s_size[i];
        int j = i - 1;
        while (j >= 0 && ((s_dir[j] < d) || (s_dir[j] == d && cmp_ci(s_name[j], nm) > 0))) {
            put(s_name[j + 1], s_name[j], NAME_LEN);
            s_dir[j + 1] = s_dir[j];
            s_size[j + 1] = s_size[j];
            j--;
        }
        put(s_name[j + 1], nm, NAME_LEN);
        s_dir[j + 1] = d;
        s_size[j + 1] = sz;
    }
}

NO_OPT static int load_dir(const char *path)
{
    s_n = 0;
    int rc = fl->list(path, list_cb, NULL);
    if (rc != PURR_FILES_OK) {
        s_listed[0] = '\0';
        return rc;
    }
    sort_entries();
    put(s_listed, path, PATH_LEN);
    return PURR_FILES_OK;
}

/* ---------------------------------------------------------------- views */

/* The card's row: 1 a card, 0 none, -1 no slot (or a system too old to say, or a user who may not see the card). free_bytes is 0 until the person has
 * opened the card once and allowed it. */
NO_OPT static int card_state(uint64_t *free_bytes)
{
    *free_bytes = 0;
    if (!s_admin || fl->version < 3 || fl->card == NULL) {
        return -1;
    }
    return fl->card(NULL, free_bytes);
}

NO_OPT static int places_count(void)
{
    uint64_t f;
    return 1 + (card_state(&f) >= 0 ? 1 : 0) + (s_admin ? 1 : 0);
}

NO_OPT static int places_row(int index, char *out, uint32_t cap)
{
    uint64_t free_bytes;
    int card = card_state(&free_bytes);
    if (index > 0 && card < 0) {
        index++;                                    /* no card row: the system files move up */
    }
    out[0] = '\0';
    if (index == 0) {
        line(out, (int)cap, "name", "Home");
        line(out, (int)cap, "sub", "Your files");
        char go[PATH_LEN + 16];
        put(go, "open:dir?path=", sizeof(go));
        append(go, s_home, sizeof(go));
        line(out, (int)cap, "go", go);
        return slen(out);
    }
    if (index == 1) {
        char sub[24];
        if (card == 0) {
            put(sub, "No card", sizeof(sub));
        } else if (free_bytes > 0) {
            fmt_free(sub, free_bytes);
        } else {
            put(sub, "In the slot", sizeof(sub));
        }
        line(out, (int)cap, "name", "SD card");
        line(out, (int)cap, "sub", sub);
        line(out, (int)cap, "go", card > 0 ? "open:card?path=/sd" : "");
        return slen(out);
    }
    if (index == 2 && s_admin) {
        line(out, (int)cap, "name", "System files");
        line(out, (int)cap, "sub", "Read only");
        line(out, (int)cap, "go", "open:dir?path=/");
        return slen(out);
    }
    return -1;
}

NO_OPT static int dir_count(const char *args)
{
    char path[PATH_LEN];
    arg_get(args, "path", path, sizeof(path));
    if (path[0] == '\0' || load_dir(path) != PURR_FILES_OK) {
        return 0;
    }
    return s_n < SHOWN ? s_n : SHOWN;
}

NO_OPT static int dir_row(const char *args, int index, char *out, uint32_t cap)
{
    char path[PATH_LEN], full[PATH_LEN + 16], sub[24];
    arg_get(args, "path", path, sizeof(path));
    if (!same(s_listed, path) || index < 0 || index >= s_n) {
        return -1;
    }
    out[0] = '\0';
    line(out, (int)cap, "name", s_name[index]);
    if (s_dir[index]) {
        put(sub, "Folder", sizeof(sub));
    } else {
        fmt_size(sub, s_size[index]);
    }
    line(out, (int)cap, "sub", sub);
    char p2[PATH_LEN];
    join(p2, path, s_name[index], sizeof(p2));
    put(full, "open:item?path=", sizeof(full));
    append(full, p2, sizeof(full));
    line(out, (int)cap, "go", full);
    return slen(out);
}

NO_OPT static int item_row(const char *args, char *out, uint32_t cap)
{
    char path[PATH_LEN], info[24], go[PATH_LEN + 16];
    uint32_t size = 0;
    int is_dir = 0;
    arg_get(args, "path", path, sizeof(path));
    if (path[0] == '\0' || fl->stat(path, &size, &is_dir) != PURR_FILES_OK) {
        return -1;
    }
    out[0] = '\0';
    line(out, (int)cap, "name", base_of(path));
    line(out, (int)cap, "path", path);
    if (is_dir) {
        put(info, "Folder", sizeof(info));
    } else {
        fmt_size(info, size);
    }
    line(out, (int)cap, "size", info);
    put(go, is_dir ? "open:dir?path=" : "open:text?path=", sizeof(go));
    append(go, path, sizeof(go));
    line(out, (int)cap, "open", go);
    return slen(out);
}

/* the first lines of a text file, one record each (printable ASCII only: anything else shows as a dot) */
NO_OPT static int text_count(const char *args)
{
    char path[PATH_LEN];
    arg_get(args, "path", path, sizeof(path));
    int n = path[0] ? fl->read(path, 0, s_txt, VIEW_MAX) : -1;
    s_txt_n = 0;
    if (n < 0) {
        return 0;
    }
    s_txt[n] = '\0';
    for (int i = 0; i < n; i++) {
        if (s_txt[i] == '\n') {
            s_txt_n++;
        }
    }
    if (n > 0 && s_txt[n - 1] != '\n') {
        s_txt_n++;
    }
    return s_txt_n < TEXT_LINES ? s_txt_n : TEXT_LINES;
}

NO_OPT static int text_row(int index, char *out, uint32_t cap)
{
    const char *p = s_txt;
    for (int i = 0; i < index && *p; i++) {
        while (*p && *p != '\n') {
            p++;
        }
        if (*p == '\n') {
            p++;
        }
    }
    if (index >= s_txt_n) {
        return -1;
    }
    char ln[LINE_LEN];
    int k = 0;
    for (; p[k] && p[k] != '\n' && k < LINE_LEN - 1; k++) {
        ln[k] = (p[k] >= 32 && p[k] < 127 && p[k] != '=') ? p[k] : (p[k] == '\t' ? ' ' : '.');
    }
    ln[k] = '\0';
    out[0] = '\0';
    line(out, (int)cap, "text", ln[0] ? ln : " ");
    return slen(out);
}

static int ask_permission(void)
{
    if (!s_ok) {
        s_ok = fl->home(s_home, sizeof(s_home)) >= 0;
        if (s_ok) {
            s_admin = fl->is_admin();
        }
    }
    return s_ok;
}

static int on_view_count(const char *view, const char *args)
{
    if (fl == NULL) {
        return -1;
    }
    if (!ask_permission()) {
        return 0;                                                /* the question is on the screen: nothing to show until it is answered */
    }
    if (same(view, "places")) return places_count();
    if (same(view, "dir")) return dir_count(args);
    if (same(view, "item")) return 1;
    if (same(view, "text")) return text_count(args);
    return -1;
}

static int on_view_row(const char *view, const char *args, int index, char *out, uint32_t cap)
{
    if (fl == NULL || !s_ok) {
        return -1;
    }
    if (same(view, "places")) return places_row(index, out, cap);
    if (same(view, "dir")) return dir_row(args, index, out, cap);
    if (same(view, "item")) return item_row(args, out, cap);
    if (same(view, "text")) return text_row(index, out, cap);
    return -1;
}

/* ---------------------------------------------------------------- actions */

NO_OPT static void changed(void)
{
    if (s_env != NULL && s_env->view_changed != NULL) {
        s_env->view_changed("dir");
        s_env->view_changed("item");
    }
}

NO_OPT static int on_action(const char *action, const char *args, char *out, uint32_t cap)
{
    char path[PATH_LEN], text[NAME_LEN], dst[PATH_LEN];
    out[0] = '\0';
    if (fl == NULL || !s_ok) {
        put(out, "Files is not ready", (int)cap);
        return -1;
    }
    arg_get(args, "path", path, sizeof(path));
    arg_get(args, "text", text, sizeof(text));
    if (same(action, "mkdir") || same(action, "rename")) {
        for (int i = 0; text[i]; i++) {
            if (text[i] == '/') {
                put(out, "A name has no slash", (int)cap);
                return -1;
            }
        }
        if (text[0] == '\0') {
            put(out, "A name is needed", (int)cap);
            return -1;
        }
        int rc;
        if (same(action, "mkdir")) {
            join(dst, path, text, sizeof(dst));
            rc = fl->mkdir(dst);
        } else {
            char dir[PATH_LEN];
            put(dir, path, sizeof(dir));
            int n = slen(dir);
            while (n > 1 && dir[n - 1] != '/') {
                n--;
            }
            dir[n > 1 ? n - 1 : 1] = '\0';
            join(dst, dir[0] ? dir : "/", text, sizeof(dst));
            rc = fl->rename(path, dst);
        }
        put(out, rc == PURR_FILES_OK ? "Done" : "Could not do that", (int)cap);
        changed();
        return rc == PURR_FILES_OK ? 0 : -1;
    }
    if (same(action, "copy")) {
        put(s_clip, path, sizeof(s_clip));
        put(out, "Copied: paste it in a folder", (int)cap);
        return 0;
    }
    if (same(action, "paste")) {
        uint32_t sz;
        int d;
        if (s_clip[0] == '\0') {
            put(out, "Nothing copied yet", (int)cap);
            return -1;
        }
        join(dst, path, base_of(s_clip), sizeof(dst));
        if (fl->stat(dst, &sz, &d) == PURR_FILES_OK) {          /* never overwrite: rename or delete first */
            put(out, "That name is taken", (int)cap);
            return -1;
        }
        int rc = fl->copy(s_clip, dst);
        put(out, rc == PURR_FILES_OK ? "Pasted" : "Could not copy", (int)cap);
        changed();
        return rc == PURR_FILES_OK ? 0 : -1;
    }
    if (same(action, "remove")) {
        int rc = fl->remove(path);
        put(out, rc == PURR_FILES_OK ? "Deleted" : "Could not delete (a folder must be empty)", (int)cap);
        changed();
        return rc == PURR_FILES_OK ? 0 : -1;
    }
    put(out, "Unknown action", (int)cap);
    return -1;
}

static int on_image(const char *id, uint16_t *px, uint32_t cap_px, int *w, int *h)
{
    (void)id;
    (void)px;
    (void)cap_px;
    (void)w;
    (void)h;
    return -1;
}

/* ---------------------------------------------------------------- lifecycle */

static int on_create(const purr_app_env_t *env, const void *state, uint32_t len)
{
    (void)state;
    (void)len;
    s_env = env;
    if (env == NULL || env->catcall_get == NULL) {
        return -1;
    }
    fl = (const purr_cc_files_t *)env->catcall_get("files", 1);
    if (fl != NULL) {
        ask_permission();                                         /* in the background the permission cannot be asked yet: the first view call does it */
    }
    return 0;
}

static void on_event(const purr_app_event_t *ev)
{
    if (fl != NULL && ev->type == PURR_APPEV_PERM) {
        s_ok = 0;
        ask_permission();
        changed();
    }
}

static void on_destroy(int reason)
{
    (void)reason;
}

static const purr_app_table3_t s_table = {
    .base = {
        .base = {.abi_version = PURR_APP_ABI_VERSION_3, .on_create = on_create, .on_destroy = on_destroy},
        .on_event = on_event,
        .memory_needed = 20480,
        .kind = PURR_APP_KIND_DAEMON,
        .flags = PURR_APP_F_BACKGROUND_OK,
    },
    .on_view_count = on_view_count,
    .on_view_row = on_view_row,
    .on_action = on_action,
    .on_image = on_image,
};

__attribute__((used))
const purr_app_table_t *files_entry(void)
{
    static purr_app_table3_t t;
    t = s_table;
    t.ui_descs = purr_app_ui_descs;
    t.ui_desc_count = purr_app_ui_desc_count;
    return (const purr_app_table_t *)&t;
}
