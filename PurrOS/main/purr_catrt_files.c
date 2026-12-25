/*
 * purr_catrt_files.c - the `files` catcall (purr_catcalls.h): what a file manager may do, and nothing more.
 *
 * The file system itself checks no owners (purr_fs.c), so what an app may reach is decided here: a path under /home/<signed-in user> needs "shared-storage" and
 * may be changed; the SD card needs "sd-card" (administrators only); any other path needs "system-files", which only an administrator can be granted, and is
 * read-only; and purr_fsscope.c keeps some places closed
 * to every app, whatever it was granted. One exception: an app reads and writes its own folder on the SD card (/sd/purr/<app>/) without asking.
 */
#include "purr_catrt_files.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_heap_caps.h"

#include "commands.h"
#include "login.h"
#include "purr_audit.h"
#include "purr_audit_plat.h"
#include "purr_catcalls.h"
#include "purr_catrt.h"
#include "purr_catrt_power.h"
#include "purr_fs.h"
#include "purr_fsscope.h"
#include "purr_perm.h"
#include "purr_runtime.h"
#include "purr_sd.h"
#include "purr_users.h"

#define PATH_MAX_LEN 120
#define COPY_MAX (64 * 1024)

static int is_admin_now(void)
{
    return purr_login_is_root() || purr_login_current()->role == PURR_ROLE_USER_ADMIN;
}

/* 0 if the calling app may do this to this path now, else a PURR_FILES_* code (ASK means a prompt is up). Which places are open at all is purr_fsscope's (other
 * apps' data, messages, contacts, permissions, the lock PIN, password hashes, Wi-Fi passwords, saved state and other users' homes are closed to every app). */
static int allow(const char *path, int write)
{
    if (path == NULL || !purr_catrt_str_ok(path, PATH_MAX_LEN + 1) || !purr_fsscope_path_ok(path)) {
        return PURR_FILES_BAD;
    }
    char app[PURR_RT_NAME_LEN];
    if (purr_catrt_caller(app, sizeof(app)) >= 0) {
        if (purr_audit_active()) {              /* every file call of an app, for the Auditor's flood rule */
            purr_audit_catcall(purr_audit_plat_ms(), app, PURR_AUDIT_CAT_FILES, write ? 2 : 1, purr_audit_plat_flags(app));
        }
        if (purr_fsscope_app_sd(path, app)) {
            return 0;
        }
    }
    switch (purr_fsscope_need(path, purr_login_current()->name, write)) {
    case PURR_FSSCOPE_HOME:
        return purr_catrt_perm_gate(PURR_PERM_SHARED_STORAGE);
    case PURR_FSSCOPE_SYSTEM:
        return is_admin_now() ? purr_catrt_perm_gate(PURR_PERM_SYSTEM_FILES) : PURR_FILES_DENIED;
    case PURR_FSSCOPE_CARD:
        return is_admin_now() ? purr_catrt_perm_gate(PURR_PERM_SD_CARD) : PURR_FILES_DENIED;
    default:
        return PURR_FILES_DENIED;
    }
}

static int map(int rc)
{
    return rc == 0 ? PURR_FILES_OK : PURR_FILES_BAD;
}

static int cc_home(char *buf, size_t cap)
{
    const char *user = purr_login_current()->name;
    if (user[0] == '\0' || buf == NULL || cap < 8 || !purr_catrt_ptr_ok(buf, cap, 1)) {
        return PURR_FILES_BAD;
    }
    return snprintf(buf, cap, "/home/%.24s", user);
}

static int cc_is_admin(void) { return is_admin_now(); }

typedef struct {
    void (*cb)(const char *name, int is_dir, uint32_t size, void *ctx);
    void *ctx;
    const char *dir;
} list_ctx_t;

static void list_thunk(void *vctx, const char *name, int is_dir, uint32_t size)
{
    list_ctx_t *l = vctx;
    if (purr_fsscope_visible(l->dir, name, purr_login_current()->name)) {       /* what no app may read is not listed either */
        l->cb(name, is_dir, size, l->ctx);
    }
}

static int cc_list(const char *path, void (*cb)(const char *name, int is_dir, uint32_t size, void *ctx), void *ctx)
{
    int a = allow(path, 0);
    if (a != 0 || cb == NULL || !purr_catrt_ptr_ok((const void *)cb, 1, 0)) {
        return a != 0 ? a : PURR_FILES_BAD;
    }
    char dir[PATH_MAX_LEN + 1];
    snprintf(dir, sizeof(dir), "%s", path);
    list_ctx_t l = {cb, ctx, dir};
    return map(purr_sd_is_path(dir) ? purr_sd_list(dir, list_thunk, &l) : purr_fs_list(purr_login_fs(), dir, list_thunk, &l));   /* /sd is the card */
}

static int cc_stat(const char *path, uint32_t *size, int *is_dir)
{
    int a = allow(path, 0);
    if (a != 0) {
        return a;
    }
    if ((size && !purr_catrt_ptr_ok(size, sizeof(*size), 1)) || (is_dir && !purr_catrt_ptr_ok(is_dir, sizeof(*is_dir), 1))) {
        return PURR_FILES_BAD;
    }
    uint32_t sz = 0;
    int dir = 0;
    if ((purr_sd_is_path(path) ? purr_sd_stat(path, &dir, &sz) : purr_fs_stat(purr_login_fs(), path, &dir, &sz)) != 0) {
        return PURR_FILES_BAD;
    }
    if (size != NULL) {
        *size = sz;
    }
    if (is_dir != NULL) {
        *is_dir = dir;
    }
    return PURR_FILES_OK;
}

static int read_impl(const char *path, uint32_t offset, void *buf, size_t len, int from_app)
{
    int a = allow(path, 0);
    if (a != 0 || buf == NULL || len == 0 || (from_app && !purr_catrt_ptr_ok(buf, len, 1))) {
        return a != 0 ? a : PURR_FILES_BAD;
    }
    /* A seek, not a read from the start: a game loads many pieces out of a large file. */
    if (purr_sd_is_path(path)) {
        int got = purr_sd_read_at(path, offset, buf, (uint32_t)len);
        return got < 0 ? PURR_FILES_BAD : got;
    }
    uint32_t got = 0, total = 0;
    return purr_fs_read_at(purr_login_fs(), path, offset, buf, (uint32_t)len, &got, &total) == 0 ? (int)got : PURR_FILES_BAD;
}

static int cc_read(const char *path, uint32_t offset, void *buf, size_t len)
{
    return read_impl(path, offset, buf, len, 1);
}

/* The whole of a file into PSRAM, with the calling app's permission, for the ui catcall's pictures. 0 and *out (the caller frees it) / *len, else a PURR_FILES_* code. */
int purr_catrt_files_load(const char *path, uint8_t **out, size_t *len, size_t max)
{
    uint32_t size = 0;
    int is_dir = 0;
    int rc = cc_stat(path, &size, &is_dir);
    if (rc != PURR_FILES_OK) {
        return rc;
    }
    if (is_dir || size == 0 || size > max) {
        return PURR_FILES_BAD;
    }
    uint8_t *buf = heap_caps_malloc(size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (buf == NULL) {
        return PURR_FILES_BAD;
    }
    int got = read_impl(path, 0, buf, size, 0);               /* one read: cc_read starts from the top each time */
    if (got != (int)size) {
        free(buf);
        return got < 0 ? got : PURR_FILES_BAD;
    }
    *out = buf;
    *len = size;
    return PURR_FILES_OK;
}

static int cc_mkdir(const char *path)
{
    int a = allow(path, 1);
    if (a != 0) {
        return a;
    }
    return map(purr_sd_is_path(path) ? purr_sd_mkdir(path) : purr_fs_mkdir(purr_login_fs(), path));
}

static int cc_remove(const char *path)
{
    int a = allow(path, 1);
    if (a != 0) {
        return a;
    }
    return map(purr_sd_is_path(path) ? purr_sd_remove(path) : purr_fs_remove(purr_login_fs(), path));
}

/* The folders above a file in the app's card folder, made as needed (/sd/purr, /sd/purr/<app> and what is below it). Errors show when the file is written. */
static void sd_parents(const char *path)
{
    char p[PATH_MAX_LEN + 1];
    snprintf(p, sizeof(p), "%s", path);
    for (char *q = p + 4; (q = strchr(q, '/')) != NULL; q++) {      /* after "/sd/" */
        *q = '\0';
        purr_sd_mkdir(p);
        *q = '/';
    }
}

static int cc_write(const char *path, const void *data, uint32_t len)
{
    int a = allow(path, 1);
    if (a != 0) {
        return a;
    }
    if (len > PURR_FILES_WRITE_MAX || (len > 0 && (data == NULL || !purr_catrt_ptr_ok(data, len, 0)))) {
        return PURR_FILES_BAD;
    }
    if (purr_sd_is_path(path)) {
        sd_parents(path);
        return map(purr_sd_write(path, data, len));
    }
    return map(purr_fs_write(purr_login_fs(), path, data, len) < 0 ? -1 : 0);
}

static int cc_rename(const char *from, const char *to)
{
    if (purr_sd_is_path(from) != purr_sd_is_path(to)) {
        return PURR_FILES_BAD;                      /* between the card and the flash it is a copy and a delete */
    }
    int a = allow(from, 1);
    if (a == 0) {
        a = allow(to, 1);
    }
    if (a != 0) {
        return a;
    }
    return map(purr_sd_is_path(from) ? purr_sd_rename(from, to) : purr_fs_rename(purr_login_fs(), from, to));
}

typedef struct {
    uint8_t *buf;
    size_t len, cap;
} acc_t;

static int acc_cb(void *vctx, const void *data, uint32_t n)
{
    acc_t *a = vctx;
    if (a->len + n > a->cap) {
        return -1;
    }
    memcpy(a->buf + a->len, data, n);
    a->len += n;
    return 0;
}

/* Between the card and the flash: the whole file in memory, up to what one write() may carry. */
static int copy_across(const char *from, const char *to)
{
    purr_fs_t *fs = purr_login_fs();
    int from_card = purr_sd_is_path(from), dir = 0;
    uint32_t sz = 0, old = 0;
    if ((from_card ? purr_sd_stat(from, &dir, &sz) : purr_fs_stat(fs, from, &dir, &sz)) != 0 || dir || sz > PURR_FILES_WRITE_MAX) {
        return PURR_FILES_BAD;
    }
    if ((from_card ? purr_fs_stat(fs, to, &dir, &old) : purr_sd_stat(to, &dir, &old)) == 0) {
        return PURR_FILES_BAD;                      /* never over an existing file */
    }
    acc_t acc = {heap_caps_malloc(sz != 0 ? sz : 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT), 0, sz};
    if (acc.buf == NULL) {
        return PURR_FILES_BAD;
    }
    int rc = 0;
    if (from_card) {
        rc = sz == 0 || purr_sd_read_at(from, 0, acc.buf, sz) == (int)sz ? 0 : -1;
        acc.len = sz;
        if (rc == 0) {
            rc = purr_fs_write(fs, to, acc.buf, (uint32_t)acc.len) < 0 ? -1 : 0;
        }
    } else {
        rc = purr_fs_read(fs, from, acc_cb, &acc);
        if (rc == 0) {
            rc = purr_sd_write(to, acc.buf, (uint32_t)acc.len);
        }
    }
    free(acc.buf);
    return map(rc);
}

static int cc_copy(const char *from, const char *to)
{
    int a = allow(from, 0);
    if (a == 0) {
        a = allow(to, 1);
    }
    if (a != 0) {
        return a;
    }
    if (purr_sd_is_path(from) && purr_sd_is_path(to)) {
        return map(purr_sd_copy(from, to));
    }
    if (purr_sd_is_path(from) || purr_sd_is_path(to)) {
        return copy_across(from, to);
    }
    purr_fs_t *fs = purr_login_fs();
    int dir = 0;
    uint32_t sz = 0;
    if (purr_fs_stat(fs, from, &dir, &sz) != 0 || dir || sz > COPY_MAX) {
        return PURR_FILES_BAD;
    }
    uint8_t *buf = heap_caps_malloc(COPY_MAX, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (buf == NULL) {
        buf = malloc(COPY_MAX);
    }
    if (buf == NULL) {
        return PURR_FILES_BAD;
    }
    acc_t acc = {buf, 0, COPY_MAX};
    int rc = purr_fs_read(fs, from, acc_cb, &acc);
    if (rc == 0) {
        rc = purr_fs_write(fs, to, buf, (uint32_t)acc.len) < 0 ? -1 : 0;
    }
    free(buf);
    return map(rc);
}

static int cc_card(uint64_t *total, uint64_t *free_bytes)
{
    if ((total != NULL && !purr_catrt_ptr_ok(total, sizeof(*total), 1)) || (free_bytes != NULL && !purr_catrt_ptr_ok(free_bytes, sizeof(*free_bytes), 1))) {
        return PURR_FILES_BAD;
    }
    if (total != NULL) {
        *total = 0;
    }
    if (free_bytes != NULL) {
        *free_bytes = 0;
    }
    if (!purr_sd_driver()) {
        return -1;
    }
    if (!purr_sd_present()) {
        return 0;
    }
    if (is_admin_now() && purr_catrt_perm_granted(PURR_PERM_SD_CARD)) {        /* asked only when the card is opened */
        purr_sd_status_t st;
        purr_sd_status(&st);
        if (total != NULL) {
            *total = st.total_bytes;
        }
        if (free_bytes != NULL) {
            *free_bytes = st.free_bytes;
        }
    }
    return 1;
}

static const purr_cc_files_t s_cc_files = {
    .version = 3,
    .home = cc_home,
    .is_admin = cc_is_admin,
    .list = cc_list,
    .stat = cc_stat,
    .read = cc_read,
    .mkdir = cc_mkdir,
    .remove = cc_remove,
    .rename = cc_rename,
    .copy = cc_copy,
    .write = cc_write,
    .card = cc_card,
};

void purr_catrt_files_init(void)
{
    purr_catrt_set_files(&s_cc_files);
}
