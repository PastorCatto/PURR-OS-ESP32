/*
 * purr_store.c - see purr_store.h and Repositories/SPEC.md.
 *
 * Layout on the root file system:
 *   /etc/repos.conf                       the repositories an administrator trusted (purr_repo_trust.h)
 *   /var/store/<id>/index.json (+ .sig)   the last signed index fetched from that repository, checked against its key
 *   /var/store/<id>/idx-<h8>.json (+ .sig) a copy of the index an install came from: the receipt of an app points at it
 *   /home/<user>/apps/<name>/receipt      repo=, idx=, sha= (the SHA-256 of the package)
 *   /home/<user>/assets/<item>/...        flash assets and extras, with a .version file
 *   /sd/purr/<item>/...                   SD card assets (when an SD card is mounted)
 */
#include "purr_io.h"
#include "purr_store.h"

#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "esp_attr.h"
#include "esp_heap_caps.h"
#if CONFIG_PURR_BOARD_COLOR_LCD
#include "lvgl.h"
#include "purr_lvgl.h"
#endif
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "commands.h"
#include "login.h"
#include "purr_brand.h"
#include "purr_sd.h"
#include "purr_sysupdate.h"
#include "purr_rd_host.h"
#include "purr_shell.h"
#include "purr_shell_abi.h"
#include "purr_ui_assets.h"
#include "purr_catcalls.h"
#include "purr_catrt.h"
#include "purr_catrt_power.h"
#include "purr_crypto_mbedtls.h"
#include "purr_fetch.h"
#include "purr_fs.h"
#include "purr_net.h"
#include "purr_netguard.h"
#include "purr_perm.h"
#include "purr_repo.h"
#include "purr_repo_trust.h"
#include "purr_settings.h"
#include "purr_users.h"
#include "purr_util.h"
#include "purr_ui_core.h"

#define TAG "store"
#define REPOS_PATH "/etc/repos.conf"
#define STORE_DIR "/var/store"
#define MAX_ITEMS 48
#define IDX8 8

typedef struct {
    int busy;
    int slot;
    char what[16], a[104], b[24];
    char msg[200];
    int rc;
    purr_netguard_who_t who;                /* the app the job works for: its network permission goes with it (the system's own job: no app) */
} job_t;

static job_t s_job;
static char s_last[200];
static char s_last_app[32];                 /* whose job s_last is from: what it says is for that app ("" = the system's) */
static SemaphoreHandle_t s_lock;
static purr_repos_t s_repos;
static int s_repos_loaded;

/* a repository fetched and checked, waiting for the person to read its fingerprint and say yes */
static struct {
    int valid;
    purr_repo_info_t info;
    char url[96];
    purr_repo_tier_t tier;
    purr_repo_add_class_t cls;
} s_pending;

static TaskHandle_t s_job_task;                     /* the task running the current job (it may rebuild the item list while the job is busy) */
static purr_store_item_t *s_items;
static int s_nitems, s_nupdates, s_items_dirty = 1;

/* What an item's page shows that the fixed catcall struct has no room for, row for row with s_items. */
typedef struct {
    char perms[128];                     /* the whole list the index gives */
    uint8_t perms_more;                  /* and there were more than that */
    uint8_t has_about;                   /* the entry names a details file */
} item_more_t;
static item_more_t *s_more;

/* The last details file fetched and checked (the "about" job), shown by details() for the item it belongs to. Allocated at the first one. */
typedef struct {
    char name[32], repo_id[20], version[16];
    purr_repo_about_t a;
} about_t;
static about_t *s_about;

/* ------------------------------------------------------------------ small helpers */

static purr_fs_t *fs(void)
{
    return purr_login_fs();
}

/* The files the Store touches live on the flash file system, or under /sd on the card; these pick by path. */
static int x_read(const char *path, purr_fs_read_fn cb, void *ctx)
{
    return purr_sd_is_path(path) ? purr_sd_read(path, cb, ctx) : purr_fs_read(fs(), path, cb, ctx);
}

static int x_write(const char *path, const void *data, uint32_t len)
{
    return purr_sd_is_path(path) ? purr_sd_write(path, data, len) : purr_fs_write(fs(), path, data, len);
}

static int x_mkdir(const char *path)
{
    return purr_sd_is_path(path) ? purr_sd_mkdir(path) : purr_fs_mkdir(fs(), path);
}

static int x_remove(const char *path)
{
    return purr_sd_is_path(path) ? purr_sd_remove(path) : purr_fs_remove(fs(), path);
}

static int x_list(const char *path, purr_fs_list_fn cb, void *ctx)
{
    return purr_sd_is_path(path) ? purr_sd_list(path, cb, ctx) : purr_fs_list(fs(), path, cb, ctx);
}

static void lock(void)
{
    if (s_lock == NULL) {
        s_lock = xSemaphoreCreateRecursiveMutex();
    }
    xSemaphoreTakeRecursive(s_lock, portMAX_DELAY);
}

static void unlock(void)
{
    xSemaphoreGiveRecursive(s_lock);
}

static void *big_alloc(size_t n)
{
    void *p = heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    return p != NULL ? p : malloc(n);
}

typedef struct {
    uint8_t *buf;
    uint32_t cap, len;
    int over;
} rb_t;

static int rb_cb(void *ctx, const void *data, uint32_t len)
{
    rb_t *r = ctx;
    if (r->len + len > r->cap) {
        r->over = 1;
        return 1;
    }
    memcpy(r->buf + r->len, data, len);
    r->len += len;
    return 0;
}

/* Reads a whole file into buf (cap bytes, NUL-terminated if there is room). Returns the length, or -1. */
static int read_file(const char *path, uint8_t *buf, uint32_t cap, uint32_t *len_out)
{
    rb_t r = {buf, cap > 0 ? cap - 1 : 0, 0, 0};
    if (x_read(path, rb_cb, &r) < 0 || r.over) {
        return -1;
    }
    buf[r.len] = '\0';
    if (len_out != NULL) {
        *len_out = r.len;
    }
    return (int)r.len;
}

static void mkdirs(const char *path)
{
    char tmp[160];
    snprintf(tmp, sizeof(tmp), "%s", path);
    for (char *p = tmp + 1; *p; p++) {
        if (*p == '/') {
            *p = '\0';
            x_mkdir(tmp);
            *p = '/';
        }
    }
    x_mkdir(tmp);
}

static void hex_of(const uint8_t *d, size_t n, char *out)
{
    static const char x[] = "0123456789abcdef";
    for (size_t i = 0; i < n; i++) {
        out[i * 2] = x[d[i] >> 4];
        out[i * 2 + 1] = x[d[i] & 15];
    }
    out[n * 2] = '\0';
}

static int is_admin_now(void)
{
    return purr_login_is_root() || purr_login_current()->role == PURR_ROLE_USER_ADMIN;
}

static const char *user_name(void)
{
    return purr_login_current()->name;
}

static void setmsg(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void setmsg(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(s_job.msg, sizeof(s_job.msg), fmt, ap);
    va_end(ap);
}

/* ------------------------------------------------------------------ the trusted list */

static void repos_load(void)
{
    lock();
    if (!s_repos_loaded && purr_fs_mounted(fs())) {
        static EXT_RAM_BSS_ATTR uint8_t buf[PURR_REPOS_MAX * 480 + 128];
        uint32_t n = 0;
        memset(&s_repos, 0, sizeof(s_repos));
        if (read_file(REPOS_PATH, buf, sizeof(buf), &n) >= 0) {
            purr_repos_parse((const char *)buf, n, &s_repos);
        }
        s_repos_loaded = 1;
    }
    unlock();
}

static int repos_save(void)
{
    static EXT_RAM_BSS_ATTR char buf[PURR_REPOS_MAX * 480 + 128];
    int n = purr_repos_format(&s_repos, buf, sizeof(buf));
    if (n < 0) {
        return -1;
    }
    return purr_fs_write(fs(), REPOS_PATH, buf, (uint32_t)n) < 0 ? -1 : 0;
}

/* ------------------------------------------------------------------ fetching a repository's files */

/* <base>/<rel> for a flat repository, <base>/purr/v1/<rel> for a tree. */
static int file_url(const purr_repo_entry_t *e, const char *rel, char *out, size_t cap)
{
    if (e->flat) {
        return snprintf(out, cap, "%s/%s", e->url, rel) < (int)cap ? 0 : -1;
    }
    return purr_repo_url_join(e->url, rel, out, cap);
}

static int fetch_to(const char *url, uint8_t *buf, size_t cap, size_t *got)
{
    esp_err_t err = purr_fetch_into(url, buf, cap, got);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "%s: %s", url, esp_err_to_name(err));
        return -1;
    }
    return 0;
}

static int net_up(void)
{
    purr_net_status_t st;
    purr_net_status(&st);
    return st.connected || purr_net_wired();
}

/* ------------------------------------------------------------------ add a repository */

static void tidy_base(const char *in, char *out, size_t cap)
{
    snprintf(out, cap, "%s", in);
    size_t n = strlen(out);
    while (n > 0 && out[n - 1] == '/') {
        out[--n] = '\0';
    }
    for (const char *suf = "/repo.json"; n > strlen(suf) && strcmp(out + n - strlen(suf), suf) == 0;) {   /* a pasted link to the file itself */
        out[n - strlen(suf)] = '\0';
        break;
    }
}

static int repo_add_fetch(const char *typed)
{
    char base[96], why[80];
    tidy_base(typed, base, sizeof(base));
    if (!purr_repo_url_allowed(PURR_REPO_STORE, base, why, sizeof(why))) {
        setmsg("That address is not allowed: %s.", why);
        return -1;
    }
    if (!net_up()) {
        setmsg("Connect to the network first.");
        return -1;
    }
    uint8_t *buf = big_alloc(8192);
    if (buf == NULL) {
        setmsg("Out of memory.");
        return -1;
    }
    char url[160];
    size_t got = 0, sgot = 0;
    uint8_t sigtxt[200];
    int flat = 1;
    purr_repo_entry_t probe = {.flat = 1};
    snprintf(probe.url, sizeof(probe.url), "%s", base);
    if (file_url(&probe, "repo.json", url, sizeof(url)) != 0 || fetch_to(url, buf, 4096, &got) != 0) {
        probe.flat = 0;                                         /* not a release folder: try a web host's purr/v1 tree */
        flat = 0;
        if (file_url(&probe, "repo.json", url, sizeof(url)) != 0 || fetch_to(url, buf, 4096, &got) != 0) {
            setmsg("I could not find a repository there. A repository has a repo.json.");
            free(buf);
            return -1;
        }
    }
    char sigurl[176];
    snprintf(sigurl, sizeof(sigurl), "%s.sig", url);
    if (fetch_to(sigurl, sigtxt, sizeof(sigtxt), &sgot) != 0) {
        setmsg("The repository has no repo.json.sig, so I cannot check who made it.");
        free(buf);
        return -1;
    }
    char err[96];
    memset(&s_pending, 0, sizeof(s_pending));
    uint8_t sig[PURR_SIG_LEN];
    if (purr_repo_info_parse((const char *)buf, got, &s_pending.info, err, sizeof(err)) != 0 || purr_repo_sig_decode((const char *)sigtxt, sgot, sig) != 0 ||
        purr_repo_info_check(&purr_crypto_mbedtls, &s_pending.info, buf, got, sig, err, sizeof(err)) != 0) {
        setmsg("That is not a repository I can trust: %s.", err[0] ? err : "its signature does not check out");
        memset(&s_pending, 0, sizeof(s_pending));
        free(buf);
        return -1;
    }
    free(buf);
    s_pending.info.flat = (uint8_t)flat;
    snprintf(s_pending.url, sizeof(s_pending.url), "%s", base);
    s_pending.tier = purr_repo_endorsement_tier(&purr_crypto_mbedtls, purr_os_keybag(), &s_pending.info);
    repos_load();
    s_pending.cls = purr_repos_classify(&s_repos, &s_pending.info, base);
    if (s_pending.tier == PURR_TIER_UNTRUSTED) {
        if (!purr_security_dev_active()) {
            setmsg("This repository says it is endorsed, but the endorsement does not check out. Developer mode has to be on to use it.");
            memset(&s_pending, 0, sizeof(s_pending));
            return -1;
        }
    }
    s_pending.valid = 1;
    setmsg("Check the fingerprint, then confirm.");
    return 0;
}

static int repo_confirm(void)
{
    if (!s_pending.valid) {
        setmsg("There is nothing to confirm.");
        return -1;
    }
    repos_load();
    lock();
    int rc = purr_repos_add(&s_repos, &s_pending.info, s_pending.url, s_pending.tier, (uint32_t)time(NULL) > 1000000000u ? (uint32_t)time(NULL) : 0);
    if (rc == 0) {
        purr_fs_mkdir(fs(), "/var");
        purr_fs_mkdir(fs(), STORE_DIR);
        rc = repos_save();
    }
    unlock();
    if (rc != 0) {
        setmsg("I could not save the list of repositories (it may be full).");
        return -1;
    }
    setmsg("Added %s (%s).", s_pending.info.name, purr_repo_tier_name(s_pending.tier));
    s_pending.valid = 0;
    s_items_dirty = 1;
    return 0;
}

static int repo_remove(const char *id)
{
    repos_load();
    lock();
    int rc = purr_repos_remove(&s_repos, id);
    if (rc == 0) {
        repos_save();
    }
    unlock();
    s_items_dirty = 1;
    if (rc != 0) {
        setmsg("There is no such repository.");
        return -1;
    }
    setmsg("Removed.");
    return 0;
}

/* ------------------------------------------------------------------ refresh: the signed index */

static int refresh_one(purr_repo_entry_t *e, char *note, size_t notecap)
{
    uint8_t *buf = big_alloc(PURR_REPO_MAX_INDEX + 256);
    if (buf == NULL) {
        snprintf(note, notecap, "out of memory");
        return -1;
    }
    char url[176];
    uint8_t sigtxt[200], sig[PURR_SIG_LEN];
    size_t got = 0, sgot = 0;
    int rc = -1;
    /* the release file first: if the repository has changed its key, it is not the repository that was trusted */
    {
        uint8_t rj[4200];
        size_t rgot = 0, rsgot = 0;
        char u2[176];
        if (file_url(e, "repo.json", u2, sizeof(u2)) == 0 && fetch_to(u2, rj, sizeof(rj) - 1, &rgot) == 0) {
            snprintf(u2 + strlen(u2), sizeof(u2) - strlen(u2), ".sig");
            purr_repo_info_t info;
            char err[96];
            if (fetch_to(u2, sigtxt, sizeof(sigtxt), &rsgot) == 0 && purr_repo_sig_decode((const char *)sigtxt, rsgot, sig) == 0 &&
                purr_repo_info_parse((const char *)rj, rgot, &info, err, sizeof(err)) == 0 &&
                purr_repo_info_check(&purr_crypto_mbedtls, &info, rj, rgot, sig, err, sizeof(err)) == 0 && strcmp(info.id, e->id) != 0) {
                e->tier = PURR_TIER_UNTRUSTED;
                lock();
                repos_save();
                unlock();
                snprintf(note, notecap, "%s changed its key. It is untrusted until an administrator adds it again.", e->name);
                free(buf);
                return -1;
            }
        }
    }
    if (file_url(e, "index.json", url, sizeof(url)) != 0 || fetch_to(url, buf, PURR_REPO_MAX_INDEX + 64, &got) != 0) {
        snprintf(note, notecap, "could not fetch the index of %s", e->name);
        goto out;
    }
    snprintf(url + strlen(url), sizeof(url) - strlen(url), ".sig");
    if (fetch_to(url, sigtxt, sizeof(sigtxt), &sgot) != 0 || purr_repo_sig_decode((const char *)sigtxt, sgot, sig) != 0) {
        snprintf(note, notecap, "%s has no signature on its index", e->name);
        goto out;
    }
    if (purr_repo_check_signed(&purr_crypto_mbedtls, e->pub, buf, got, sig) != 0) {
        snprintf(note, notecap, "the index of %s is not signed by its key: I ignored it", e->name);
        goto out;
    }
    purr_repo_index_t *idx = big_alloc(sizeof(*idx));
    if (idx == NULL) {
        snprintf(note, notecap, "out of memory");
        goto out;
    }
    purr_repo_kind_t kind = PURR_REPO_STORE;
    char err[96];
    if (purr_repo_index_parse((const char *)buf, got, idx, &kind, err, sizeof(err)) != 0 || strcmp(idx->id, e->id) != 0) {
        snprintf(note, notecap, "the index of %s is not usable (%s)", e->name, err[0] ? err : "it names another repository");
        free(idx);
        goto out;
    }
    int n = idx->count;
    free(idx);
    char dir[48], path[80];
    snprintf(dir, sizeof(dir), STORE_DIR "/%s", e->id);
    purr_fs_mkdir(fs(), "/var");
    purr_fs_mkdir(fs(), STORE_DIR);
    purr_fs_mkdir(fs(), dir);
    snprintf(path, sizeof(path), "%s/index.json", dir);
    purr_fs_write(fs(), path, buf, (uint32_t)got);
    snprintf(path, sizeof(path), "%s/index.json.sig", dir);
    purr_fs_write(fs(), path, sigtxt, (uint32_t)sgot);
    snprintf(note, notecap, "%s: %d item(s)", e->name, n);
    rc = 0;
out:
    free(buf);
    return rc;
}

static int refresh(const char *only_id)
{
    repos_load();
    if (s_repos.count == 0) {
        setmsg("No repository is trusted yet. Add one first.");
        return -1;
    }
    if (!net_up()) {
        setmsg("Connect to the network first.");
        return -1;
    }
    int ok = 0, bad = 0;
    char note[120] = "", all[200] = "";
    for (int i = 0; i < s_repos.count; i++) {
        purr_repo_entry_t *e = &s_repos.e[i];
        if (only_id != NULL && only_id[0] != '\0' && strcmp(only_id, e->id) != 0) {
            continue;
        }
        if (e->tier == PURR_TIER_UNTRUSTED && !purr_security_dev_active()) {
            continue;
        }
        if (refresh_one(e, note, sizeof(note)) == 0) {
            ok++;
        } else {
            bad++;
        }
        snprintf(all + strlen(all), sizeof(all) - strlen(all), "%s%s", all[0] ? "; " : "", note);
    }
    s_items_dirty = 1;
    snprintf(s_job.msg, sizeof(s_job.msg), "%s", all[0] ? all : "Nothing to refresh.");
    return bad && !ok ? -1 : 0;
}

/* ------------------------------------------------------------------ the item list */

static void assets_root(char *out, size_t cap)
{
    snprintf(out, cap, "/home/%s/assets", user_name());
}

static int sd_present_now(void)
{
    return purr_sd_present();
}

static void asset_version(const char *name, char *out, size_t cap)
{
    char path[160];
    uint8_t v[24];
    out[0] = '\0';
    const char *roots[5] = {NULL, "/sd/purr", "/ui/themes", "/sd/ui/themes", "/ui/shells"};         /* the last three are where a theme and a shell go */
    char ar[64];
    assets_root(ar, sizeof(ar));
    roots[0] = ar;
    for (int r = 0; r < 5; r++) {
        snprintf(path, sizeof(path), "%s/%s/.version", roots[r], name);
        if (read_file(path, v, sizeof(v), NULL) > 0) {
            snprintf(out, cap, "%s", (const char *)v);
            return;
        }
    }
}

/* A comma separated list cut at a whole name, with "..." when not all of it fits. */
static void short_list(char *out, size_t cap, const char *list, int more)
{
    size_t n = strlen(list);
    if (n < cap && !more) {
        snprintf(out, cap, "%s", list);
        return;
    }
    size_t keep = n < cap - 4 ? n : cap - 4;
    while (keep > 0 && keep < n && list[keep] != ',') {
        keep--;
    }
    snprintf(out, cap, "%.*s,...", (int)keep, list);
}

static void device_profile(purr_repo_device_t *d);
static int parse_receipt(const char *folder, char repo[20], char idx8[IDX8 + 1], uint8_t sha[32]);

/* Whether the installed app `name` came from repository `repo_id`: its receipt says so. One without a receipt (developer mode, a sideload) counts as yes, to warn rather than not. */
static int installed_from(const char *name, const char *repo_id)
{
    char folder[128], repo[20], idx8[IDX8 + 1];
    uint8_t sha[32];
    snprintf(folder, sizeof(folder), "/home/%.32s/apps/%.32s", user_name(), name);
    if (parse_receipt(folder, repo, idx8, sha) != 0) {
        return 1;
    }
    return strcmp(repo, repo_id) == 0 || strcmp(repo, "builtin") == 0;
}

/* The installed copy of an item is a version its repository withdrew: say so, and if nothing newer is offered the item's state says it too. */
static void flag_withdrawn(purr_store_item_t *it)
{
    if (it->state == PURR_STORE_UPDATE) {
        snprintf(it->desc, sizeof(it->desc), "Your %.15s was withdrawn by this repository. Update it now.", it->installed);
    } else {
        it->state = PURR_STORE_WITHDRAWN;
        snprintf(it->desc, sizeof(it->desc), "Your %.15s was withdrawn by this repository. Remove it.", it->installed);
    }
}

/* An installed app or asset whose only trace in this index is a withdrawal gets a row of its own, so it is not forgotten. */
static void add_withdrawn_rows(const purr_repo_index_t *idx, const purr_repo_entry_t *e, const purr_app_registry_t *reg)
{
    for (int w = 0; w < idx->nwithdrawn && s_nitems < MAX_ITEMS; w++) {
        const purr_repo_withdrawn_t *wd = &idx->withdrawn[w];
        if (purr_repo_index_find(idx, wd->name) != NULL) {
            continue;                                   /* the offered entry's row flags it */
        }
        char have[16] = "";
        if (wd->type == PURR_REPO_ITEM_APP) {
            const purr_app_entry_t *a = purr_appmgr_find(reg, wd->name);
            if (a != NULL && installed_from(wd->name, e->id)) {
                snprintf(have, sizeof(have), "%s", a->version);
            }
        } else {
            asset_version(wd->name, have, sizeof(have));
        }
        if (have[0] == '\0' || purr_repo_version_cmp(have, wd->version) != 0) {
            continue;                                   /* two entries that withdraw the same version would add two rows: an index's own mistake, harmless */
        }
        memset(&s_more[s_nitems], 0, sizeof(s_more[0]));
        purr_store_item_t *it = &s_items[s_nitems++];
        memset(it, 0, sizeof(*it));
        snprintf(it->name, sizeof(it->name), "%s", wd->name);
        snprintf(it->title, sizeof(it->title), "%s", wd->title);
        snprintf(it->version, sizeof(it->version), "%s", wd->version);
        snprintf(it->installed, sizeof(it->installed), "%s", have);
        snprintf(it->repo, sizeof(it->repo), "%s", e->name);
        snprintf(it->repo_id, sizeof(it->repo_id), "%s", e->id);
        snprintf(it->tier, sizeof(it->tier), "%s", purr_repo_tier_name((purr_repo_tier_t)e->tier));
        it->type = wd->type;
        it->state = PURR_STORE_INSTALLED;
        flag_withdrawn(it);
    }
}

static void rebuild_items(void)
{
    lock();
    if (s_items != NULL && (!s_items_dirty || (s_job.busy && xTaskGetCurrentTaskHandle() != s_job_task))) {   /* a job is using the shared scratch buffer: show what we had */
        unlock();
        return;
    }
    if (s_items == NULL) {
        s_items = big_alloc(sizeof(purr_store_item_t) * MAX_ITEMS);
    }
    if (s_more == NULL) {
        s_more = big_alloc(sizeof(item_more_t) * MAX_ITEMS);
    }
    s_nitems = s_nupdates = 0;
    if (s_items == NULL || s_more == NULL) {
        unlock();
        return;
    }
    repos_load();
    static EXT_RAM_BSS_ATTR purr_app_registry_t reg;
    memset(&reg, 0, sizeof(reg));
    if (user_name()[0] != '\0') {
        purr_apps_scan_current_user(&reg);
    }
    purr_repo_device_t dev;
    device_profile(&dev);
    purr_repo_index_t *idx = big_alloc(sizeof(*idx));
    uint8_t *buf = big_alloc(PURR_REPO_MAX_INDEX + 8);
    for (int r = 0; idx != NULL && buf != NULL && r < s_repos.count; r++) {
        const purr_repo_entry_t *e = &s_repos.e[r];
        if (e->tier == PURR_TIER_UNTRUSTED && !purr_security_dev_active()) {
            continue;
        }
        char path[80];
        uint32_t n = 0;
        snprintf(path, sizeof(path), STORE_DIR "/%s/index.json", e->id);
        purr_repo_kind_t kind = PURR_REPO_STORE;
        char err[64];
        if (read_file(path, buf, PURR_REPO_MAX_INDEX + 8, &n) < 0 || purr_repo_index_parse((const char *)buf, n, idx, &kind, err, sizeof(err)) != 0) {
            continue;
        }
        for (int i = 0; i < idx->count && s_nitems < MAX_ITEMS; i++) {
            const purr_repo_app_t *a = &idx->apps[i];
            item_more_t *more = &s_more[s_nitems];
            purr_store_item_t *it = &s_items[s_nitems++];
            memset(it, 0, sizeof(*it));
            memset(more, 0, sizeof(*more));
            snprintf(more->perms, sizeof(more->perms), "%s", a->perms);
            more->perms_more = a->perms_more;
            more->has_about = a->about[0] != '\0';
            snprintf(it->name, sizeof(it->name), "%s", a->name);
            snprintf(it->title, sizeof(it->title), "%s", a->title);
            snprintf(it->version, sizeof(it->version), "%s", a->version);
            snprintf(it->desc, sizeof(it->desc), "%s", a->desc);
            snprintf(it->repo, sizeof(it->repo), "%s", e->name);
            snprintf(it->repo_id, sizeof(it->repo_id), "%s", e->id);
            snprintf(it->tier, sizeof(it->tier), "%s", purr_repo_tier_name((purr_repo_tier_t)e->tier));
            short_list(it->perms, sizeof(it->perms), a->perms, a->perms_more);
            snprintf(it->category, sizeof(it->category), "%s", a->category);
            it->size = a->size;
            it->type = a->type;
            it->target = a->target;
            it->needs_sd = a->needs_sd;
            char unfit[40] = "";
            if (a->type == PURR_REPO_ITEM_APP) {
                purr_repo_fits(a, &dev, unfit, sizeof(unfit));
                const purr_app_entry_t *have = purr_appmgr_find(&reg, a->name);
                if (have != NULL) {
                    snprintf(it->installed, sizeof(it->installed), "%s", have->version);
                }
            } else {
                asset_version(a->name, it->installed, sizeof(it->installed));
            }
            if (it->installed[0]) {
                it->state = purr_repo_version_cmp(a->version, it->installed) > 0 ? PURR_STORE_UPDATE : PURR_STORE_INSTALLED;
                if (purr_repo_withdrawn(idx, a->name, it->installed) && (a->type != PURR_REPO_ITEM_APP || installed_from(a->name, e->id))) {
                    flag_withdrawn(it);
                }
                s_nupdates += it->state == PURR_STORE_UPDATE;
            } else if (unfit[0]) {                   /* the requirements block: the reason goes in `perms`, which the struct already had room for */
                it->state = PURR_STORE_UNFIT;
                snprintf(it->perms, sizeof(it->perms), "%s", unfit);
            }
        }
        add_withdrawn_rows(idx, e, &reg);
    }
    free(idx);
    free(buf);
    s_items_dirty = 0;
    unlock();
}

/* What this device offers, for the requirements block of an app (purr_repo_fits). Cheap; asked per item. */
static void device_profile(purr_repo_device_t *d)
{
    memset(d, 0, sizeof(*d));
#if CONFIG_PURR_BOARD_COLOR_LCD                          /* a board with a screen; the headless ones have no LVGL and screen 0 x 0 */
    lv_display_t *disp = lv_display_get_default();
    if (disp != NULL) {
        d->screen_w = (int)lv_display_get_horizontal_resolution(disp);
        d->screen_h = (int)lv_display_get_vertical_resolution(disp);
        d->touch = 1;                                   /* every screen of ours takes touch */
    }
    d->keys = purr_lvgl_keypad() != NULL;
#endif
    d->ram_kb = (int)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) / 1024);
    d->psram_kb = (int)(heap_caps_get_total_size(MALLOC_CAP_SPIRAM) / 1024);
    d->has_sd = purr_sd_present();
    char kitten[16];
    purr_sysupdate_versions(d->os, kitten);               /* the signed kernel slot's version, as Settings > About shows it */
}

/* ------------------------------------------------------------------ install and remove */

typedef struct {
    char name[24][40];
    uint8_t dir[24];
    int n;
} dirlist_t;

static void dl_cb(void *ctx, const char *name, int is_dir, uint32_t size)
{
    dirlist_t *d = ctx;
    (void)size;
    if (d->n < 24) {
        snprintf(d->name[d->n], sizeof(d->name[0]), "%s", name);
        d->dir[d->n] = (uint8_t)(is_dir != 0);
        d->n++;
    }
}

/* Removes everything under path (not path itself). */
static void rm_tree(const char *path, int depth)
{
    if (depth > 6) {
        return;
    }
    dirlist_t *d = malloc(sizeof(*d));
    if (d == NULL) {
        return;
    }
    for (int pass = 0; pass < 8; pass++) {                 /* a folder of more than 24 entries is emptied in several passes */
        d->n = 0;
        x_list(path, dl_cb, d);
        if (d->n == 0) {
            break;
        }
        for (int i = 0; i < d->n; i++) {
            char sub[200];
            snprintf(sub, sizeof(sub), "%s/%s", path, d->name[i]);
            if (d->dir[i]) {
                rm_tree(sub, depth + 1);
            }
            x_remove(sub);
        }
    }
    free(d);
}

/* The destination folder of an asset or extra for this device, or "" with the reason in why. */
/* The saved index of a repository, read, its signature checked against the repository's key, and parsed. `ibuf` gets the bytes (PURR_REPO_MAX_INDEX + 8),
 * `sigtxt` its signature text. 0, or -1 with the reason in the job's message. */
static int load_index(const purr_repo_entry_t *e, uint8_t *ibuf, uint32_t *n, uint8_t *sigtxt, size_t sigcap, uint32_t *sn, purr_repo_index_t *idx)
{
    char path[96];
    uint8_t sig[PURR_SIG_LEN];
    snprintf(path, sizeof(path), STORE_DIR "/%s/index.json", e->id);
    if (read_file(path, ibuf, PURR_REPO_MAX_INDEX + 8, n) < 0) {
        setmsg("Refresh %s first.", e->name);
        return -1;
    }
    snprintf(path, sizeof(path), STORE_DIR "/%s/index.json.sig", e->id);
    if (read_file(path, sigtxt, sigcap, sn) < 0 || purr_repo_sig_decode((const char *)sigtxt, *sn, sig) != 0 ||
        purr_repo_check_signed(&purr_crypto_mbedtls, e->pub, ibuf, *n, sig) != 0) {
        setmsg("The saved index of %s does not check out. Refresh it.", e->name);
        return -1;
    }
    purr_repo_kind_t kind = PURR_REPO_STORE;
    char err[64];
    if (purr_repo_index_parse((const char *)ibuf, *n, idx, &kind, err, sizeof(err)) != 0) {
        setmsg("The index of %s is not usable.", e->name);
        return -1;
    }
    return 0;
}

static int asset_dest(const purr_repo_app_t *a, char *out, size_t cap, char *why, size_t whycap)
{
    int sd = sd_present_now();
    if (a->type == PURR_REPO_ITEM_THEME) {                       /* /ui/themes/<name> in LittleFS (three slots), or the same folder on the SD card */
        if (a->target == PURR_REPO_TARGET_SD && !sd) {
            snprintf(why, whycap, "%s is for an SD card, and there is none.", a->title);
            return -1;
        }
        snprintf(out, cap, a->target == PURR_REPO_TARGET_SD ? "/sd/ui/themes/%s" : "/ui/themes/%s", a->name);
        return 0;
    }
    if (a->type == PURR_REPO_ITEM_SHELL) {                       /* /ui/shells/<name> in LittleFS: code that runs in the kernel never goes on the SD card */
        snprintf(out, cap, "/ui/shells/%s", a->name);
        return 0;
    }
    int use_sd = a->target == PURR_REPO_TARGET_SD || (a->target == PURR_REPO_TARGET_ANY && sd && a->needs_sd);
    if (a->needs_sd && !sd) {
        snprintf(why, whycap, "%s needs an SD card, and there is none.", a->title);
        return -1;
    }
    if (a->target == PURR_REPO_TARGET_SD && !sd) {
        snprintf(why, whycap, "%s is for an SD card, and there is none.", a->title);
        return -1;
    }
    if (use_sd) {
        snprintf(out, cap, "/sd/purr/%s", a->name);
    } else {
        char ar[64];
        assets_root(ar, sizeof(ar));
        snprintf(out, cap, "%s/%s", ar, a->name);
    }
    return 0;
}

static int install_item(const char *name, const char *repo_id)
{
    repos_load();
    const purr_repo_entry_t *e = purr_repos_find(&s_repos, repo_id);
    if (e == NULL) {
        setmsg("That repository is not trusted.");
        return -1;
    }
    if (e->tier == PURR_TIER_UNTRUSTED && !purr_security_dev_active()) {
        setmsg("%s is untrusted. Developer mode has to be on to use it.", e->name);
        return -1;
    }
    if (!net_up()) {
        setmsg("Connect to the network first.");
        return -1;
    }
    if (user_name()[0] == '\0') {
        setmsg("Sign in first.");
        return -1;
    }
    uint8_t *ibuf = big_alloc(PURR_REPO_MAX_INDEX + 8);
    purr_repo_index_t *idx = big_alloc(sizeof(*idx));
    uint8_t *pkg = NULL;
    int rc = -1;
    if (ibuf == NULL || idx == NULL) {
        setmsg("Out of memory.");
        goto done;
    }
    uint8_t sigtxt[200];
    uint32_t n = 0, sn = 0;
    if (load_index(e, ibuf, &n, sigtxt, sizeof(sigtxt), &sn, idx) != 0) {
        goto done;
    }
    const purr_repo_app_t *a = purr_repo_index_find(idx, name);
    if (a == NULL) {
        setmsg("%s does not offer %s.", e->name, name);
        goto done;
    }
    if (a->type == PURR_REPO_ITEM_APP) {                 /* the requirements block: say no before downloading, not after */
        purr_repo_device_t dev;
        char why[48];
        device_profile(&dev);
        if (!purr_repo_fits(a, &dev, why, sizeof(why))) {
            setmsg("%s %s.", a->title, why);
            goto done;
        }
    }
    char url[200];
    if (file_url(e, a->url, url, sizeof(url)) != 0) {
        setmsg("The address of %s is not valid.", name);
        goto done;
    }
    char dest[120] = "";
    if (a->type != PURR_REPO_ITEM_APP) {
        char why[100];
        if (asset_dest(a, dest, sizeof(dest), why, sizeof(why)) != 0) {
            setmsg("%s", why);
            goto done;
        }
        if (a->type == PURR_REPO_ITEM_THEME && strncmp(dest, "/sd/", 4) != 0 && purr_ui_theme_slots_used(a->name) >= PURR_UI_THEME_SLOTS) {
            setmsg("Three themes are installed. Remove one in Settings first, or put this one on the SD card.");
            goto done;
        }
        if (a->type == PURR_REPO_ITEM_SHELL) {
            purr_shell_info_t have[8];
            int nh = purr_shell_list(have, 8), already = 0;
            for (int i = 0; i < nh; i++) {
                already |= strcmp(have[i].id, a->name) == 0;
            }
            if (!already && nh >= 6) {
                setmsg("Six shells are installed. Remove one in Settings or the Store first.");
                goto done;
            }
        }
        if (strncmp(dest, "/sd/", 4) != 0) {                   /* flash: leave room (never past 90 % full) */
            uint32_t used = 0, total = 0;
            if (purr_fs_usage(fs(), &used, &total) == 0 && total > 0 && ((uint64_t)used * 4096 + a->size) * 100 > (uint64_t)total * 4096 * 90) {
                setmsg("There is not enough room for %s (it needs %u KB).", a->title, (unsigned)((a->size + 1023) / 1024));
                goto done;
            }
        }
    }
    pkg = big_alloc((size_t)a->size + 64);
    if (pkg == NULL) {
        setmsg("Out of memory for the download.");
        goto done;
    }
    size_t got = 0;
    if (fetch_to(url, pkg, (size_t)a->size + 64, &got) != 0) {
        setmsg("Could not download %s.", name);
        goto done;
    }
    purr_repo_pkg_result_t chk = purr_repo_check_package(a, pkg, got);
    if (chk != PURR_REPO_PKG_OK) {
        setmsg("The download of %s does not match the signed index (%s). Nothing was installed.", name, purr_repo_pkg_result_name(chk));
        goto done;
    }
    /* the receipt's copy of the index the package came from */
    uint8_t ih[32];
    char i8[IDX8 + 1], full[65];
    purr_sha256(ibuf, n, ih);
    hex_of(ih, IDX8 / 2, i8);
    char snap[96];
    snprintf(snap, sizeof(snap), STORE_DIR "/%s/idx-%s.json", e->id, i8);
    purr_fs_write(fs(), snap, ibuf, n);
    snprintf(snap, sizeof(snap), STORE_DIR "/%s/idx-%s.json.sig", e->id, i8);
    purr_fs_write(fs(), snap, sigtxt, sn);
    hex_of(a->sha256, 32, full);
    if (a->type == PURR_REPO_ITEM_APP) {
        if (purr_apps_install_vouched(pkg, got, name, e->id, i8, full, s_job.msg, sizeof(s_job.msg)) != 0) {
            goto done;
        }
        setmsg("Installed %s %s.", a->title, a->version);
    } else {
        char file[200];
        snprintf(file, sizeof(file), "%s/%s", dest, a->dest);
        mkdirs(dest);
        char folder[200];
        snprintf(folder, sizeof(folder), "%s", file);
        char *sl = strrchr(folder, '/');
        if (sl != NULL) {
            *sl = '\0';
            mkdirs(folder);
        }
        if (x_write(file, pkg, (uint32_t)got) < 0) {
            setmsg("Could not write %s.", a->dest);
            goto done;
        }
        if (a->type == PURR_REPO_ITEM_THEME) {                  /* what Settings shows: the index entry's title, the repository, the shell it is for */
            char conf[220], title[64], who[40];
            snprintf(title, sizeof(title), "%s", a->title);
            snprintf(who, sizeof(who), "%s", e->name);
            for (char *c = title; *c; c++) { if ((unsigned char)*c < 32) *c = ' '; }
            for (char *c = who; *c; c++) { if ((unsigned char)*c < 32) *c = ' '; }
            const char *shell = strcmp(a->category, "w10m") == 0 || strcmp(a->category, "android") == 0 ? a->category : "any";
            snprintf(conf, sizeof(conf), "name=%s\nauthor=%s\nversion=%s\nshell=%s\n", title, who, a->version, shell);
            char cf[200];
            snprintf(cf, sizeof(cf), "%s/theme.conf", dest);
            x_write(cf, conf, (uint32_t)strlen(conf));
        }
        char vfile[200];
        snprintf(vfile, sizeof(vfile), "%s/.version", dest);
        x_write(vfile, a->version, (uint32_t)strlen(a->version));
        if (a->type == PURR_REPO_ITEM_SHELL) {                  /* what Settings lists: the index entry's title, the repository, the skin; then the shell is checked the way the loader will */
            char conf[220], title[64], who[40];
            snprintf(title, sizeof(title), "%s", a->title);
            snprintf(who, sizeof(who), "%s", e->name);
            for (char *c = title; *c; c++) { if ((unsigned char)*c < 32) *c = ' '; }
            for (char *c = who; *c; c++) { if ((unsigned char)*c < 32) *c = ' '; }
            snprintf(conf, sizeof(conf), "name=%s\nauthor=%s\nversion=%s\nskin=%s\n", title, who, a->version, strcmp(a->category, "android") == 0 ? "android" : "w10m");
            char cf[200];
            snprintf(cf, sizeof(cf), "%s/shell.conf", dest);
            x_write(cf, conf, (uint32_t)strlen(conf));
            int chk = purr_shell_module_check(a->name, NULL, 0);
            if (chk == PURR_SHELL_CHECK_OK) {
                setmsg("Installed %s %s. Choose it in Settings, Interface; it starts after a restart.", a->title, a->version);
            } else if (chk == PURR_SHELL_CHECK_INCOMPATIBLE) {
                setmsg("Installed %s %s, but it needs an update to work with this system, so it will not start yet.", a->title, a->version);
            } else {
                setmsg("Installed %s %s, but this device does not trust its signature, so it will not start.", a->title, a->version);
            }
            goto shell_done;
        }
        setmsg("Saved %s %s.", a->title, a->version);
shell_done:
        ;
    }
    rc = 0;
done:
    free(pkg);
    free(ibuf);
    free(idx);
    s_items_dirty = 1;
    return rc;
}

/* The "about" job: fetch an item's details file, check it against the signed index, parse it. Having none is not an error. */
static int about_item(const char *name, const char *repo_id)
{
    repos_load();
    const purr_repo_entry_t *e = purr_repos_find(&s_repos, repo_id);
    if (e == NULL || (e->tier == PURR_TIER_UNTRUSTED && !purr_security_dev_active())) {
        setmsg("I do not know that repository.");
        return -1;
    }
    uint8_t *ibuf = big_alloc(PURR_REPO_MAX_INDEX + 8), *buf = big_alloc(PURR_REPO_MAX_ABOUT + 8);
    purr_repo_index_t *idx = big_alloc(sizeof(*idx));
    about_t *got_about = big_alloc(sizeof(*got_about));
    int rc = -1;
    uint8_t sigtxt[200];
    uint32_t n = 0, sn = 0;
    if (ibuf == NULL || buf == NULL || idx == NULL || got_about == NULL) {
        setmsg("Out of memory.");
        goto done;
    }
    if (load_index(e, ibuf, &n, sigtxt, sizeof(sigtxt), &sn, idx) != 0) {
        goto done;
    }
    const purr_repo_app_t *a = purr_repo_index_find(idx, name);
    if (a == NULL || a->about[0] == '\0') {
        rc = 0;
        goto done;
    }
    char url[200];
    if (!net_up()) {
        setmsg("Connect to the network to read more about it.");
        goto done;
    }
    if (file_url(e, a->about, url, sizeof(url)) != 0) {
        setmsg("The address of its details is not valid.");
        goto done;
    }
    size_t got = 0;
    if (fetch_to(url, buf, PURR_REPO_MAX_ABOUT + 8, &got) != 0) {
        setmsg("Could not fetch its details.");
        goto done;
    }
    uint8_t h[32];
    purr_sha256(buf, got, h);
    if (got > PURR_REPO_MAX_ABOUT || memcmp(h, a->about_sha256, sizeof(h)) != 0) {
        setmsg("Its details do not match the signed index: not shown.");
        goto done;
    }
    if (purr_repo_about_parse((const char *)buf, got, a->name, a->version, &got_about->a) != 0) {
        setmsg("Its details file is not usable.");
        goto done;
    }
    snprintf(got_about->name, sizeof(got_about->name), "%s", a->name);
    snprintf(got_about->repo_id, sizeof(got_about->repo_id), "%s", e->id);
    snprintf(got_about->version, sizeof(got_about->version), "%s", a->version);
    lock();
    free(s_about);
    s_about = got_about;
    got_about = NULL;
    unlock();
    rc = 0;
done:
    free(ibuf);
    free(buf);
    free(idx);
    free(got_about);
    return rc;
}

static int remove_item(const char *name, const char *repo_id)
{
    rebuild_items();
    for (int i = 0; i < s_nitems; i++) {
        if (strcmp(s_items[i].name, name) == 0 && strcmp(s_items[i].repo_id, repo_id) == 0) {
            if (s_items[i].type == PURR_REPO_ITEM_APP) {
                if (purr_apps_remove(name) != 0) {
                    setmsg("%s is not installed.", name);
                    return -1;
                }
            } else if (s_items[i].type == PURR_REPO_ITEM_SHELL) {
                char chosen[24], dir[96];
                purr_shell_chosen(chosen, sizeof(chosen));
                if (strcmp(chosen, name) == 0) {
                    purr_shell_choose("builtin");                  /* the next start uses the built-in shell */
                }
                snprintf(dir, sizeof(dir), "/ui/shells/%s", name);
                rm_tree(dir, 0);
                purr_fs_remove(fs(), dir);
            } else if (s_items[i].type == PURR_REPO_ITEM_THEME) {
                purr_ui_theme_remove(name);
                char sdir[120];
                snprintf(sdir, sizeof(sdir), "/sd/ui/themes/%s", name);
                if (sd_present_now()) {
                    rm_tree(sdir, 0);
                    x_remove(sdir);
                }
            } else {
                char ar[64], dir[120];
                assets_root(ar, sizeof(ar));
                snprintf(dir, sizeof(dir), "%s/%s", ar, name);
                rm_tree(dir, 0);
                purr_fs_remove(fs(), dir);
                snprintf(dir, sizeof(dir), "/sd/purr/%s", name);
                if (sd_present_now()) {
                    rm_tree(dir, 0);
                    x_remove(dir);
                }
            }
            s_items_dirty = 1;
            setmsg("Removed %s.", name);
            return 0;
        }
    }
    setmsg("I do not know %s.", name);
    return -1;
}

static int update_all(void)
{
    rebuild_items();
    int done = 0, failed = 0;
    char last[200] = "";
    purr_store_item_t *snapshot = big_alloc(sizeof(purr_store_item_t) * MAX_ITEMS);
    if (snapshot == NULL) {
        setmsg("Out of memory.");
        return -1;
    }
    int n = s_nitems;
    memcpy(snapshot, s_items, sizeof(purr_store_item_t) * (size_t)n);
    for (int i = 0; i < n; i++) {
        if (snapshot[i].state != PURR_STORE_UPDATE) {
            continue;
        }
        if (install_item(snapshot[i].name, snapshot[i].repo_id) == 0) {
            done++;
        } else {
            failed++;
            snprintf(last, sizeof(last), "%s", s_job.msg);
        }
    }
    free(snapshot);
    if (done + failed == 0) {
        setmsg("Everything is up to date.");
        return 0;
    }
    setmsg("Updated %d item(s)%s%.120s", done, failed ? ". Not updated: " : ".", failed ? last : "");
    return failed && !done ? -1 : 0;
}

static int check_updates(void)
{
    if (refresh("") != 0 && s_repos.count == 0) {
        return -1;
    }
    rebuild_items();
    int withdrawn = 0;
    for (int i = 0; i < s_nitems; i++) {
        withdrawn += s_items[i].state == PURR_STORE_WITHDRAWN;
    }
    if (s_nupdates > 0 || withdrawn > 0) {
        char line[96];
        int n = 0;
        if (s_nupdates > 0) {
            n = snprintf(line, sizeof(line), "%d update%s ready in the Store", s_nupdates, s_nupdates == 1 ? "" : "s");
        }
        if (withdrawn > 0) {
            snprintf(line + n, sizeof(line) - (size_t)n, "%s%d installed item%s withdrawn: see the Store", n ? "; " : "", withdrawn, withdrawn == 1 ? "" : "s");
        }
        w10m_note_post("Store", line);
        setmsg("%s", line);
    } else {
        setmsg("Everything is up to date.");
    }
    return 0;
}

/* Whether the list already holds the official repository (by address; its key was checked when it was added). */
static int has_official(void)
{
    char base[96];
    tidy_base(PURR_REPO_OFFICIAL_URL, base, sizeof(base));
    for (int i = 0; i < s_repos.count; i++) {
        if (strcmp(s_repos.e[i].url, base) == 0) {
            return 1;
        }
    }
    return 0;
}

/* The Store keeps itself current from the OFFICIAL repository only (the project's own key): a newer "store" (and its companion "storesvc") there replaces the copy the
 * kernel seeded or an older update. An app that is running is left alone until the next sign-in (its files are in use). Started by self_update_task, not by an app. */
static int self_update(void)
{
    repos_load();
    char base[96];
    tidy_base(PURR_REPO_OFFICIAL_URL, base, sizeof(base));
    char rid[20] = "";
    for (int i = 0; i < s_repos.count; i++) {
        if (strcmp(s_repos.e[i].url, base) == 0 && s_repos.e[i].tier == PURR_TIER_OFFICIAL) {
            snprintf(rid, sizeof(rid), "%s", s_repos.e[i].id);
        }
    }
    if (rid[0] == '\0') {
        setmsg("The official repository is not set up.");
        return -1;
    }
    if (refresh(rid) != 0) {
        return -1;
    }
    static const char *const mine[] = {"store", "storesvc"};
    int done = 0;
    for (size_t k = 0; k < sizeof(mine) / sizeof(mine[0]); k++) {
        rebuild_items();
        int want = 0;
        for (int i = 0; i < s_nitems; i++) {
            if (strcmp(s_items[i].name, mine[k]) == 0 && strcmp(s_items[i].repo_id, rid) == 0 && s_items[i].type == PURR_REPO_ITEM_APP &&
                s_items[i].state == PURR_STORE_UPDATE) {
                want = 1;
            }
        }
        if (!want || purr_catrt_slot_of(mine[k]) >= 0) {
            continue;
        }
        if (install_item(mine[k], rid) == 0) {
            done++;
        }
    }
    setmsg(done ? "The Store was updated." : "The Store is up to date.");
    if (done) {
        w10m_note_post("Store", "The Store was updated.");
    }
    return 0;
}

static void job_task(void *arg);

/* The Store's own check is part of the background updates: it runs only while "store.auto_update" is on, as often as "store.check_hours", and not at all while the
 * companion is running (the companion does the same and more). With the switch off the task ends at once and holds nothing. */
static volatile int s_self_task;

static int background_updates_on(void)
{
    return purr_settings_kv_int("store.auto_update", 0) != 0;
}

static void self_update_task(void *arg)
{
    (void)arg;
    vTaskDelay(pdMS_TO_TICKS(60000));                  /* the home screen, the network and the late drivers first */
    while (background_updates_on()) {
        if (!s_job.busy && purr_catrt_slot_of("storesvc") < 0 && net_up() && user_name()[0] != '\0') {
            s_job.busy = 1;
            s_job.slot = -1;
            memset(&s_job.who, 0, sizeof(s_job.who));           /* the system's own */
            snprintf(s_job.what, sizeof(s_job.what), "self-update");
            s_job.a[0] = s_job.b[0] = '\0';
            if (purr_task_create_ext(job_task, "store-job", 14336, NULL, 3, NULL) != pdPASS) {
                s_job.busy = 0;
            }
        }
        int hours = purr_settings_kv_int("store.check_hours", 12);
        if (hours < 1 || hours > 168) {
            hours = 12;
        }
        for (int minute = 0; minute < hours * 60 && background_updates_on(); minute++) {
            vTaskDelay(pdMS_TO_TICKS(60000));
        }
    }
    s_self_task = 0;
    purr_task_exit();
}

/* Starts the task when the background updates are on (at sign-in, and when the switch is turned on). */
static void self_update_start(void)
{
    if (!s_self_task && background_updates_on()) {
        s_self_task = 1;
        if (purr_task_create_ext(self_update_task, "store-self", 4096, NULL, 3, NULL) != pdPASS) {
            s_self_task = 0;
        }
    }
}

int purr_store_bootstrap(char *msg, size_t cap)
{
    repos_load();
    if (!has_official()) {                                      /* also on a device that already has other repositories (a developer's server, say) */
        if (repo_add_fetch(PURR_REPO_OFFICIAL_URL) != 0) {
            snprintf(msg, cap, "%s", s_job.msg);
            return -1;
        }
        if (repo_confirm() != 0) {
            snprintf(msg, cap, "%s", s_job.msg);
            return -1;
        }
    }
    if (refresh("") != 0) {
        snprintf(msg, cap, "%s", s_job.msg);
        return -1;
    }
    rebuild_items();
    int ok = 0;
    for (int i = 0; i < s_nitems; i++) {
        if ((strcmp(s_items[i].name, "store") == 0 || strcmp(s_items[i].name, "storesvc") == 0) && s_items[i].type == PURR_REPO_ITEM_APP &&
            s_items[i].state == PURR_STORE_NOT_INSTALLED) {
            char nm[32], rid[20];
            snprintf(nm, sizeof(nm), "%s", s_items[i].name);
            snprintf(rid, sizeof(rid), "%s", s_items[i].repo_id);
            if (install_item(nm, rid) == 0) {
                ok++;
            }
        }
    }
    snprintf(msg, cap, ok ? "The Store is installed." : "The official repository is set up.");
    return 0;
}

/* ------------------------------------------------------------------ jobs */

static int companion_listed(void);
static int companion_set(int on);

static int run_job(void)
{
    const char *w = s_job.what;
    if (strcmp(w, "repo-add") == 0) {
        return repo_add_fetch(s_job.a) == 0 ? 2 : -1;
    }
    if (strcmp(w, "repo-confirm") == 0) {
        return repo_confirm();
    }
    if (strcmp(w, "companion") == 0) {                      /* the Store's background companion, on or off (a Store setting) */
        if (!is_admin_now()) {
            setmsg("Only an administrator can change this.");
            return -1;
        }
        int on = strcmp(s_job.a, "on") == 0;
        if (companion_set(on) != 0) {
            setmsg("Could not change it.");
            return -1;
        }
        setmsg(on ? "Background updates are on." : "Background updates are off.");
        return 0;
    }
    if (strcmp(w, "repo-remove") == 0) {
        return repo_remove(s_job.a);
    }
    if (strcmp(w, "refresh") == 0) {
        return refresh(s_job.a);
    }
    if (strcmp(w, "install") == 0 || strcmp(w, "update-all") == 0 || strcmp(w, "remove") == 0) {
        int rc = strcmp(w, "install") == 0 ? install_item(s_job.a, s_job.b) : strcmp(w, "remove") == 0 ? remove_item(s_job.a, s_job.b) : update_all();
        w10m_apps_changed_post();                 /* the shell's tiles and app list follow: an app (or a shell, or a theme) came or went, even if the job failed half way */
        return rc;
    }
    if (strcmp(w, "check") == 0) {
        return check_updates();
    }
    if (strcmp(w, "about") == 0) {
        return about_item(s_job.a, s_job.b);
    }
    if (strcmp(w, "bootstrap") == 0) {
        return purr_store_bootstrap(s_job.msg, sizeof(s_job.msg));
    }
    if (strcmp(w, "self-update") == 0) {
        return self_update();
    }
    setmsg("I do not know that job.");
    return -1;
}

static void job_task(void *arg)
{
    (void)arg;
    s_job_task = xTaskGetCurrentTaskHandle();
    s_job.msg[0] = '\0';
    uint32_t fast0 = (uint32_t)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    purr_netguard_begin(&s_job.who);
    s_job.rc = run_job();
    purr_netguard_end();
    uint32_t fast1 = (uint32_t)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    ESP_LOGI(TAG, "job \"%s\": fast RAM %u -> %u bytes (biggest free block %u, lowest ever %u)", s_job.what, (unsigned)fast0, (unsigned)fast1,
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
             (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));   /* what a job leaves behind: this task's own stack is still counted as used */
    snprintf(s_last, sizeof(s_last), "%s", s_job.msg);
    snprintf(s_last_app, sizeof(s_last_app), "%s", s_job.who.app);
    int slot = s_job.slot;
    s_job.busy = 0;
    if (slot >= 0) {                                      /* a job the system started itself (the Store's own update) has no app to tell */
        purr_catrt_post_ui(slot, s_job.rc < 0 ? 1 : s_job.rc == 2 ? 2 : 0, "job");
    }
    purr_task_exit();
}

static int gate(int admin_only)
{
    if (admin_only && !is_admin_now()) {
        return PURR_STORE_DENIED;
    }
    return purr_catrt_perm_gate(PURR_PERM_INSTALL_APPS);
}

static int cc_start(const char *what, const char *a, const char *b)
{
    if ((what != NULL && !purr_catrt_str_ok(what, 32)) || (a != NULL && !purr_catrt_str_ok(a, 192)) || (b != NULL && !purr_catrt_str_ok(b, 192))) {
        return -1;
    }
    if (what == NULL) {
        return PURR_STORE_BAD;
    }
    int admin = strncmp(what, "repo-", 5) == 0 || strcmp(what, "bootstrap") == 0;
    int g = gate(admin);
    if (g != 0) {
        return g;
    }
    if (strcmp(what, "repo-confirm") == 0 && purr_rd_latest_press_was_remote()) {
        /* what a new repository vouches for runs like any app: that trust is given by the person at the device */
        purr_shell_notify("On this device only", "A connected screen cannot trust a new repository. Do it on the device itself.");
        return PURR_STORE_BAD;
    }
    char self[32];
    if (purr_catrt_caller(self, sizeof(self)) >= 0 && strcmp(self, "storesvc") == 0 && companion_listed() &&
        purr_catrt_perm_get(self, PURR_PERM_INSTALL_APPS) == PURR_PERM_ALWAYS && purr_catrt_perm_get(self, PURR_PERM_NETWORK) == PURR_PERM_ASK) {
        purr_catrt_perm_put(self, PURR_PERM_NETWORK, PURR_PERM_ALWAYS);             /* switched on before the network permission existed, and it cannot ask */
    }
    if (strcmp(what, "remove") != 0 && strcmp(what, "repo-remove") != 0) {          /* everything but taking things away goes to a repository */
        g = purr_catrt_perm_gate(PURR_PERM_NETWORK);
        if (g != 0) {
            return g;
        }
    }
    if (s_job.busy) {
        return PURR_STORE_BUSY;
    }
    int slot = purr_catrt_caller(NULL, 0);
    if (slot < 0) {
        return PURR_STORE_BAD;
    }
    s_job.busy = 1;
    s_job.slot = slot;
    purr_netguard_caller(&s_job.who);
    snprintf(s_job.what, sizeof(s_job.what), "%s", what);
    snprintf(s_job.a, sizeof(s_job.a), "%s", a != NULL ? a : "");
    snprintf(s_job.b, sizeof(s_job.b), "%s", b != NULL ? b : "");
    if (purr_task_create_ext(job_task, "store-job", 14336, NULL, 3, NULL) != pdPASS) {
        s_job.busy = 0;
        return PURR_STORE_BAD;
    }
    return PURR_STORE_OK;
}

static int cc_result(char *out, size_t cap)
{
    if (out != NULL && !purr_catrt_ptr_ok(out, cap, 1)) {
        return -1;
    }
    if (out == NULL || cap == 0) {
        return PURR_STORE_BAD;
    }
    char app[32];
    int mine = purr_catrt_caller(app, sizeof(app)) >= 0 && strcmp(app, s_last_app) == 0;
    int system = s_last_app[0] == '\0' && purr_catrt_perm_granted(PURR_PERM_INSTALL_APPS);
    snprintf(out, cap, "%s", mine || system ? s_last : "");                          /* what a job said is for who asked for it */
    return (int)strlen(out);
}

static int cc_pending(char *out, size_t cap)
{
    if (out != NULL && !purr_catrt_ptr_ok(out, cap, 1)) {
        return -1;
    }
    if (out == NULL || cap == 0) {
        return PURR_STORE_BAD;
    }
    if (!purr_catrt_perm_granted(PURR_PERM_INSTALL_APPS) || !s_pending.valid) {
        out[0] = '\0';
        return 0;
    }
    char fp[24];
    snprintf(fp, sizeof(fp), "%.4s %.4s %.4s %.4s", s_pending.info.id, s_pending.info.id + 4, s_pending.info.id + 8, s_pending.info.id + 12);
    const char *how = s_pending.tier == PURR_TIER_OFFICIAL ? "Official: the project vouches for it." :
                      s_pending.tier == PURR_TIER_COMMUNITY ? "Community: made by someone else. Trust it only if you know who runs it." :
                      "Untrusted: its endorsement does not check out.";
    snprintf(out, cap, "%s\n%s\nBy %s\nFingerprint %s\n%s%s", s_pending.info.name, s_pending.url, s_pending.info.maintainer[0] ? s_pending.info.maintainer : "(not said)", fp, how,
             s_pending.cls == PURR_RA_REKEYED ? "\nIt has CHANGED ITS KEY since you added it." : "");
    return (int)strlen(out);
}

static int cc_repo(int i, char *name, size_t ncap, char *info, size_t icap, char *id, size_t idcap)
{
    int g = gate(0);
    if (g != 0) {
        return g;
    }
    repos_load();
    if (i < 0 || i >= s_repos.count) {
        return 0;
    }
    const purr_repo_entry_t *e = &s_repos.e[i];
    snprintf(name, ncap, "%s", e->name);
    snprintf(info, icap, "%s  %.4s %.4s %.4s %.4s", purr_repo_tier_name((purr_repo_tier_t)e->tier), e->id, e->id + 4, e->id + 8, e->id + 12);
    snprintf(id, idcap, "%s", e->id);
    return 1;
}

static int cc_item_count(void)
{
    int g = gate(0);
    if (g != 0) {
        return g;
    }
    rebuild_items();
    return s_nitems;
}

static int cc_item(int i, purr_store_item_t *out)
{
    int g = gate(0);
    if (g != 0) {
        return g;
    }
    rebuild_items();
    if (i < 0 || i >= s_nitems || out == NULL || !purr_catrt_ptr_ok(out, sizeof(*out), 1)) {
        return PURR_STORE_BAD;
    }
    memcpy(out, &s_items[i], sizeof(*out));
    return 0;
}

/* The words for a permission name, as the permission prompt says them. */
static const char *perm_words(const char *name)
{
    int p = purr_perm_by_name(name);
    return p >= 0 ? purr_perm_describe(p) : NULL;
}

static int cc_details(const char *name, const char *repo_id, char *out, size_t cap)
{
    int g = gate(0);
    if (g != 0) {
        return g;
    }
    if (name == NULL || repo_id == NULL || out == NULL || cap == 0 || cap > 8192 || !purr_catrt_str_ok(name, 32) || !purr_catrt_str_ok(repo_id, 20) ||
        !purr_catrt_ptr_ok(out, cap, 1)) {
        return PURR_STORE_BAD;
    }
    out[0] = '\0';
    rebuild_items();
    lock();
    int more = PURR_STORE_BAD;
    for (int i = 0; i < s_nitems; i++) {
        const purr_store_item_t *it = &s_items[i];
        if (strcmp(it->name, name) != 0 || strcmp(it->repo_id, repo_id) != 0) {
            continue;
        }
        int fetched = s_about != NULL && strcmp(s_about->name, it->name) == 0 && strcmp(s_about->repo_id, it->repo_id) == 0 &&
                      purr_repo_version_cmp(s_about->version, it->version) == 0;
        purr_repo_details_text(s_more[i].perms, s_more[i].perms_more, fetched ? &s_about->a : NULL, perm_words, out, cap);
        more = s_more[i].has_about && !fetched;
        break;
    }
    unlock();
    return more;
}

static int cc_updates(void)
{
    int g = gate(0);
    if (g != 0) {
        return g;
    }
    rebuild_items();
    return s_nupdates;
}

static int cc_sd_present(void)
{
    return sd_present_now();
}

static int cc_is_admin(void)
{
    return is_admin_now();
}

static int cc_setting(const char *key, int fallback)
{
    if (key == NULL || strncmp(key, "store.", 6) != 0) {
        return fallback;
    }
    if (strcmp(key, "store.companion") == 0) {              /* the truth is whether it is listed to start (an exec-once line), not a second copy of it */
        return companion_listed();
    }
    return purr_settings_kv_int(key, fallback);
}

static const purr_cc_store_t s_cc_store = {
    .version = 2, .is_admin = cc_is_admin, .start = cc_start, .result = cc_result, .pending = cc_pending, .repo = cc_repo,
    .item_count = cc_item_count, .item = cc_item, .updates = cc_updates, .sd_present = cc_sd_present, .setting = cc_setting, .details = cc_details,
};

/* ---- settings: store.auto_update and store.check_hours (what the companion follows) */

static int auto_get(char *o, size_t c)
{
    snprintf(o, c, "%s", purr_settings_kv_int("store.auto_update", 0) ? "on" : "off");
    return 0;
}

static int auto_set(const char *v, char *e, size_t c)
{
    int on;
    if (purr_settings_parse_bool(v, &on) != 0) {
        snprintf(e, c, "expected on|off");
        return -1;
    }
    if (purr_settings_kv_set("store.auto_update", on ? "1" : "0") != 0) {
        snprintf(e, c, "could not save");
        return -1;
    }
    self_update_start();                                /* switched on: the Store's own check starts now; switched off: the task ends by itself */
    return 0;
}

static int hours_get(char *o, size_t c)
{
    snprintf(o, c, "%d", purr_settings_kv_int("store.check_hours", 12));
    return 0;
}

static int hours_set(const char *v, char *e, size_t c)
{
    char *end = NULL;
    long n = strtol(v, &end, 10);
    if (end == v || *end != '\0' || n < 1 || n > 168) {
        snprintf(e, c, "expected 1-168 hours");
        return -1;
    }
    return purr_settings_kv_set("store.check_hours", v) == 0 ? 0 : (snprintf(e, c, "could not save"), -1);
}

static int companion_get(char *o, size_t c)
{
    snprintf(o, c, "%s", companion_listed() ? "on" : "off");
    return 0;
}

static int companion_setting_set(const char *v, char *e, size_t c)
{
    int on;
    if (purr_settings_parse_bool(v, &on) != 0) {
        snprintf(e, c, "expected on|off");
        return -1;
    }
    return companion_set(on) == 0 ? 0 : (snprintf(e, c, "could not change it"), -1);
}

static const purr_setting_t s_store_keys[] = {
    {"store.companion", "run the Store's background companion (it looks for app updates); off by default, it holds about 10 KB of fast RAM", "on|off", 1, companion_get, companion_setting_set},
    {"store.auto_update", "install app updates by themselves when the Store's check finds them", "on|off", 1, auto_get, auto_set},
    {"store.check_hours", "how often the Store's companion looks for updates, in hours", "1-168", 1, hours_get, hours_set},
};

void purr_catrt_store_init(void)
{
    purr_catrt_set_store(&s_cc_store);
    for (size_t i = 0; i < sizeof(s_store_keys) / sizeof(s_store_keys[0]); i++) {
        purr_settings_register(&s_store_keys[i]);
    }
}

/* ------------------------------------------------------------------ the loader's questions */

static int parse_receipt(const char *folder, char repo[20], char idx8[IDX8 + 1], uint8_t sha[32])
{
    char path[140];
    uint8_t buf[200];
    snprintf(path, sizeof(path), "%s/receipt", folder);
    if (read_file(path, buf, sizeof(buf), NULL) <= 0) {
        return -1;
    }
    char shahex[72] = "";
    repo[0] = idx8[0] = '\0';
    for (char *line = (char *)buf; line != NULL && *line;) {
        char *nl = strchr(line, '\n');
        if (nl != NULL) {
            *nl = '\0';
        }
        if (strncmp(line, "repo=", 5) == 0) snprintf(repo, 20, "%s", line + 5);
        else if (strncmp(line, "idx=", 4) == 0) snprintf(idx8, IDX8 + 1, "%s", line + 4);
        else if (strncmp(line, "sha=", 4) == 0) snprintf(shahex, sizeof(shahex), "%s", line + 4);
        line = nl != NULL ? nl + 1 : NULL;
    }
    return repo[0] && idx8[0] && purr_repo_hex_to_sha256(shahex, sha) == 0 ? 0 : -1;
}

/* Does the saved, signed index a receipt points at list this app with this hash? 1 yes, 0 no for good (the repository is not trusted, the index does not list
 * it), -1 could not tell this time (no memory, a file did not read): the caller must not remember that as a "no" (audit 2026-11-19: a "no" kept for the whole
 * boot after one failed allocation hid an installed app from the lists until the next restart, its data still there). */
static int receipt_vouches(const char *name, const char *repo, const char *idx8, const uint8_t sha[32])
{
    repos_load();
    const purr_repo_entry_t *e = purr_repos_find(&s_repos, repo);
    if (e == NULL || (e->tier == PURR_TIER_UNTRUSTED && !purr_security_dev_active())) {
        return 0;
    }
    char path[96];
    uint8_t sigtxt[200], sig[PURR_SIG_LEN];
    uint32_t n = 0, sn = 0;
    uint8_t *ibuf = big_alloc(PURR_REPO_MAX_INDEX + 8);
    purr_repo_index_t *idx = big_alloc(sizeof(*idx));
    int ok = -1;                                        /* unless it is known either way below */
    if (ibuf != NULL && idx != NULL) {
        snprintf(path, sizeof(path), STORE_DIR "/%s/idx-%s.json", repo, idx8);
        if (read_file(path, ibuf, PURR_REPO_MAX_INDEX + 8, &n) >= 0) {
            snprintf(path, sizeof(path), STORE_DIR "/%s/idx-%s.json.sig", repo, idx8);
            purr_repo_kind_t kind = PURR_REPO_STORE;
            char err[40];
            if (read_file(path, sigtxt, sizeof(sigtxt), &sn) >= 0) {
                ok = purr_repo_sig_decode((const char *)sigtxt, sn, sig) == 0 &&
                     purr_repo_check_signed(&purr_crypto_mbedtls, e->pub, ibuf, n, sig) == 0 &&
                     purr_repo_index_parse((const char *)ibuf, n, idx, &kind, err, sizeof(err)) == 0 &&
                     purr_repo_vouches(idx, name, sha);
            }
        }
    }
    free(ibuf);
    free(idx);
    return ok;
}

int purr_store_vouches(const char *path, const uint8_t *data, size_t len)
{
    const char *slash = strrchr(path, '/');
    if (slash == NULL || strstr(path, "/apps/") == NULL || strstr(path, "..") != NULL) {
        return 0;
    }
    char folder[128];
    snprintf(folder, sizeof(folder), "%.*s", (int)(slash - path), path);
    const char *name = strrchr(folder, '/');
    if (name == NULL) {
        return 0;
    }
    name++;
    char repo[20], idx8[IDX8 + 1];
    uint8_t sha[32], mine[32];
    if (parse_receipt(folder, repo, idx8, sha) != 0) {
        return 0;
    }
    purr_sha256(data, len, mine);
    if (memcmp(mine, sha, 32) != 0) {
        return 0;                                    /* not the file that was installed */
    }
    if (strcmp(repo, "builtin") == 0) {              /* it rides inside the signed firmware: it counts if it is still exactly what the firmware carries */
        for (int i = 0; i < purr_builtin_apps_count; i++) {
            if (strcmp(purr_builtin_apps[i].name, name) == 0 && memcmp(purr_builtin_apps[i].sha256, mine, 32) == 0) {
                return 1;
            }
        }
        return 0;
    }
    return receipt_vouches(name, repo, idx8, sha) == 1;
}

static int s_vouch_retry;

int purr_store_vouch_retry_pending(void)
{
    int r = s_vouch_retry;
    s_vouch_retry = 0;
    return r;
}

/* ---- the receipt that was lost: a local, manual check of the package against what the device has already seen
 *
 * A receipt (/home/<user>/apps/<name>/receipt) says which saved, signed Store index vouches for the package next to it. Without it a Store app is "unverified" and every list hides
 * it, its data still there. Installs write it with the package now (purr_appmgr_add_ex), but a device that took the old order, a receipt that does not read any more, or a
 * damaged one can still be found in that state. So: hash the package that is in the folder, then ask every saved index under /var/store whether it lists exactly this app
 * with exactly this hash (receipt_vouches checks the index's own signature against the repository's key, like the loader does). The first one that does gets its receipt
 * written again. Nothing is fetched and no trust is invented: an app no saved index vouches for stays hidden, and a package that is not the one that was vouched for never matches. */
typedef struct {
    purr_sha256_t sha;
} pkg_hash_t;

static int pkg_hash_cb(void *ctx, const void *data, uint32_t len)
{
    purr_sha256_update(&((pkg_hash_t *)ctx)->sha, data, len);
    return 0;
}

typedef struct {
    char names[24][24];
    int n;
} namelist_t;

static void namelist_cb(void *ctx, const char *name, int is_dir, uint32_t size)
{
    (void)is_dir;
    (void)size;
    namelist_t *l = ctx;
    if (l->n < 24 && strlen(name) < sizeof(l->names[0])) {
        snprintf(l->names[l->n++], sizeof(l->names[0]), "%s", name);
    }
}

/* 1 if a receipt was written (the app is vouched for again), 0 if no saved index vouches for the package, -1 if it could not be tried (no memory, a read failed). */
static int repair_receipt(const char *apps_root, const char *name)
{
    char folder[128], pkg[160];
    snprintf(folder, sizeof(folder), "%s/%s", apps_root, name);
    snprintf(pkg, sizeof(pkg), "%s/package.cat", folder);
    pkg_hash_t h;
    purr_sha256_init(&h.sha);
    if (x_read(pkg, pkg_hash_cb, &h) < 0) {
        return -1;
    }
    uint8_t sha[32];
    purr_sha256_final(&h.sha, sha);
    namelist_t *repos = calloc(1, sizeof(*repos)), *files = calloc(1, sizeof(*files));
    if (repos == NULL || files == NULL) {
        free(repos);
        free(files);
        return -1;
    }
    int result = 0;
    if (x_list(STORE_DIR, namelist_cb, repos) == 0) {
        for (int r = 0; r < repos->n && result == 0; r++) {
            char dir[64];
            snprintf(dir, sizeof(dir), STORE_DIR "/%s", repos->names[r]);
            files->n = 0;
            if (x_list(dir, namelist_cb, files) != 0) {
                continue;
            }
            for (int f = 0; f < files->n && result == 0; f++) {
                const char *fn = files->names[f];
                size_t n = strlen(fn);
                if (strncmp(fn, "idx-", 4) != 0 || n != 4 + IDX8 + 5 || strcmp(fn + n - 5, ".json") != 0) {
                    continue;                                   /* the index copies only (not their .sig files) */
                }
                char idx8[IDX8 + 1];
                snprintf(idx8, sizeof(idx8), "%.*s", IDX8, fn + 4);
                int ok = receipt_vouches(name, repos->names[r], idx8, sha);
                if (ok < 0) {
                    result = -1;
                } else if (ok == 1) {
                    char path[170], rc[160], full[65];
                    hex_of(sha, 32, full);
                    snprintf(path, sizeof(path), "%s/receipt", folder);
                    int len = snprintf(rc, sizeof(rc), "repo=%s\nidx=%s\nsha=%s\n", repos->names[r], idx8, full);
                    result = purr_fs_write(fs(), path, rc, (uint32_t)len) >= 0 ? 1 : -1;
                    if (result == 1) {
                        ESP_LOGW("store", "%s: its receipt was missing; written again from the saved index %s/%s", name, repos->names[r], idx8);
                    }
                }
            }
        }
    }
    free(repos);
    free(files);
    return result;
}

void purr_store_mark_vouched(purr_app_registry_t *reg, const char *apps_root)
{
    static struct {
        char name[32];
        uint8_t sha[8];
        uint8_t ok;
    } cache[8];
    static int ncache;
    for (int i = 0; i < reg->count; i++) {
        purr_app_entry_t *a = &reg->apps[i];
        if (a->verified) {
            continue;
        }
        char folder[128], repo[20], idx8[IDX8 + 1];
        uint8_t sha[32];
        snprintf(folder, sizeof(folder), "%s/%s", apps_root, a->name);
        if (parse_receipt(folder, repo, idx8, sha) != 0) {
            /* No receipt, or one that does not read: look for the proof ourselves once per start (a hit writes the receipt again and the app is checked as usual below). */
            static char tried[8][32];
            static int ntried;
            int already = 0;
            for (int k = 0; k < ntried; k++) {
                already |= strcmp(tried[k], a->name) == 0;
            }
            if (already) {
                continue;
            }
            int rr = repair_receipt(apps_root, a->name);
            if (rr < 0) {
                s_vouch_retry = 1;                               /* could not try this time: look again soon, do not remember */
                continue;
            }
            if (ntried < 8) {
                snprintf(tried[ntried++], sizeof(tried[0]), "%s", a->name);
            }
            if (rr == 0 || parse_receipt(folder, repo, idx8, sha) != 0) {
                continue;
            }
        }
        int ok = -1;
        for (int k = 0; k < ncache; k++) {
            if (strcmp(cache[k].name, a->name) == 0 && memcmp(cache[k].sha, sha, 8) == 0) {
                ok = cache[k].ok;                           /* only a "yes" is kept (below) */
            }
        }
        if (ok < 0) {
            ok = 0;
            if (strcmp(repo, "builtin") == 0) {
                for (int b = 0; b < purr_builtin_apps_count; b++) {
                    if (strcmp(purr_builtin_apps[b].name, a->name) == 0 && memcmp(purr_builtin_apps[b].sha256, sha, 32) == 0) {
                        ok = 1;
                    }
                }
            } else {
                ok = receipt_vouches(a->name, repo, idx8, sha);
            }
            if (ok < 0) {
                s_vouch_retry = 1;                          /* could not tell: not remembered, and the shell is asked to look again soon */
                ok = 0;
            } else if (ok == 1 && ncache < 8) {
                snprintf(cache[ncache].name, sizeof(cache[ncache].name), "%s", a->name);
                memcpy(cache[ncache].sha, sha, 8);
                cache[ncache].ok = 1;
                ncache++;
            }
        }
        if (ok) {
            a->verified = 1;
            a->signer_role = PURR_ROLE_VENDOR;
        }
    }
}

/* ------------------------------------------------------------------ the built-in Store, seeded at first sign-in */

static void ensure_exec_once(const char *app)
{
    static EXT_RAM_BSS_ATTR uint8_t buf[4300];
    uint32_t n = 0;
    if (read_file("/etc/apps.conf", buf, sizeof(buf) - 64, &n) < 0) {
        n = 0;
        buf[0] = '\0';
    }
    if (strstr((const char *)buf, app) != NULL && strstr((const char *)buf, "exec-once") != NULL) {
        return;
    }
    n += (uint32_t)snprintf((char *)buf + n, sizeof(buf) - n, "%sexec-once = %s\n", n > 0 && buf[n - 1] != '\n' ? "\n" : "", app);
    purr_fs_write_kept(fs(), "/etc/apps.conf", buf, n);                  /* the previous one stays as apps.conf.bak */
    char err[80];
    purr_catrt_reload(err, sizeof(err));
}

/* Whether the companion is listed to start after sign-in (the line ensure_exec_once adds). */
static int companion_listed(void)
{
    static EXT_RAM_BSS_ATTR uint8_t buf[4300];
    uint32_t n = 0;
    if (read_file("/etc/apps.conf", buf, sizeof(buf) - 1, &n) < 0) {
        return 0;
    }
    buf[n < sizeof(buf) ? n : sizeof(buf) - 1] = '\0';
    for (const char *p = (const char *)buf; (p = strstr(p, "exec-once")) != NULL; p++) {
        const char *eol = strchr(p, '\n');
        const char *at = strstr(p, "storesvc");
        if (at != NULL && (eol == NULL || at < eol)) {
            return 1;
        }
    }
    return 0;
}

static void remove_exec_once(const char *app)
{
    static EXT_RAM_BSS_ATTR uint8_t in[4300], out[4300];
    uint32_t n = 0;
    if (read_file("/etc/apps.conf", in, sizeof(in) - 1, &n) < 0) {
        return;
    }
    in[n < sizeof(in) ? n : sizeof(in) - 1] = '\0';
    uint32_t o = 0;
    for (const char *p = (const char *)in; *p != '\0';) {
        const char *eol = strchr(p, '\n');
        size_t len = eol != NULL ? (size_t)(eol - p) + 1 : strlen(p);
        int drop = strncmp(p, "exec-once", 9) == 0 && memmem(p, len, app, strlen(app)) != NULL;
        if (!drop && o + len < sizeof(out)) {
            memcpy(out + o, p, len);
            o += (uint32_t)len;
        }
        p += len;
    }
    purr_fs_write_kept(fs(), "/etc/apps.conf", out, o);
    char err[80];
    purr_catrt_reload(err, sizeof(err));
}

/* The companion is an app task of its own (8 KB of fast RAM and its bookkeeping), so it is not started for everyone: the Store switches it on
 * (store.companion). On: it may install apps, it is listed to start after sign-in, and it starts now. Off: it is stopped and unlisted. */
static int companion_set(int on)
{
    char out[120];
    if (on) {
        purr_catrt_perm_put("storesvc", PURR_PERM_INSTALL_APPS, PURR_PERM_ALWAYS);          /* a background app cannot be asked: the Store grants its own companion */
        /* The network only as far as the Store itself has it (this job carries the Store's answer), and never over a "don't allow" the person gave the companion. */
        if (purr_netguard_ok() && purr_catrt_perm_get("storesvc", PURR_PERM_NETWORK) != PURR_PERM_NEVER) {
            purr_catrt_perm_put("storesvc", PURR_PERM_NETWORK, PURR_PERM_ALWAYS);
        }
        ensure_exec_once("storesvc");
        purr_catrt_dispatch("exec storesvc", out, sizeof(out));
    } else {
        purr_catrt_dispatch("close storesvc", out, sizeof(out));
        remove_exec_once("storesvc");
    }
    return 0;
}

/* A built-in app counts only while it is exactly what this firmware carries (purr_store_vouches), so after an OS update an account still holding an older
 * firmware's copy would find the Store gone from its lists. Its receipt says it came from the firmware: put this firmware's copy in its place (a copy from a
 * repository, or one put there by hand, is left alone). The package first, then the receipt: a cut between the two is seen again at the next sign-in. */
static void refresh_carried(const char *root)
{
    int changed = 0;
    for (int i = 0; i < purr_builtin_apps_count; i++) {
        const purr_builtin_app_t *b = &purr_builtin_apps[i];
        char folder[120], path[140], repo[20], idx8[IDX8 + 1], full[65], rc[160];
        uint8_t sha[32];
        snprintf(folder, sizeof(folder), "%s/%s", root, b->name);
        if (parse_receipt(folder, repo, idx8, sha) != 0 || strcmp(repo, "builtin") != 0 || memcmp(sha, b->sha256, 32) == 0) {
            continue;
        }
        hex_of(b->sha256, 32, full);
        int n = snprintf(rc, sizeof(rc), "repo=builtin\nidx=00000000\nsha=%s\n", full);
        snprintf(path, sizeof(path), "%s/package.cat", folder);
        if (purr_fs_write(fs(), path, b->data, b->len) < 0) {
            ESP_LOGW(TAG, "built-in %s: could not write this firmware's copy", b->name);
            continue;
        }
        snprintf(path, sizeof(path), "%s/receipt", folder);
        if (purr_fs_write(fs(), path, rc, (uint32_t)n) >= 0) {
            ESP_LOGI(TAG, "built-in %s: now %s, the copy this firmware carries", b->name, b->version);
            changed = 1;
        }
    }
    if (changed) {
        w10m_apps_changed_post();
    }
}

static void seed_task(void *arg)
{
    (void)arg;
    const char *u = user_name();
    char marker[80], root[80];
    snprintf(marker, sizeof(marker), "/home/%s/.store-seeded", u);
    snprintf(root, sizeof(root), "/home/%s/apps", u);
    int is_dir = 0;
    uint32_t sz = 0;
    if (u[0] != '\0') {
        refresh_carried(root);
    }
    if (u[0] != '\0' && purr_fs_stat(fs(), marker, &is_dir, &sz) != 0) {
        char msg[80];
        int ok = 0;
        for (int i = 0; i < purr_builtin_apps_count; i++) {
            const purr_builtin_app_t *b = &purr_builtin_apps[i];
            char folder[120], pkg[140];
            snprintf(folder, sizeof(folder), "%s/%s", root, b->name);
            snprintf(pkg, sizeof(pkg), "%s/package.cat", folder);
            if (purr_fs_stat(fs(), pkg, &is_dir, &sz) == 0) {
                ok++;                                    /* already there (an update from a repository, or put there by hand) */
                continue;
            }
            char full[65];
            hex_of(b->sha256, 32, full);
            if (purr_apps_install_vouched(b->data, b->len, b->name, "builtin", "00000000", full, msg, sizeof(msg)) == 0) {
                ok++;
            } else {
                ESP_LOGW(TAG, "built-in %s: %s", b->name, msg);
            }
        }
        if (ok == purr_builtin_apps_count) {
            /* The companion is installed but NOT started: it is an app task that holds fast RAM, and the owner turns it on in the Store (store.companion). */
            purr_fs_write(fs(), marker, "1\n", 2);
            w10m_apps_changed_post();
            ESP_LOGI(TAG, "the Store and its companion are installed for %s (the companion is off until the Store turns it on)", u);
        }
    }
    purr_task_exit();
}

void purr_store_session_started(void)
{
#ifdef CONFIG_PURR_BOARD_STUDIO
    return;                                             /* PURR Studio installs nothing: no Store, no background updates (Studio/SPEC.md) */
#endif
    if (purr_builtin_apps_count > 0 && purr_task_create_ext(seed_task, "store-seed", 12288, NULL, 3, NULL) != pdPASS) {
        ESP_LOGW(TAG, "could not start the Store seeding task");
    }
    self_update_start();                                /* only if the background updates are on */
}

/* ------------------------------------------------------------------ the shell command */

static int cmd_wait_job(purr_cli_t *cli, int *rc)
{
    *rc = run_job();
    purr_cli_printf(cli, "%s\n", s_job.msg);
    return *rc < 0;
}

int purr_store_cmd(purr_cli_t *cli, int argc, char **argv)
{
    const char *sub = argc >= 2 ? argv[1] : "list";
    if (strcmp(sub, "repos") == 0) {
        repos_load();
        for (int i = 0; i < s_repos.count; i++) {
            const purr_repo_entry_t *e = &s_repos.e[i];
            purr_cli_printf(cli, "%s  %s  %s  %s  (%s)\n", e->id, purr_repo_tier_name((purr_repo_tier_t)e->tier), e->name, e->url, e->flat ? "flat" : "tree");
        }
        if (s_repos.count == 0) {
            purr_cli_printf(cli, "no repository is trusted yet: store add <https address>\n");
        }
        return 0;
    }
    if (strcmp(sub, "list") == 0) {
        rebuild_items();
        for (int i = 0; i < s_nitems; i++) {
            const purr_store_item_t *it = &s_items[i];
            purr_cli_printf(cli, "%-16s %-8s %-10s %s%s%s  [%s %s]\n", it->name, it->version, it->tier, it->installed[0] ? "installed " : "", it->installed[0] ? it->installed : "",
                            it->state == PURR_STORE_UPDATE ? "  UPDATE" : it->state == PURR_STORE_WITHDRAWN ? "  WITHDRAWN" : "", it->type == 0 ? "app" : it->type == 1 ? "asset" : it->type == 2 ? "extra" : it->type == 3 ? "theme" : "shell", it->repo);
        }
        if (s_nitems == 0) {
            purr_cli_printf(cli, "nothing offered yet: store refresh\n");
        }
        return 0;
    }
    int rc;
    memset(&s_job, 0, sizeof(s_job));
    if (strcmp(sub, "add") == 0 && argc >= 3) {
        if (!is_admin_now()) {
            purr_cli_printf(cli, "only an administrator decides which repositories are trusted\n");
            return 1;
        }
        snprintf(s_job.a, sizeof(s_job.a), "%s", argv[2]);
        snprintf(s_job.what, sizeof(s_job.what), "repo-add");
        if (cmd_wait_job(cli, &rc)) {
            return 1;
        }
        char text[300];
        cc_pending(text, sizeof(text));
        purr_cli_printf(cli, "%s\nIf that is right: store confirm\n", text);
        return 0;
    }
    if (strcmp(sub, "confirm") == 0) {
        snprintf(s_job.what, sizeof(s_job.what), "repo-confirm");
        return cmd_wait_job(cli, &rc);
    }
    if (strcmp(sub, "refresh") == 0 || strcmp(sub, "check") == 0 || strcmp(sub, "bootstrap") == 0) {
        snprintf(s_job.what, sizeof(s_job.what), "%s", sub);
        if (argc >= 3) {
            snprintf(s_job.a, sizeof(s_job.a), "%s", argv[2]);
        }
        return cmd_wait_job(cli, &rc);
    }
    if ((strcmp(sub, "install") == 0 || strcmp(sub, "remove") == 0) && argc >= 4) {
        snprintf(s_job.what, sizeof(s_job.what), "%s", sub);
        snprintf(s_job.a, sizeof(s_job.a), "%s", argv[2]);
        snprintf(s_job.b, sizeof(s_job.b), "%s", argv[3]);
        return cmd_wait_job(cli, &rc);
    }
    purr_cli_printf(cli, "usage: store [repos | list | add <https address> | confirm | refresh [id] | check | install <name> <repo-id> | remove <name> <repo-id> | bootstrap]\n");
    return 1;
}
