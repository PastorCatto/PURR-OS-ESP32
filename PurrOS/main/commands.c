#include "commands.h"
#include "purr_share.h"

#include <stdarg.h>
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <unistd.h>

#include "esp_attr.h"
#include "purr_link.h"
#include "purr_node_update.h"
#include "purr_io.h"
#include "purr_brand.h"
#include "esp_cache.h"
#include "esp_chip_info.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_mmu_map.h"
#include "esp_ota_ops.h"
#include "esp_partition.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "sdkconfig.h"

#include "login.h"
#include "purr_app_abi.h"
#include "purr_appmgr.h"
#include "purr_secdb_plat.h"
#include "purr_drvpart.h"
#include "purr_drvpart_plat.h"
#include "purr_kernel_table.h"   /* the prototype kernel<->CoreOS boundary -- see s_kernel_table */
#include "purr_module.h"
#include "purr_module_abi.h"
#include "purr_repo.h"
#include "purr_relocate.h"
#include "purr_shellhdr.h"
#if CONFIG_PURR_PROFILE_FULL
#include "purr_shell_abi.h"
#endif
#include "purr_cfgstore.h"
#include "purr_swap.h"
#include "purr_bootimg.h"
#include "purr_bootupdate.h"
#include "purr_console.h"
#include "purr_crypto_mbedtls.h"
#include "purr_driver.h"
#include "purr_driver_bus.h"
#include "purr_fetch.h"
#include "purr_catrt.h"
#include "purr_catrt_storage.h"
#include "purr_catrt_files.h"
#include "purr_catrt_location.h"
#include "purr_catrt_net.h"
#include "purr_catrt_msg.h"
#include "purr_catrt_devices.h"
#include "purr_store.h"

/* The Store (repositories, receipts) is part of the full system only: the recovery profile and the loader have no use for it and no room. */
#if CONFIG_PURR_PROFILE_FULL
#define STORE_VOUCHES(path, rb, len) purr_store_vouches(path, rb, len)
#define STORE_MARK_VOUCHED(reg, root) purr_store_mark_vouched(reg, root)
#define STORE_INIT() purr_catrt_store_init()
#else
#define STORE_VOUCHES(path, rb, len) 0
#define STORE_MARK_VOUCHED(reg, root) ((void)0)
#define STORE_INIT() ((void)0)
#endif
#include "purr_settings.h"
#include "purr_power_plat.h"
#include "purr_hwscan_plat.h"
#include "purr_drvcmds.h"
#include "purr_hwsetup.h"
#include "purr_notify.h"
#if CONFIG_PURR_PROFILE_FULL
#include "purr_shell.h"                /* purr_shell_notify: a notification from any task (it hops onto the UI task; purr_notify_add builds widgets and is for the UI task only) */
#endif
#include "purr_recovery_src.h"
#include "purr_audit_plat.h"
#include "purr_catrt_power.h"
#include "purr_catrt_audio.h"
#include "purr_catrt_media.h"
#include "purr_catrt_radio.h"
#if CONFIG_PURR_BOARD_COLOR_LCD
#include "purr_catrt_link.h"
#include "purr_catrt_settings.h"
#endif
#include "purr_runtime.h"
#include "purr_fs.h"
#include "purr_kernel.h"
#include "purr_vm.h"
#include "purr_resetnote.h"
#include "purr_resetnote_os.h"
#include "purr_slot_trailer.h"
#include "purr_trust_os.h"
#include "purr_lvgl.h"
#include "purr_manifest.h"
#include "purr_menu.h"
#include "purr_net.h"
#include "purr_netsettle.h"
#include "purr_netguard.h"
#include "purr_netrec.h"
#include "purr_util.h"
#include "purr_appmeta.h"
#include "purr_verify.h"
#include "purr_wifi.h"
#include "services/accounts.h"
#include "services/cmd_common.h"
#include "services/drvguard.h"

extern const purr_key_t purr_default_keys[];
extern const size_t purr_default_keys_count;

#if CONFIG_IDF_TARGET_ESP32S3
#define NET_INSTALL_CHIP PURR_CHIP_ESP32S3
#else
#define NET_INSTALL_CHIP PURR_CHIP_ESP32
#endif

#define VERSION "0.1.0"

/* Where real modules (Modules/SPEC.md) live on the root filesystem. */
#define PURR_MODULES_DIR "/system"
/* Where prototype kernel-table modules (purr_kernel_table.h) live -- a separate folder from
 * PURR_MODULES_DIR, kept apart on purpose so the two boundaries stay conceptually distinct. */
#define PURR_KERNELMODS_DIR "/kernelmods"
/* Where loadable driver modules live (Drivers/SPEC.md section 1: "Drivers are files in
 * /boot/drivers"). A third, separate folder from the two above for the same reason they're
 * separate from each other -- a different trust/ABI boundary (purr_driver_bus_table_t, not
 * purr_core_table_t or purr_kernel_table_t). */
#define PURR_DRIVERS_DIR "/boot/drivers"

#if CONFIG_PURR_PROFILE_RECOVERY
#define SYSTEM_NAME  PURR_BRAND_RECOVERY
#define PROFILE_NAME "recovery"
#elif CONFIG_PURR_PROFILE_MINIMAL
#define SYSTEM_NAME  "PURR Loader"
#define PROFILE_NAME "minimal"
#else
#define SYSTEM_NAME  PURR_BRAND_PRODUCT
#define PROFILE_NAME "full"
#endif

const char *purr_system_name(void)
{
    return SYSTEM_NAME;
}

/* ---------------------------------------------------------------- filesystem */

static purr_fs_t s_fs;

/* Forward-declared here so purr_appmgr's fs view (used by the app-management section just
 * below) can exist before it; the actual bodies live with the rest of the kernel table's
 * fs_* wrappers, further down this file. */
static int kernel_table_fs_list(const char *path, purr_fs_list_fn cb, void *ctx);
static int kernel_table_fs_read(const char *path, purr_fs_read_fn cb, void *ctx);
static int kernel_table_fs_write(const char *path, const void *data, uint32_t len);
static int kernel_table_fs_mkdir(const char *path);
static int kernel_table_fs_remove(const char *path);
static int kernel_table_fs_rename(const char *from, const char *to);
static int kernel_table_fs_stat(const char *path, int *is_dir, uint32_t *size);

/* Forward-declared for the same reason: app_format/fs_format/reboot_system/net_install/
 * net_forget below all need the shared admin check (F-10), defined with the accounts
 * cluster further down. */

/* purr_appmgr's own view of the filesystem (purr_appmgr.h's purr_appmgr_fs_t): the exact same
 * underlying calls the kernel table's fs_* entries make, just gathered under the smaller
 * interface purr_appmgr.c actually depends on now that it no longer touches purr_fs_t
 * directly (found needing this while building it as a relocatable module,
 * PurrOS/SPEC.md section 6). */
static const purr_appmgr_fs_t s_appmgr_fs = {
    .list = kernel_table_fs_list,
    .read = kernel_table_fs_read,
    .write = kernel_table_fs_write,
    .mkdir = kernel_table_fs_mkdir,
    .remove = kernel_table_fs_remove,
    .rename = kernel_table_fs_rename,
    .stat = kernel_table_fs_stat,
};

static void fail(purr_cli_t *cli, const char *what, int err)
{
    purr_cli_printf(cli, "%s: %s\n", what, purr_fs_strerror(err));
}

/* Paths are absolute. A missing leading slash is added, so "etc" means "/etc". */
static const char *abs_path(const char *in, char *out, size_t n)
{
    snprintf(out, n, "%s%s", in[0] == '/' ? "" : "/", in);
    return out;
}

static int need_fs(purr_cli_t *cli)
{
    if (purr_fs_mounted(&s_fs)) {
        return 1;
    }
    purr_cli_puts(cli, "no filesystem mounted (run: format --yes)\n");
    return 0;
}

purr_fs_t *purr_login_fs(void)
{
    return &s_fs;
}

/* ---------------------------------------------------------------- file ownership (F-10) */

/* The one shared admin boolean (is_admin, services/accounts.c) is what both fs_allowed() and the destructive-command
 * checks build on. */

/* Root's uid is always 0; an admin who hasn't su'd still has their own real uid, which is
 * what matters for "do they own this file" (su'ing to root bypasses ownership entirely via
 * fs_allowed() below, same as is_admin() already treats admin as root-equivalent for the
 * accounts cluster). */
static uint8_t current_uid(void)
{
    return purr_login_is_root() ? 0 : purr_login_current()->uid;
}

/* Does the current session have `need` (PURR_FS_MODE_OREAD or _OWRITE) access to `path`,
 * given its effective owner (purr_fs_effective_owner walks up to the nearest ancestor with
 * one set, defaulting to root/no-access -- PurrOS/components/coreos/SPEC.md 4.2)? Root and
 * an admin acting on their own behalf always do. */
int fs_allowed(const char *path, uint8_t need)
{
    if (is_admin()) {
        return 1;
    }
    purr_fs_owner_t owner;
    purr_fs_effective_owner(&s_fs, path, &owner);
    if (owner.owner_uid == current_uid()) {
        return 1;
    }
    return (owner.mode & need) != 0;
}

/* A newly created path (one with no owner of its own yet) belongs to whoever is creating
 * it, root included -- so e.g. a standard user writing a new file somewhere they already
 * have write access leaves a real trail, and an admin/root-created system file is root's. */
static void fs_claim(const char *path)
{
    purr_fs_owner_t owner = {current_uid(), 0};
    purr_fs_set_owner(&s_fs, path, &owner);
}

/* The fixed baseline (PurrOS/components/coreos/SPEC.md 4.2): every path the OS itself
 * depends on, root-owned, checked and corrected on every mount. /system and /kernelmods
 * are world-read since every account's shell lists and runs from them; /boot is world-
 * closed, it only ever holds in-progress component swaps (purr_swap.h); /etc/shadow and
 * /etc/wifi hold secrets, no outside access at all. */
static const struct { const char *path; uint8_t mode; } s_fs_baseline[] = {
    {"/etc",        PURR_FS_MODE_OREAD},
    {"/etc/passwd", PURR_FS_MODE_OREAD},
    {"/etc/shadow", 0},
    {"/etc/wifi",   0},
    {"/boot",       0},
    {"/system",     PURR_FS_MODE_OREAD},
    {"/kernelmods", PURR_FS_MODE_OREAD},
    {"/home",       PURR_FS_MODE_OREAD},
};

/* Checks every baseline path's actual attribute against what it should be and corrects a
 * mismatch, then reads it back to confirm the correction took (the same verify-after-write
 * pattern purr_net_install_run already uses for a downloaded image) -- self-heal and, on a
 * device that has never seen this feature, first-time migration are the same pass: "missing"
 * and "wrong" are the same case here. A path that doesn't exist yet is skipped; it gets
 * claimed (fs_claim(), above) whenever something first creates it. A real correction (the
 * attribute existed and was wrong, not just missing) is logged -- that's tamper/corruption
 * evidence, a first-time migration is expected and silent. */
static void fs_check_baseline(purr_cli_t *cli)
{
    for (size_t i = 0; i < sizeof(s_fs_baseline) / sizeof(s_fs_baseline[0]); i++) {
        const char *path = s_fs_baseline[i].path;
        uint8_t mode = s_fs_baseline[i].mode;
        purr_fs_owner_t cur;
        int e = purr_fs_get_owner(&s_fs, path, &cur);
        if (e == LFS_ERR_NOENT) {
            continue;
        }
        if (e == 0 && cur.owner_uid == 0 && cur.mode == mode) {
            continue;
        }
        purr_fs_owner_t want = {0, mode};
        purr_fs_set_owner(&s_fs, path, &want);
        purr_fs_owner_t check;
        if (purr_fs_get_owner(&s_fs, path, &check) != 0 ||
            check.owner_uid != 0 || check.mode != mode) {
            purr_cli_printf(cli, "permissions: could not fix %s\n", path);
        } else if (e == 0) {
            purr_cli_printf(cli, "permissions: corrected %s (was owner %u mode %u)\n",
                            path, (unsigned)cur.owner_uid, (unsigned)cur.mode);
        }
    }
}

/* Existing per-user files are not on the fixed baseline above -- a device upgrading to this
 * feature assigns each /home/<name> to that account by the name itself (Users/SPEC.md 2.1),
 * so the one-time migration is seamless for ordinary account data. Only an entry that has no
 * owner attribute AT ALL gets one; an already-owned or already-orphaned (no matching
 * account) home is left exactly as it is. */
static void migrate_home_entry(void *ctx, const char *name, int is_dir, uint32_t size)
{
    (void)ctx;
    (void)size;
    if (!is_dir) {
        return;
    }
    char path[48];
    snprintf(path, sizeof(path), "/home/%s", name);
    purr_fs_owner_t cur;
    if (purr_fs_get_owner(&s_fs, path, &cur) != LFS_ERR_NOATTR) {
        return;
    }
    purr_user_t *u = purr_user_list_find(purr_login_users(), name);
    if (u == NULL) {
        return;        /* no matching account -- stays root-only, fail-closed */
    }
    purr_fs_owner_t owner = {u->uid, 0};
    purr_fs_set_owner(&s_fs, path, &owner);
}

/* F-10: NOT called from purr_fs_setup() -- that runs before login.c has loaded the account
 * list (purr_fs_setup happens at boot before any login; purr_login_users() would see an
 * empty list), so this is exposed instead and called once accounts are actually loaded
 * (commands.h). */
void purr_fs_permissions_migrate(void)
{
    purr_fs_list(&s_fs, "/home", migrate_home_entry, NULL);
}

/* LittleFS is not thread-safe and the wrapper shares one file buffer, and the root filesystem is used by the UI task, app tasks (their data), install jobs, the
 * launcher and login at once (audit 2026-11-19, plan7.md). One recursive lock around every operation: recursive because a read callback may call back in. */
static SemaphoreHandle_t s_fs_mutex;

static void fs_lock_take(void *ctx)
{
    xSemaphoreTakeRecursive((SemaphoreHandle_t)ctx, portMAX_DELAY);
}

static void fs_lock_give(void *ctx)
{
    xSemaphoreGiveRecursive((SemaphoreHandle_t)ctx);
}

void purr_fs_setup(purr_cli_t *cli)
{
    purr_bd_t bd;
    if (purr_fs_flash_bd("root", &bd) != 0) {
        purr_cli_puts(cli, "root: no such partition\n");
        return;
    }
    if (s_fs_mutex == NULL) {
        s_fs_mutex = xSemaphoreCreateRecursiveMutex();
    }
    if (s_fs_mutex != NULL) {
        purr_fs_set_lock(&s_fs, fs_lock_take, fs_lock_give, s_fs_mutex);
    }
    int e = purr_fs_mount(&s_fs, &bd);
#if CONFIG_PURR_PROFILE_RECOVERY
    /* KittenOS checks this before anything else touches root (KittenOS/SPEC.md section 4): a
     * blank or damaged filesystem -- a freshly flashed device, most often -- gets formatted
     * automatically instead of leaving the device stuck asking a human to run "format --yes"
     * before KittenOS can even start restoring the rest of the system. purr_fs_mount()
     * deliberately never formats on its own (purr_fs.h), so this is the one place that does,
     * and only in the profile whose whole job is bringing a device back from nothing.
     *
     * documentation/FINDINGS.md F-37, fixed 2026-10-01: this used to format on ANY mount
     * failure, including a transient I/O error or an out-of-memory, or a partly corrupt
     * filesystem LittleFS could still have recovered from on its own -- wiping accounts, apps,
     * modules and saved Wi-Fi with no prompt, for something that wasn't actually "blank or
     * damaged". Retrying once first absorbs a one-off transient failure; formatting only on
     * LFS_ERR_CORRUPT keeps the destructive path to what the comment above always claimed it
     * was for. A genuinely blank (never-formatted) device also reports LFS_ERR_CORRUPT here
     * (no superblock to find), so that case still formats as before. */
    if (e != 0) {
        e = purr_fs_mount(&s_fs, &bd);        /* one retry before giving up on a clean mount */
    }
    if (e == LFS_ERR_CORRUPT) {
        /* Say WHY before the data goes (the reason survives the wipe: it is kept outside the data partition). A blank, never-formatted partition is just a new
         * device and needs no warning; one with a superblock (or any bytes in its first two blocks) held data. */
        uint8_t head[16];
        int had_data = 0;
        for (uint32_t blk = 0; blk < 2 && blk < bd.block_count && !had_data; blk++) {
            if (bd.read(bd.ctx, blk, 0, head, sizeof(head)) == 0) {
                for (size_t i = 0; i < sizeof(head); i++) {
                    if (head[i] != 0xFF) {
                        had_data = 1;
                        break;
                    }
                }
            }
        }
        if (had_data) {
            purr_resetnote_record(PURR_RESET_AUTO_FORMAT, e, 1);
        }
        purr_cli_printf(cli, "root: not mounted (%s), formatting...\n", purr_fs_strerror(e));
        e = purr_fs_format(&s_fs, &bd);
        if (e != 0) {
            purr_cli_printf(cli, "root: format failed (%s)\n", purr_fs_strerror(e));
        }
    }
#endif
    if (e == 0) {
        uint32_t used = 0, total = 0;
        purr_fs_usage(&s_fs, &used, &total);
        purr_cli_printf(cli, "root: mounted, %uK of %uK used\n",
                        (unsigned)(used * 4), (unsigned)(total * 4));
        fs_check_baseline(cli);       /* F-10: self-heal + first-time migration, every mount */
    } else {
        purr_cli_printf(cli, "root: not mounted (%s)\nrun: format --yes\n", purr_fs_strerror(e));
    }
}

/* ls/cat/mkdir/rm/mv/write/df/format used to be inline here -- they're now
 * Modules/coreos/fs_module.c, the second real slice ported onto the prototype kernel table
 * (purr_kernel_table.h's fs_* entries, right below). fail()/abs_path()/need_fs() stay here:
 * appinstall/appremove/appformat/plantmodules/etc. still use them directly, unconverted. */

/* ---------------------------------------------------------------- apps */
/*
 * Apps live per-user now (Users/SPEC.md), at "/home/<name>/apps" on the shared root
 * filesystem -- not a dedicated partition (that partition existed for one session and is
 * gone; see the partition CSVs). Every command below scans/adds/removes under the CURRENT
 * logged-in user's own home, via purr_appmgr's root parameter.
 */
/* The packages are read into these buffers: 512 KB where there is PSRAM, 36 KB on a board with none (the largest free block there is 38 to 45 KB, and the Meshtastic package is 34 KB) (the Heltec node: its packages are a few tens of KB). */
void purr_heap_step(const char *where);
static size_t app_scratch_cap(void);
#define APP_SCRATCH_CAP app_scratch_cap()
static uint8_t *s_app_scratch;                /* allocated on first use; apps is rarely touched */
static size_t app_scratch_cap(void) { return heap_caps_get_total_size(MALLOC_CAP_SPIRAM) > 0 ? (512 * 1024) : (60 * 1024); }

static uint8_t *app_scratch(void)
{
    if (s_app_scratch == NULL) {
        s_app_scratch = heap_caps_malloc(APP_SCRATCH_CAP, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (s_app_scratch == NULL) {
            s_app_scratch = malloc(APP_SCRATCH_CAP);
        }
    }
    return s_app_scratch;
}

/* A scan reads every installed package into a buffer to verify it; an install reads or downloads the new package into another. They used to be the same buffer, so a
 * scan on the UI task (the home screen reloads on every app change) trampled a package another task was installing (audit 2026-11-19). Now a scan has its own
 * buffer and lock, and installs are one at a time under theirs; a scan never waits for a download. */
static uint8_t *s_scan_scratch;
static SemaphoreHandle_t s_scan_lock, s_install_lock;

static uint8_t *scan_scratch(void)
{
    if (s_scan_scratch == NULL) {
        s_scan_scratch = heap_caps_malloc(APP_SCRATCH_CAP, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (s_scan_scratch == NULL) {
            s_scan_scratch = malloc(APP_SCRATCH_CAP);
        }
    }
    return s_scan_scratch;
}

static void apps_locks_init(void)
{
    static portMUX_TYPE once = portMUX_INITIALIZER_UNLOCKED;
    portENTER_CRITICAL(&once);
    if (s_scan_lock == NULL) {
        s_scan_lock = xSemaphoreCreateRecursiveMutex();
    }
    if (s_install_lock == NULL) {
        s_install_lock = xSemaphoreCreateRecursiveMutex();
    }
    portEXIT_CRITICAL(&once);
}

static void scratch_unlock(SemaphoreHandle_t *m)
{
    if (*m != NULL) {
        xSemaphoreGiveRecursive(*m);
    }
}

/* Held to the end of the function that declares it, whichever way it returns. */
#define SCRATCH_GUARD(lockvar) apps_locks_init(); SemaphoreHandle_t guard_##lockvar __attribute__((cleanup(scratch_unlock))) = (xSemaphoreTakeRecursive(lockvar, portMAX_DELAY), lockvar)

/* purr_appmgr_scan with the scan buffer, serialised. An empty registry if there is no memory for it (no app is shown rather than a wrong one). */
static void apps_scan(const char *root, const purr_appmgr_env_t *env, purr_app_registry_t *reg)
{
    SCRATCH_GUARD(s_scan_lock);
    uint8_t *buf = scan_scratch();
    if (buf == NULL) {
        memset(reg, 0, sizeof(*reg));
        return;
    }
    purr_appmgr_scan(&s_appmgr_fs, root, env, buf, APP_SCRATCH_CAP, reg);
    static int s_said_dropped;
    if (reg->dropped > 0 && reg->dropped != s_said_dropped) {      /* said once per change, so a log is not filled by every list refresh */
        ESP_LOGW("apps", "%s: %d folder(s) were not listed (no readable package, a bad image, or more entries than the listing holds)", root, reg->dropped);
    }
    s_said_dropped = reg->dropped;
}

/* "/home/<name>/apps", built fresh each time from whoever is logged in right now -- never
 * cached, since the logged-in user can change between calls (su, logout/login). */
static void user_apps_root(char *out, size_t outcap, const char *username)
{
    snprintf(out, outcap, "/home/%s/apps", username);
}

/* Creates /home, /home/<name> and /home/<name>/apps if they don't already exist. purr_fs_mkdir
 * on an existing directory is just an error this ignores; LittleFS needs each level to exist
 * before the next can be created, so these go one at a time, outermost first. */
static void ensure_user_home(const char *username)
{
    purr_fs_mkdir(&s_fs, "/home");
    char home[48];
    snprintf(home, sizeof(home), "/home/%s", username);
    purr_fs_mkdir(&s_fs, home);
    char apps[64];
    user_apps_root(apps, sizeof(apps), username);
    purr_fs_mkdir(&s_fs, apps);

    /* F-10: the owner has to be set the moment the directory exists, not just at the next
     * boot's baseline/migration pass (purr_fs_setup()) -- otherwise a brand-new account's own
     * home is briefly only as accessible as /home's inherited (root, world-read) rule: too
     * open to every other user, and not even writable by the account it belongs to. Cheap and
     * idempotent, so it's fine to repeat on every call, not just the one that actually creates
     * the directory. */
    purr_user_t *u = purr_user_list_find(purr_login_users(), username);
    if (u != NULL) {
        purr_fs_owner_t owner = {u->uid, 0};
        purr_fs_set_owner(&s_fs, home, &owner);
    }
}

/* Replaces the old dedicated apps-partition mount: ensures every already-registered user has
 * a home+apps folder, and cleans up any cut install left over from last time, for each of
 * them. Called once at boot, after purr_fs_setup (this needs the root filesystem, not a
 * separate one). */
void purr_apps_setup(purr_cli_t *cli)
{
    if (!purr_fs_mounted(&s_fs)) {
        purr_cli_puts(cli, "apps: no root filesystem mounted\n");
        return;
    }
    purr_user_list_t *users = purr_login_users();
    int n = 0;
    for (int i = 0; users != NULL && i < users->count; i++) {
        ensure_user_home(users->users[i].name);
        char root[64];
        user_apps_root(root, sizeof(root), users->users[i].name);
        purr_appmgr_recover(&s_appmgr_fs, root);
        n++;
    }
    purr_cli_printf(cli, "apps: ready (%d user home%s)\n", n, n == 1 ? "" : "s");
}

static purr_appmgr_env_t apps_env(purr_cfg_t *cfg_out)
{
    purr_flash_t fl;
    if (purr_cfgstore_open(&fl) != 0 || purr_cfg_load(&fl, cfg_out, NULL) < 0) {
        purr_cfg_defaults(cfg_out);
    }
    /* The callers pass cfg_out to the app manager for decisions only, never store it, so it
     * becomes the effective view in place (purr_trust_os.h): the app manager then reads the real
     * secure_mode, and only override keys a valid signature vouched for. */
    os_cfg_view(cfg_out, cfg_out);
    static purr_keybag_t bag;
    purr_keybag_build(&bag, purr_default_keys, purr_default_keys_count, cfg_out);
    purr_appmgr_env_t env = {NET_INSTALL_CHIP, &bag, &purr_crypto_mbedtls, purr_secdb_plat_db()};
    return env;
}

/* cmd_apps used to live here. It's now Modules/appmanager/apps_module.c, the first real
 * command ported out of the monolith and into an actual loaded module -- see
 * Modules/SPEC.md. core_table_apps_scan() (near the module loader, further down this file)
 * is what it calls through the core table instead of touching purr_appmgr directly. */

/* appinfo/appinstall/appremove/appformat used to be inline commands here -- they're now
 * Modules/coreos/appmgr_module.c, the fourth real slice ported onto the prototype kernel
 * table. Like netinstall/fs_format, each stays one opaque, cli-aware kernel_table_app_*
 * function: they touch the signing key bag (purr_appmgr_scan/add/remove verify against it)
 * and the raw per-user apps filesystem, neither of which a module is ever handed. Bodies are
 * unchanged from the old inline commands, just taking their name/file argument as a plain
 * parameter instead of parsing argv themselves. */

static int kernel_table_app_info(purr_cli_t *cli, const char *name)
{
    if (!need_fs(cli)) return 1;
    char root[64];
    user_apps_root(root, sizeof(root), purr_login_current()->name);
    purr_cfg_t cfg;
    purr_appmgr_env_t env = apps_env(&cfg);
    purr_app_registry_t reg;
    apps_scan(root, &env, &reg);
    const purr_app_entry_t *e = purr_appmgr_find(&reg, name);
    if (e == NULL) {
        purr_cli_printf(cli, "appinfo: no such app '%s'\n", name);
        return 1;
    }
    purr_cli_printf(cli, "name:     %s\n", e->name);
    purr_cli_printf(cli, "version:  %s\n", e->version);
    purr_cli_printf(cli, "size:     %uK\n", (unsigned)(e->size / 1024));
    purr_cli_printf(cli, "chip:     %s\n", e->chip_ok ? "matches this device" : "WRONG for this device");
    purr_cli_printf(cli, "verified: %s (signer role %u)\n", e->verified ? "yes" : "no", (unsigned)e->signer_role);
    return 0;
}

typedef struct {
    uint8_t *buf;
    uint32_t cap, len;
} appinstall_read_ctx_t;

static int appinstall_accumulate(void *vctx, const void *data, uint32_t n)
{
    appinstall_read_ctx_t *c = vctx;
    if (c->len + n > c->cap) {
        return -1;
    }
    memcpy(c->buf + c->len, data, n);
    c->len += n;
    return 0;
}

static int is_url(const char *s)
{
    return strncmp(s, "http://", 7) == 0 || strncmp(s, "https://", 8) == 0;
}

static int kernel_table_app_install(purr_cli_t *cli, const char *file_or_url)
{
    if (!need_fs(cli)) return 1;
    char root[64];
    user_apps_root(root, sizeof(root), purr_login_current()->name);
    ensure_user_home(purr_login_current()->name); /* in case this user was created after boot */

    SCRATCH_GUARD(s_install_lock);                  /* one install at a time: this buffer is the package being installed */
    uint8_t *scratch = app_scratch();
    if (scratch == NULL) {
        purr_cli_puts(cli, "appinstall: out of memory\n");
        return 1;
    }

    /* Scan first, while `scratch` is free to use for reading each existing app; the
     * result is what add() needs to apply the update-must-be-newer rule. */
    purr_cfg_t cfg;
    purr_appmgr_env_t env = apps_env(&cfg);
    if (purr_security_unsigned_apps_allowed()) {
        cfg.secure_mode = PURR_SECURE_OFF;          /* the app manager's accept-unsigned rule */
    }
    purr_app_registry_t reg;
    apps_scan(root, &env, &reg);

    /* Now read the package to install into the same buffer, either from a URL (there is
     * no other way onto the device yet, with no MTP transport built) or from root. */
    uint32_t len = 0;
    if (is_url(file_or_url)) {
        purr_cli_printf(cli, "fetching %s...\n", file_or_url);
        purr_console_flush();
        size_t got = 0;
        esp_err_t err = purr_fetch_into(file_or_url, scratch, APP_SCRATCH_CAP, &got);
        if (err != ESP_OK) {
            purr_cli_printf(cli, "appinstall: fetch failed (%s)\n", esp_err_to_name(err));
            return 1;
        }
        len = (uint32_t)got;
    } else {
        char path[80];
        appinstall_read_ctx_t rc = {scratch, APP_SCRATCH_CAP, 0};
        int e = purr_fs_read(&s_fs, abs_path(file_or_url, path, sizeof(path)), appinstall_accumulate, &rc);
        if (e < 0) {
            fail(cli, file_or_url, e);
            return 1;
        }
        len = rc.len;
    }

    purr_app_result_t r = purr_appmgr_add(&s_appmgr_fs, root, &env, &cfg, &reg, scratch, len);
    if (r != PURR_APP_OK) {
        purr_cli_printf(cli, "appinstall: %s\n", purr_app_result_name(r));
        return 1;
    }
    purr_cli_puts(cli, "installed\n");
    return 0;
}

/* verifycache [status|clear]: the signature cache that makes restarts quick (components/kernel purr_crypto_mbedtls.c). clear is admin only. A locked device never has one. */
int purr_verify_cache_allowed(void)
{
    return !purr_secure_dev_locked();
}

static int cmd_verifycache(purr_cli_t *cli, int argc, char **argv)
{
    if (argc >= 2 && strcmp(argv[1], "clear") == 0) {
        if (!require_admin(cli)) {
            return 1;
        }
        purr_verify_cache_clear();
        purr_cli_puts(cli, "verify cache cleared: the next start checks every signature\n");
        return 0;
    }
    unsigned hits, checked;
    int st;
    purr_verify_cache_stats(&hits, &checked, &st);
    purr_cli_printf(cli, "verify cache: %s; this start: %u from cache, %u fully checked\n",
                    st > 0 ? "on" : (purr_secure_dev_locked() ? "off (locked device)" : "not in use this start"), hits, checked);
    return 0;
}

#if !CONFIG_PURR_PROFILE_RECOVERY
/* secdb [update|auto on|off]: the security database (purr_secdb_plat.h). Admin only: switching its updates off weakens the device. */
static int cmd_secdb(purr_cli_t *cli, int argc, char **argv)
{
    if (!require_admin(cli)) {
        return 1;
    }
    if (argc == 2 && strcmp(argv[1], "update") == 0) {
        char msg[96];
        int r = purr_secdb_plat_update(1, msg, sizeof(msg));
        purr_cli_printf(cli, "%s\n", msg);
        return r < 0 ? 1 : 0;
    }
    if (argc == 3 && strcmp(argv[1], "auto") == 0 && (strcmp(argv[2], "on") == 0 || strcmp(argv[2], "off") == 0)) {
        purr_secdb_plat_set_auto(strcmp(argv[2], "on") == 0);
    } else if (argc != 1) {
        purr_cli_puts(cli, "usage: secdb [update|auto on|off]\n");
        return 1;
    }
    char issued[PURR_SECDB_DATE_LEN];
    int downloaded = purr_secdb_plat_info(issued, sizeof(issued));
    const purr_secdb_t *db = purr_secdb_plat_db();
    purr_cli_printf(cli, "security database: %u of %s, %s; %d block(s); updates over Wi-Fi %s\n", (unsigned)db->serial, issued,
                    downloaded ? "downloaded" : "built into PURR OS", db->blocks, purr_secdb_plat_auto() ? "on" : "off");
    return 0;
}
#endif

/* approllback <app>: go back to the version an update replaced (the kept `<app>.prev`, appmgr). Admin only (the command table lists it); it is a second install, so the keys and floors apply again. */
static int cmd_approllback(purr_cli_t *cli, int argc, char **argv)
{
    if (!require_admin(cli) || !need_fs(cli)) {
        return 1;
    }
    if (argc != 2) {
        purr_cli_puts(cli, "usage: approllback <app>\n");
        return 1;
    }
    char root[64];
    user_apps_root(root, sizeof(root), purr_login_current()->name);
    SCRATCH_GUARD(s_install_lock);
    uint8_t *scratch = app_scratch();
    if (scratch == NULL) {
        purr_cli_puts(cli, "approllback: out of memory\n");
        return 1;
    }
    purr_cfg_t cfg;
    purr_appmgr_env_t env = apps_env(&cfg);
    if (purr_security_unsigned_apps_allowed()) {
        cfg.secure_mode = PURR_SECURE_OFF;
    }
    purr_app_result_t r = purr_appmgr_rollback(&s_appmgr_fs, root, &env, &cfg, argv[1], scratch, APP_SCRATCH_CAP);
    if (r != PURR_APP_OK) {
        purr_cli_printf(cli, "approllback: %s%s\n", purr_app_result_name(r), r == PURR_APP_IO_ERROR ? " (no earlier version is kept)" : "");
        return 1;
    }
    purr_cli_printf(cli, "%s: back to the version before the last update (run it again to undo)\n", argv[1]);
    return 0;
}

static int kernel_table_app_remove(purr_cli_t *cli, const char *name)
{
    if (!need_fs(cli)) return 1;
    char root[64];
    user_apps_root(root, sizeof(root), purr_login_current()->name);
    if (purr_appmgr_remove(&s_appmgr_fs, root, name) != 0) {
        purr_cli_printf(cli, "appremove: no such app '%s'\n", name);
        return 1;
    }
    purr_cli_printf(cli, "%s removed\n", name);
    return 0;
}

/* The same install and remove the shell commands do, without a prompt, for the Settings app: one
 * place for the rules, `msg` says what happened. Both run on the caller's task and use the shared
 * scratch buffer, so call them from a worker, one at a time. */
int purr_apps_install(const char *file_or_url, char *msg, size_t cap)
{
    if (!purr_fs_mounted(&s_fs)) {
        snprintf(msg, cap, "the filesystem is not mounted");
        return -1;
    }
    char root[64];
    user_apps_root(root, sizeof(root), purr_login_current()->name);
    ensure_user_home(purr_login_current()->name);
    SCRATCH_GUARD(s_install_lock);                  /* one install at a time: this buffer is the package being installed */
    uint8_t *scratch = app_scratch();
    if (scratch == NULL) {
        snprintf(msg, cap, "out of memory");
        return -1;
    }
    static EXT_RAM_BSS_ATTR purr_app_registry_t reg;                 /* ~1.6 KB: not for a small task stack */
    purr_cfg_t cfg;
    purr_appmgr_env_t env = apps_env(&cfg);
    if (purr_security_unsigned_apps_allowed()) {
        cfg.secure_mode = PURR_SECURE_OFF;          /* developer mode, unsigned apps switched on */
    }
    apps_scan(root, &env, &reg);
    uint32_t len = 0;
    if (is_url(file_or_url)) {
        size_t got = 0;
        esp_err_t err = purr_fetch_into(file_or_url, scratch, APP_SCRATCH_CAP, &got);
        if (err != ESP_OK) {
            snprintf(msg, cap, "could not fetch it (%s)", esp_err_to_name(err));
            return -1;
        }
        len = (uint32_t)got;
    } else {
        char path[80];
        appinstall_read_ctx_t rc = {scratch, APP_SCRATCH_CAP, 0};
        if (purr_fs_read(&s_fs, abs_path(file_or_url, path, sizeof(path)), appinstall_accumulate, &rc) < 0) {
            snprintf(msg, cap, "could not read %s", file_or_url);
            return -1;
        }
        len = rc.len;
    }
    purr_app_result_t r = purr_appmgr_add(&s_appmgr_fs, root, &env, &cfg, &reg, scratch, len);
    if (r != PURR_APP_OK) {
        snprintf(msg, cap, "%s", purr_app_result_name(r));
        return -1;
    }
    snprintf(msg, cap, "installed");
    return 0;
}

/* ---------------------------------------------------------------- an app shared by a paired device (purr_share_rx.c) */

/* Always the strict rules, whatever this device's settings allow: an unsigned package is never taken from another device (developer mode's "unsigned apps" does not apply). */
static void shared_env(purr_appmgr_env_t *env, purr_cfg_t *cfg, purr_app_registry_t *reg, char *root, size_t root_cap)
{
    user_apps_root(root, root_cap, purr_login_current()->name);
    *env = apps_env(cfg);
    if (cfg->secure_mode == PURR_SECURE_OFF) {
        cfg->secure_mode = PURR_SECURE_WARN;
    }
    apps_scan(root, env, reg);
}

int purr_apps_check_shared(const uint8_t *data, uint32_t len, purr_app_entry_t *out, char *why, size_t cap)
{
    memset(out, 0, sizeof(*out));
    if (!purr_fs_mounted(&s_fs) || purr_login_current()->name[0] == '\0') {
        snprintf(why, cap, "no user is signed in");
        return -1;
    }
    SCRATCH_GUARD(s_install_lock);
    static EXT_RAM_BSS_ATTR purr_app_registry_t reg;
    purr_appmgr_env_t env;
    purr_cfg_t cfg;
    char root[64];
    shared_env(&env, &cfg, &reg, root, sizeof(root));
    purr_app_result_t r = purr_appmgr_inspect(&env, &cfg, &reg, data, len, out);
    if (r != PURR_APP_OK) {
        snprintf(why, cap, "%s", r == PURR_APP_BAD_VERIFY ? "not signed by a key this device trusts" : purr_app_result_name(r));
        return -1;
    }
    return 0;
}

int purr_apps_install_shared(const uint8_t *data, uint32_t len, char *why, size_t cap)
{
    if (!purr_fs_mounted(&s_fs) || purr_login_current()->name[0] == '\0') {
        snprintf(why, cap, "no user is signed in");
        return -1;
    }
    ensure_user_home(purr_login_current()->name);
    SCRATCH_GUARD(s_install_lock);
    static EXT_RAM_BSS_ATTR purr_app_registry_t reg;
    purr_appmgr_env_t env;
    purr_cfg_t cfg;
    char root[64];
    shared_env(&env, &cfg, &reg, root, sizeof(root));
    purr_app_result_t r = purr_appmgr_add(&s_appmgr_fs, root, &env, &cfg, &reg, data, len);
    if (r != PURR_APP_OK) {
        snprintf(why, cap, "%s", purr_app_result_name(r));
        return -1;
    }
    return 0;
}

/* The signed-in user's installed app as it was installed, for handing to a paired device (purr_share_tx.c). Only one this device verifies: the other one checks it again. */
int purr_apps_read_package(const char *name, uint8_t *buf, uint32_t cap, uint32_t *len, char *version, size_t vcap, char *why, size_t wcap)
{
    if (!purr_fs_mounted(&s_fs) || purr_login_current()->name[0] == '\0') {
        snprintf(why, wcap, "no user is signed in");
        return -1;
    }
    SCRATCH_GUARD(s_install_lock);
    static EXT_RAM_BSS_ATTR purr_app_registry_t reg;
    purr_appmgr_env_t env;
    purr_cfg_t cfg;
    char root[64];
    user_apps_root(root, sizeof(root), purr_login_current()->name);
    env = apps_env(&cfg);
    apps_scan(root, &env, &reg);
    const purr_app_entry_t *e = purr_appmgr_find(&reg, name);
    if (e == NULL) {
        snprintf(why, wcap, "it is not installed");
    } else if (e->blocked) {
        snprintf(why, wcap, "the security database blocks it");
    } else if (!e->verified) {
        snprintf(why, wcap, "it is not signed by a trusted key, so the other device would refuse it");
    } else if (purr_appmgr_read(&s_appmgr_fs, root, e->name, buf, cap, len) != 0) {
        snprintf(why, wcap, e->size > cap ? "it is too big to send (512 KB at most)" : "it could not be read");
    } else {
        snprintf(version, vcap, "%s", e->version);
        return 0;
    }
    return -1;
}

/* ---------------------------------------------------------------- the developer folder */

static void user_devapps_root(char *out, size_t cap, const char *username)
{
    snprintf(out, cap, "/home/%s/devapps", username);
}

static void ensure_devapps_root(void)
{
    char home[48], root[64];
    snprintf(home, sizeof(home), "/home/%s", purr_login_current()->name);
    purr_fs_mkdir(&s_fs, "/home");
    purr_fs_mkdir(&s_fs, home);
    user_devapps_root(root, sizeof(root), purr_login_current()->name);
    purr_fs_mkdir(&s_fs, root);
}

void purr_devapps_scan(purr_app_registry_t *out_reg)
{
    memset(out_reg, 0, sizeof(*out_reg));
    if (!purr_fs_mounted(&s_fs) || !purr_security_dev_active() || purr_login_current()->name[0] == '\0') {
        return;
    }
    ensure_devapps_root();
    char root[64];
    user_devapps_root(root, sizeof(root), purr_login_current()->name);
    purr_cfg_t cfg;
    purr_appmgr_env_t env = apps_env(&cfg);
    apps_scan(root, &env, out_reg);
}

int purr_devapps_remove(const char *name)
{
    if (!purr_fs_mounted(&s_fs) || !purr_security_dev_active() || name == NULL || name[0] == '\0' ||
        strchr(name, '/') != NULL) {
        return -1;
    }
    char root[64];
    user_devapps_root(root, sizeof(root), purr_login_current()->name);
    return purr_appmgr_remove(&s_appmgr_fs, root, name) == 0 ? 0 : -1;
}

int purr_devapps_install_url(const char *url, const purr_repo_app_t *app, char *msg, size_t cap)
{
    if (!purr_fs_mounted(&s_fs) || !purr_security_dev_active()) {
        snprintf(msg, cap, "developer mode is not active this boot");
        return -1;
    }
    SCRATCH_GUARD(s_install_lock);                  /* one install at a time: this buffer is the package being installed */
    uint8_t *scratch = app_scratch();
    if (scratch == NULL) {
        snprintf(msg, cap, "out of memory");
        return -1;
    }
    ensure_devapps_root();
    char root[64];
    user_devapps_root(root, sizeof(root), purr_login_current()->name);
    static EXT_RAM_BSS_ATTR purr_app_registry_t reg;                 /* ~1.6 KB: not for a small task stack */
    purr_cfg_t cfg;
    purr_appmgr_env_t env = apps_env(&cfg);
    apps_scan(root, &env, &reg);   /* before the download reuses the buffer */
    if (purr_security_unsigned_apps_allowed()) {
        cfg.secure_mode = PURR_SECURE_OFF;          /* the app manager's accept-unsigned rule */
    }
    size_t got = 0;
    esp_err_t err = purr_fetch_local_into(url, scratch, APP_SCRATCH_CAP, &got);
    if (err != ESP_OK) {
        snprintf(msg, cap, "could not download it (%s)", esp_err_to_name(err));
        return -1;
    }
    purr_repo_pkg_result_t chk = purr_repo_check_package(app, scratch, got);
    if (chk != PURR_REPO_PKG_OK) {
        snprintf(msg, cap, "the download does not match the server's index (%s)", purr_repo_pkg_result_name(chk));
        return -1;
    }
    purr_app_result_t r = purr_appmgr_add(&s_appmgr_fs, root, &env, &cfg, &reg, scratch, (uint32_t)got);
    if (r != PURR_APP_OK) {
        snprintf(msg, cap, "%s", purr_app_result_name(r));
        return -1;
    }
    snprintf(msg, cap, "installed");
    return 0;
}

const purr_keybag_t *purr_os_keybag(void)
{
    purr_cfg_t cfg;
    purr_appmgr_env_t env = apps_env(&cfg);
    return env.bag;
}

int purr_apps_install_vouched(const uint8_t *data, size_t len, const char *name, const char *repo_id, const char *idx8, const char *sha_hex, char *msg, size_t cap)
{
    if (!purr_fs_mounted(&s_fs) || purr_login_current()->name[0] == '\0') {
        snprintf(msg, cap, "sign in first");
        return -1;
    }
    char root[64];
    user_apps_root(root, sizeof(root), purr_login_current()->name);
    ensure_user_home(purr_login_current()->name);
    purr_fs_mkdir(&s_fs, root);
    SCRATCH_GUARD(s_install_lock);                  /* one install at a time: this buffer is the package being installed */
    uint8_t *scratch = app_scratch();
    if (scratch == NULL) {
        snprintf(msg, cap, "out of memory");
        return -1;
    }
    static EXT_RAM_BSS_ATTR purr_app_registry_t reg;
    purr_cfg_t cfg;
    purr_appmgr_env_t env = apps_env(&cfg);
    apps_scan(root, &env, &reg);    /* before the package is copied over the buffer */
    cfg.secure_mode = PURR_SECURE_OFF;               /* the repository's signed index stands for the package; the receipt is what the loader checks */
    if (len > APP_SCRATCH_CAP) {
        snprintf(msg, cap, "the package is too big");
        return -1;
    }
    memcpy(scratch, data, len);
    /* The receipt goes into the staging folder with the package, so one rename makes both appear. It used to be written after the app was in place: a reset between the two
     * left an installed app with no receipt, which the loader does not trust and every list hides, its data still there (audit 2026-11-21). */
    char rc[160];
    int n = snprintf(rc, sizeof(rc), "repo=%s\nidx=%s\nsha=%s\n", repo_id, idx8, sha_hex);
    purr_app_result_t r = purr_appmgr_add_ex(&s_appmgr_fs, root, &env, &cfg, &reg, scratch, (uint32_t)len, "receipt", (const uint8_t *)rc, (uint32_t)n);
    if (r != PURR_APP_OK) {
        snprintf(msg, cap, "%s", purr_app_result_name(r));
        return -1;
    }
    snprintf(msg, cap, "installed");
    return 0;
}

int purr_preload_apps(purr_preload_app_t *out, int max)
{
    if (!purr_fs_mounted(&s_fs)) {
        return 0;
    }
    SCRATCH_GUARD(s_install_lock);                  /* the list reads each package into the install buffer */
    uint8_t *scratch = app_scratch();
    if (scratch == NULL) {
        return 0;
    }
    purr_cfg_t cfg;
    purr_appmgr_env_t env = apps_env(&cfg);
    return purr_preload_list(&s_appmgr_fs, PURR_PRELOAD_DIR, env.chip_id, scratch, APP_SCRATCH_CAP, out, max);
}

int purr_preload_plant_files(const char *user, const char *const *files, int n, int *failed, char *why, size_t why_cap)
{
    int done = 0, bad = 0;
    if (why != NULL && why_cap > 0) {
        why[0] = '\0';
    }
    if (!purr_fs_mounted(&s_fs) || user == NULL || user[0] == '\0') {
        if (failed != NULL) {
            *failed = n;
        }
        return 0;
    }
    char root[64];
    user_apps_root(root, sizeof(root), user);
    ensure_user_home(user);
    purr_fs_mkdir(&s_fs, root);
    SCRATCH_GUARD(s_install_lock);
    uint8_t *scratch = app_scratch();
    if (scratch == NULL) {
        if (failed != NULL) {
            *failed = n;
        }
        if (why != NULL) {
            snprintf(why, why_cap, "out of memory");
        }
        return 0;
    }
    purr_cfg_t cfg;
    purr_appmgr_env_t env = apps_env(&cfg);
    static EXT_RAM_BSS_ATTR purr_app_registry_t reg;
    for (int i = 0; i < n; i++) {
        apps_scan(root, &env, &reg);                /* as it is now: each install changes it */
        purr_app_result_t r = purr_preload_plant(&s_appmgr_fs, PURR_PRELOAD_DIR, files[i], root, &env, &cfg, &reg, scratch, APP_SCRATCH_CAP);
        if (r == PURR_APP_OK || r == PURR_APP_EXISTS_NEWER) {
            done++;
        } else {
            bad++;
            ESP_LOGW("preload", "%s: %s", files[i], purr_app_result_name(r));
            if (why != NULL && why[0] == '\0') {
                snprintf(why, why_cap, "%.30s: %s", files[i], purr_app_result_name(r));
            }
        }
    }
    if (failed != NULL) {
        *failed = bad;
    }
    return done;
}

int purr_preload_legal(char *buf, size_t cap)
{
    if (!purr_fs_mounted(&s_fs) || cap < 2) {
        return -1;
    }
    appinstall_read_ctx_t rc = {(uint8_t *)buf, (uint32_t)cap - 1, 0};
    if (purr_fs_read(&s_fs, PURR_PRELOAD_DIR "/legal.txt", appinstall_accumulate, &rc) < 0) {
        return -1;
    }
    buf[rc.len] = '\0';
    return (int)rc.len;
}

int purr_apps_remove(const char *name)
{
    if (!purr_fs_mounted(&s_fs) || name == NULL || name[0] == '\0' || strchr(name, '/') != NULL) {
        return -1;
    }
    char root[64];
    user_apps_root(root, sizeof(root), purr_login_current()->name);
    return purr_appmgr_remove(&s_appmgr_fs, root, name) == 0 ? 0 : -1;
}

/* The apps of one folder that the security database blocks, added to out[n..]. The reason is read from the package again: a block by
 * its hash does not show in the name. */
static int blocked_in(const char *root, const purr_appmgr_env_t *env, purr_app_registry_t *reg, int removable, purr_blocked_app_t *out, int n,
                      int max)
{
    apps_scan(root, env, reg);
    for (int i = 0; i < reg->count && n < max; i++) {
        const purr_app_entry_t *e = &reg->apps[i];
        if (!e->blocked) {
            continue;
        }
        purr_blocked_app_t *b = &out[n];
        memset(b, 0, sizeof(*b));
        snprintf(b->name, sizeof(b->name), "%s", e->name);
        b->removable = removable;
        uint8_t *pkg = heap_caps_malloc(e->size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        uint32_t len = 0;
        if (pkg != NULL && purr_appmgr_read(&s_appmgr_fs, root, e->name, pkg, e->size, &len) == 0) {
            purr_secdb_blocks_image(env->secdb, pkg, len, b->reason, sizeof(b->reason));
        }
        free(pkg);
        n++;
    }
    return n;
}

int purr_apps_blocked(purr_blocked_app_t *out, int max)
{
    if (!purr_fs_mounted(&s_fs)) {
        return 0;
    }
    SCRATCH_GUARD(s_install_lock);
    static EXT_RAM_BSS_ATTR purr_app_registry_t reg;
    purr_cfg_t cfg;
    purr_appmgr_env_t env = apps_env(&cfg);
    int n = 0;
    if (purr_login_current()->name[0] != '\0') {
        char root[64];
        user_apps_root(root, sizeof(root), purr_login_current()->name);
        n = blocked_in(root, &env, &reg, 1, out, n, max);
    }
    return blocked_in("/apps", &env, &reg, 0, out, n, max);
}

void purr_apps_enforce_secdb(void)
{
    purr_blocked_app_t *list = heap_caps_calloc(8, sizeof(*list), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (list == NULL) {
        return;
    }
    int n = purr_apps_blocked(list, 8);
    for (int i = 0; i < n; i++) {
        if (purr_catrt_slot_of(list[i].name) >= 0) {
            char line[48], reply[96];
            snprintf(line, sizeof(line), "kill %s", list[i].name);
            purr_catrt_dispatch(line, reply, sizeof(reply));
        }
#if CONFIG_PURR_BOARD_COLOR_LCD
        char title[64];
        snprintf(title, sizeof(title), "%s is blocked", list[i].name);
        if (title[0] >= 'a' && title[0] <= 'z') {
            title[0] = (char)(title[0] - 32);
        }
        purr_notify_add(title, "On the security database. It will not open.");
#endif
    }
    free(list);
}

static int kernel_table_app_format(purr_cli_t *cli)
{
    if (!require_admin(cli)) return 1;        /* F-10 */
    if (!need_fs(cli)) return 1;
    char root[64];
    user_apps_root(root, sizeof(root), purr_login_current()->name);

    /* Apps now live on the SHARED root filesystem, alongside every other user, logins, and
     * /system -- a raw low-level format here would erase everything on the device, not just
     * apps. This removes only what purr_appmgr itself put under this user's own apps root. */
    purr_cfg_t cfg;
    purr_appmgr_env_t env = apps_env(&cfg);
    purr_app_registry_t reg;
    apps_scan(root, &env, &reg);
    int removed = 0;
    for (int i = 0; i < reg.count; i++) {
        if (purr_appmgr_remove(&s_appmgr_fs, root, reg.apps[i].name) == 0) {
            removed++;
        }
    }
    purr_cli_printf(cli, "removed %d app(s).\n", removed);
    return 0;
}

/* Defined further down, right after load_relocatable_file() (which it calls and which is
 * itself defined much later in this file, near the module loader). Forward-declared here so
 * it can be wired into s_kernel_table below without reordering the whole "app management"
 * section around one function. */
static int kernel_table_app_run(purr_cli_t *cli, const char *name);

#if CONFIG_PURR_DEV_COMMANDS
/* Defined much later, right after load_kernelmods_from() (which load_one_driver_file() reuses
 * load_relocatable_file() alongside) -- forward-declared so it can go in the command table
 * below without moving the driver-loading proof code out of its natural neighborhood. */
static int cmd_testdriverload(purr_cli_t *cli, int argc, char **argv);

/* Same neighborhood/reasoning as cmd_testdriverload's own forward declaration above -- this
 * one tests the real kbd_i2c driver module against live hardware instead of a harmless
 * no-op driver. */
static int cmd_testkbdmodule(purr_cli_t *cli, int argc, char **argv);
#endif /* CONFIG_PURR_DEV_COMMANDS */

/* ---------------------------------------------------------------- Wi-Fi */

void purr_net_setup(purr_cli_t *cli)
{
    esp_err_t e = purr_net_init(&s_fs);
    if (e != ESP_OK) {
        purr_cli_printf(cli, "%s: did not start (%s)\n", purr_net_wired() ? "ethernet" : "wifi",
                        esp_err_to_name(e));
    }
    purr_net_settle_start();                    /* devices flagged to wait for Wi-Fi (the LoRa radio) bind once it has settled */
}


/* Shows "Install PURR OS now?" with a Yes/No choice, reusing purr_menu.c's selection and
 * auto-boot-countdown engine exactly the way bootpkg's own boot menu does (pkg_main.c) --
 * two fake "boot entries" instead of partitions, both always bootable -- rather than a
 * second, from-scratch menu engine for one screen. purr_kernel_key() (purr_kernel.h) is
 * already the single input source that reads either a real keyboard or (on a board with
 * none, via purr_board_t's btn_boot_pin/btn_pwr_pin) the two buttons, so this works
 * identically on both without this function knowing which it has. Defaults to Yes once the
 * countdown runs out with no input -- preserving today's fully-unattended behavior for a
 * device nobody is watching -- so an attended one is the only case that can actually say no.
 * Returns 1 for yes, 0 for no. */
static int confirm_install(purr_cli_t *cli)
{
    purr_menu_part_t parts[2] = {
        {.label = "Yes", .bootable = 1},
        {.label = "No",  .bootable = 1},
    };
    purr_menu_t m;
    purr_menu_init(&m, parts, 2, 0);   /* Yes preferred/default */

    int last_sel = -1, last_secs = -1;
    purr_menu_result_t r = {PURR_MENU_ACT_NONE, -1};
    while (r.action == PURR_MENU_ACT_NONE) {
        int secs = purr_menu_seconds_left(&m);
        if (m.selected != last_sel || secs != last_secs) {
            purr_console_clear();
            purr_cli_puts(cli, "Install " PURR_BRAND_PRODUCT " now?\n"
                               "(fetches kernel + modules over the saved network)\n\n");
            purr_cli_printf(cli, "%s Yes\n", m.selected == 0 ? ">" : " ");
            purr_cli_printf(cli, "%s No\n", m.selected == 1 ? ">" : " ");
            if (secs >= 0) {
                purr_cli_printf(cli, "\ndefaulting to Yes in %d... any key/button stops\n", secs);
            }
            purr_console_flush();
            last_sel = m.selected;
            last_secs = secs;
        }
        vTaskDelay(pdMS_TO_TICKS(50));
        r = purr_menu_step(&m, 50, purr_key_from_char(purr_kernel_key()));
    }
    return r.index == 0;
}

/* Whether the kernel slot holds an image and no reset has marked it bad. The recovery loader installs the kernel itself now; KittenOS only
 * fetches it when it is missing (a loader from before that change restored KittenOS alone). */
int purr_kernel_installed(void)
{
    const esp_partition_t *kp = esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_OTA_0, NULL);
    uint8_t first = 0;
    return kp != NULL && purr_io_partition_read(kp, 0, &first, 1) == ESP_OK && first == 0xE9 && !purr_slot_marked_bad(kp);
}

/* Whether a recovery install is waiting to continue, without clearing the request. */
int purr_stage2_pending(void)
{
    purr_flash_t fl;
    purr_cfg_t cfg;
    if (purr_cfgstore_open(&fl) != 0 || purr_cfg_load(&fl, &cfg, NULL) < 0) {
        return 0;
    }
    return (cfg.flags & PURR_CFGF_CONTINUE_INSTALL) != 0;
}

/* Stage 2 of recovery (PURR_CFGF_CONTINUE_INSTALL, purr_abi.h): called once every boot, right
 * after Wi-Fi starts and before this boot's normal login/shell loop; a no-op unless the flag
 * is actually set (checked and cleared here, the same one-shot shape every other purrcfg flag
 * already uses), so it's safe to call unconditionally. A freshly-installed KittenOS has no
 * saved networks of its own yet (the root filesystem was just formatted), so this reuses the
 * one network already proven to work -- the same recovery network record the loader itself
 * just connected with (`purr_netrec_load`/`purr_net_connect`, the identical calls
 * `recovery_loader.c` makes) -- rather than leaving the device sitting at a normal login
 * prompt as if this were an ordinary first boot, with kernel/the modules still missing
 * (Install/SPEC.md step 3: "KittenOS... downloads the rest"). Best-effort throughout: any
 * failure here just means the device comes up without kernel/modules installed yet, same as
 * before this existed -- never fatal to booting. */
void purr_continue_install(purr_cli_t *cli)
{
    purr_flash_t fl;
    purr_cfg_t cfg;
    if (purr_cfgstore_open(&fl) != 0 || purr_cfg_load(&fl, &cfg, NULL) < 0) {
        return;                                    /* nothing stored, so nothing to continue */
    }
    if (!purr_cfg_take_flag(&cfg, PURR_CFGF_CONTINUE_INSTALL)) {
        return;
    }
    if (purr_cfg_store(&fl, &cfg) != 0) {
        ESP_LOGW("stage2", "purrcfg: could not clear the continue-install request");
    }

    purr_cli_puts(cli, "continuing installation (stage 2)...\n");
    purr_console_flush();

    if (purr_net_wired()) {
        /* No remembered network on a wire: it has an address or it does not. */
        purr_cli_puts(cli, "stage 2: waiting for the wired link and an address...\n");
        purr_console_flush();
        if (purr_net_connect("", "", 30000) != ESP_OK) {
            purr_cli_puts(cli, "stage 2: no wired link or address, skipping\n");
            return;
        }
    } else {
        char ssid[PURR_NETREC_SSID_LEN] = "", pass[PURR_NETREC_PASS_LEN] = "";
        if (purr_netrec_load(ssid, pass) != 0) {
            purr_cli_puts(cli, "stage 2: no saved recovery network, skipping. Get online, then run: netinstall modules\n");
            return;
        }
        purr_cli_printf(cli, "stage 2: connecting to %s...\n", ssid);
        purr_console_flush();
        if (purr_net_connect(ssid, pass, 15000) != ESP_OK) {
            purr_cli_puts(cli, "stage 2: could not connect, skipping. Get online, then run: netinstall modules\n");
            return;
        }
    }

    /* Keyboard boards keep today's fully-silent, fully-automatic behavior exactly as it
     * was -- this screen exists only because a keyboardless board (waveshare154) has no
     * other way to say no to an unattended install. purr_device_handle (purr_kernel.h) is
     * NULL when no keyboard device is even registered on this board, not merely when one
     * failed to answer -- the right test for "does this board have one at all". */
    if (purr_device_handle("keyboard") == NULL && !confirm_install(cli)) {
        purr_console_clear();
        purr_cli_puts(cli, "stage 2: install declined\n");
        purr_console_flush();
        return;
    }

    purr_console_clear();
    if (!purr_kernel_installed()) {
        purr_net_install_run(cli, "kernel");
    }
    purr_net_install_run(cli, "drivers");              /* after the kernel: its bus ABI serves the release's drivers; a release without the component says so and goes on */
    purr_net_install_run(cli, "modules");              /* no picture packs: the Android shell's pictures (Froyo and Holo) are in the OS image, and another shell brings its own */
    purr_stage2_step(cli, 2);                          /* the bootloader, if the server has a newer one */
}

/* Stage 2 for the setup wizard (oobe_firstboot.c): the same installs as purr_continue_install(), one step at a time and without the
 * text prompts. take_pending says whether a recovery install is waiting to be continued (and clears the request); step 0 is the
 * kernel, step 1 the modules. The cli's output is the caller's to keep or throw away. */
int purr_stage2_take_pending(void)
{
    purr_flash_t fl;
    purr_cfg_t cfg;
    if (purr_cfgstore_open(&fl) != 0 || purr_cfg_load(&fl, &cfg, NULL) < 0) {
        return 0;
    }
    if (!purr_cfg_take_flag(&cfg, PURR_CFGF_CONTINUE_INSTALL)) {
        return 0;
    }
    if (purr_cfg_store(&fl, &cfg) != 0) {
        ESP_LOGW("stage2", "purrcfg: could not clear the continue-install request");
    }
    return 1;
}

int purr_stage2_step(purr_cli_t *cli, int step)
{
    if (step == 2) {                                    /* Broken Kitty first (only a newer or changed one; never the slot this system runs from), then */
        purr_net_install_run(cli, "loader");            /* the bootloader: staged, then swapped in at once, with a backup; restarts the device when it does */
        int r = purr_net_install_run(cli, "bootloader");
        if (r == 0) {
            purr_swap_setup(cli);
        }
        return r;
    }
    if (step == 0) {                                    /* the kernel, then the drivers the same release brings (never when the kernel failed) */
        int k = purr_net_install_run(cli, "kernel");
        if (k == 0) {
            purr_net_install_run(cli, "drivers");
        }
        return k;
    }
    return purr_net_install_run(cli, "modules");
}

/* ---------------------------------------------------------------- net install: moved to services/netinstall.c */

/* version/info/parts/echo/clear/reboot/purrcfg used to be inline commands here -- they're
 * now folded into Modules/coreos/sysinfo_module.c alongside mem/uptime (the fifth and last
 * sweep of the built-in table). version/info/parts/purrcfg are read-only display commands
 * with no reason to decompose into structured data, so each kernel_table_print_* just prints
 * directly onto `cli`, same as net_install/fs_format's own progress messages. reboot touches
 * the raw purrcfg partition (a one-shot boot-target flag), so it stays one opaque call too. */

static void kernel_table_print_version(purr_cli_t *cli)
{
    purr_cli_printf(cli, "%s %s (%s profile)\n", SYSTEM_NAME, VERSION, PROFILE_NAME);
}

static void kernel_table_print_info(purr_cli_t *cli)
{
    esp_chip_info_t chip;
    esp_chip_info(&chip);
    purr_display_info_t di = {0};
    const purr_display_v2_t *d = purr_kernel_display();
    if (d) {
        d->get_info(&di);
    }
    purr_cli_printf(cli, "system:  %s %s\n", SYSTEM_NAME, VERSION);
    purr_cli_printf(cli, "board:   %s\n", purr_board()->name);
    purr_cli_printf(cli, "chip:    %s rev %d.%d, %d cores\n", CONFIG_IDF_TARGET,
                    chip.revision / 100, chip.revision % 100, chip.cores);
    purr_cli_printf(cli, "display: %s %dx%d\n", d ? di.name : "none", di.width, di.height);
    purr_cli_printf(cli, "idf:     %s\n", esp_get_idf_version());
}

static void kernel_table_print_parts(purr_cli_t *cli)
{
    purr_cli_puts(cli, "name      type sub offset   size\n");
    esp_partition_iterator_t it = esp_partition_find(ESP_PARTITION_TYPE_ANY, ESP_PARTITION_SUBTYPE_ANY, NULL);
    for (; it != NULL; it = esp_partition_next(it)) {
        const esp_partition_t *p = esp_partition_get(it);
        purr_cli_printf(cli, "%-9s %-4s %02x  %06x  %uK\n", p->label,
                        p->type == ESP_PARTITION_TYPE_APP ? "app" : "data",
                        (unsigned)p->subtype, (unsigned)p->address, (unsigned)(p->size / 1024));
    }
    esp_partition_iterator_release(it);
}

static void kernel_table_console_clear(void) { purr_console_clear(); }

/* Load purrcfg, or say why not. */
int load_cfg(purr_cli_t *cli, purr_flash_t *fl, purr_cfg_t *cfg)
{
    if (purr_cfgstore_open(fl) != 0) {
        purr_cli_puts(cli, "purrcfg: no such partition\n");
        return -1;
    }
    int r = purr_cfg_load(fl, cfg, NULL);
    if (r < 0) {
        purr_cli_puts(cli, "purrcfg: read error\n");
        return -1;
    }
    return r;                                     /* 0 = read, 1 = blank, defaults used */
}

/* Raises cfg's floor for the component the running app partition is, to that slot's verified
 * version. Returns 1 if cfg changed. Only kernel, kittenos and loader slots carry a trailer. */
static int raise_running_slot_floor(purr_cfg_t *cfg)
{
    const esp_partition_t *run = esp_ota_get_running_partition();
    if (run == NULL) {
        return 0;
    }
    uint8_t comp, type, subtype;
    if (strcmp(run->label, "kernel") == 0) {
        comp = PURR_COMP_KERNEL; type = PURR_IMG_MODULE; subtype = PURR_MOD_KERNEL;
    } else if (strcmp(run->label, "kittenos") == 0) {
        comp = PURR_COMP_KITTENOS; type = PURR_IMG_RECOVERY; subtype = 0;
#if !CONFIG_PURR_NODE_SERVICE_SESSION     /* a node has no loader: that slot holds a system on trial, and a trial that fails must not block the fix after it (plan9.md "Node updates") */
    } else if (strcmp(run->label, "loader") == 0) {
        comp = PURR_COMP_LOADER; type = PURR_IMG_MODULE; subtype = PURR_MOD_LOADER;
#endif
    } else {
        return 0;
    }

    purr_image_header_t hdr;
    uint32_t version = 0;
    if (purr_slot_trailer_header(run, &hdr) != 0 ||
        purr_version_parse(hdr.version, sizeof(hdr.version), &version) != 0 ||
        version <= find_floor(cfg, comp)) {
        return 0;                                  /* no trailer, or nothing to raise */
    }

    purr_cfg_t view;
    os_cfg_view(cfg, &view);                       /* cfg is stored by the caller: decide from a view */
    purr_keybag_t bag;
    purr_keybag_build(&bag, purr_default_keys, purr_default_keys_count, &view);
    purr_verify_env_t env = {
        .chip_id = NET_INSTALL_CHIP, .bag = &bag, .crypto = &purr_crypto_mbedtls,
        .bootloader_version = 0, .version_floor = 0, .enforce_floor = 0,
    };
    if (purr_slot_trailer_check(&env, run, type, subtype) != PURR_V_OK) {
        return 0;                                  /* an unverified slot never raises a floor */
    }
    raise_floor(cfg, comp, version);
    return 1;
}

void purr_mark_boot_healthy(purr_cli_t *cli)
{
    purr_verify_cache_commit();                       /* this start got here: what it checked may be remembered */
    purr_flash_t fl;
    purr_cfg_t cfg;
    if (load_cfg(cli, &fl, &cfg) < 0) {
        return;                                    /* load_cfg already said why */
    }
    int changed = 0;
    if (cfg.boot_fail_count != 0) {
        cfg.boot_fail_count = 0;
        changed = 1;
    }
#if !CONFIG_PURR_PROFILE_RECOVERY && !CONFIG_PURR_PROFILE_MINIMAL
    if (cfg.flags & PURR_CFGF_FRESH) {                  /* the full OS reached a healthy boot: no longer a first run */
        cfg.flags &= ~PURR_CFGF_FRESH;
        changed = 1;
    }
#endif
    /* Confirm a pending system-file update (PurrOS/SPEC.md section 6.1, step 6): reaching
     * healthy after KittenOS's swap means the new file actually works. Raise its version
     * floor -- a downgrade past this point needs an explicit override -- and close out the
     * update. purr_swap_setup() (KittenOS's side, this file) is the only thing that ever sets
     * UNCONFIRMED, so this only fires right after a swap, never on an ordinary boot. */
    if (cfg.update.state == PURR_UPD_UNCONFIRMED) {
        raise_floor(&cfg, cfg.update.target, cfg.update.version);
        cfg.update.state = PURR_UPD_CONFIRMED;
        changed = 1;
    }
    /* The slot we are running from has just reached healthy, so its version is confirmed on this
     * device: raise that component's floor to it (bootloader/SPEC.md section 6 step 6), so an
     * older, validly signed image can no longer be booted in enforce mode. The version comes from
     * the slot's signature trailer and is used ONLY if the trailer verifies right now -- never
     * from an unchecked header. The cheap version test goes first so the verify (a hash over the
     * whole slot) only runs on the boot that would actually raise the floor. */
    if (raise_running_slot_floor(&cfg)) {
        changed = 1;
    }
    if (!changed) {
        return;                                    /* nothing to record */
    }
    if (purr_cfg_store(&fl, &cfg) != 0) {
        purr_cli_puts(cli, "purrcfg: could not record the healthy boot\n");
    }
}

typedef struct { uint8_t *buf; uint32_t cap; uint32_t got; } read_all_ctx_t;

static int read_all_cb(void *ctx, const void *data, uint32_t len)
{
    read_all_ctx_t *c = ctx;
    if (c->got + len > c->cap) {
        return -1;
    }
    memcpy(c->buf + c->got, data, len);
    c->got += len;
    return 0;
}

/* ---------------------------------------------------------------- the bootloader swap: moved to services/bootswap.c */

static void kernel_table_reboot_system(purr_cli_t *cli, const char *target)
{
    uint32_t flag = 0;
    const char *what = NULL;
    if (target != NULL && strcmp(target, "recovery") == 0) {
        flag = PURR_CFGF_FORCE_RECOVERY;
        what = "recovery";
    } else if (target != NULL && strcmp(target, "loader") == 0) {
        flag = PURR_CFGF_FORCE_LOADER;
        what = "Broken Kitty";
    }
    /* F-10: a plain `reboot` is harmless (any user can already power-cycle the device), but
     * forcing recovery or the loader can hand the device to a from-scratch reinstall. */
    if (flag != 0 && !require_admin(cli)) {
        return;
    }
    if (flag != 0) {
        /* The one-shot request: the bootloader clears it and starts the target once. */
        purr_flash_t fl;
        purr_cfg_t cfg;
        if (load_cfg(cli, &fl, &cfg) < 0) {
            return;
        }
        purr_cfg_set_flag(&cfg, flag);
        if (purr_cfg_store(&fl, &cfg) != 0) {
            purr_cli_puts(cli, "purrcfg: could not write the request\n");
            return;
        }
        purr_cli_printf(cli, "restarting into %s...\n", what);
    } else {
        purr_cli_puts(cli, "restarting...\n");
        purr_warm_arm_restart();                  /* a plain restart may skip the second check when "Restart without a check" is on */
    }
    purr_console_flush();
    esp_restart();
}

static void kernel_table_print_purrcfg(purr_cli_t *cli)
{
    purr_flash_t fl;
    purr_cfg_t cfg;
    int r = load_cfg(cli, &fl, &cfg);
    if (r < 0) {
        return;
    }
    static const char *const modes[] = {"off", "warn", "enforce"};
    purr_cli_printf(cli, "copy:        %s\n", r == 0 ? "stored" : "none yet (defaults)");
    purr_cli_printf(cli, "seq:         %u\n", (unsigned)cfg.seq);
    {
        /* The effective state (purr_trust.h), then what the raw fields say. */
        purr_trust_t tr;
        os_trust(&cfg, &tr);
        purr_cli_printf(cli, "secure mode: %s%s, %s trust block\n", modes[tr.mode],
                        tr.dev ? " (DEVELOPMENT MODE)" : "",
                        tr.signature_ok ? "signed" : "unsigned");
        purr_cli_printf(cli, "  stored:    mode %s, tighten %s, dev flag %s, dev lock %s\n",
                        cfg.secure_mode < 3 ? modes[cfg.secure_mode] : "?",
                        cfg.tighten < 3 ? modes[cfg.tighten] : "?",
                        (cfg.flags & PURR_CFGF_DEV_MODE) ? "on" : "off",
                        (cfg.trust_flags & PURR_TRUSTF_DEV_LOCKED) ? "set" : "clear");
    }
    purr_cli_printf(cli, "flags:       0x%x%s\n", (unsigned)cfg.flags,
                    (cfg.flags & PURR_CFGF_FORCE_RECOVERY) ? " (recovery requested)" : "");
    purr_cli_printf(cli, "boot count:  %u, fails %u\n", (unsigned)cfg.boot_seq, (unsigned)cfg.boot_fail_count);

    static const char *const states[] = {"none", "verified", "failed (warned)", "forced recovery",
                                         "purrcfg default", "auto reinstall", "unchecked"};
    purr_handoff_t h;
    if (purr_kernel_handoff(&h) != 0) {
        purr_cli_printf(cli, "handoff:     none (cold boot, or not the PURR bootloader)\n");
    } else {
        purr_cli_printf(cli, "handoff:     %s, key %u, flags used 0x%x, enforced %s%s%s, bootloader %u.%u.%u\n",
                        h.boot_state < sizeof(states) / sizeof(states[0]) ? states[h.boot_state] : "?",
                        (unsigned)h.key_id_used, (unsigned)h.flags_used,
                        modes[PURR_SECST_MODE(h.secure_state) < 3 ? PURR_SECST_MODE(h.secure_state) : 1],
                        (h.secure_state & PURR_SECST_DEV) ? " + DEVELOPMENT MODE" : "",
                        (h.secure_state & PURR_SECST_SIGNED) ? " (signed trust block)" : "",
                        (unsigned)(h.bootloader_version >> 16), (unsigned)((h.bootloader_version >> 8) & 0xFF),
                        (unsigned)(h.bootloader_version & 0xFF));
    }
}

/* ---------------------------------------------------------------- secure status and trust
 * plan3.md "Design: trust block, development mode, secure status". The policy itself is the
 * bootloader's (purr_trust.h); these are the ways a person reads and changes it. Tightening is
 * allowed to any admin; the only unsigned way to loosen is development mode, which is explicit,
 * confirmed at the keyboard, shown everywhere, and refused on a device whose signed trust block
 * says DEV_LOCKED. Anything else that loosens needs a signed trust block (`trust apply`). */

static const char *secure_mode_name(uint8_t m)
{
    static const char *const n[] = {"off", "warn", "enforce"};
    return m < 3 ? n[m] : "?";
}

static void secure_print_status(purr_cli_t *cli)
{
    purr_secure_status_t st;
    purr_secure_status(&st);
    purr_cli_printf(cli, "status:        %s\n", purr_secure_level_name(st.level));
    if (st.have_handoff) {
        purr_cli_printf(cli, "this boot:     enforced %s%s%s, running slot %s%s\n",
                        secure_mode_name(st.mode_at_boot), st.dev_at_boot ? " + DEVELOPMENT MODE" : "",
                        st.signed_at_boot ? ", signed trust block" : ", unsigned trust block",
                        st.slot_verified ? "verified" : st.warm_start ? "not checked at start" : "NOT verified",
                        st.slot_verified ? "" : st.warm_start ? " (restarted without a check)" : " (booted with a warning)");
    } else {
        purr_cli_puts(cli, "this boot:     no handoff (not the PURR bootloader, or it was lost)\n");
    }
    purr_cli_printf(cli, "next boot:     %s%s, %s trust block\n", secure_mode_name(st.mode_now),
                    st.dev_now ? " + DEVELOPMENT MODE" : "", st.signed_now ? "signed" : "unsigned");
    purr_cli_puts(cli, "(software attestation: the hardware root of trust is not enabled)\n");
}

/* Verify the signature trailer of kernel, kittenos and loader against the effective key bag.
 * Returns how many are present but do NOT verify; prints each when verbose. */
static int secure_check_slots(purr_cli_t *cli, int verbose)
{
    static const struct { const char *label; uint8_t type, subtype; } slots[] = {
        {"kernel", PURR_IMG_MODULE, PURR_MOD_KERNEL},
        {"kittenos", PURR_IMG_RECOVERY, 0},
        {"loader", PURR_IMG_MODULE, PURR_MOD_LOADER},
    };
    purr_flash_t fl;
    purr_cfg_t cfg, view;
    if (purr_cfgstore_open(&fl) != 0 || purr_cfg_load(&fl, &cfg, NULL) < 0) {
        purr_cfg_defaults(&cfg);
    }
    os_cfg_view(&cfg, &view);
    purr_keybag_t bag;
    purr_keybag_build(&bag, purr_default_keys, purr_default_keys_count, &view);
    purr_verify_env_t env = {.chip_id = NET_INSTALL_CHIP, .bag = &bag, .crypto = &purr_crypto_mbedtls,
                             .bootloader_version = 0, .version_floor = 0, .enforce_floor = 0};
    int bad = 0;
    for (size_t i = 0; i < sizeof(slots) / sizeof(slots[0]); i++) {
        const esp_partition_t *p = esp_partition_find_first(ESP_PARTITION_TYPE_ANY,
                                                             ESP_PARTITION_SUBTYPE_ANY, slots[i].label);
        if (p == NULL) {
            continue;
        }
        purr_verify_result_t r = purr_slot_trailer_check(&env, p, slots[i].type, slots[i].subtype);
        if (r != PURR_V_OK) {
            bad++;
        }
        if (verbose) {
            purr_cli_printf(cli, "  %-9s %s\n", slots[i].label, purr_verify_name(r));
        }
    }
    return bad;
}

/* A deliberate keypress, not a typo: Y within 15 s, anything else (or nothing) is no. */
static int secure_confirm(purr_cli_t *cli, const char *what)
{
    purr_cli_printf(cli, "%s\nPress Y to confirm, anything else cancels... ", what);
    purr_console_flush();
    for (int i = 0; i < 750; i++) {
        char c = purr_kernel_key();
        if (c != 0) {
            purr_cli_puts(cli, "\n");
            return c == 'y' || c == 'Y';
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    purr_cli_puts(cli, "\ntimed out, cancelled\n");
    return 0;
}

static int secure_store(purr_cli_t *cli, void (*change)(purr_cfg_t *, intptr_t), intptr_t arg)
{
    purr_flash_t fl;
    purr_cfg_t cfg;
    if (load_cfg(cli, &fl, &cfg) < 0) {
        return 1;
    }
    change(&cfg, arg);
    if (purr_cfg_store(&fl, &cfg) != 0) {
        purr_cli_puts(cli, "purrcfg: could not write the change\n");
        return 1;
    }
    return 0;
}

static void change_tighten(purr_cfg_t *cfg, intptr_t level) { cfg->tighten = (uint8_t)level; }
static void change_dev(purr_cfg_t *cfg, intptr_t on)
{
    if (on) {
        cfg->flags |= PURR_CFGF_DEV_MODE;
    } else {
        cfg->flags &= ~PURR_CFGF_DEV_MODE;
    }
}

static int cmd_secure(purr_cli_t *cli, int argc, char **argv)
{
    const char *sub = argc > 1 ? argv[1] : "status";

    if (strcmp(sub, "status") == 0) {
        secure_print_status(cli);
        return 0;
    }
    if (!require_admin(cli)) {
        return 1;
    }

    if (strcmp(sub, "enforce") == 0) {
        /* Never leave the device with nothing it may boot: every slot has to verify right now. */
        purr_cli_puts(cli, "checking the boot slots first...\n");
        if (secure_check_slots(cli, 1) != 0) {
            purr_cli_puts(cli, "refusing: enforcing now would make the slot(s) above unbootable.\n"
                               "reinstall them (netinstall / recovery) so they carry a valid signature.\n");
            return 1;
        }
        if (!secure_confirm(cli, "Enforce from the next boot: an unsigned, tampered or older image will be\n"
                                 "REFUSED instead of booted with a warning.")) {
            return 1;
        }
        if (secure_store(cli, change_tighten, PURR_SECURE_ENFORCE) != 0) {
            return 1;
        }
        purr_cli_puts(cli, "enforce is set. It applies from the next boot (reboot).\n");
        return 0;
    }
    if (strcmp(sub, "relax") == 0) {
        /* Undo the tighten floor only; a signed trust block's own mode still applies. */
        if (secure_store(cli, change_tighten, PURR_SECURE_OFF) != 0) {
            return 1;
        }
        purr_cli_puts(cli, "the tighten floor is cleared; the signed policy (or warn) applies from the next boot.\n");
        return 0;
    }
    if (strcmp(sub, "dev") == 0 && argc > 2) {
        if (strcmp(argv[2], "off") == 0) {
            if (secure_store(cli, change_dev, 0) != 0) {
                return 1;
            }
            purr_cli_puts(cli, "development mode is off. It applies from the next boot.\n");
            return 0;
        }
        if (strcmp(argv[2], "on") == 0) {
            purr_cli_puts(cli, "development mode can only be turned on from the Security tab in recovery (" PURR_BRAND_RECOVERY "):\n"
                               "it asks for an administrator and about your data first.\n");
            return 1;
        }
    }
    purr_cli_puts(cli, "usage: secure [status]\n"
                       "       secure enforce        (admin) enforce from the next boot\n"
                       "       secure relax          (admin) clear the tighten floor\n"
                       "       secure dev off        (admin) turn development mode off (turning it on is in recovery)\n");
    return 1;
}

/* trust apply <file>: take a signed trust block (purrstrap keys trust-block) and make it the
 * device's policy. Only the SIGNED fields are taken -- mode, dev lock, revocations, override keys
 * and the signature itself -- and only if the signature verifies against the compiled-in boot
 * keys. Everything else on the device (floors, boot count, flags) stays. This is the way to
 * loosen without development mode: it needs the owner's boot key. */
static int cmd_trust(purr_cli_t *cli, int argc, char **argv)
{
    if (argc < 3 || strcmp(argv[1], "apply") != 0) {
        purr_cli_puts(cli, "usage: trust apply <file>   (a purrcfg image from `purrstrap keys trust-block`)\n");
        return 1;
    }
    if (!require_admin(cli) || !need_fs(cli)) {
        return 1;
    }
    uint8_t *buf = malloc(2 * PURR_CFG_SECTOR_SIZE);
    if (buf == NULL) {
        purr_cli_puts(cli, "out of memory\n");
        return 1;
    }
    read_all_ctx_t rd = {buf, 2 * PURR_CFG_SECTOR_SIZE, 0};
    if (purr_fs_read(&s_fs, argv[2], read_all_cb, &rd) != 0 || rd.got < sizeof(purr_cfg_t)) {
        free(buf);
        purr_cli_printf(cli, "could not read %s (a purrcfg image, at least %u bytes)\n", argv[2],
                        (unsigned)sizeof(purr_cfg_t));
        return 1;
    }
    purr_cfg_t block;
    memcpy(&block, buf, sizeof(block));
    free(buf);
    if (!purr_cfg_valid(&block)) {
        purr_cli_puts(cli, "that is not a valid purrcfg image (magic, size or checksum)\n");
        return 1;
    }
    purr_trust_t bt;
    os_trust(&block, &bt);
    if (!bt.signature_ok) {
        purr_cli_puts(cli, "refused: the trust block is not signed by a boot key this device trusts\n");
        return 1;
    }
    if (!secure_confirm(cli, "Replace this device's signed trust policy with the one in the file?")) {
        return 1;
    }
    purr_flash_t fl;
    purr_cfg_t cfg;
    if (load_cfg(cli, &fl, &cfg) < 0) {
        return 1;
    }
    cfg.secure_mode = block.secure_mode;
    cfg.trust_flags = block.trust_flags;
    cfg.revoked_keys = block.revoked_keys;
    memcpy(cfg.keys, block.keys, sizeof(cfg.keys));
    memcpy(cfg.trust_sig, block.trust_sig, sizeof(cfg.trust_sig));
    if (purr_cfg_store(&fl, &cfg) != 0) {
        purr_cli_puts(cli, "purrcfg: could not write the trust block\n");
        return 1;
    }
    purr_trust_t after;
    os_trust(&cfg, &after);
    purr_cli_printf(cli, "trust block applied: %s%s from the next boot (reboot)\n",
                    secure_mode_name(after.mode), after.dev ? " + DEVELOPMENT MODE" : "");
    return 0;
}

/* ---------------------------------------------------------------- accounts: moved to services/accounts.c */

/* ---------------------------------------------------------------- security, without a prompt */

typedef struct {
    char *buf;
    size_t cap, len;
} sec_capture_t;

static void sec_capture_put(void *ctx, char c)
{
    sec_capture_t *cp = ctx;
    if (cp->len + 1 < cp->cap) {
        cp->buf[cp->len++] = c == '\n' ? ' ' : c;
        cp->buf[cp->len] = '\0';
    }
}

static int sec_admin(char *msg, size_t cap)
{
    if (purr_login_is_root() || purr_login_current()->role == PURR_ROLE_USER_ADMIN) {
        return 1;
    }
    snprintf(msg, cap, "only an administrator can change security settings");
    return 0;
}

int purr_security_dev_active(void)
{
    static int cached = -1;                 /* constant for a boot, and the VM fallback below verifies a signature */
    if (cached >= 0) {
        return cached;
    }
    purr_handoff_t h;
    int have = purr_kernel_handoff(&h) == 0;
    int active = have && (h.secure_state & PURR_SECST_DEV) != 0;
#if CONFIG_PURR_NET_ETH_W5500
    /* The VM flavor only (never a device): the emulator's RTC memory does not survive a cold power-on, so
     * the bootloader's handoff can be missing. Then the trust block in flash decides. The standard build
     * has no such fallback and only ever believes the bootloader. */
    if (!have) {
        purr_secure_status_t st;
        purr_secure_status(&st);
        active = st.dev_now != 0;
    }
#endif
    cached = active;
    return active;
}

int purr_security_unsigned_apps_allowed(void)
{
#if CONFIG_PURR_BOARD_STUDIO
    return 0;                   /* PURR Studio runs first-party code only (Studio/SPEC.md): every app is signed, whatever the developer settings say */
#else
    return purr_security_dev_active() && purr_settings_kv_int("dev.unsigned_apps", 0) == 1;
#endif
}

int purr_security_set_enforce(int on, char *msg, size_t cap)
{
    if (!sec_admin(msg, cap)) {
        return -1;
    }
    purr_cli_t quiet;
    sec_capture_t cp = {msg, cap, 0};
    msg[0] = '\0';
    purr_cli_init(&quiet, NULL, 0, sec_capture_put, &cp, "");
    if (on) {
        /* never leave the device with nothing it may boot: every slot has to verify right now */
        if (secure_check_slots(&quiet, 0) != 0) {
            snprintf(msg, cap, "a boot slot does not verify; reinstall it first, enforcing would make it unbootable");
            return -1;
        }
    }
    if (secure_store(&quiet, change_tighten, on ? PURR_SECURE_ENFORCE : PURR_SECURE_OFF) != 0) {
        if (msg[0] == '\0') snprintf(msg, cap, "could not write the setting");
        return -1;
    }
    snprintf(msg, cap, on ? "Enforcing signatures from the next boot." : "Enforce floor cleared; applies from the next boot.");
    return 0;
}

int purr_security_set_dev(int on, char *msg, size_t cap)
{
    if (!sec_admin(msg, cap)) {
        return -1;
    }
    purr_cli_t quiet;
    sec_capture_t cp = {msg, cap, 0};
    msg[0] = '\0';
    purr_cli_init(&quiet, NULL, 0, sec_capture_put, &cp, "");
    if (on) {                       /* weakening the bootloader is recovery's job (recovery_app.c), where the data question is asked */
        snprintf(msg, cap, "turn developer mode on from recovery (" PURR_BRAND_RECOVERY " > Security)");
        return -1;
    }
    if (secure_store(&quiet, change_dev, on ? 1 : 0) != 0) {
        if (msg[0] == '\0') snprintf(msg, cap, "could not write the setting");
        return -1;
    }
    if (!on) {
        purr_settings_kv_set("dev.unsigned_apps", "0");      /* it cannot outlive developer mode */
    }
    snprintf(msg, cap, on ? "Developer mode on from the next boot." : "Developer mode off from the next boot.");
    return 0;
}

int purr_security_set_unsigned_apps(int on, char *msg, size_t cap)
{
    if (!sec_admin(msg, cap)) {
        return -1;
    }
    if (on && !purr_security_dev_active()) {
        snprintf(msg, cap, "developer mode is not active this boot; turn it on and restart first");
        return -1;
    }
    if (purr_settings_kv_set("dev.unsigned_apps", on ? "1" : "0") != 0) {
        snprintf(msg, cap, "could not save");
        return -1;
    }
    if (on) {
        ESP_LOGW("security", "UNSIGNED APPS ALLOWED by %s (developer mode)", purr_login_current()->name);
    }
    snprintf(msg, cap, on ? "Unsigned apps may now be installed and run." : "Only signed apps will run.");
    return 0;
}

/*
 * The system modules this kernel carries (generated into system_modules.inc): a device with nothing yet still has its commands and can
 * reach the network to fetch newer ones. plant_temp_modules_ex() puts them on the filesystem.
 */
#include "system_modules.inc"     /* s_about_module ... s_appmgr_module, made by tools/release/system_modules.py */




typedef struct {
    const char *filename;
    const uint8_t *data;
    uint32_t len;
} temp_module_asset_t;

static const temp_module_asset_t s_temp_modules[] = {
    {"about.cat", s_about_module, sizeof(s_about_module)},
    {"apps.cat", s_apps_module, sizeof(s_apps_module)},
    {"wifi.cat", s_wifi_module, sizeof(s_wifi_module)},
    {"netinstall.cat", s_netinstall_module, sizeof(s_netinstall_module)},
};

static const temp_module_asset_t s_temp_kernelmods[] = {
    {"sysinfo.cat", s_sysinfo_module, sizeof(s_sysinfo_module)},
    {"fs.cat", s_fs_module, sizeof(s_fs_module)},
    {"login.cat", s_login_module, sizeof(s_login_module)},
    {"appmgr.cat", s_appmgr_module, sizeof(s_appmgr_module)},
};



static const uint8_t s_w5500_driver_module[] = {
    0x52, 0x52, 0x55, 0x50, 0x01, 0xad, 0x00, 0x09, 0x00, 0x03, 0x04, 0x05,
    0x00, 0x77, 0x35, 0x35, 0x30, 0x30, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x31, 0x2e, 0x31,
    0x2e, 0x30, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xad, 0x00, 0x00,
    0x00, 0x48, 0x0f, 0x00, 0x00, 0xe2, 0xd9, 0xd4, 0xb8, 0xc4, 0x91, 0xca,
    0x80, 0x38, 0xff, 0x0b, 0x66, 0x72, 0x9f, 0xda, 0xdd, 0x6f, 0x10, 0x9d,
    0x06, 0xf8, 0xe8, 0x6f, 0x2a, 0x3d, 0x6f, 0xd5, 0x57, 0xc0, 0x54, 0xe5,
    0x13, 0x8a, 0x7f, 0x4f, 0x09, 0x87, 0x53, 0x76, 0x6f, 0x91, 0x62, 0xcf,
    0xc6, 0xc2, 0x1d, 0x40, 0x6e, 0x8c, 0x40, 0xf2, 0x94, 0x66, 0x61, 0x78,
    0xe6, 0x3d, 0x3d, 0xc3, 0xe1, 0xe9, 0x62, 0xcf, 0xbc, 0xcf, 0x81, 0x20,
    0x87, 0x1d, 0x23, 0x94, 0x61, 0x41, 0xd2, 0x03, 0x2e, 0x98, 0x35, 0x07,
    0xfe, 0x2a, 0x1e, 0x6a, 0x2e, 0xce, 0x8f, 0xab, 0xcc, 0xb5, 0xfe, 0x65,
    0x78, 0xe5, 0xb4, 0xe6, 0x7e, 0x38, 0x0c, 0x00, 0x00, 0x10, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x10, 0x01, 0x00, 0x00, 0x14, 0x01, 0x00,
    0x00, 0x18, 0x01, 0x00, 0x00, 0x1c, 0x01, 0x00, 0x00, 0x20, 0x01, 0x00,
    0x00, 0x24, 0x01, 0x00, 0x00, 0x28, 0x01, 0x00, 0x00, 0x2c, 0x01, 0x00,
    0x00, 0x30, 0x01, 0x00, 0x00, 0x34, 0x01, 0x00, 0x00, 0x38, 0x01, 0x00,
    0x00, 0x34, 0x0c, 0x00, 0x00, 0xa8, 0x0e, 0x00, 0x00, 0xac, 0x0e, 0x00,
    0x00, 0xc4, 0x0e, 0x00, 0x00, 0x07, 0x00, 0x00, 0x00, 0xb0, 0x0e, 0x00,
    0x00, 0xb4, 0x0e, 0x00, 0x00, 0xcc, 0x0e, 0x00, 0x00, 0xd0, 0x0e, 0x00,
    0x00, 0xd4, 0x0e, 0x00, 0x00, 0xd8, 0x0e, 0x00, 0x00, 0xdc, 0x0e, 0x00,
    0x00, 0x00, 0x13, 0x00, 0x00, 0x36, 0x41, 0x00, 0xad, 0x04, 0x4d, 0x05,
    0xb8, 0x22, 0xd0, 0x33, 0x11, 0x52, 0x11, 0x10, 0xe0, 0x84, 0x11, 0x80,
    0x83, 0x20, 0xa0, 0xc8, 0x41, 0x38, 0x32, 0xc2, 0x4b, 0x00, 0x82, 0x4b,
    0x02, 0x3b, 0x9b, 0xa2, 0x4b, 0x01, 0x0c, 0x0c, 0x50, 0x85, 0x20, 0x76,
    0x88, 0x0d, 0xad, 0x0c, 0x8c, 0x14, 0xa2, 0x06, 0x00, 0xa2, 0x49, 0x00,
    0x1b, 0x66, 0x1b, 0x99, 0x81, 0xf0, 0xff, 0xa8, 0x12, 0x88, 0x08, 0x3b,
    0xd5, 0x88, 0x28, 0xd0, 0xd0, 0xf4, 0xcd, 0x03, 0xe0, 0x08, 0x00, 0x2d,
    0x0a, 0xdc, 0x6a, 0xdc, 0x64, 0x3b, 0xc3, 0x50, 0x85, 0x20, 0x76, 0x88,
    0x09, 0x92, 0x0c, 0x00, 0x1b, 0xcc, 0x92, 0x47, 0x00, 0x1b, 0x77, 0x86,
    0x00, 0x00, 0x00, 0x7c, 0xf2, 0x1d, 0xf0, 0x00, 0x00, 0x36, 0x61, 0x00,
    0x7d, 0x02, 0x21, 0xe1, 0xff, 0x49, 0x01, 0x0c, 0x85, 0x30, 0x30, 0x74,
    0x42, 0xa0, 0x00, 0xb8, 0x27, 0x88, 0x02, 0x0c, 0x89, 0x68, 0x37, 0x42,
    0x4b, 0x00, 0x32, 0x4b, 0x01, 0x92, 0x4b, 0x02, 0x42, 0x4b, 0x03, 0x42,
    0x4b, 0x04, 0x88, 0x28, 0xa8, 0x17, 0x0c, 0x5d, 0x60, 0xc6, 0x20, 0xe0,
    0x08, 0x00, 0x0c, 0x5d, 0x56, 0x9a, 0x05, 0xb8, 0x27, 0x88, 0x02, 0x0c,
    0x8a, 0xe2, 0x06, 0x03, 0x98, 0x37, 0x62, 0x06, 0x04, 0x42, 0x4b, 0x00,
    0x32, 0x4b, 0x01, 0xa2, 0x4b, 0x02, 0x42, 0x4b, 0x03, 0x42, 0x4b, 0x04,
    0x88, 0x28, 0xa8, 0x17, 0xcd, 0x09, 0x99, 0x11, 0x80, 0x66, 0x11, 0xe0,
    0x66, 0x20, 0xe0, 0x08, 0x00, 0x98, 0x11, 0x0b, 0x55, 0xec, 0x4a, 0x82,
    0x09, 0x04, 0x92, 0x09, 0x03, 0x80, 0x88, 0x11, 0x90, 0x88, 0x20, 0x87,
    0x96, 0x13, 0x98, 0x01, 0x60, 0x88, 0x74, 0x80, 0x66, 0x11, 0x80, 0x66,
    0x20, 0x62, 0x59, 0x00, 0xc6, 0x01, 0x00, 0x00, 0x00, 0x00, 0x56, 0xd5,
    0xf7, 0x7c, 0xfa, 0x2d, 0x0a, 0x1d, 0xf0, 0x00, 0x00, 0x68, 0x0e, 0x00,
    0x00, 0x70, 0x0e, 0x00, 0x00, 0x78, 0x0e, 0x00, 0x00, 0x80, 0x0e, 0x00,
    0x00, 0x88, 0x0e, 0x00, 0x00, 0x90, 0x0e, 0x00, 0x00, 0x98, 0x0e, 0x00,
    0x00, 0x9c, 0x0e, 0x00, 0x00, 0xe8, 0x12, 0x00, 0x00, 0xe0, 0x0e, 0x00,
    0x00, 0xe4, 0x10, 0x00, 0x00, 0x00, 0x2d, 0x31, 0x01, 0x36, 0x61, 0x00,
    0x0c, 0x0a, 0x0c, 0x18, 0x9d, 0x0a, 0x30, 0x98, 0x83, 0x40, 0xa8, 0x83,
    0x49, 0x11, 0xa0, 0x99, 0x20, 0x58, 0x92, 0x56, 0xc9, 0x2a, 0x50, 0x89,
    0x93, 0x56, 0x68, 0x2a, 0x81, 0xa8, 0xff, 0x48, 0x08, 0x88, 0x14, 0x16,
    0xc8, 0x29, 0x88, 0x24, 0x16, 0x78, 0x29, 0x82, 0x24, 0x17, 0x16, 0x18,
    0x29, 0x82, 0x24, 0x18, 0x16, 0xb8, 0x28, 0x88, 0xd4, 0x16, 0x68, 0x28,
    0x88, 0xc4, 0x16, 0x18, 0x28, 0x61, 0xeb, 0xff, 0x28, 0x06, 0x56, 0x92,
    0x27, 0xd2, 0x05, 0x00, 0x16, 0x3d, 0x27, 0x4b, 0x75, 0xed, 0x07, 0xcd,
    0x02, 0x82, 0x0e, 0x00, 0x91, 0xdd, 0xff, 0xad, 0x0e, 0xcc, 0x78, 0x86,
    0x08, 0x00, 0x82, 0x0a, 0x00, 0x16, 0x58, 0x31, 0xb2, 0x09, 0x00, 0x1b,
    0xaa, 0x1b, 0x99, 0x87, 0x1b, 0xef, 0xc6, 0x03, 0x00, 0xc0, 0xcc, 0x90,
    0x50, 0x9c, 0xa0, 0x98, 0x39, 0x99, 0x21, 0xd6, 0x49, 0x01, 0x46, 0x8f,
    0x00, 0x1b, 0xcc, 0xcb, 0xee, 0x66, 0xac, 0x02, 0xc6, 0x8c, 0x00, 0xd7,
    0x2c, 0xc2, 0x46, 0x8b, 0x00, 0x00, 0x00, 0x38, 0x73, 0xfd, 0x07, 0x39,
    0x01, 0xed, 0x02, 0x0c, 0x13, 0x92, 0x0f, 0x00, 0xa1, 0xcb, 0xff, 0xbd,
    0x0f, 0xcc, 0x79, 0xc6, 0x07, 0x00, 0x92, 0x0b, 0x00, 0x16, 0x09, 0x2c,
    0xc2, 0x0a, 0x00, 0x1b, 0xbb, 0x1b, 0xaa, 0x97, 0x1c, 0xef, 0x06, 0x03,
    0x00, 0xe0, 0xee, 0x90, 0x50, 0x8e, 0xa0, 0x88, 0x38, 0xdc, 0x98, 0x06,
    0x51, 0x00, 0x1b, 0xee, 0xcb, 0xff, 0xd7, 0x2e, 0x02, 0x86, 0x4e, 0x00,
    0xa2, 0xce, 0xf4, 0x9d, 0x08, 0xa0, 0x93, 0x93, 0x56, 0xd9, 0xfb, 0x06,
    0x4b, 0x00, 0x32, 0x24, 0x19, 0x16, 0x63, 0x1d, 0xfd, 0x07, 0xed, 0x02,
    0x0c, 0x14, 0x82, 0x0f, 0x00, 0xa1, 0xb8, 0xff, 0xbd, 0x0f, 0xcc, 0x98,
    0x86, 0x0a, 0x00, 0x00, 0x00, 0x82, 0x0b, 0x00, 0x16, 0x28, 0x26, 0xc2,
    0x0a, 0x00, 0x1b, 0xbb, 0x1b, 0xaa, 0x87, 0x1c, 0xef, 0x46, 0x05, 0x00,
    0xe0, 0xee, 0x90, 0x50, 0x9e, 0xa0, 0x98, 0x39, 0x99, 0x01, 0x96, 0x19,
    0x1a, 0xed, 0x07, 0xfd, 0x02, 0x0c, 0x14, 0x86, 0x05, 0x00, 0x1b, 0xee,
    0xa2, 0xce, 0xf4, 0x8d, 0x09, 0xa0, 0x84, 0x93, 0xcb, 0xff, 0x16, 0x98,
    0x18, 0xd7, 0x2e, 0xb5, 0xc6, 0x60, 0x00, 0x00, 0x00, 0xa2, 0x0e, 0x00,
    0x91, 0xa5, 0xff, 0xbd, 0x0e, 0xcc, 0x7a, 0x86, 0x07, 0x00, 0xa2, 0x0b,
    0x00, 0x16, 0xca, 0x20, 0xc2, 0x09, 0x00, 0x1b, 0xbb, 0x1b, 0x99, 0xa7,
    0x1c, 0xef, 0xc6, 0x02, 0x00, 0x00, 0xf0, 0xff, 0x90, 0x50, 0x8f, 0xa0,
    0x48, 0x38, 0xc6, 0x04, 0x00, 0x1b, 0xff, 0xcb, 0xee, 0xd7, 0xaf, 0x0a,
    0xa2, 0xcf, 0xf4, 0x9d, 0x08, 0xa0, 0x94, 0x93, 0x56, 0x19, 0xfc, 0x7c,
    0xf4, 0xcd, 0x07, 0xed, 0x02, 0x92, 0x0c, 0x00, 0x81, 0x95, 0xff, 0xad,
    0x0c, 0xcc, 0x79, 0x86, 0x07, 0x00, 0x92, 0x0a, 0x00, 0x16, 0xd9, 0x1b,
    0xb2, 0x08, 0x00, 0x1b, 0xaa, 0x1b, 0x88, 0x97, 0x1b, 0xef, 0xc6, 0x02,
    0x00, 0xe0, 0xee, 0x90, 0x50, 0x8e, 0xa0, 0xc8, 0x38, 0x06, 0x03, 0x00,
    0x00, 0x1b, 0xee, 0xcb, 0xcc, 0xd7, 0xae, 0x02, 0x66, 0xae, 0xc9, 0x7c,
    0xfc, 0xed, 0x07, 0xfd, 0x02, 0x92, 0x0e, 0x00, 0x81, 0x87, 0xff, 0xad,
    0x0e, 0xcc, 0x79, 0x86, 0x07, 0x00, 0x92, 0x0a, 0x00, 0x16, 0x89, 0x17,
    0xb2, 0x08, 0x00, 0x1b, 0xaa, 0x1b, 0x88, 0x97, 0x1b, 0xef, 0xc6, 0x02,
    0x00, 0x00, 0xf0, 0xff, 0x90, 0x50, 0x8f, 0xa0, 0xd8, 0x38, 0xc6, 0x02,
    0x00, 0x1b, 0xff, 0xcb, 0xee, 0x26, 0xaf, 0x02, 0xd7, 0x2f, 0xc9, 0x7c,
    0xfd, 0xa2, 0x21, 0x00, 0xe2, 0xa2, 0x03, 0x40, 0xb4, 0x20, 0xe0, 0x03,
    0x00, 0x56, 0xaa, 0x0b, 0x91, 0x2d, 0xff, 0xd2, 0x05, 0x00, 0x48, 0x09,
    0x16, 0x9d, 0x05, 0xed, 0x07, 0xcd, 0x02, 0x92, 0x0e, 0x00, 0x81, 0x72,
    0xff, 0xad, 0x0e, 0xcc, 0x89, 0x06, 0x09, 0x00, 0x00, 0x92, 0x0a, 0x00,
    0x16, 0x69, 0x11, 0xb2, 0x08, 0x00, 0x1b, 0xaa, 0x1b, 0x88, 0x97, 0x1b,
    0xef, 0x06, 0x04, 0x00, 0x00, 0xc0, 0xcc, 0x90, 0x50, 0x8c, 0xa0, 0xa8,
    0x38, 0xa9, 0x56, 0xd6, 0xfa, 0x00, 0xc6, 0x08, 0x00, 0x1b, 0xcc, 0xcb,
    0xee, 0x26, 0xac, 0x1c, 0xd7, 0x2c, 0xc3, 0x86, 0x05, 0x00, 0x88, 0x84,
    0x9c, 0x18, 0x98, 0xb4, 0x16, 0xd9, 0x00, 0xb2, 0xa0, 0x01, 0xe0, 0x08,
    0x00, 0xb1, 0x16, 0xff, 0x48, 0x0b, 0xc6, 0x00, 0x00, 0x7c, 0xf8, 0x89,
    0x56, 0x88, 0x26, 0x8c, 0x38, 0x88, 0x36, 0x56, 0xe8, 0x04, 0x88, 0xe4,
    0x16, 0xa8, 0x0a, 0xa2, 0xa2, 0x03, 0xe0, 0x08, 0x00, 0x81, 0x0e, 0xff,
    0xa9, 0x26, 0x48, 0x08, 0x88, 0xe4, 0xcc, 0x88, 0x81, 0x58, 0xff, 0x89,
    0x36, 0xfc, 0x0a, 0x86, 0x08, 0x00, 0xa2, 0xa2, 0x03, 0xe0, 0x08, 0x00,
    0xb8, 0x26, 0x0c, 0x18, 0x0c, 0x09, 0xb0, 0x98, 0x83, 0xa9, 0x36, 0x90,
    0xb0, 0x74, 0xcc, 0xb9, 0xa0, 0x8b, 0x93, 0xcc, 0x68, 0x91, 0x02, 0xff,
    0x48, 0x09, 0xc6, 0x02, 0x00, 0x0c, 0x08, 0x89, 0x36, 0x89, 0x26, 0x7c,
    0xf2, 0x86, 0x2f, 0x00, 0x00, 0xc2, 0x05, 0x00, 0xe8, 0x14, 0xbc, 0x7c,
    0xdd, 0x02, 0x92, 0x07, 0x00, 0x81, 0x45, 0xff, 0xad, 0x07, 0xcc, 0x99,
    0xc6, 0x07, 0x00, 0x00, 0x00, 0x92, 0x0a, 0x00, 0x16, 0x19, 0x05, 0xb2,
    0x08, 0x00, 0x1b, 0xaa, 0x1b, 0x88, 0x97, 0x1b, 0xef, 0x86, 0x02, 0x00,
    0xd0, 0xdd, 0x90, 0x50, 0x8d, 0xa0, 0xd8, 0x38, 0x06, 0x03, 0x00, 0x1b,
    0xdd, 0xcb, 0x77, 0x26, 0xad, 0x02, 0xc7, 0x2d, 0xc8, 0xd1, 0x3c, 0xff,
    0xb8, 0x21, 0xa8, 0x01, 0x0c, 0x0c, 0xe0, 0x0e, 0x00, 0xa9, 0x16, 0x16,
    0x8a, 0xfa, 0x0c, 0x08, 0x82, 0x46, 0x10, 0x0c, 0x18, 0x89, 0x06, 0x88,
    0x11, 0x69, 0x08, 0x06, 0x17, 0x00, 0x81, 0x32, 0xff, 0x89, 0x26, 0x81,
    0x30, 0xff, 0x89, 0x36, 0x46, 0xe4, 0xff, 0x00, 0x00, 0x82, 0x08, 0x00,
    0x56, 0xf8, 0xfb, 0x46, 0xec, 0xff, 0x82, 0x08, 0x00, 0x56, 0x08, 0xf0,
    0x46, 0xbb, 0xff, 0x00, 0x00, 0x82, 0x08, 0x00, 0x56, 0x98, 0xe9, 0xc6,
    0xa2, 0xff, 0x82, 0x08, 0x00, 0x56, 0x48, 0xe5, 0x46, 0x91, 0xff, 0x00,
    0x00, 0x92, 0x09, 0x00, 0x56, 0x59, 0xe0, 0xc6, 0x7d, 0xff, 0xa2, 0x0a,
    0x00, 0x56, 0x9a, 0xdb, 0x06, 0x68, 0xff, 0x00, 0x00, 0xa2, 0x0a, 0x00,
    0x56, 0x2a, 0xd5, 0x86, 0x50, 0xff, 0x92, 0x09, 0x00, 0x56, 0x09, 0xd0,
    0x46, 0x3b, 0xff, 0x1d, 0xf0, 0x36, 0x41, 0x00, 0xbc, 0x92, 0x88, 0x02,
    0xbc, 0x58, 0x71, 0xca, 0xfe, 0x88, 0x07, 0x82, 0x28, 0x17, 0xe0, 0x08,
    0x00, 0xb8, 0x22, 0x0c, 0x08, 0x98, 0x07, 0x2c, 0xea, 0x68, 0x32, 0x82,
    0x4b, 0x00, 0xa2, 0x4b, 0x01, 0x82, 0x4b, 0x02, 0x82, 0x4b, 0x03, 0x88,
    0x29, 0xa8, 0x12, 0x0c, 0x4d, 0x60, 0xc6, 0x20, 0xe0, 0x08, 0x00, 0x88,
    0x07, 0x8c, 0x9a, 0x82, 0x28, 0x18, 0xe0, 0x08, 0x00, 0x7c, 0xf2, 0x46,
    0x04, 0x00, 0x82, 0x28, 0x18, 0x22, 0x06, 0x03, 0xe0, 0x08, 0x00, 0x82,
    0xa0, 0xff, 0x87, 0x12, 0xeb, 0x20, 0x20, 0x24, 0x1d, 0xf0, 0x00, 0x00,
    0x00, 0x9f, 0x86, 0x01, 0x00, 0x36, 0x61, 0x00, 0xb8, 0x22, 0x61, 0xb3,
    0xfe, 0x0c, 0x0a, 0xc8, 0x32, 0xa2, 0x4b, 0x00, 0x0c, 0x1a, 0xa2, 0x4b,
    0x01, 0x88, 0x06, 0x0c, 0xca, 0xa2, 0x4b, 0x02, 0x32, 0x4b, 0x03, 0x88,
    0x28, 0xa8, 0x12, 0xd2, 0xa0, 0x04, 0xe0, 0x08, 0x00, 0x7d, 0x02, 0x5d,
    0x0a, 0x56, 0x8a, 0x06, 0x88, 0x06, 0x0c, 0x14, 0xa8, 0xd8, 0xe0, 0x0a,
    0x00, 0xa9, 0x01, 0xb9, 0x11, 0xb8, 0x27, 0x98, 0x06, 0x0c, 0x18, 0x0c,
    0x8a, 0x38, 0x37, 0x52, 0x4b, 0x00, 0x82, 0x4b, 0x01, 0xa2, 0x4b, 0x02,
    0x52, 0x4b, 0x03, 0x98, 0x29, 0xa8, 0x17, 0x0c, 0x4d, 0xcd, 0x03, 0xe0,
    0x09, 0x00, 0x2d, 0x0a, 0xfc, 0x5a, 0x82, 0x03, 0x03, 0xbc, 0x28, 0x88,
    0x06, 0xa8, 0xd8, 0xe0, 0x0a, 0x00, 0x98, 0x01, 0x8d, 0x0a, 0x90, 0xda,
    0xc0, 0x98, 0x11, 0xad, 0x04, 0x40, 0xc4, 0x20, 0x90, 0xbb, 0xc0, 0xd7,
    0x38, 0x02, 0x20, 0xc2, 0x20, 0xc7, 0x9b, 0x10, 0x81, 0xdd, 0xff, 0xd7,
    0x38, 0x0a, 0x88, 0x06, 0x88, 0xc8, 0xe0, 0x08, 0x00, 0x06, 0xe9, 0xff,
    0x00, 0x7c, 0xf2, 0x1d, 0xf0, 0x36, 0x41, 0x00, 0xac, 0xd2, 0x88, 0x02,
    0xac, 0x98, 0x82, 0x02, 0x10, 0xac, 0x48, 0x71, 0x8a, 0xfe, 0x88, 0x07,
    0x82, 0x28, 0x17, 0xe0, 0x08, 0x00, 0x0c, 0x08, 0x82, 0x42, 0x10, 0x1c,
    0x0b, 0x20, 0xa2, 0x20, 0x25, 0xf4, 0xff, 0x88, 0x07, 0x2d, 0x0a, 0x82,
    0x28, 0x18, 0xe0, 0x08, 0x00, 0x86, 0x00, 0x00, 0x00, 0x7c, 0xf2, 0x1d,
    0xf0, 0x36, 0xc1, 0x00, 0x39, 0xb1, 0x59, 0xc1, 0x16, 0xd2, 0x18, 0x88,
    0x02, 0x16, 0x88, 0x18, 0x82, 0x02, 0x10, 0x16, 0x28, 0x18, 0x0c, 0x18,
    0x0c, 0x09, 0x30, 0x98, 0x83, 0x90, 0xa0, 0x74, 0x56, 0x59, 0x17, 0x40,
    0x8a, 0x93, 0x56, 0xf8, 0x16, 0x51, 0x76, 0xfe, 0x82, 0x25, 0x00, 0xa2,
    0x28, 0x0d, 0xe0, 0x0a, 0x00, 0xa9, 0x91, 0xb9, 0xa1, 0x88, 0x05, 0x82,
    0x28, 0x17, 0xe0, 0x08, 0x00, 0xc2, 0xc1, 0x12, 0x2c, 0x6b, 0xad, 0x02,
    0xe5, 0xa2, 0xff, 0x3d, 0x0a, 0x8c, 0x1a, 0x86, 0x4f, 0x00, 0x72, 0x11,
    0x09, 0x88, 0x05, 0x16, 0x37, 0x14, 0xb8, 0x22, 0x68, 0x32, 0x2c, 0x89,
    0xa2, 0x4b, 0x00, 0x0c, 0x8a, 0x92, 0x4b, 0x01, 0xa2, 0x4b, 0x02, 0x32,
    0x4b, 0x03, 0x32, 0x4b, 0x04, 0x88, 0x28, 0xa8, 0x12, 0x0c, 0x5d, 0x60,
    0xc6, 0x20, 0xe0, 0x08, 0x00, 0x8c, 0x1a, 0x86, 0x43, 0x00, 0x82, 0x06,
    0x04, 0xa2, 0x06, 0x03, 0x80, 0x88, 0x11, 0xa0, 0x88, 0x20, 0x80, 0xd8,
    0x74, 0x80, 0x88, 0x11, 0xd0, 0x88, 0x20, 0x80, 0x80, 0xf4, 0x89, 0x81,
    0xc8, 0x81, 0x0c, 0x28, 0x89, 0x01, 0xf2, 0xc1, 0x10, 0xed, 0x03, 0xdd,
    0x03, 0x0c, 0x3b, 0x20, 0xa2, 0x20, 0x65, 0x95, 0xff, 0x56, 0xca, 0x0d,
    0x82, 0x11, 0x08, 0xb2, 0xa5, 0xe0, 0x80, 0x98, 0x74, 0x80, 0x88, 0x11,
    0x90, 0x88, 0x20, 0x80, 0x80, 0xf4, 0xa2, 0xc8, 0xf0, 0xa0, 0xa0, 0xf4,
    0xa7, 0x3b, 0x12, 0x87, 0x37, 0x0f, 0x62, 0xc8, 0xfe, 0x60, 0x60, 0xf4,
    0x7d, 0x08, 0x67, 0x34, 0x58, 0x46, 0x12, 0x00, 0x00, 0x00, 0xb2, 0x22,
    0x02, 0x82, 0x21, 0x08, 0xd2, 0xa0, 0x00, 0xc8, 0x32, 0x8a, 0x97, 0xd2,
    0x4b, 0x00, 0x2c, 0x8d, 0xd2, 0x4b, 0x01, 0x90, 0xa8, 0x74, 0x0c, 0xcd,
    0x88, 0x05, 0xd2, 0x4b, 0x02, 0xa2, 0x4b, 0x03, 0x92, 0x4b, 0x04, 0x88,
    0x28, 0xa8, 0x12, 0x0c, 0x5d, 0xe0, 0x08, 0x00, 0x56, 0xda, 0x07, 0x4c,
    0x0b, 0xad, 0x02, 0x65, 0xe1, 0xff, 0x8c, 0x1a, 0x46, 0x1c, 0x00, 0x88,
    0x05, 0x82, 0x28, 0x18, 0xe0, 0x08, 0x00, 0x46, 0x1e, 0x00, 0x98, 0x81,
    0x3d, 0x06, 0x2b, 0x89, 0x80, 0x80, 0xf4, 0xc6, 0x02, 0x00, 0x98, 0x81,
    0x40, 0x60, 0xf4, 0x2b, 0x89, 0x80, 0x80, 0xf4, 0x3d, 0x04, 0x39, 0xa1,
    0x38, 0xb1, 0x79, 0x91, 0x7d, 0x08, 0xa2, 0xa2, 0x00, 0xa0, 0x46, 0x63,
    0x0c, 0x0e, 0x49, 0x01, 0xfd, 0x03, 0xdd, 0x0e, 0xcd, 0x07, 0x0c, 0x3b,
    0xad, 0x02, 0x65, 0x8a, 0xff, 0x40, 0x66, 0xc0, 0x4a, 0x87, 0x60, 0x60,
    0xf4, 0xec, 0x4a, 0x80, 0x70, 0xf4, 0x4a, 0x33, 0x56, 0x66, 0xfd, 0x46,
    0x1a, 0x00, 0x00, 0xb2, 0xa0, 0x40, 0x20, 0xa2, 0x20, 0xe5, 0xda, 0xff,
    0x16, 0x2a, 0x00, 0x86, 0x02, 0x00, 0x88, 0x05, 0x82, 0x28, 0x18, 0xe0,
    0x08, 0x00, 0x46, 0x20, 0x00, 0x88, 0x05, 0x82, 0x28, 0x18, 0xe0, 0x08,
    0x00, 0x7c, 0xf3, 0x06, 0x1d, 0x00, 0x82, 0x28, 0x18, 0xe0, 0x08, 0x00,
    0x88, 0x05, 0x0c, 0x07, 0xa8, 0xd8, 0xe0, 0x0a, 0x00, 0x88, 0x91, 0xcd,
    0x0a, 0x80, 0xaa, 0xc0, 0x0c, 0x19, 0xa7, 0x3c, 0x01, 0x9d, 0x07, 0x88,
    0xa1, 0xc2, 0xa3, 0xe8, 0x80, 0xbb, 0xc0, 0x0c, 0x0d, 0x90, 0xbb, 0xc0,
    0x65, 0x49, 0x00, 0xb7, 0x97, 0x44, 0x98, 0xc1, 0x97, 0xba, 0x3f, 0x88,
    0x05, 0x0c, 0x1a, 0x82, 0x28, 0x0c, 0xe0, 0x08, 0x00, 0x06, 0x96, 0xff,
    0x98, 0x81, 0x78, 0x91, 0xb8, 0x22, 0x7a, 0x89, 0x2c, 0x8d, 0xc8, 0x32,
    0x80, 0xa8, 0x74, 0xd2, 0x4b, 0x01, 0x98, 0x05, 0x0c, 0xcd, 0xd2, 0x4b,
    0x02, 0x62, 0x4b, 0x00, 0xa2, 0x4b, 0x03, 0x82, 0x4b, 0x04, 0x88, 0x29,
    0xa8, 0x12, 0x0c, 0x5d, 0x38, 0xa1, 0xe0, 0x08, 0x00, 0x16, 0x6a, 0xf6,
    0x46, 0xdf, 0xff, 0x2d, 0x03, 0x1d, 0xf0, 0x00, 0x00, 0x1f, 0x4e, 0x00,
    0x00, 0x36, 0x81, 0x00, 0x16, 0x52, 0x18, 0x88, 0x02, 0x16, 0x08, 0x18,
    0x82, 0x02, 0x10, 0x16, 0xa8, 0x17, 0x82, 0xc4, 0xf2, 0x92, 0xa5, 0xdc,
    0x87, 0xb9, 0x02, 0x86, 0x5b, 0x00, 0x16, 0xb3, 0x16, 0x61, 0xf1, 0xfd,
    0x88, 0x06, 0x82, 0x28, 0x17, 0xe0, 0x08, 0x00, 0xcd, 0x01, 0x2c, 0x0b,
    0xad, 0x02, 0x65, 0x82, 0xff, 0xec, 0xaa, 0x82, 0x11, 0x00, 0xc8, 0x06,
    0x47, 0x38, 0x23, 0xb8, 0x22, 0x2c, 0x48, 0x78, 0x32, 0x82, 0x4b, 0x01,
    0x0c, 0x88, 0xa2, 0x4b, 0x00, 0x82, 0x4b, 0x02, 0xa2, 0x4b, 0x03, 0xa2,
    0x4b, 0x04, 0x88, 0x2c, 0xa8, 0x12, 0x0c, 0x5d, 0xcd, 0x07, 0xe0, 0x08,
    0x00, 0x8c, 0x5a, 0x7c, 0xf2, 0x06, 0x46, 0x00, 0x00, 0x00, 0x82, 0x07,
    0x04, 0xa2, 0x07, 0x03, 0x80, 0x88, 0x11, 0xa0, 0x88, 0x20, 0x80, 0x98,
    0x74, 0x80, 0x88, 0x11, 0x90, 0x88, 0x20, 0x80, 0x80, 0xf4, 0x40, 0x40,
    0xf4, 0x89, 0x51, 0x5d, 0x08, 0x42, 0x61, 0x04, 0x8d, 0x03, 0xb8, 0x22,
    0xa2, 0xa2, 0x00, 0x50, 0x98, 0x41, 0xc8, 0x32, 0xa0, 0x74, 0x63, 0x92,
    0x4b, 0x00, 0x1c, 0x49, 0x92, 0x4b, 0x02, 0x3b, 0xab, 0x52, 0x4b, 0x01,
    0x70, 0x38, 0x80, 0x70, 0x97, 0x20, 0x76, 0x89, 0x09, 0xd2, 0x08, 0x00,
    0x1b, 0x88, 0xd2, 0x4a, 0x00, 0x1b, 0xaa, 0x88, 0x06, 0x3b, 0xd7, 0x88,
    0x28, 0xa8, 0x12, 0xd0, 0xd0, 0xf4, 0xe0, 0x08, 0x00, 0x56, 0x6a, 0xf9,
    0x70, 0x44, 0xc0, 0x40, 0x40, 0xf4, 0x5a, 0x77, 0x70, 0x50, 0xf4, 0x8d,
    0x03, 0x56, 0x14, 0xfb, 0x86, 0x2c, 0x00, 0x2c, 0x0b, 0xad, 0x02, 0xe5,
    0xc2, 0xff, 0x56, 0x9a, 0xf7, 0x88, 0x06, 0x7d, 0x04, 0xa8, 0xd8, 0x0c,
    0x23, 0xe0, 0x0a, 0x00, 0xa9, 0x41, 0xb9, 0x51, 0x1c, 0x05, 0xb8, 0x22,
    0x0c, 0x8a, 0x98, 0x06, 0x48, 0x32, 0x72, 0x4b, 0x00, 0x32, 0x4b, 0x01,
    0xa2, 0x4b, 0x02, 0x72, 0x4b, 0x03, 0x98, 0x29, 0xa8, 0x12, 0x0c, 0x4d,
    0xcd, 0x04, 0xe0, 0x09, 0x00, 0x56, 0x6a, 0xf4, 0x82, 0x04, 0x03, 0xa8,
    0x06, 0x50, 0x48, 0x10, 0x57, 0x08, 0x21, 0xb8, 0x22, 0x0c, 0xc8, 0xc8,
    0x32, 0x72, 0x4b, 0x00, 0x32, 0x4b, 0x01, 0x82, 0x4b, 0x02, 0x52, 0x4b,
    0x03, 0x88, 0x2a, 0xa8, 0x12, 0x0c, 0x4d, 0xe0, 0x08, 0x00, 0x2d, 0x0a,
    0xbc, 0x9a, 0x46, 0xc6, 0xff, 0xa8, 0xda, 0xe0, 0x0a, 0x00, 0x88, 0x41,
    0x98, 0x51, 0x80, 0xea, 0xc0, 0xcd, 0x0a, 0x0c, 0x1a, 0xa0, 0xda, 0x20,
    0x90, 0x8b, 0xc0, 0xe7, 0x3c, 0x02, 0x40, 0xd4, 0x20, 0xd7, 0x18, 0x02,
    0xc6, 0xbd, 0xff, 0x81, 0xa4, 0xff, 0xe7, 0xb8, 0x02, 0x86, 0xbb, 0xff,
    0x82, 0x26, 0x00, 0x82, 0x28, 0x0c, 0xe0, 0x08, 0x00, 0x46, 0xde, 0xff,
    0x00, 0x88, 0x06, 0x82, 0x28, 0x18, 0xe0, 0x08, 0x00, 0x86, 0x0d, 0x00,
    0x00, 0x7c, 0xf2, 0x06, 0x0c, 0x00, 0xa8, 0x51, 0x98, 0x41, 0xb8, 0x22,
    0xaa, 0x89, 0x2c, 0x4e, 0xc8, 0x32, 0x80, 0xd8, 0x74, 0xe2, 0x4b, 0x01,
    0xa8, 0x06, 0x0c, 0xce, 0xd2, 0x4b, 0x03, 0x42, 0x4b, 0x00, 0xe2, 0x4b,
    0x02, 0x82, 0x4b, 0x04, 0x88, 0x2a, 0xa8, 0x12, 0x0c, 0x5d, 0xe0, 0x08,
    0x00, 0x16, 0xea, 0xf1, 0xc6, 0xa7, 0xff, 0x1d, 0xf0, 0x1f, 0xa1, 0x07,
    0x00, 0x36, 0x81, 0x00, 0x39, 0x61, 0x7d, 0x02, 0x16, 0x12, 0x24, 0x88,
    0x02, 0x16, 0xc8, 0x23, 0x31, 0x83, 0xfd, 0x88, 0x03, 0x82, 0x28, 0x17,
    0xe0, 0x08, 0x00, 0xa8, 0x52, 0x96, 0x6a, 0x02, 0x88, 0x03, 0x0c, 0x0b,
    0x82, 0x28, 0x0b, 0xe0, 0x08, 0x00, 0x88, 0x03, 0x0c, 0x2a, 0x88, 0xc8,
    0xe0, 0x08, 0x00, 0x88, 0x03, 0xa8, 0x52, 0x88, 0xb8, 0x0c, 0x1b, 0xe0,
    0x08, 0x00, 0x88, 0x03, 0x0c, 0xaa, 0x88, 0xc8, 0xe0, 0x08, 0x00, 0xb8,
    0x27, 0x0c, 0x08, 0xc8, 0x37, 0x82, 0x4b, 0x00, 0x82, 0x4b, 0x01, 0x0c,
    0x48, 0x82, 0x4b, 0x02, 0xa8, 0x03, 0x82, 0xaf, 0x80, 0x82, 0x4b, 0x03,
    0x88, 0x2a, 0xa8, 0x17, 0x0c, 0x4d, 0xe0, 0x08, 0x00, 0xa9, 0x51, 0x8c,
    0x3a, 0x7c, 0xf2, 0x86, 0x73, 0x00, 0x88, 0x03, 0x0c, 0x12, 0xa8, 0xd8,
    0xe0, 0x0a, 0x00, 0x68, 0x51, 0xa9, 0x41, 0x4d, 0x0b, 0xb8, 0x27, 0x98,
    0x03, 0x58, 0x37, 0x62, 0x4b, 0x00, 0x62, 0x4b, 0x01, 0x62, 0x4b, 0x02,
    0x62, 0x4b, 0x03, 0x98, 0x29, 0xa8, 0x17, 0x0c, 0x4d, 0xcd, 0x05, 0xe0,
    0x09, 0x00, 0x56, 0xba, 0xfc, 0x98, 0x03, 0x82, 0x05, 0x03, 0x98, 0xd9,
    0x77, 0x68, 0x28, 0xe0, 0x09, 0x00, 0x98, 0x41, 0x8d, 0x0a, 0x90, 0xca,
    0xc0, 0x40, 0xbb, 0xc0, 0x0c, 0xaa, 0x9d, 0x02, 0xc7, 0x38, 0x01, 0x98,
    0x51, 0x97, 0x9b, 0xa8, 0x81, 0xce, 0xff, 0xc7, 0x38, 0xa2, 0x88, 0x03,
    0x88, 0xc8, 0xe0, 0x08, 0x00, 0x06, 0xeb, 0xff, 0x4d, 0x0a, 0xe0, 0x09,
    0x00, 0xa9, 0x41, 0x2d, 0x0b, 0x6d, 0x04, 0x3c, 0x95, 0x49, 0x51, 0xb8,
    0x27, 0x98, 0x03, 0x48, 0x37, 0x62, 0x4b, 0x00, 0x52, 0x4b, 0x01, 0x62,
    0x4b, 0x02, 0x62, 0x4b, 0x03, 0x98, 0x29, 0xa8, 0x17, 0xd2, 0xa0, 0x04,
    0x40, 0xc4, 0x20, 0xe0, 0x09, 0x00, 0x56, 0x7a, 0xf6, 0x82, 0x04, 0x03,
    0xa8, 0x03, 0x26, 0x48, 0x34, 0xa2, 0x2a, 0x0d, 0xe0, 0x0a, 0x00, 0x88,
    0x41, 0x9d, 0x0a, 0x80, 0xda, 0xc0, 0x0c, 0x1c, 0x0c, 0xaa, 0x20, 0x8b,
    0xc0, 0xd7, 0x39, 0x01, 0xc8, 0x51, 0xc7, 0x18, 0x02, 0x06, 0xd0, 0xff,
    0x81, 0xb4, 0xff, 0xd7, 0xb8, 0x02, 0xc6, 0xcd, 0xff, 0x88, 0x03, 0x82,
    0x28, 0x0c, 0xe0, 0x08, 0x00, 0x86, 0xe8, 0xff, 0x00, 0x00, 0xb8, 0x27,
    0x1c, 0xed, 0x0c, 0xc5, 0x1c, 0x04, 0xc8, 0x37, 0xd2, 0x4b, 0x01, 0x62,
    0x4b, 0x00, 0x52, 0x4b, 0x02, 0x42, 0x4b, 0x03, 0xe8, 0x2a, 0xa8, 0x17,
    0xdd, 0x08, 0x89, 0x71, 0xe0, 0x0e, 0x00, 0x88, 0x71, 0x56, 0x4a, 0xf0,
    0xb8, 0x27, 0xa8, 0x03, 0x1c, 0xfd, 0xc8, 0x37, 0xd2, 0x4b, 0x01, 0x62,
    0x4b, 0x00, 0x52, 0x4b, 0x02, 0x42, 0x4b, 0x03, 0xe8, 0x2a, 0xa8, 0x17,
    0xdd, 0x08, 0x89, 0x71, 0xe0, 0x0e, 0x00, 0x88, 0x71, 0x56, 0x0a, 0xee,
    0xb8, 0x27, 0xa8, 0x03, 0xc8, 0x37, 0x82, 0x4b, 0x02, 0x62, 0x4b, 0x00,
    0x62, 0x4b, 0x01, 0x42, 0x4b, 0x03, 0xe8, 0x2a, 0xa8, 0x17, 0xdd, 0x08,
    0x89, 0x71, 0xe0, 0x0e, 0x00, 0x88, 0x71, 0x56, 0xea, 0xeb, 0xb8, 0x27,
    0xa8, 0x03, 0x1c, 0x8d, 0xc8, 0x37, 0xd2, 0x4b, 0x01, 0x82, 0x4b, 0x02,
    0x62, 0x4b, 0x00, 0x62, 0x4b, 0x03, 0xe8, 0x2a, 0xa8, 0x17, 0xdd, 0x08,
    0x89, 0x71, 0xe0, 0x0e, 0x00, 0x88, 0x71, 0x56, 0xaa, 0xe9, 0xb8, 0x27,
    0xa8, 0x03, 0xd2, 0xaf, 0x84, 0xc8, 0x37, 0xd2, 0x4b, 0x03, 0x62, 0x4b,
    0x00, 0x62, 0x4b, 0x01, 0x52, 0x4b, 0x02, 0xe8, 0x2a, 0xa8, 0x17, 0xdd,
    0x08, 0x89, 0x71, 0xe0, 0x0e, 0x00, 0x88, 0x71, 0x56, 0x5a, 0xe7, 0xb8,
    0x27, 0xa8, 0x03, 0x2c, 0xcd, 0xc8, 0x37, 0xd2, 0x4b, 0x01, 0x62, 0x4b,
    0x00, 0x52, 0x4b, 0x02, 0x82, 0x4b, 0x03, 0xe8, 0x2a, 0xa8, 0x17, 0x80,
    0xd8, 0x20, 0xe0, 0x0e, 0x00, 0xbd, 0x0a, 0x56, 0x2a, 0xe5, 0x0c, 0x68,
    0xe8, 0x61, 0xfd, 0x0a, 0x89, 0x01, 0x0c, 0x1d, 0xc2, 0xa0, 0x09, 0x70,
    0xa7, 0x20, 0x65, 0x3f, 0xff, 0x56, 0xca, 0xe3, 0x0c, 0x1b, 0xad, 0x07,
    0x65, 0x91, 0xff, 0x2d, 0x0a, 0x56, 0x0a, 0xe3, 0x0c, 0x18, 0x82, 0x47,
    0x10, 0x88, 0x03, 0x82, 0x28, 0x18, 0xe0, 0x08, 0x00, 0x86, 0x00, 0x00,
    0x00, 0x7c, 0xf2, 0x1d, 0xf0, 0xa8, 0x0e, 0x00, 0x00, 0x36, 0x41, 0x00,
    0x81, 0xf1, 0xfc, 0x29, 0x08, 0x21, 0xfd, 0xff, 0x1d, 0xf0, 0x00, 0x00,
    0x00, 0x36, 0x41, 0x00, 0x8c, 0x92, 0x88, 0x02, 0x8c, 0x58, 0x0c, 0x08,
    0x89, 0x02, 0x82, 0x42, 0x10, 0x1d, 0xf0, 0x00, 0x00, 0x36, 0x41, 0x00,
    0xbd, 0x03, 0x9d, 0x02, 0xad, 0x02, 0x8d, 0x04, 0x3d, 0x05, 0x2d, 0x0b,
    0x56, 0x75, 0x12, 0x47, 0xbb, 0x27, 0x90, 0xf4, 0x40, 0x16, 0xd9, 0x0b,
    0x00, 0x19, 0x40, 0x00, 0x2b, 0xa1, 0x90, 0xb0, 0x60, 0x00, 0x0b, 0x40,
    0xa0, 0xb0, 0x91, 0x00, 0x19, 0x40, 0x00, 0x84, 0xa1, 0x20, 0x2b, 0x20,
    0x00, 0x19, 0x40, 0x00, 0xaa, 0xa1, 0x06, 0x27, 0x00, 0x00, 0xcc, 0x34,
    0x0c, 0x1c, 0x40, 0x8c, 0xc2, 0xc0, 0xf8, 0x40, 0x80, 0x2b, 0xc0, 0x0c,
    0x13, 0x16, 0x9c, 0x08, 0x2c, 0x0a, 0xc0, 0xaa, 0xc0, 0x00, 0x1c, 0x40,
    0x00, 0x88, 0xa1, 0x00, 0x0a, 0x40, 0xb0, 0x30, 0x91, 0x80, 0xd0, 0xf5,
    0x00, 0x0a, 0x40, 0x90, 0xa0, 0x91, 0x00, 0x1c, 0x40, 0x00, 0xbb, 0xa1,
    0xb0, 0xba, 0x20, 0x00, 0x1c, 0x40, 0x00, 0xa9, 0xa1, 0xd0, 0x93, 0xe2,
    0x80, 0xc0, 0xf4, 0xd0, 0x33, 0xc2, 0x30, 0xec, 0x82, 0x10, 0x40, 0x40,
    0xb0, 0x99, 0x81, 0xe7, 0xb9, 0x16, 0x8a, 0x99, 0x0b, 0xf3, 0xe7, 0xb9,
    0x0d, 0x87, 0x39, 0x0a, 0x32, 0xc3, 0xfe, 0x8a, 0x99, 0x06, 0x01, 0x00,
    0x00, 0x00, 0x00, 0x3d, 0x0f, 0xe0, 0x99, 0xc0, 0xd0, 0x29, 0xe2, 0xd0,
    0x99, 0xc2, 0x00, 0x22, 0x11, 0xb0, 0xb0, 0xf4, 0x90, 0xcc, 0x82, 0xb0,
    0x22, 0x20, 0xc7, 0xb2, 0x13, 0x8a, 0x22, 0x0b, 0xb9, 0xc7, 0xb2, 0x0a,
    0x87, 0x32, 0x07, 0x92, 0xc9, 0xfe, 0x8a, 0x22, 0x46, 0x00, 0x00, 0x9d,
    0x0b, 0x00, 0x33, 0x11, 0xc0, 0x22, 0xc0, 0x90, 0x33, 0x20, 0x80, 0xd0,
    0xf5, 0xd0, 0x92, 0xe2, 0x80, 0xc0, 0xf4, 0xd0, 0x22, 0xc2, 0x20, 0xbc,
    0x82, 0x10, 0x40, 0x40, 0xa0, 0x99, 0x81, 0xb7, 0xb9, 0x16, 0x8a, 0x99,
    0x0b, 0xe2, 0xb7, 0xb9, 0x0d, 0x87, 0x39, 0x0a, 0x22, 0xc2, 0xfe, 0x8a,
    0x99, 0x06, 0x01, 0x00, 0x00, 0x00, 0x00, 0x2d, 0x0e, 0xb0, 0x99, 0xc0,
    0xd0, 0xb9, 0xe2, 0xd0, 0x99, 0xc2, 0x00, 0xbb, 0x11, 0xa0, 0xa0, 0xf4,
    0x90, 0xcc, 0x82, 0xa0, 0xab, 0x20, 0xc7, 0xba, 0x0f, 0xaa, 0xa8, 0xb2,
    0xc9, 0xff, 0xc7, 0xba, 0x05, 0x92, 0xc9, 0xfe, 0x87, 0xba, 0x01, 0x9d,
    0x0b, 0x00, 0x22, 0x11, 0x90, 0x22, 0x20, 0x06, 0x34, 0x00, 0x00, 0x0c,
    0x03, 0x0c, 0x02, 0x57, 0xbb, 0x02, 0x46, 0x31, 0x00, 0xc0, 0xf5, 0x40,
    0xdc, 0x6c, 0x0c, 0x18, 0xb7, 0x35, 0x02, 0x82, 0xa0, 0x00, 0x0c, 0x1a,
    0x47, 0xb9, 0x01, 0x0c, 0x0a, 0xa0, 0x28, 0x20, 0x20, 0x20, 0x74, 0x86,
    0x29, 0x00, 0x2c, 0x0a, 0xc0, 0xaa, 0xc0, 0x00, 0x0a, 0x40, 0x40, 0xd0,
    0x91, 0x00, 0x1c, 0x40, 0x00, 0x55, 0xa1, 0x00, 0x0a, 0x40, 0xb0, 0x80,
    0x91, 0x50, 0xdd, 0x20, 0x00, 0x1c, 0x40, 0x00, 0xbb, 0xa1, 0x00, 0x0a,
    0x40, 0x90, 0xa0, 0x91, 0xb0, 0xea, 0x20, 0xd0, 0xb0, 0xf5, 0xb0, 0xa8,
    0xe2, 0xd0, 0xf0, 0xf4, 0xb0, 0x88, 0xc2, 0x80, 0x5f, 0x82, 0x10, 0x40,
    0x40, 0xe0, 0xaa, 0x81, 0x00, 0x1c, 0x40, 0x00, 0x44, 0xa1, 0x57, 0xba,
    0x13, 0xda, 0xaa, 0x0b, 0x38, 0x57, 0xba, 0x0a, 0xd7, 0x3a, 0x07, 0x82,
    0xc8, 0xfe, 0xda, 0xaa, 0x46, 0x00, 0x00, 0x8d, 0x03, 0x50, 0xaa, 0xc0,
    0xb0, 0x3a, 0xe2, 0xb0, 0xba, 0xc2, 0x00, 0x33, 0x11, 0xe0, 0xa0, 0xf4,
    0xb0, 0xff, 0x82, 0xa0, 0x33, 0x20, 0xf7, 0xb3, 0x13, 0xda, 0x33, 0x0b,
    0xab, 0xf7, 0xb3, 0x0a, 0xd7, 0x33, 0x07, 0xb2, 0xcb, 0xfe, 0xda, 0x33,
    0x46, 0x00, 0x00, 0xbd, 0x0a, 0x00, 0x88, 0x11, 0xb0, 0x28, 0x20, 0x40,
    0x82, 0x82, 0x40, 0x42, 0xa2, 0xf0, 0x33, 0xc0, 0x47, 0x33, 0x0b, 0x00,
    0x1c, 0x40, 0x00, 0x99, 0xa1, 0x87, 0xb9, 0x04, 0x47, 0x93, 0x01, 0x0b,
    0x22, 0x0c, 0x03, 0x1d, 0xf0, 0x63, 0x73, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x6f, 0x77, 0x6e, 0x5f, 0x62, 0x75, 0x73, 0x00, 0x68, 0x6f, 0x73,
    0x74, 0x00, 0x00, 0x00, 0x00, 0x73, 0x63, 0x6c, 0x6b, 0x00, 0x00, 0x00,
    0x00, 0x6d, 0x6f, 0x73, 0x69, 0x00, 0x00, 0x00, 0x00, 0x6d, 0x69, 0x73,
    0x6f, 0x00, 0x00, 0x00, 0x00, 0x72, 0x73, 0x74, 0x00, 0x68, 0x7a, 0x00,
    0x00, 0x77, 0x35, 0x35, 0x30, 0x30, 0x00, 0x00, 0x00, 0xa0, 0x0e, 0x00,
    0x00, 0xa0, 0x0e, 0x00, 0x00, 0x40, 0x01, 0x00, 0x00, 0x48, 0x0c, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0x07, 0x00, 0x00,
    0x00, 0xc8, 0x0e, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0xe4, 0x09, 0x00,
    0x00, 0xc8, 0x05, 0x00, 0x00, 0xcc, 0x04, 0x00, 0x00, 0x1c, 0x08, 0x00,
    0x00, 0x00, 0x06, 0x00, 0x00,
};


/* The only driver still compiled into the kernel is the W5500 (a virtual device: purr_vm_info() decides, and a VM has no other way to the network). Every other driver the
 * firmware provides (the display, the keyboard, the touch panel, the battery gauge, the Playtime gamepad) is a signed module in the `drivers` partition
 * (purr_drvpart_plat.h, Drivers/SPEC.md "The driver partition"), written when the image is made and replaceable without rebuilding the kernel. */
#ifdef PURR_EMBED_PROXIMITY
extern const uint8_t _binary_proximity_cat_start[];
extern const uint8_t _binary_proximity_cat_end[];
#endif
#ifdef PURR_EMBED_LORA_SX126X
extern const uint8_t _binary_lora_sx126x_cat_start[];
extern const uint8_t _binary_lora_sx126x_cat_end[];
#endif
#ifdef PURR_EMBED_MESHTASTIC
extern const uint8_t _binary_meshtastic_cat_start[];
extern const uint8_t _binary_meshtastic_cat_end[];
#endif
#ifdef PURR_EMBED_MESSAGES
extern const uint8_t _binary_messages_cat_start[];
extern const uint8_t _binary_messages_cat_end[];
#endif

static const temp_module_asset_t s_temp_drivers[] = {
    {"w5500.cat", s_w5500_driver_module, sizeof(s_w5500_driver_module)},      /* only in a VM: temp_driver_wanted() */
};

/* The firmware's own drivers go onto every device, except the wired network chip, which only a virtual device has (purr_vm.h), and the gamepad driver, which only Playtime has: on a T-Deck they would be
 * planted for nothing. */
static int temp_driver_wanted(const char *filename)
{
    if (strcmp(filename, "w5500.cat") == 0) {
#if CONFIG_PURR_NET_ETH_W5500
        return 0;       /* the built-in wired backend owns the chip: the module would open the VM's Ethernet bus first and the backend could not start (purr_net_eth.c) */
#else
        {   /* the wired chip is planted by itself, on its own flag: a virtual device with no Wi-Fi radio (the emulator's VM-info block, purr_vm.h). A real board, or a VM that has a radio, never gets it */
            const purr_vm_info_t *vm = purr_vm_info();
            return vm->present && !(vm->flags & PURR_VM_HAS_RADIO);
        }
#endif
    }
    return 1;
}

/* Plants one slot of the drivers partition into /boot/drivers under its own file name (what the image maker or an update put there is what the board needs, so there is
 * no check of the board's name here any more). */
static int fs_file_is(const char *path, const uint8_t *want, uint32_t want_len);

/* The first bytes of a file (at most cap): how many were read, 0 for a missing or empty file. */
typedef struct { uint8_t *buf; uint32_t cap, got; } head_cap_t;
static int head_cb(void *ctx, const void *data, uint32_t len)
{
    head_cap_t *h = ctx;
    uint32_t n = len < h->cap - h->got ? len : h->cap - h->got;
    memcpy(h->buf + h->got, data, n);
    h->got += n;
    return h->got >= h->cap ? 1 : 0;
}

static uint32_t fs_read_head(const char *path, uint8_t *buf, uint32_t cap)
{
    int is_dir = 0;
    uint32_t size = 0;
    if (purr_fs_stat(&s_fs, path, &is_dir, &size) != 0 || is_dir || size == 0) {
        return 0;
    }
    head_cap_t h = {buf, cap, 0};
    purr_fs_read(&s_fs, path, head_cb, &h);
    return h.got;
}

typedef struct {
    purr_cli_t *cli;
    int only_if_missing;
    int rc;
} plant_drv_t;

static int plant_slot_cb(void *vctx, const char *file, const uint8_t *cat, uint32_t len)
{
    plant_drv_t *c = vctx;
    char path[64];
    snprintf(path, sizeof(path), "%s/%s", PURR_DRIVERS_DIR, file);
    if (c->only_if_missing) {
        /* the automatic planting at boot: the pack is the default, a NEWER driver already in /boot/drivers wins (plan1.md D25). The explicit command (only_if_missing 0)
         * always writes the pack's, which is how a device is reset to the pack. */
        uint8_t head[sizeof(purr_image_header_t)];
        uint32_t have_len = fs_read_head(path, head, sizeof(head));
        int why = purr_drvpart_plant_decision(head, have_len, have_len ? fs_file_is(path, cat, len) : 0, 0, cat, len);
        if (why < 0) {
            if (why == PURR_PLANT_KEEP_NEWER) {
                purr_cli_printf(c->cli, "kept %s (newer than the pack's)\n", path);
            }
            return 0;
        }
        if (why == PURR_PLANT_BADPACK) {
            purr_cli_printf(c->cli, "pack driver %s has a bad header, not planted\n", file);
            return 0;
        }
    }
    int e = purr_fs_write(&s_fs, path, cat, len);
    if (e < 0) {
        fail(c->cli, path, e);
        c->rc = 1;
        return 1;
    }
    purr_cli_printf(c->cli, "planted %s (%u bytes)\n", path, (unsigned)len);
    return 0;
}

/* Shared by cmd_plantmodules (manual, explicit, always overwrites) and purr_modules_setup's
 * own automatic call (below, fills in only what's missing -- see that call site's comment
 * on why those are different, not the same unconditional-overwrite behavior this function
 * used to always have). purr_fs_write silently no-ops into a fresh copy each boot when
 * nothing changed, so repeating it isn't free but it's cheap -- the fix for the exact
 * friction every ABI bump hit this session: re-flashing the app image never touches what's
 * already sitting on the root filesystem, so a stale on-disk kernelmod gets rejected as an
 * ABI mismatch, correctly, until a newer copy replaces it (planted_copy_stands() below: a kernel that carries a newer module
 * version replaces the old file at boot). */
/* Whether the file at `path` already holds exactly `want`. */
typedef struct {
    const uint8_t *want;
    uint32_t want_len, pos;
    int same;
} file_cmp_t;

static int file_cmp_cb(void *ctx, const void *data, uint32_t len)
{
    file_cmp_t *c = ctx;
    if (c->pos + len > c->want_len || memcmp(c->want + c->pos, data, len) != 0) {
        c->same = 0;
        return 1;
    }
    c->pos += len;
    return 0;
}

static int fs_file_is(const char *path, const uint8_t *want, uint32_t want_len)
{
    int is_dir = 0;
    uint32_t size = 0;
    if (purr_fs_stat(&s_fs, path, &is_dir, &size) != 0 || is_dir || size != want_len) {
        return 0;
    }
    file_cmp_t c = {want, want_len, 0, 1};
    purr_fs_read(&s_fs, path, file_cmp_cb, &c);
    return c.same && c.pos == want_len;
}


#if defined(PURR_EMBED_MESHTASTIC) || defined(PURR_EMBED_MESSAGES)
/* An app this image carries (optional files under out/link, main/CMakeLists.txt): planted in /apps/<name>/package.cat, the folder the runtime looks in after a user's own. */
static int carried_copy_stands(const char *path, const uint8_t *built_in, uint32_t built_in_len);
static void plant_carried_app(purr_cli_t *cli, const char *name, const uint8_t *data, uint32_t len, int only_if_missing)
{
    char dir[40], path[64];
    snprintf(dir, sizeof(dir), "/apps/%s", name);
    snprintf(path, sizeof(path), "/apps/%s/package.cat", name);
    purr_fs_mkdir(&s_fs, "/apps");
    purr_fs_mkdir(&s_fs, dir);
    if (!(only_if_missing && carried_copy_stands(path, data, len))) {
        if (purr_fs_write(&s_fs, path, data, len) < 0) {
            purr_cli_printf(cli, "could not plant %s\n", path);
        } else {
            purr_cli_printf(cli, "planted %s (%u bytes)\n", path, (unsigned)len);
        }
    }
}
#endif

/* The header of the signed image at `path`; 0 when the file is there and is one. */
typedef struct {
    uint8_t *out;
    uint32_t cap, pos;
} head_read_t;

static int head_read_cb(void *ctx, const void *data, uint32_t len)
{
    head_read_t *h = ctx;
    uint32_t n = len < h->cap - h->pos ? len : h->cap - h->pos;
    memcpy(h->out + h->pos, data, n);
    h->pos += n;
    return h->pos >= h->cap;
}

static int image_head_at(const char *path, purr_image_header_t *out)
{
    head_read_t h = {(uint8_t *)out, sizeof(*out), 0};
    purr_fs_read(&s_fs, path, head_read_cb, &h);
    return h.pos == sizeof(*out) && out->magic == PURR_IMAGE_MAGIC ? 0 : -1;
}

/* Keys 1 and 2 signed the built-in modules of earlier releases and are retired (keys/purr_default_keys.c). */
static int retired_key(uint8_t key_id)
{
    return key_id == 1 || key_id == 2;
}

/* Whether the module already at `path` stays at boot: a whole image, not signed by a retired key, and at least as new as the built-in copy,
 * so what netinstall or the Store gave the device is never stepped back. */
static int planted_copy_stands(const char *path, const uint8_t *built_in, uint32_t built_in_len)
{
    purr_image_header_t have, ours;
    if (built_in_len < sizeof(ours) || image_head_at(path, &have) != 0 || retired_key(have.key_id)) {
        return 0;
    }
    memcpy(&ours, built_in, sizeof(ours));
    char a[PURR_VERSION_LEN + 1] = {0}, b[PURR_VERSION_LEN + 1] = {0};
    memcpy(a, ours.version, PURR_VERSION_LEN);
    memcpy(b, have.version, PURR_VERSION_LEN);
    return purr_repo_version_cmp(a, b) <= 0;
}

#define CARRIED_COPY_MAX (512u * 1024u)

/* Signed by a key this device trusts, as the loader checks it (no developer or repository way in). */
static int signed_by_a_trusted_key(const uint8_t *data, uint32_t len)
{
    purr_cfg_t cfg;
    purr_flash_t fl;
    if (purr_cfgstore_open(&fl) != 0 || purr_cfg_load(&fl, &cfg, NULL) < 0) {
        purr_cfg_defaults(&cfg);
    }
    purr_cfg_t view;
    os_cfg_view(&cfg, &view);
    purr_keybag_t bag;
    purr_keybag_build(&bag, purr_default_keys, purr_default_keys_count, &view);
    purr_verify_env_t env = {.chip_id = NET_INSTALL_CHIP, .bag = &bag, .crypto = &purr_crypto_mbedtls};
    purr_mem_read_ctx_t mrc = {(uint8_t *)data, len};
    purr_image_header_t hdr;
    return purr_image_verify(&env, purr_mem_read, &mrc, len, &hdr) == PURR_V_OK;
}

/* A driver or app this image carries, against the file installed under the same path. The installed one stands when it is the same file, or a newer version of the same
 * package that the loader would take (netinstall, the Store or a paired device brought it). Anything else (none, not newer, damaged, a retired or untrusted key) is
 * replaced by this image's copy, so a fixed driver still arrives with a firmware that carries it. */
static int carried_copy_stands(const char *path, const uint8_t *built_in, uint32_t built_in_len)
{
    if (fs_file_is(path, built_in, built_in_len)) {
        return 1;
    }
#if CONFIG_PURR_NODE_SERVICE_SESSION
    if (purr_node_update_rolled_back()) {
        return 0;               /* a new system did not hold: its newer drivers must not stay with the one from before */
    }
#endif
    purr_image_header_t have;
    int is_dir = 0;
    uint32_t size = 0;
    if (image_head_at(path, &have) != 0 || retired_key(have.key_id) || !purr_carried_is_newer((const uint8_t *)&have, sizeof(have), built_in, built_in_len) ||
        purr_fs_stat(&s_fs, path, &is_dir, &size) != 0 || is_dir || size > CARRIED_COPY_MAX) {
        return 0;
    }
    if (have.image_type == PURR_IMG_MODULE && purr_security_unsigned_apps_allowed()) {
        return 1;                                   /* developer mode: the driver loader takes it as it is */
    }
    uint8_t *buf = malloc(size);
    int ok = buf != NULL && fs_read_head(path, buf, size) == size && signed_by_a_trusted_key(buf, size);
    free(buf);
    return ok;
}

static int plant_temp_modules_ex(purr_cli_t *cli, int only_if_missing)
{
    if (!need_fs(cli)) return 1;
    if (purr_fs_mkdir(&s_fs, PURR_MODULES_DIR) < 0) {
        /* already exists is fine; anything else, the write below will fail too and say why */
    }
    for (size_t i = 0; i < sizeof(s_temp_modules) / sizeof(s_temp_modules[0]); i++) {
        char path[64];
        snprintf(path, sizeof(path), "%s/%s", PURR_MODULES_DIR, s_temp_modules[i].filename);
        if (only_if_missing && planted_copy_stands(path, s_temp_modules[i].data, s_temp_modules[i].len)) {
            continue;
        }
        int e = purr_fs_write(&s_fs, path, s_temp_modules[i].data, s_temp_modules[i].len);
        if (e < 0) {
            fail(cli, path, e);
            return 1;
        }
        purr_cli_printf(cli, "planted %s (%u bytes)\n", path, (unsigned)s_temp_modules[i].len);
    }
    purr_fs_mkdir(&s_fs, PURR_KERNELMODS_DIR);
    for (size_t i = 0; i < sizeof(s_temp_kernelmods) / sizeof(s_temp_kernelmods[0]); i++) {
        char path[64];
        snprintf(path, sizeof(path), "%s/%s", PURR_KERNELMODS_DIR, s_temp_kernelmods[i].filename);
        if (only_if_missing && planted_copy_stands(path, s_temp_kernelmods[i].data, s_temp_kernelmods[i].len)) {
            continue;
        }
        int e = purr_fs_write(&s_fs, path, s_temp_kernelmods[i].data, s_temp_kernelmods[i].len);
        if (e < 0) {
            fail(cli, path, e);
            return 1;
        }
        purr_cli_printf(cli, "planted %s (%u bytes)\n", path, (unsigned)s_temp_kernelmods[i].len);
    }
    /* the serial debug console earlier releases planted is not carried any more: the copy they left (retired key) is removed, one installed since stays */
    purr_image_header_t dbg;
    if (image_head_at(PURR_KERNELMODS_DIR "/debug.cat", &dbg) == 0 && retired_key(dbg.key_id)) {
        purr_fs_remove(&s_fs, PURR_KERNELMODS_DIR "/debug.cat");
    }
    purr_fs_mkdir(&s_fs, "/boot");
    purr_fs_mkdir(&s_fs, PURR_DRIVERS_DIR);
    for (size_t i = 0; i < sizeof(s_temp_drivers) / sizeof(s_temp_drivers[0]); i++) {
        char path[64];
        if (!temp_driver_wanted(s_temp_drivers[i].filename)) {
            continue;
        }
        snprintf(path, sizeof(path), "%s/%s", PURR_DRIVERS_DIR, s_temp_drivers[i].filename);
        /* "Only if missing" once left a stale touch module on the filesystem across a firmware flash that fixed it (2026-10-25), so a different file is replaced unless
         * it is a newer, trusted version of this driver (netinstall or a paired device). */
        if (only_if_missing && carried_copy_stands(path, s_temp_drivers[i].data, (uint32_t)s_temp_drivers[i].len)) {
            continue;
        }
        int e = purr_fs_write(&s_fs, path, s_temp_drivers[i].data, s_temp_drivers[i].len);
        if (e < 0) {
            fail(cli, path, e);
            return 1;
        }
        purr_cli_printf(cli, "planted %s (%u bytes)\n", path, (unsigned)s_temp_drivers[i].len);
    }
#ifdef PURR_EMBED_PROXIMITY
    {   /* the proximity link's driver, carried in this image (main/CMakeLists.txt); a newer one from the driver index replaces it the same way any driver is replaced */
        const char *path = PURR_DRIVERS_DIR "/proximity.cat";
        uint32_t plen = (uint32_t)(_binary_proximity_cat_end - _binary_proximity_cat_start);
        if (!(only_if_missing && carried_copy_stands(path, _binary_proximity_cat_start, plen))) {
            if (purr_fs_write(&s_fs, path, _binary_proximity_cat_start, plen) < 0) {
                purr_cli_printf(cli, "could not plant %s\n", path);
            } else {
                purr_cli_printf(cli, "planted %s (%u bytes)\n", path, (unsigned)plen);
            }
        }
    }
#endif
#ifdef PURR_EMBED_LORA_SX126X
    {   /* the LoRa radio's driver (Modules/drivers/lora_sx126x_module.c), carried in this image the same way */
        const char *path = PURR_DRIVERS_DIR "/lora-sx126x.cat";
        uint32_t plen = (uint32_t)(_binary_lora_sx126x_cat_end - _binary_lora_sx126x_cat_start);
        if (!(only_if_missing && carried_copy_stands(path, _binary_lora_sx126x_cat_start, plen))) {
            if (purr_fs_write(&s_fs, path, _binary_lora_sx126x_cat_start, plen) < 0) {
                purr_cli_printf(cli, "could not plant %s\n", path);
            } else {
                purr_cli_printf(cli, "planted %s (%u bytes)\n", path, (unsigned)plen);
            }
        }
    }
#endif
#if defined(PURR_EMBED_MESHTASTIC) && CONFIG_PURR_BOARD_COLOR_LCD
    plant_carried_app(cli, "meshtastic", _binary_meshtastic_cat_start, (uint32_t)(_binary_meshtastic_cat_end - _binary_meshtastic_cat_start), only_if_missing);
#endif
#ifdef PURR_EMBED_MESSAGES
    plant_carried_app(cli, "messages", _binary_messages_cat_start, (uint32_t)(_binary_messages_cat_end - _binary_messages_cat_start), only_if_missing);
#endif
    plant_drv_t pd = {cli, only_if_missing, 0};
    if (purr_drvpart_each(plant_slot_cb, &pd) < 0) {
        purr_cli_puts(cli, "drivers: this board's flash has no drivers partition (a layout from before flash map v3): only the built-in drivers are planted\n");
    } else if (pd.rc != 0) {
        return 1;
    }
    return 0;
}

#if CONFIG_PURR_DEV_COMMANDS
static int cmd_plantmodules(purr_cli_t *cli, int argc, char **argv)
{
    (void)argc; (void)argv;
    if (plant_temp_modules_ex(cli, 0) != 0) {    /* explicit: always overwrite, as before */
        return 1;
    }
    purr_cli_puts(cli, "reboot to load them.\n");
    return 0;
}
#endif /* CONFIG_PURR_DEV_COMMANDS */

#if CONFIG_PURR_DEV_COMMANDS
/* AppRuntime/SPEC.md chunk E: the first real .cat app, embedded the same temporary
 * way s_temp_modules/s_temp_kernelmods are above -- no transport onto the device yet
 * (section 7's MTP/SD/serial are all unbuilt), so this is how the test app actually
 * reaches real hardware to prove load->relocate->call->lifecycle end to end. Remove
 * once a real transport exists, same as cmd_plantmodules's own comment says for
 * modules/kernelmods. */
static const uint8_t s_hello_app_package[] = {
    0x52, 0x52, 0x55, 0x50, 0x01, 0xad, 0x00, 0x09, 0x00, 0x04, 0x02, 0x00,
    0x00, 0x68, 0x65, 0x6c, 0x6c, 0x6f, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x30, 0x2e, 0x31,
    0x2e, 0x30, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xad, 0x00, 0x00,
    0x00, 0x7c, 0x00, 0x00, 0x00, 0x03, 0x47, 0x91, 0x9f, 0xbf, 0x80, 0xba,
    0x8e, 0xf4, 0xdc, 0x8c, 0x99, 0x5a, 0x0c, 0x68, 0xea, 0xe8, 0x05, 0x41,
    0xcf, 0x97, 0x9a, 0x2c, 0x3a, 0xa4, 0x8d, 0x94, 0x79, 0x3d, 0x82, 0x08,
    0xbe, 0xe5, 0xe8, 0xe6, 0x86, 0x65, 0x1b, 0xdc, 0x7b, 0x7f, 0xb2, 0x11,
    0xb4, 0xbb, 0x39, 0xc2, 0xce, 0xfe, 0xbc, 0x86, 0x80, 0x58, 0xcf, 0xa3,
    0x08, 0x94, 0x60, 0x38, 0x74, 0x10, 0x8a, 0x40, 0x68, 0x3e, 0xc5, 0x9c,
    0x37, 0x74, 0x66, 0x7d, 0x15, 0x7a, 0x33, 0x6d, 0x4a, 0x67, 0x18, 0x21,
    0x65, 0xe5, 0x92, 0x51, 0x1b, 0x2a, 0x91, 0xaf, 0x40, 0xfc, 0x11, 0x2b,
    0x05, 0x80, 0x44, 0x66, 0x89, 0x1c, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x18, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00,
    0x00, 0x58, 0x00, 0x00, 0x00, 0x5c, 0x00, 0x00, 0x00, 0x2c, 0x00, 0x00,
    0x00, 0x36, 0x41, 0x00, 0x8c, 0x92, 0x88, 0x02, 0x16, 0x58, 0x00, 0xa1,
    0xfc, 0xff, 0xe0, 0x08, 0x00, 0x0c, 0x02, 0x1d, 0xf0, 0x54, 0x00, 0x00,
    0x00, 0x36, 0x41, 0x00, 0x21, 0xfe, 0xff, 0x1d, 0xf0, 0x36, 0x41, 0x00,
    0x1d, 0xf0, 0x00, 0x00, 0x00, 0x68, 0x65, 0x6c, 0x6c, 0x6f, 0x20, 0x66,
    0x72, 0x6f, 0x6d, 0x20, 0x68, 0x65, 0x6c, 0x6c, 0x6f, 0x5f, 0x61, 0x70,
    0x70, 0x21, 0x20, 0x6f, 0x6e, 0x5f, 0x63, 0x72, 0x65, 0x61, 0x74, 0x65,
    0x20, 0x72, 0x61, 0x6e, 0x2e, 0x0a, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00,
    0x00, 0x04, 0x00, 0x00, 0x00, 0x24, 0x00, 0x00, 0x00,
};

static int cmd_planthelloapp(purr_cli_t *cli, int argc, char **argv)
{
    (void)argc; (void)argv;
    if (!need_fs(cli)) return 1;
    const char *path = "/tmp_hello.cat";
    int e = purr_fs_write(&s_fs, path, s_hello_app_package, sizeof(s_hello_app_package));
    if (e < 0) {
        fail(cli, path, e);
        return 1;
    }
    purr_cli_printf(cli, "wrote %s (%u bytes). now run: appinstall %s\n", path,
                    (unsigned)sizeof(s_hello_app_package), path);
    return 0;
}
#endif /* CONFIG_PURR_DEV_COMMANDS */

/* Proof-of-life for the LVGL shell UI chunk (documentation/ UI design, not yet written):
 * proves the flush-callback-to-purr_display_v2_t pipeline actually draws real pixels,
 * without touching the boot sequence or the working text shell -- that wiring (LVGL first,
 * text shell as the fallback) is a separate, later chunk.
 *
 * Color-LCD T-Deck boards only (PurrOS/main/CMakeLists.txt's own matching condition on
 * whether purr_lvgl.c is even compiled in) -- waveshare154's 8 MB layout doesn't have the
 * flash budget for LVGL yet; see that CMakeLists comment for the real overflow this avoided. */
#if CONFIG_PURR_BOARD_COLOR_LCD
#if CONFIG_PURR_DEV_COMMANDS
static int cmd_lvgldemo(purr_cli_t *cli, int argc, char **argv)
{
    (void)argc; (void)argv;
    purr_cli_puts(cli, "lvgl: starting (15s demo)...\n");
    purr_console_flush();
    if (purr_lvgl_init() != ESP_OK) {
        purr_cli_puts(cli, "lvgl: init failed (see the log)\n");
        return 1;
    }
    purr_lvgl_demo_screen();
    purr_lvgl_run_for_ms(15000);
    purr_kernel_table()->console_clear();
    purr_cli_puts(cli, "lvgl: done\n");
    return 0;
}
#endif /* CONFIG_PURR_DEV_COMMANDS */
#endif

/* ---------------------------------------------------------------- purrctl (plan6.md)
 * The shell's way into the app runtime, in the manner of hyprctl: dispatchers change things,
 * queries read them, `events` streams what happens. Every one of these is a request to the
 * runtime's manager task (purr_catrt.h); the shell holds no state of its own. */
static int purrctl_run(purr_cli_t *cli, int rc_wanted_text, const char *line, int is_query)
{
    (void)rc_wanted_text;
    char *out = malloc(1600);
    if (out == NULL) {
        purr_cli_puts(cli, "purrctl: out of memory\n");
        return 1;
    }
    int rc = is_query ? purr_catrt_query(line, out, 1600) : purr_catrt_dispatch(line, out, 1600);
    purr_cli_puts(cli, out);
    free(out);
    return rc < 0 ? 1 : 0;
}

static unsigned purrctl_mods(const char *s)
{
    unsigned m = 0;
    if (strstr(s, "SUPER") || strstr(s, "super")) m |= PURR_RT_MOD_SUPER;
    if (strstr(s, "CTRL") || strstr(s, "ctrl")) m |= PURR_RT_MOD_CTRL;
    if (strstr(s, "ALT") || strstr(s, "alt")) m |= PURR_RT_MOD_ALT;
    if (strstr(s, "SHIFT") || strstr(s, "shift")) m |= PURR_RT_MOD_SHIFT;
    return m;
}

static int cmd_purrctl(purr_cli_t *cli, int argc, char **argv)
{
    if (argc < 2) {
        purr_cli_puts(cli,
            "usage: purrctl dispatch <open|close|kill|focus|cycle|suspend|resume|background|pin|post> [args]\n"
            "       purrctl <apps|activeapp|memory|rules|binds|version> [-j]\n"
            "       purrctl events | reload | key <MODS> <key>\n");
        return 1;
    }
    char line[PURR_RT_LINE_LEN];
    line[0] = '\0';
    const char *sub = argv[1];
    if (strcmp(sub, "dispatch") == 0) {
        for (int i = 2; i < argc; i++) {
            size_t n = strlen(line);
            snprintf(line + n, sizeof(line) - n, "%s%s", i > 2 ? " " : "", argv[i]);
        }
        return purrctl_run(cli, 1, line, 0);
    }
    if (strcmp(sub, "events") == 0) {
        purr_cli_puts(cli, "events (any key stops):\n");
        purr_console_flush();
        uint32_t cur = purr_catrt_event_cursor();
        char ev[PURR_RT_LINE_LEN * 2];
        for (;;) {
            while (purr_catrt_event_next(&cur, ev, sizeof(ev))) {
                purr_cli_puts(cli, ev);
                purr_cli_puts(cli, "\n");
            }
            purr_console_flush();
            if (purr_kernel_key() != 0) {
                break;
            }
            vTaskDelay(pdMS_TO_TICKS(100));
        }
        return 0;
    }
    if (strcmp(sub, "reload") == 0) {
        char err[512];
        int bad = purr_catrt_reload(err, sizeof(err));
        if (bad < 0) {
            purr_cli_puts(cli, "purrctl: the runtime did not answer\n");
            return 1;
        }
        if (bad == 0) {
            purr_cli_puts(cli, "reloaded /etc/apps.conf\n");
        } else {
            purr_cli_printf(cli, "reloaded /etc/apps.conf with %d bad line%s:\n%s", bad,
                            bad == 1 ? "" : "s", err);
        }
        return bad ? 1 : 0;
    }
    if (strcmp(sub, "key") == 0) {
        if (argc < 4) {
            purr_cli_puts(cli, "usage: purrctl key <MODS> <key>   e.g. purrctl key SUPER Tab\n");
            return 1;
        }
        int handled = purr_catrt_key(purrctl_mods(argv[2]), argv[3]);
        purr_cli_puts(cli, handled > 0 ? "handled\n" : "no bind for that\n");
        return handled > 0 ? 0 : 1;
    }
    for (int i = 1; i < argc; i++) {
        size_t n = strlen(line);
        snprintf(line + n, sizeof(line) - n, "%s%s", i > 1 ? " " : "", argv[i]);
    }
    return purrctl_run(cli, 1, line, 1);
}

#if !CONFIG_PURR_BOARD_COLOR_LCD
/* node: what a node says about itself (the Server Tools of a Mini, and the serial console): version, how long it has been up, memory, whether it is set up, whether Meshtastic is on. */
static int cmd_node(purr_cli_t *cli, int argc, char **argv)
{
    (void)argc; (void)argv;
    char v[16] = "off";
    purr_settings_kv_get("node.meshtastic", v, sizeof(v));
    char nm[32] = "";
    purr_settings_kv_get("device.name", nm, sizeof(nm));
    long up = (long)(esp_timer_get_time() / 1000000);
    purr_cli_printf(cli, "%s node %s\n", purr_system_name(), nm[0] != '\0' ? nm : "(no name yet)");
    purr_cli_printf(cli, "up %ld:%02ld:%02ld\n", up / 3600, (up / 60) % 60, up % 60);
    purr_cli_printf(cli, "memory: %u KB free, largest block %u KB\n", (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024),
                    (unsigned)(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL) / 1024));
#if CONFIG_PURR_NODE_SERVICE_SESSION
    purr_cli_printf(cli, "set up: %s\n", purr_login_node_is_set_up() ? "yes" : "no (setup mode)");
#endif
    purr_cli_printf(cli, "meshtastic: %s\n", v[0] == '1' ? "on" : "off");
    return 0;
}

/* wifi: the Wi-Fi of a node (the commands of the wifi module are not loaded on a node): status | scan | list | join <ssid> [password] | forget <ssid>. "join" connects, waits for an address and
 * saves the network, so the node comes back to it at every start. */
static int cmd_node_wifi(purr_cli_t *cli, int argc, char **argv)
{
    const char *sub = argc > 1 ? argv[1] : "status";
    if (strcmp(sub, "status") == 0) {
        purr_net_status_t st;
        purr_net_status(&st);
        if (st.connected) {
            purr_cli_printf(cli, "connected to %s, %s, signal %d\n", st.ssid, st.ip, st.rssi);
        } else {
            purr_cli_puts(cli, "not connected\n");
        }
        return 0;
    }
    if (strcmp(sub, "scan") == 0) {
        purr_net_ap_t ap[8];
        int n = 0;
        purr_net_scan(ap, 8, &n);
        for (int i = 0; i < n && i < 8; i++) {
            purr_cli_printf(cli, "%s %s %d\n", ap[i].ssid, ap[i].open ? "(open)" : "", ap[i].rssi);
        }
        if (n == 0) {
            purr_cli_puts(cli, "no network found\n");
        }
        return 0;
    }
    if (strcmp(sub, "list") == 0) {
        purr_net_ap_t ap[8];
        int n = purr_net_saved(ap, 8);
        for (int i = 0; i < n; i++) {
            purr_cli_printf(cli, "%s\n", ap[i].ssid);
        }
        if (n == 0) {
            purr_cli_puts(cli, "none saved\n");
        }
        return 0;
    }
    if (strcmp(sub, "forget") == 0 && argc > 2) {
        return purr_net_forget(argv[2]) == ESP_OK ? 0 : 1;
    }
    if (strcmp(sub, "join") == 0 && argc > 2) {
        esp_err_t e = purr_net_connect(argv[2], argc > 3 ? argv[3] : "", 20000);
        if (e == ESP_OK) {
            purr_net_status_t st;
            purr_net_status(&st);
            purr_cli_printf(cli, "joined %s, %s\n", argv[2], st.ip);
            return 0;
        }
        purr_cli_printf(cli, "could not join %s (reason %u)\n", argv[2], (unsigned)purr_net_last_disconnect_reason());
        return 1;
    }
    purr_cli_puts(cli, "usage: wifi status | scan | list | join <ssid> [password] | forget <ssid>\n");
    return 1;
}
#endif

#if !CONFIG_PURR_BOARD_COLOR_LCD && CONFIG_PURR_PROFILE_FULL
/* pair [seconds | off]: opens the time a new device may ask to pair with a board that has no Settings screen (the screen boards have "Pair a new device"). Not an admin
 * command, as there: it grants nothing by itself, the question still has to be answered on this board's button once the digits match. */
static int cmd_pair(purr_cli_t *cli, int argc, char **argv)
{
    int seconds = -1000;                                        /* no argument: only say whether it is open */
    if (argc > 1) {
        seconds = strcmp(argv[1], "off") == 0 ? 0 : atoi(argv[1]);
        if (argc > 2 || (seconds <= 0 && strcmp(argv[1], "off") != 0)) {
            purr_cli_puts(cli, "usage: pair [seconds (up to 300) | off]\n");
            return 1;
        }
    }
    int left = purr_link_option(PURR_LINK_OPT_PAIR_WINDOW, seconds);
    if (left >= 0 && seconds != -1000) {
        left = purr_link_option(PURR_LINK_OPT_PAIR_WINDOW, -1000);
    }
    if (left < 0) {
        purr_cli_puts(cli, "pairing is not running on this device\n");
        return 1;
    }
    if (left > 0) {
        char name[17] = "";
        uint8_t id[8];
        (void)purr_link_self(id, name);
        purr_cli_printf(cli, "a new device may ask for %d s. On it, pair with %s; then answer the question on this board's button.\n", left, name);
    } else {
        purr_cli_puts(cli, "closed: only devices close by may ask\n");
    }
    return 0;
}
#endif

static const purr_cmd_t s_cmds[] = {
#if !CONFIG_PURR_BOARD_COLOR_LCD
    {"node", "this node: name, uptime, memory, setup, meshtastic", cmd_node},
    {"wifi", "wifi status | scan | list | join <ssid> [password] | forget <ssid>", cmd_node_wifi},
#if CONFIG_PURR_PROFILE_FULL
    {"pair", "pair [seconds|off]: let a new device ask to pair", cmd_pair},
#endif
#endif
    {"help",    "list the commands",             purr_cli_cmd_help},
#if CONFIG_PURR_DEV_COMMANDS
    {"plantmodules", "temporary: plant the real modules for testing", cmd_plantmodules},
#endif
#if CONFIG_PURR_DEV_COMMANDS
    {"planthelloapp", "temporary: stage the hello test app for appinstall", cmd_planthelloapp},
#endif
    {"purrctl", "app runtime: dispatch|apps|activeapp|memory|rules|binds|version|events|reload|key", cmd_purrctl},
#if CONFIG_PURR_DEV_COMMANDS
    {"testdriverload", "temporary: proof of the loadable-driver mechanism", cmd_testdriverload},
#endif
    {"secure", "security status; enforce / relax / dev on|off (admin)", cmd_secure},
    {"trust", "trust apply <file>: apply a signed trust block (admin)", cmd_trust},
    {"approllback", "approllback <app>: back to the version before the last update (admin)", cmd_approllback},
    {"verifycache", "verifycache [status|clear]: the signature cache that makes restarts quick", cmd_verifycache},
#if !CONFIG_PURR_PROFILE_RECOVERY
    {"secdb", "secdb [update|auto on|off]: the security database: which apps must not run", cmd_secdb},
#endif
    {"settings", "settings [list] | get <key> | set <key> <value>: the same settings as the Settings app",
     purr_settings_cmd},
    {"perms", "perms [app | reset <app>]: what apps are allowed to do (admin to change)", purr_perms_cmd},
    {"audit", "audit [log [n] | clear]: what looks unusual in what apps did (admin)", purr_audit_cmd},
    {"grant", "grant <app> <permission>: allow keep-awake or wake-alarm (admin)", purr_perms_cmd},
    {"revoke", "revoke <app> <permission>: the app asks again (admin)", purr_perms_cmd},
#if CONFIG_PURR_PROFILE_FULL
    {"hwscan", "hwscan [power <gpio>]: look for attached hardware (I2C), reading only", purr_hwscan_cmd},
    {"store", "store [repos | list | add <url> | confirm | refresh | check | install <name> <repo-id> | remove <name> <repo-id> | bootstrap]: repositories and the Store", purr_store_cmd},
    {"sd", "sd [status | mount | unmount | ls [path] | test | format erase]: the SD card at /sd", purr_sd_cmd},
    {"gps", "gps [fix | watch | power on|off | rate <hz>]: the GPS receiver", purr_gps_cmd},
    {"radio", "radio config <MHz> [...] | tx <text> | rx [seconds] | sleep | status: the LoRa radio", purr_radio_cmd},
    {"battery", "the battery gauge: the raw reading and what the OS makes of it", purr_battery_cmd},
    {"modem", "modem [status | power on|off | connect <apn> | disconnect | at <cmd>]: a cellular modem", purr_modem_cmd},
    {"hwdev", "hwdev [add <driver> <sda> <scl> <addr> | read <name> | remove <name>]: devices set up by hand or by Find hardware", purr_hwsetup_cmd},
#endif
    {"power", "power [screen on|off | timeout <seconds|never>]: sleep state, wake locks and alarms",
     purr_power_cmd},
#if CONFIG_PURR_BOARD_COLOR_LCD
#if CONFIG_PURR_DEV_COMMANDS
    {"lvgldemo", "proof of life: draw one LVGL screen for 15s", cmd_lvgldemo},
#endif
#if CONFIG_PURR_DEV_COMMANDS
    {"testkbdmodule", "temporary: test the real kbd_i2c driver module against live hardware", cmd_testkbdmodule},
#endif
#endif
};

/* ---------------------------------------------------------------- Modules (real) */
/*
 * The first real module (Modules/SPEC.md): loads every `.cat` file in /modules on the root
 * filesystem at boot: verify -> parse layout -> relocate (two passes, one per base -- section
 * 4) -> map executable -> call entry, merging each module's exported commands into the
 * shell's dispatch table. This is permanent: it is how a module actually becomes usable.
 */
/* PURR_MODULE_MAX: services/cmd_common.h */
/* The buffer a module file is read into before it is checked and relocated: 128 KB with PSRAM; a board without it (the Heltec node) has no 128 KB block left once the first module is loaded, and its modules are a few KB (the largest, the pairing driver, is 28 KB); the heap there is in pieces, so a smaller buffer is the one that is found. */
static inline uint32_t purr_module_read_cap(void) { return heap_caps_get_total_size(MALLOC_CAP_SPIRAM) > 0 ? (128u * 1024u) : (32u * 1024u); }
#define PURR_MODULE_READ_CAP purr_module_read_cap()

typedef struct {
    uint8_t *databuf;                  /* kept forever: modules are never unloaded (yet) */
    const purr_module_table_t *table;
} loaded_module_t;

static loaded_module_t s_loaded_modules[PURR_MODULE_MAX];
static int s_loaded_module_count = 0;

/*
 * The prototype kernel<->CoreOS boundary (PurrOS/components/coreos/include/
 * purr_kernel_table.h, PurrOS/components/coreos/SPEC.md section 4.1), one layer below the
 * CoreOS-to-module boundary above. Loads from /kernelmods, a separate folder from /system, so
 * the two boundaries stay conceptually distinct even while this monolith hosts both roles
 * until a real kernel binary exists.
 */
#define PURR_KERNELMOD_MAX 8

typedef struct {
    uint8_t *databuf;
    const purr_kernel_module_table_t *table;
} loaded_kernelmod_t;

static loaded_kernelmod_t s_loaded_kernelmods[PURR_KERNELMOD_MAX];
static int s_loaded_kernelmod_count = 0;

static void core_table_puts(purr_cli_t *cli, const char *s)
{
    purr_cli_puts(cli, s);
}

static void core_table_printf(purr_cli_t *cli, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    char buf[160];
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    purr_cli_puts(cli, buf);
}

/* What Modules/appmanager/apps_module.c's `apps` command calls through the core table
 * instead of touching purr_fs/purr_appmgr directly -- the exact same scan cmd_apps used to
 * do inline, before it moved into a module. A module never gets a purr_fs_t or a key bag. */
static void core_table_apps_scan(purr_app_registry_t *out_reg)
{
    if (!purr_fs_mounted(&s_fs)) {
        memset(out_reg, 0, sizeof(*out_reg));
        return;
    }
    char root[64];
    user_apps_root(root, sizeof(root), purr_login_current()->name);
    purr_cfg_t cfg;
    purr_appmgr_env_t env = apps_env(&cfg);
    apps_scan(root, &env, out_reg);
    STORE_MARK_VOUCHED(out_reg, root);               /* what a trusted repository vouches for shows and runs like any app */
}

void purr_apps_scan_current_user(purr_app_registry_t *out_reg)
{
    core_table_apps_scan(out_reg);
}

/* Only what carries a trusted signature of its own: what can be handed to another device. A repository's vouching stays on this one. */
void purr_apps_scan_signed(purr_app_registry_t *out_reg)
{
    if (!purr_fs_mounted(&s_fs)) {
        memset(out_reg, 0, sizeof(*out_reg));
        return;
    }
    char root[64];
    user_apps_root(root, sizeof(root), purr_login_current()->name);
    purr_cfg_t cfg;
    purr_appmgr_env_t env = apps_env(&cfg);
    apps_scan(root, &env, out_reg);
}

/* Words a person reads, not an ESP-IDF error name -- moved here from the old inline
 * cmd_wifi_connect, since a module can't see a wifi_err_reason_t at all. */
static const char *net_reason_text(uint8_t reason)
{
    switch (reason) {
    case WIFI_REASON_NO_AP_FOUND:
    case WIFI_REASON_NO_AP_FOUND_W_COMPATIBLE_SECURITY:
    case WIFI_REASON_NO_AP_FOUND_IN_AUTHMODE_THRESHOLD:
    case WIFI_REASON_NO_AP_FOUND_IN_RSSI_THRESHOLD:
        return "network not found";
    case WIFI_REASON_AUTH_FAIL:
    case WIFI_REASON_AUTH_EXPIRE:
    case WIFI_REASON_MIC_FAILURE:
    case WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT:
    case WIFI_REASON_HANDSHAKE_TIMEOUT:
        return "likely a wrong password";
    default:
        return NULL;
    }
}

static int core_table_net_scan(purr_module_net_ap_t *out, int max, int *out_n, char *err, size_t err_cap)
{
    purr_net_ap_t aps[16];
    int cap = max < 16 ? max : 16;
    int n = 0;
    esp_err_t e = purr_net_scan(aps, cap, &n);
    if (e != ESP_OK) {
        snprintf(err, err_cap, "scan failed: %s", esp_err_to_name(e));
        return 0;
    }
    int shown = n < cap ? n : cap;
    for (int i = 0; i < shown; i++) {
        snprintf(out[i].ssid, sizeof(out[i].ssid), "%s", aps[i].ssid);
        out[i].rssi = aps[i].rssi;
        out[i].open = aps[i].open;
    }
    *out_n = n;
    return 1;
}

static int core_table_net_connect(const char *ssid, const char *pass, char *err, size_t err_cap)
{
    esp_err_t e = purr_net_connect(ssid, pass, 15000);
    if (e != ESP_OK) {
        if (e == ESP_ERR_TIMEOUT) {
            const char *why = net_reason_text(purr_net_last_disconnect_reason());
            snprintf(err, err_cap, "connection timed out. Could not connect.%s%s",
                    why ? " " : "", why ? why : "");
        } else {
            snprintf(err, err_cap, "could not connect (%s).", esp_err_to_name(e));
        }
        return 0;
    }
    return 1;
}

static int core_table_net_forget(purr_cli_t *cli, const char *ssid)
{
    if (!require_admin(cli)) {        /* F-10 */
        return 1;
    }
    purr_net_forget(ssid);
    return 0;
}

static int core_table_net_saved(purr_module_net_ap_t *out, int max)
{
    purr_net_ap_t saved[PURR_WIFI_MAX_SAVED];
    int cap = max < PURR_WIFI_MAX_SAVED ? max : PURR_WIFI_MAX_SAVED;
    int n = purr_net_saved(saved, cap);
    int shown = n < cap ? n : cap;
    for (int i = 0; i < shown; i++) {
        snprintf(out[i].ssid, sizeof(out[i].ssid), "%s", saved[i].ssid);
        out[i].rssi = saved[i].rssi;
        out[i].open = saved[i].open;
    }
    return shown;
}

static void core_table_net_status(purr_module_net_status_t *out)
{
    purr_net_status_t st;
    purr_net_status(&st);
    out->connected = st.connected;
    snprintf(out->ssid, sizeof(out->ssid), "%s", st.ssid);
    out->rssi = st.rssi;
    snprintf(out->ip, sizeof(out->ip), "%s", st.ip);
}

/* The one opaque call the netinstall module gets, instead of decomposed primitives -- see the
 * comment on purr_core_table_t's net_install field. purr_net_install_run() is the exact body
 * cmd_net_install used to be, unmoved except for its name and where argv[1] gets resolved. */
static int core_table_net_install(purr_cli_t *cli, const char *component)
{
    /* F-10: gated here, not inside purr_net_install_run() itself -- that function is also
     * how purr_continue_install() (commands.c) finishes a recovery install automatically,
     * early in boot before any session exists to check. This is the boundary a module (the
     * only other caller) actually crosses. */
    if (!require_admin(cli)) {
        return 1;
    }
    return purr_net_install_run(cli, component);
}

static const purr_core_table_t s_core_table = {
    .puts = core_table_puts,
    .printf = core_table_printf,
    .apps_scan = core_table_apps_scan,
    .net_scan = core_table_net_scan,
    .net_connect = core_table_net_connect,
    .net_forget = core_table_net_forget,
    .net_saved = core_table_net_saved,
    .net_status = core_table_net_status,
    .net_install = core_table_net_install,
};

/* The prototype kernel table's real implementation -- backed by the actual running
 * heap/timer, exactly what a real kernel binary would provide, just hosted in this monolith
 * for now (purr_kernel_table.h's own comment explains why). */
static void *kernel_table_heap_alloc(size_t n) { return malloc(n); }
static void kernel_table_heap_free(void *p) { free(p); }
static uint32_t kernel_table_heap_free_internal(void)
{
    return (uint32_t)heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
}
static uint32_t kernel_table_heap_largest_free_internal(void)
{
    return (uint32_t)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL);
}
static uint32_t kernel_table_heap_free_psram(void)
{
    return (uint32_t)heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
}
static uint32_t kernel_table_heap_total_psram(void)
{
    return (uint32_t)heap_caps_get_total_size(MALLOC_CAP_SPIRAM);
}
static uint64_t kernel_table_uptime_us(void) { return (uint64_t)esp_timer_get_time(); }

/* The filesystem sweep's kernel-side: plain wrappers around the same purr_fs_t calls the
 * inline commands used before, except fs_format(), which folds in the flash_bd/unmount
 * sequence that used to be spread across cmd_format's body -- a module is never handed a raw
 * block device (purr_kernel_table.h's own comment on this). */
/* F-10: every entry point a module can reach gets checked here, once, against the caller's
 * session (fs_allowed(), above) -- kernel-internal code that calls purr_fs_* directly
 * instead of through this table (login.c, purr_fs_setup() itself, ensure_user_home()) never
 * crosses this check, by construction, so a wrong or corrupted permission can only ever stop
 * a standard user from reaching something they don't own, never the kernel itself. */
static int kernel_table_fs_list(const char *path, purr_fs_list_fn cb, void *ctx)
{
    if (!fs_allowed(path, PURR_FS_MODE_OREAD)) {
        return PURR_FS_ERR_DENIED;
    }
    return purr_fs_list(&s_fs, path, cb, ctx);
}
static int kernel_table_fs_read(const char *path, purr_fs_read_fn cb, void *ctx)
{
    if (!fs_allowed(path, PURR_FS_MODE_OREAD)) {
        return PURR_FS_ERR_DENIED;
    }
    return purr_fs_read(&s_fs, path, cb, ctx);
}
static int kernel_table_fs_write(const char *path, const void *data, uint32_t len)
{
    if (!fs_allowed(path, PURR_FS_MODE_OWRITE)) {
        return PURR_FS_ERR_DENIED;
    }
    int is_new = (purr_fs_stat(&s_fs, path, NULL, NULL) == LFS_ERR_NOENT);
    int e = purr_fs_write(&s_fs, path, data, len);
    if (e == 0 && is_new) {
        fs_claim(path);          /* a brand-new file belongs to whoever just created it */
    }
    return e;
}
static int kernel_table_fs_mkdir(const char *path)
{
    if (!fs_allowed(path, PURR_FS_MODE_OWRITE)) {
        return PURR_FS_ERR_DENIED;
    }
    int e = purr_fs_mkdir(&s_fs, path);
    if (e == 0) {
        fs_claim(path);
    }
    return e;
}
static int kernel_table_fs_remove(const char *path)
{
    if (!fs_allowed(path, PURR_FS_MODE_OWRITE)) {
        return PURR_FS_ERR_DENIED;
    }
    return purr_fs_remove(&s_fs, path);
}
static int kernel_table_fs_rename(const char *from, const char *to)
{
    if (!fs_allowed(from, PURR_FS_MODE_OWRITE) || !fs_allowed(to, PURR_FS_MODE_OWRITE)) {
        return PURR_FS_ERR_DENIED;
    }
    return purr_fs_rename(&s_fs, from, to);
}
static int kernel_table_fs_stat(const char *path, int *is_dir, uint32_t *size)
{
    return purr_fs_stat(&s_fs, path, is_dir, size);
}

static int kernel_table_fs_usage(uint32_t *used, uint32_t *total)
{
    return purr_fs_usage(&s_fs, used, total);
}
static int kernel_table_fs_mounted(void) { return purr_fs_mounted(&s_fs); }
static const char *kernel_table_fs_strerror(int err) { return purr_fs_strerror(err); }
static int kernel_table_fs_format(void)
{
    if (!is_admin()) {         /* F-10 -- no cli reaches this entry, so no message to print */
        return PURR_FS_ERR_DENIED;
    }
    purr_bd_t bd;
    if (purr_fs_flash_bd("root", &bd) != 0) {
        return -1;
    }
    purr_fs_unmount(&s_fs);
    return purr_fs_format(&s_fs, &bd);
}
static void kernel_table_console_flush(void) { purr_console_flush(); }

static const purr_kernel_table_t s_kernel_table = {
    .puts = core_table_puts,
    .printf = core_table_printf,
    .heap_alloc = kernel_table_heap_alloc,
    .heap_free = kernel_table_heap_free,
    .heap_free_internal = kernel_table_heap_free_internal,
    .heap_largest_free_internal = kernel_table_heap_largest_free_internal,
    .heap_free_psram = kernel_table_heap_free_psram,
    .heap_total_psram = kernel_table_heap_total_psram,
    .uptime_us = kernel_table_uptime_us,
    .fs_list = kernel_table_fs_list,
    .fs_read = kernel_table_fs_read,
    .fs_write = kernel_table_fs_write,
    .fs_mkdir = kernel_table_fs_mkdir,
    .fs_remove = kernel_table_fs_remove,
    .fs_rename = kernel_table_fs_rename,
    .fs_usage = kernel_table_fs_usage,
    .fs_mounted = kernel_table_fs_mounted,
    .fs_strerror = kernel_table_fs_strerror,
    .fs_format = kernel_table_fs_format,
    .console_flush = kernel_table_console_flush,
    .login_whoami = kernel_table_login_whoami,
    .login_logout = kernel_table_login_logout,
    .login_su = kernel_table_login_su,
    .login_passwd = kernel_table_login_passwd,
    .login_useradd = kernel_table_login_useradd,
    .login_userdel = kernel_table_login_userdel,
    .login_usermod = kernel_table_login_usermod,
    .app_info = kernel_table_app_info,
    .app_install = kernel_table_app_install,
    .app_remove = kernel_table_app_remove,
    .app_format = kernel_table_app_format,
    .app_run = kernel_table_app_run,
    .print_version = kernel_table_print_version,
    .print_info = kernel_table_print_info,
    .print_parts = kernel_table_print_parts,
    .print_purrcfg = kernel_table_print_purrcfg,
    .console_clear = kernel_table_console_clear,
    .reboot_system = kernel_table_reboot_system,
    .read_key = kernel_table_read_key,
    .login_run = kernel_table_login_run,
    .login_skip = kernel_table_login_skip,
    .login_take_logout = kernel_table_login_take_logout,
    .serial_write = kernel_table_serial_write,
    .serial_read = kernel_table_serial_read,
    .task_create = kernel_table_task_create,
};

const purr_kernel_table_t *purr_kernel_table(void)
{
    return &s_kernel_table;
}

void collect_module_row(void *ctx, const char *name, int is_dir, uint32_t size)
{
    (void)size;
    module_listing_t *l = ctx;
    if (l->count < PURR_MODULE_MAX) {
        strncpy(l->names[l->count], name, sizeof(l->names[l->count]) - 1);
        l->names[l->count][sizeof(l->names[l->count]) - 1] = '\0';
        l->is_dir[l->count] = is_dir;
        l->count++;
    }
}

/* Why a module didn't end up loaded, coarse enough to decide whether the file itself is at
 * fault (Modules/SPEC.md section 7.1): UNTRUSTED and INCOMPATIBLE are both deterministic
 * properties of the file's own bytes -- they will fail exactly the same way on every future
 * boot too, so the sweep quarantines the file rather than leaving it to fail silently forever.
 * TRANSIENT is everything environment/resource-shaped (a read error, an allocation failure, an
 * `esp_mmu_map` failure) -- not the file's fault, and might well succeed on a later boot, so
 * it's just logged and left where it is. */
typedef enum {
    MODULE_LOAD_OK = 0,
    MODULE_LOAD_UNTRUSTED,      /* failed verification, wrong image type, or a malformed payload */
    MODULE_LOAD_INCOMPATIBLE,   /* verified fine, but entry() returned a bad/mismatched ABI table */
    MODULE_LOAD_TRANSIENT,      /* resource/environment failure, unrelated to trust */
} module_load_result_t;

/*
 * Reads, verifies, relocates and maps a relocatable file's payload as one executable PSRAM
 * block -- Modules/SPEC.md section 7's steps 1-7, shared by every loader below instead of
 * duplicated per caller (it used to be, once for /system modules and again, near-identically,
 * for /kernelmods). Multi-page now, not fixed at one `CONFIG_MMU_PAGE_SIZE` block: `max_pages`
 * lets a caller allow more room than a module needs today, which is the "real work, not a
 * design question" PurrOS/SPEC.md section 6 calls for before CoreOS itself -- far bigger than
 * anything built as a module so far -- can load this way. Existing callers keep passing 1, so
 * nothing about their behavior changes; a future CoreOS loader passes a real page budget.
 *
 * `expected_image_type` is PURR_IMG_MODULE for /system and /kernelmods, or PURR_IMG_APP for
 * AppRuntime's minimal runtime (chunk C) -- the container format, the layout parser and the
 * two-base relocation scheme underneath are identical either way (purr_appmgr.c never looks
 * past the container header at a payload's own shape), so this stays one function with one
 * more parameter instead of a near-duplicate for apps.
 *
 * On PURR_LOAD_OK, `*out_databuf` (writable) and `*out_exec_ptr` (executable) are two aliases
 * of the same mapped block, and `*out_entry_offset` is the entry point's byte offset into it --
 * the caller adds it to `*out_exec_ptr`, casts to its own entry function type, and calls it.
 * The caller owns cleanup on every path (esp_mmu_unmap + free) once it has these three values;
 * this function only cleans up its own intermediate allocations and, on failure, everything.
 */
#if CONFIG_PURR_PROFILE_FULL
static const uint8_t *s_shell_pack;                     /* the picture pack a loaded shell carries inside itself (purr_shell_module_pack) */
static uint32_t s_shell_pack_size;
#endif
typedef enum {
    PURR_LOAD_OK = 0,
    PURR_LOAD_TRANSIENT,    /* OOM, mmu-map failure: not the file's fault, retry next boot */
    PURR_LOAD_UNTRUSTED,    /* bad signature, bad layout, too big: quarantine, don't retry */
    PURR_LOAD_BLOCKED,      /* an app the security database blocks */
} purr_load_result_t;

/* Only an app in a user's own folder, /home/<name>/apps/<app>/package.cat or the developer folder
 * /home/<name>/devapps/<app>/package.cat, can ever be unsigned. The system's /apps, /system, /kernelmods
 * and /boot/drivers can not, whatever the settings say. */
static int path_in_user_apps(const char *path)
{
    if (strncmp(path, "/home/", 6) != 0 || strstr(path, "..") != NULL) {
        return 0;
    }
    const char *after_name = strchr(path + 6, '/');
    return after_name != NULL &&
           (strncmp(after_name, "/apps/", 6) == 0 || strncmp(after_name, "/devapps/", 9) == 0);
}

/* A driver file in /boot/drivers. Developer mode with the "unsigned" switch on may load one that has no trusted signature (onboarding new
 * hardware); the same rule as for an unsigned app: its hash must still match, a revoked key is still refused, and nothing outside
 * /boot/drivers qualifies. Drivers are native code in the kernel, which is why this needs developer mode and can never apply to a
 * device whose signed trust block says DEV_LOCKED. */
static int path_in_boot_drivers(const char *path)
{
    return strncmp(path, PURR_DRIVERS_DIR "/", sizeof(PURR_DRIVERS_DIR)) == 0 && strstr(path, "..") == NULL;
}

/* A module's memory is one of two kinds. With PSRAM (every T-Deck): a block of PSRAM, plus an MMU mapping that shows the same pages as instructions. With no PSRAM (the Heltec V3):
 * a block of internal RAM that the S3 shows twice, as data at one address and as instructions at a fixed offset (SOC_I_D_OFFSET): there is no mapping to undo, only the block to free.
 * Every place that used to call esp_mmu_unmap(exec_ptr) calls this, so either kind is let go the right way. */
#include "esp_memory_utils.h"
static void module_unmap(void *exec_ptr)
{
    if (!esp_ptr_in_diram_iram(exec_ptr)) {
        esp_mmu_unmap(exec_ptr);
    }
}

/* Everything after the bytes are in memory: verify the signature, lay the module out, relocate it, map it executable. Takes
 * ownership of rb (malloc'd, len bytes) and frees it. The file version below reads the module from the filesystem; the recovery
 * loader, which has no filesystem, hands in the baked-in driver modules directly (purr_loader_load_drivers). */
static purr_load_result_t load_relocatable_image_ex(uint8_t *rb, size_t len, const char *path, const char *log_tag,
                                                    uint32_t max_pages, uint8_t expected_image_type, int expected_subtype,
                                                    uint8_t **out_databuf, void **out_exec_ptr,
                                                    uint32_t *out_entry_offset, uint32_t *out_exec_len, purr_catrt_pkg_t *pkg);

static purr_load_result_t load_relocatable_image(uint8_t *rb, size_t len, const char *path, const char *log_tag,
                                                 uint32_t max_pages, uint8_t expected_image_type,
                                                 uint8_t **out_databuf, void **out_exec_ptr,
                                                 uint32_t *out_entry_offset, uint32_t *out_exec_len)
{
    return load_relocatable_image_ex(rb, len, path, log_tag, max_pages, expected_image_type, -1, out_databuf, out_exec_ptr, out_entry_offset, out_exec_len, NULL);
}

/* `expected_subtype` is -1 for "any" (every module and app today) or a PURR_MOD_* the file must carry: a shell is the only caller that sets it, so a driver or any other
 * module signed by a trusted key can never be loaded as a shell. For PURR_MOD_SHELL the shell header at the start of the code is checked before anything is
 * mapped (ABI version, export count) and its bss size is added to the mapped block (zeroed memory after the code, where the linker put .bss). */
#define PURR_GAME_LOAD_MAX_PAGES 16            /* a signed app whose header says it is a game: 1 MB of code and variables (purrstrap's GAME_PAGES) */

/* A load's temporary buffers. With PSRAM the file is read into the scan's work buffer (kept for the life of the system anyway) and the
 * relocation lists go in what is left of it: a block of their own would take the place right after the last module, and push this one a whole
 * page on. Only the load that holds that buffer, under its lock, uses the rest of it. */
#define LOAD_PAGE_SLACK 32u             /* left free at the end of a module's last page, so the next one can start on the next page */
static uint8_t *s_load_next, *s_load_end;

static void *load_temp(const uint8_t *rb, size_t n)
{
    n = (n + 3u) & ~(size_t)3u;
    if (rb != NULL && rb == s_scan_scratch && s_load_next != NULL && n <= (size_t)(s_load_end - s_load_next)) {
        void *p = s_load_next;
        s_load_next += n;
        return p;
    }
    return malloc(n);
}

static void load_temp_free(void *p)
{
    if (s_scan_scratch != NULL && (uint8_t *)p >= s_scan_scratch && (uint8_t *)p < s_scan_scratch + APP_SCRATCH_CAP) {
        return;                         /* part of the work buffer: nothing to give back */
    }
    free(p);
}

static purr_load_result_t load_relocatable_image_ex(uint8_t *rb, size_t len, const char *path, const char *log_tag,
                                                    uint32_t max_pages, uint8_t expected_image_type, int expected_subtype,
                                                    uint8_t **out_databuf, void **out_exec_ptr,
                                                    uint32_t *out_entry_offset, uint32_t *out_exec_len, purr_catrt_pkg_t *pkg)
{
#if CONFIG_PURR_TEST_DEBUG
    int64_t prof_t0 = esp_timer_get_time();
#endif
    purr_cfg_t cfg;
    purr_flash_t fl;
    if (purr_cfgstore_open(&fl) != 0 || purr_cfg_load(&fl, &cfg, NULL) < 0) {
        purr_cfg_defaults(&cfg);
    }
    purr_cfg_t view;
    os_cfg_view(&cfg, &view);
    purr_keybag_t bag;
    purr_keybag_build(&bag, purr_default_keys, purr_default_keys_count, &view);
#if CONFIG_PURR_TEST_DEBUG
    int64_t prof_t1 = esp_timer_get_time();
#endif
    purr_verify_env_t env = {.chip_id = NET_INSTALL_CHIP, .bag = &bag, .crypto = &purr_crypto_mbedtls};
    purr_mem_read_ctx_t mrc = {rb, len};
    purr_image_header_t hdr;
    purr_verify_result_t vr = purr_image_verify(&env, purr_mem_read, &mrc, len, &hdr);
#if CONFIG_PURR_TEST_DEBUG
    int64_t prof_t2 = esp_timer_get_time();
#endif
    /* Who signed it: only a real signature counts, not the developer-mode and repository ways in below. */
    uint8_t signer_role = PURR_ROLE_NONE;
    if (vr == PURR_V_OK) {
        const purr_key_t *key = purr_keybag_find(&bag, hdr.key_id);
        signer_role = key != NULL ? key->role : PURR_ROLE_NONE;
    }
    /* Developer mode, with "allow unsigned apps" switched on, lets an APP through that has no trusted
     * signature (never a module, driver or kernel mod, and never a revoked key). The verifier stops at the
     * key lookup, before it has looked at the payload, so its hash is checked here: an unsigned app is
     * still not allowed to be a damaged one. */
    if ((vr == PURR_V_NO_KEY || vr == PURR_V_ROLE_MISMATCH || vr == PURR_V_BAD_SIGNATURE) &&
        expected_image_type == PURR_IMG_APP && hdr.image_type == PURR_IMG_APP &&
        path_in_user_apps(path) && purr_security_unsigned_apps_allowed() &&
        (uint64_t)hdr.payload_offset + hdr.payload_size <= len) {
        uint8_t digest[PURR_SHA256_LEN];
        purr_sha256(rb + hdr.payload_offset, hdr.payload_size, digest);
        if (memcmp(digest, hdr.payload_sha256, PURR_SHA256_LEN) == 0) {
            ESP_LOGW(log_tag, "%s: UNSIGNED APP, loaded because developer mode allows it", path);
            vr = PURR_V_OK;
        }
    }
    /* A trusted repository's signed index stands for the package (Repositories/SPEC.md section 5): an unprivileged app with a receipt that matches these
     * exact bytes. Never a module or a driver, and never an app in any folder but a user's own apps. */
    if ((vr == PURR_V_NO_KEY || vr == PURR_V_ROLE_MISMATCH || vr == PURR_V_BAD_SIGNATURE) &&
        expected_image_type == PURR_IMG_APP && hdr.image_type == PURR_IMG_APP && path_in_user_apps(path) &&
        STORE_VOUCHES(path, rb, len)) {
        ESP_LOGI(log_tag, "%s: vouched for by a trusted repository", path);
        vr = PURR_V_OK;
    }
    if ((vr == PURR_V_NO_KEY || vr == PURR_V_ROLE_MISMATCH || vr == PURR_V_BAD_SIGNATURE) &&
        expected_image_type == PURR_IMG_MODULE && hdr.image_type == PURR_IMG_MODULE &&
        PURR_FLAGS_SUBTYPE(hdr.flags) == PURR_MOD_DRIVER && path_in_boot_drivers(path) &&
        purr_security_unsigned_apps_allowed() && (uint64_t)hdr.payload_offset + hdr.payload_size <= len) {
        uint8_t digest[PURR_SHA256_LEN];
        purr_sha256(rb + hdr.payload_offset, hdr.payload_size, digest);
        if (memcmp(digest, hdr.payload_sha256, PURR_SHA256_LEN) == 0) {
            ESP_LOGW(log_tag, "%s: UNSIGNED DRIVER, loaded because developer mode allows it", path);
            vr = PURR_V_OK;
        }
    }
    if (vr != PURR_V_OK || hdr.image_type != expected_image_type ||
        (expected_subtype >= 0 && PURR_FLAGS_SUBTYPE(hdr.flags) != (unsigned)expected_subtype)) {
        ESP_LOGW(log_tag, "%s: %s", path, vr != PURR_V_OK ? purr_verify_name(vr) : "wrong image type");
        load_temp_free(rb);
        return PURR_LOAD_UNTRUSTED;
    }
    if ((uint64_t)hdr.payload_offset + hdr.payload_size > len) {
        ESP_LOGW(log_tag, "%s: payload runs past the file", path);
        load_temp_free(rb);
        return PURR_LOAD_UNTRUSTED;
    }
    /* Signed or not, however it got here: an app the security database names does not run. */
    if (expected_image_type == PURR_IMG_APP) {
        char why[96];
        if (purr_secdb_blocks_image(purr_secdb_plat_db(), rb, len, why, sizeof(why))) {
            ESP_LOGW(log_tag, "%s: blocked by the security database: %s", path, why);
            load_temp_free(rb);
            return PURR_LOAD_BLOCKED;
        }
    }

    if (pkg != NULL) {                              /* what the permission gate needs to know (purr_catrt_power.c) */
        memset(pkg, 0, sizeof(*pkg));
        pkg->signer_role = signer_role;
        uint32_t perms = 0;
        purr_mem_read_ctx_t dr = {rb, len};
        purr_appmeta_result_t ar = purr_appmeta_read_decl(purr_mem_read, &dr, &hdr, len, &perms);
        pkg->declares = ar != PURR_APPMETA_NONE;    /* a declaration that does not check out declares nothing */
        pkg->declared = perms;
    }

    const uint8_t *payload = rb + hdr.payload_offset;
    purr_module_layout_t layout;
    purr_module_layout_result_t lr = purr_module_parse_layout(payload, hdr.payload_size, &layout);
    if (lr != PURR_MOD_LAYOUT_OK) {
        ESP_LOGW(log_tag, "%s: bad layout: %s", path, purr_module_layout_result_name(lr));
        load_temp_free(rb);
        return PURR_LOAD_UNTRUSTED;
    }

    /* Two relocation passes against two different bases, not one (Modules/SPEC.md section
     * 4, revised): a word holding a FUNCTION's address (the entry point, or -- found the
     * hard way, on real hardware -- a function pointer sitting in an exported table) must
     * resolve to wherever the module ends up mapped EXECUTABLE, since that's the only alias
     * anything will ever be called through. A word holding an OBJECT's address (a global,
     * written to or just read; a string; a const table) must resolve to the plain WRITABLE
     * copy instead: the executable mapping is exec+read only, not writable, so a global
     * relocated to it can be read but never written -- a first version of this relocated
     * everything the same way and a module with one writable global crashed the device with
     * a hardware cache-safety trap the instant it tried to initialize that global. purrstrap
     * tells the two apart using the compiler's own FUNC/OBJECT symbol types (readelf, not
     * nm's section letters), not anything guessed here. */
    uint32_t *data_offsets = NULL;
    if (layout.data_reloc_count > 0) {
        data_offsets = load_temp(rb, layout.data_reloc_count * sizeof(uint32_t));
        if (data_offsets == NULL) {
            load_temp_free(rb);
            return PURR_LOAD_TRANSIENT;
        }
        purr_module_read_data_relocs(payload, &layout, data_offsets);
    }
    uint32_t *code_offsets = NULL;
    if (layout.code_reloc_count > 0) {
        code_offsets = load_temp(rb, layout.code_reloc_count * sizeof(uint32_t));
        if (code_offsets == NULL) {
            load_temp_free(data_offsets);
            load_temp_free(rb);
            return PURR_LOAD_TRANSIENT;
        }
        purr_module_read_code_relocs(payload, &layout, code_offsets);
    }

    /* An app's launcher footer (purr_appmeta.h) follows the trailer of its variables. It comes off first (no code pointer: the footer only), so the trailer is the last
     * thing left for purr_module_memory() to read. Copied into memory, either one would be the first of the app's variables. */
    layout.code_size = purr_appmeta_program_size(hdr.image_type, hdr.flags, NULL, layout.code_size, NULL, NULL);
    /* The module's variables (.bss) are not in the file and come right after its code, so the block must be big enough for both, on every board (purr_module_memory()). Rounding the
     * code alone up to a 64 KB page was not enough: the Meshtastic app's 25 KB of variables ran 13 KB past its page onto the next heap blocks, and the next app's load died in
     * the allocator ("block_locate_free", plan1.md incident of 2026-12-20). On the Heltec (no PSRAM) the very first module damaged the heap the same way. */
    purr_module_mem_t mm;
    if (purr_module_memory(payload + layout.code_offset, layout.code_size, data_offsets, layout.data_reloc_count, &mm) != 0 || layout.entry_offset >= mm.code_size) {
        ESP_LOGW(log_tag, "%s: claims more variables than any module has, or starts outside its own code", path);
        load_temp_free(data_offsets);
        load_temp_free(code_offsets);
        load_temp_free(rb);
        return PURR_LOAD_UNTRUSTED;
    }
    layout.code_size = mm.code_size;                                        /* the trailer is not copied: the variables start where the code ends */
    uint32_t extra = mm.bss_size;                                           /* zeroed memory after the code */
#if CONFIG_PURR_PROFILE_FULL
    purr_shellhdr_t sh = {0};
    if (expected_subtype == PURR_MOD_SHELL) {
        const char *problem = NULL;
        purr_shellhdr_result_t hr = purr_shellhdr_parse_range(payload + layout.code_offset, layout.code_size, PURR_SHELL_ABI_MIN, PURR_SHELL_ABI_VERSION, &sh);
        if (hr == PURR_SHELLHDR_OK) {
            hr = purr_shellhdr_check(payload + layout.code_offset, layout.code_size, &sh, purr_shell_export_names, (uint32_t)purr_shell_export_count,
                                     (const purr_shellhdr_pair_t *)purr_shell_layout, (uint32_t)purr_shell_layout_count, &problem);
        }
        if (hr != PURR_SHELLHDR_OK) {
            ESP_LOGW(log_tag, "%s: %s%s%s", path, purr_shellhdr_result_name(hr), problem != NULL ? ": " : "", problem != NULL ? problem : "");
            load_temp_free(data_offsets);
            load_temp_free(code_offsets);
            load_temp_free(rb);
            return PURR_LOAD_UNTRUSTED;
        }
        if (sh.bss_size > extra) {
            extra = sh.bss_size;
        }
    }
#endif
    /* Round up to a whole number of pages -- esp_mmu_map needs a page-aligned length, and this
     * is also where "too big" gets decided, against the caller's own budget rather than a
     * single hardcoded page. The budget covers the variables too. */
    if (hdr.image_type == PURR_IMG_APP && (hdr.flags & PURR_IMGF_APP_GAME) != 0) {
        max_pages = PURR_GAME_LOAD_MAX_PAGES;         /* a game engine is several hundred KB (plan6.md, full-screen games) */
    }
    uint64_t need = (uint64_t)layout.code_size + extra;
    if (need > (uint64_t)max_pages * CONFIG_MMU_PAGE_SIZE) {
        ESP_LOGW(log_tag, "%s: too big (%u bytes of code, %u of variables, room for %u page(s))", path,
                (unsigned)layout.code_size, (unsigned)extra, (unsigned)max_pages);
        load_temp_free(data_offsets);
        load_temp_free(code_offsets);
        load_temp_free(rb);
        return PURR_LOAD_UNTRUSTED;
    }
    uint32_t want = (uint32_t)((need + CONFIG_MMU_PAGE_SIZE - 1) / CONFIG_MMU_PAGE_SIZE) * CONFIG_MMU_PAGE_SIZE;
    /* Only the pages that hold code are mapped executable: the variables' own pages stay data (nothing calls into them). */
    const uint32_t code_want = (layout.code_size + CONFIG_MMU_PAGE_SIZE - 1) / CONFIG_MMU_PAGE_SIZE * CONFIG_MMU_PAGE_SIZE;
    purr_heap_step(path);
    const int internal = heap_caps_get_total_size(MALLOC_CAP_SPIRAM) == 0;      /* no PSRAM on this board: the module lives in internal RAM (see module_unmap) */
    uint8_t *databuf;
    if (internal) {
        want = (layout.code_size + extra + 15u) & ~15u;                         /* no mapping, so no whole pages: just the bytes (the page budget above still caps the size) */
        /* Only the part of the internal RAM that is both data and instruction memory can run code. The allocator may hand out the data-only chunk first (on this board it is the
         * largest block): keep what it gives that cannot run code, ask again, and give those blocks back afterwards, so the next answer is a block that can. */
        void *held[4];
        int nheld = 0;
        databuf = NULL;
        for (int attempt = 0; attempt < 5; attempt++) {
            uint8_t *b = heap_caps_aligned_alloc(16, want, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
            if (b == NULL) {
                break;
            }
            if (esp_ptr_in_diram_dram(b)) {
                databuf = b;
                break;
            }
            if (nheld < 4) {
                held[nheld++] = b;
            } else {
                free(b);
                break;
            }
        }
        while (nheld > 0) {
            free(held[--nheld]);
        }
    } else {
        /* The heap keeps a few bytes of its own in front of every block, so a block of exactly whole pages leaves the next module unable to
         * start on the next page: it skipped one, 64 KB lost after each module, until a game found no 4 MB block. */
        if (need + LOAD_PAGE_SLACK <= want) {
            want -= LOAD_PAGE_SLACK;
        }
        databuf = heap_caps_aligned_alloc(CONFIG_MMU_PAGE_SIZE, want, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    }
    if (databuf == NULL) {
        if (internal) {
            ESP_LOGW(log_tag, "%s: no internal RAM for %u bytes (largest free block %u)", path, (unsigned)want, (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
        }
        load_temp_free(data_offsets);
        load_temp_free(code_offsets);
        load_temp_free(rb);
        return PURR_LOAD_TRANSIENT;
    }
    memset(databuf, 0, want);
    memcpy(databuf, payload + layout.code_offset, layout.code_size);
    purr_heap_step("loader: copied the module in");

    /* Data relocations only need databuf's own address, available immediately. */
    purr_reloc_result_t rr = purr_relocate(databuf, want, data_offsets, layout.data_reloc_count,
                                          (uint32_t)(uintptr_t)databuf);
    purr_heap_step("loader: data relocations done");
    load_temp_free(data_offsets);
    if (rr != PURR_RELOC_OK) {
        ESP_LOGW(log_tag, "%s: data relocation failed: %s", path, purr_reloc_result_name(rr));
        load_temp_free(code_offsets);
        load_temp_free(rb);
        free(databuf);
        return PURR_LOAD_UNTRUSTED;
    }

    /* Code relocations need the executable alias's address, which only exists after mapping. */
    esp_err_t ee = ESP_OK;
    esp_paddr_t paddr = 0;
    mmu_target_t target = 0;
    void *exec_ptr = NULL;
    if (internal) {
        exec_ptr = esp_ptr_diram_dram_to_iram(databuf);                         /* the same bytes, seen as instructions: nothing to map */
    } else {
        ee = esp_cache_msync(databuf, want, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
        if (ee == ESP_OK) ee = esp_mmu_vaddr_to_paddr(databuf, &paddr, &target);
        if (ee == ESP_OK) {
            ee = esp_mmu_map(paddr, code_want, MMU_TARGET_PSRAM0, MMU_MEM_CAP_EXEC | MMU_MEM_CAP_READ,
                             ESP_MMU_MMAP_FLAG_PADDR_SHARED, &exec_ptr);
        }
    }
    if (ee != ESP_OK) {
        ESP_LOGW(log_tag, "%s: PSRAM exec mapping failed: %s", path, esp_err_to_name(ee));
        load_temp_free(code_offsets);
        load_temp_free(rb);
        free(databuf);
        return PURR_LOAD_TRANSIENT;
    }

    rr = purr_relocate(databuf, want, code_offsets, layout.code_reloc_count,
                       (uint32_t)(uintptr_t)exec_ptr);
    purr_heap_step("loader: code relocations done");
    load_temp_free(code_offsets);
    load_temp_free(rb);
    if (rr != PURR_RELOC_OK) {
        ESP_LOGW(log_tag, "%s: code relocation failed: %s", path, purr_reloc_result_name(rr));
        module_unmap(exec_ptr);
        free(databuf);
        return PURR_LOAD_UNTRUSTED;
    }
#if CONFIG_PURR_PROFILE_FULL
    if (expected_subtype == PURR_MOD_SHELL) {                               /* the real address of every OS name the shell uses, over the placeholders the linker left */
        purr_shellhdr_result_t hr = purr_shellhdr_patch(databuf, layout.code_size, &sh, purr_shell_export_names, (uint32_t)purr_shell_export_count, purr_shell_exports);
        if (hr != PURR_SHELLHDR_OK) {
            ESP_LOGW(log_tag, "%s: %s", path, purr_shellhdr_result_name(hr));
            module_unmap(exec_ptr);
            free(databuf);
            return PURR_LOAD_UNTRUSTED;
        }
    }
#endif

    ee = internal ? ESP_OK : esp_cache_msync(databuf, want, ESP_CACHE_MSYNC_FLAG_DIR_C2M);      /* internal RAM has no cache to flush */
    if (ee == ESP_OK && !internal) {
        ee = esp_cache_msync(exec_ptr, code_want,
                            ESP_CACHE_MSYNC_FLAG_DIR_M2C | ESP_CACHE_MSYNC_FLAG_TYPE_INST | ESP_CACHE_MSYNC_FLAG_INVALIDATE);
    }
    if (ee != ESP_OK) {
        ESP_LOGW(log_tag, "%s: post-relocation cache sync failed: %s", path, esp_err_to_name(ee));
        module_unmap(exec_ptr);
        free(databuf);
        return PURR_LOAD_TRANSIENT;
    }

#if CONFIG_PURR_PROFILE_FULL
    if (expected_subtype == PURR_MOD_SHELL) {
        s_shell_pack = sh.pack_size != 0 ? databuf + sh.pack_offset : NULL;     /* readable through the data alias, and it stays: a shell is never unloaded */
        s_shell_pack_size = sh.pack_size;
    }
#endif
#if CONFIG_PURR_TEST_DEBUG
    ESP_LOGI("loadprof", "%s: cfg+keybag %ld us, verify %ld us, rest %ld us (%u bytes)", path, (long)(prof_t1 - prof_t0), (long)(prof_t2 - prof_t1),
             (long)(esp_timer_get_time() - prof_t2), (unsigned)len);
#endif
    *out_databuf = databuf;
    *out_exec_ptr = exec_ptr;
    *out_entry_offset = layout.entry_offset;
    if (out_exec_len != NULL) {
        *out_exec_len = internal ? want : code_want;          /* what the executable view covers, for the pointer rule */
    }
    return PURR_LOAD_OK;
}

static purr_load_result_t load_relocatable_file_ex(const char *path, const char *log_tag,
                                                   uint32_t read_cap, uint32_t max_pages,
                                                   uint8_t expected_image_type,
                                                   uint8_t **out_databuf, void **out_exec_ptr,
                                                   uint32_t *out_entry_offset, uint32_t *out_exec_len, purr_catrt_pkg_t *pkg)
{
    /* The buffer only has to hold this file: on a board whose heap is in pieces (the Heltec node) a buffer of the largest file's size may find no block, and a small file needs a small one. */
    int is_dir = 0;
    uint32_t fsize = 0;
    if (purr_fs_stat(&s_fs, path, &is_dir, &fsize) == 0 && !is_dir && fsize > 0 && fsize + 64u < read_cap) {
        read_cap = fsize + 64u;
    }
    SCRATCH_GUARD(s_scan_lock);                     /* the work buffer is the file being loaded until the load is over */
    uint8_t *rb = NULL;
    if (heap_caps_get_total_size(MALLOC_CAP_SPIRAM) > 0 && read_cap <= APP_SCRATCH_CAP) {
        rb = scan_scratch();
    }
    if (rb == NULL) {
        rb = malloc(read_cap);
    }
    if (rb == NULL) {
        return PURR_LOAD_TRANSIENT;
    }
    appinstall_read_ctx_t rc = {rb, read_cap, 0};
    if (purr_fs_read(&s_fs, path, appinstall_accumulate, &rc) < 0) {
        load_temp_free(rb);
        return PURR_LOAD_TRANSIENT;
    }
    if (rb == s_scan_scratch) {
        s_load_next = rb + ((rc.len + 3u) & ~(size_t)3u);
        s_load_end = rb + APP_SCRATCH_CAP;
    }
    purr_load_result_t r = load_relocatable_image_ex(rb, rc.len, path, log_tag, max_pages, expected_image_type, -1, out_databuf,
                                                     out_exec_ptr, out_entry_offset, out_exec_len, pkg);
    s_load_next = s_load_end = NULL;
    return r;
}

static purr_load_result_t load_relocatable_file(const char *path, const char *log_tag,
                                                uint32_t read_cap, uint32_t max_pages,
                                                uint8_t expected_image_type,
                                                uint8_t **out_databuf, void **out_exec_ptr,
                                                uint32_t *out_entry_offset, uint32_t *out_exec_len)
{
    return load_relocatable_file_ex(path, log_tag, read_cap, max_pages, expected_image_type, out_databuf, out_exec_ptr, out_entry_offset, out_exec_len, NULL);
}

#if CONFIG_PURR_PROFILE_FULL
/* A shell's own budget, apart from the modules': eight 64 KB pages and a 1 MB read buffer (plan7.md). The Windows 10 Mobile shell is about 37 KB with its bss. */
#define PURR_SHELL_LOAD_MAX_PAGES 8
#define PURR_SHELL_READ_CAP (1024 * 1024)

/* A shell file is large (hundreds of KB with its pictures) and the root file system has no lock: another task using it during a long read can leave wrong bytes in what
 * this read returns, without any error. So the payload hash is checked as soon as the bytes are in memory, and a file that does not match is read again (up to three
 * times) before it is called damaged. A retry is logged: seeing it means something else was using the file system. Returns the buffer (len set), or NULL. */
static int shell_payload_hash_ok(const uint8_t *rb, size_t len)
{
    purr_image_header_t hdr;
    uint8_t d[PURR_SHA256_LEN];
    if (len < sizeof(hdr)) {
        return 0;
    }
    memcpy(&hdr, rb, sizeof(hdr));
    if ((uint64_t)hdr.payload_offset + hdr.payload_size > len) {
        return 0;
    }
    purr_sha256(rb + hdr.payload_offset, hdr.payload_size, d);
    return memcmp(d, hdr.payload_sha256, PURR_SHA256_LEN) == 0;
}

static uint8_t *read_shell_file(const char *path, uint32_t cap, size_t *len)
{
    for (int attempt = 1; attempt <= 3; attempt++) {
        uint8_t *rb = malloc(cap);
        if (rb == NULL) {
            return NULL;
        }
        appinstall_read_ctx_t rc = {rb, cap, 0};
        if (purr_fs_read(&s_fs, path, appinstall_accumulate, &rc) >= 0 && shell_payload_hash_ok(rb, rc.len)) {
            if (attempt > 1) {
                ESP_LOGW("shell", "%s: the first %d read(s) did not match the file's own hash; read again (something else was using the file system)", path, attempt - 1);
            }
            *len = rc.len;
            return rb;
        }
        free(rb);
        vTaskDelay(pdMS_TO_TICKS(50));                  /* let whatever else is using the file system finish */
    }
    return NULL;
}

/* The picture pack the loaded shell carries inside itself, if it has one: 0 and its address and size, else -1. Valid for the rest of the boot. */
int purr_shell_module_pack(const uint8_t **pack, uint32_t *size)
{
    if (s_shell_pack == NULL || s_shell_pack_size == 0) {
        return -1;
    }
    *pack = s_shell_pack;
    *size = s_shell_pack_size;
    return 0;
}

/* Is this shell file signed by a key this device trusts for shells? The same verification the loader does (key bag, role, revoked keys), nothing more: a shell has no
 * unsigned or "vouched by a repository" way in, whatever the settings say (it is native code that owns the screen). */
static int shell_image_trusted(const uint8_t *rb, size_t len)
{
    purr_cfg_t cfg;
    purr_flash_t fl;
    if (purr_cfgstore_open(&fl) != 0 || purr_cfg_load(&fl, &cfg, NULL) < 0) {
        purr_cfg_defaults(&cfg);
    }
    purr_cfg_t view;
    os_cfg_view(&cfg, &view);
    purr_keybag_t bag;
    purr_keybag_build(&bag, purr_default_keys, purr_default_keys_count, &view);
    purr_verify_env_t env = {.chip_id = NET_INSTALL_CHIP, .bag = &bag, .crypto = &purr_crypto_mbedtls};
    purr_mem_read_ctx_t mrc = {(uint8_t *)rb, len};
    purr_image_header_t hdr;
    return purr_image_verify(&env, purr_mem_read, &mrc, len, &hdr) == PURR_V_OK && hdr.image_type == PURR_IMG_MODULE && PURR_FLAGS_SUBTYPE(hdr.flags) == PURR_MOD_SHELL;
}

/* The same check on a theme's bytes: its signature by a key that may sign a shell, then its header against this kernel. `label` is for the log. */
static int shell_bytes_check(const uint8_t *rb, uint32_t len, const char *label, char *built_for, size_t cap)
{
    int res = PURR_SHELL_CHECK_BAD;
    purr_image_header_t hdr;
    if (len >= sizeof(hdr) && shell_image_trusted(rb, len)) {
        memcpy(&hdr, rb, sizeof(hdr));
        purr_module_layout_t layout;
        if (hdr.image_type == PURR_IMG_MODULE && PURR_FLAGS_SUBTYPE(hdr.flags) == PURR_MOD_SHELL && (uint64_t)hdr.payload_offset + hdr.payload_size <= len &&
            purr_module_parse_layout(rb + hdr.payload_offset, hdr.payload_size, &layout) == PURR_MOD_LAYOUT_OK) {
            const uint8_t *code = rb + hdr.payload_offset + layout.code_offset;
            purr_shellhdr_t sh;
            const char *problem = NULL;
            purr_shellhdr_result_t hr = purr_shellhdr_parse_range(code, layout.code_size, PURR_SHELL_ABI_MIN, PURR_SHELL_ABI_VERSION, &sh);
            if (hr == PURR_SHELLHDR_OK) {
                if (built_for != NULL) {
                    snprintf(built_for, cap, "%s", sh.built_for);
                }
                hr = purr_shellhdr_check(code, layout.code_size, &sh, purr_shell_export_names, (uint32_t)purr_shell_export_count,
                                         (const purr_shellhdr_pair_t *)purr_shell_layout, (uint32_t)purr_shell_layout_count, &problem);
            }
            if (hr == PURR_SHELLHDR_OK) {
                res = PURR_SHELL_CHECK_OK;
            } else if (hr == PURR_SHELLHDR_NEEDS_NEWER || hr == PURR_SHELLHDR_LAYOUT_MISMATCH || hr == PURR_SHELLHDR_BAD_ABI) {
                ESP_LOGW("shell", "%s: %s%s%s", label, purr_shellhdr_result_name(hr), problem != NULL ? ": " : "", problem != NULL ? problem : "");
                res = PURR_SHELL_CHECK_INCOMPATIBLE;
            }
        }
    }
    return res;
}

/* Is the installed shell /ui/shells/<id>/shell.cat compatible with this kernel? Reads the file and reads its header: every OS name it uses must exist here, and every
 * layout fact it carries must match (purr_shell_layout.def). purr_shell_module_load() repeats all of it. Returns
 * PURR_SHELL_CHECK_OK, PURR_SHELL_CHECK_INCOMPATIBLE (a newer kernel or an updated shell would fix it) or PURR_SHELL_CHECK_BAD (missing, unreadable, not a shell, damaged,
 * or not signed by a key this device trusts for shells: the signature is checked here too, so Settings and the Store can say so before the shell is chosen).
 * built_for (when not NULL) gets the kernel version the shell was built for. */
int purr_shell_module_check(const char *id, char *built_for, size_t cap)
{
    if (built_for != NULL && cap > 0) {
        built_for[0] = '\0';
    }
    char path[64];
    snprintf(path, sizeof(path), "/ui/shells/%s/shell.cat", id);
    int is_dir = 0;
    uint32_t file_size = 0;
    if (purr_fs_stat(&s_fs, path, &is_dir, &file_size) != 0 || is_dir || file_size == 0 || file_size > PURR_SHELL_READ_CAP) {
        return PURR_SHELL_CHECK_BAD;
    }
    size_t flen = 0;
    uint8_t *rb = read_shell_file(path, file_size, &flen);
    if (rb == NULL) {
        return PURR_SHELL_CHECK_BAD;
    }
    int res = shell_bytes_check(rb, (uint32_t)flen, path, built_for, cap);
    free(rb);
    return res;
}

/* Loads /ui/shells/<id>/shell.cat: verifies it (a trusted key whose role may sign a shell, the shell subtype, a header for this ABI), relocates it, writes the real
 * addresses of the OS names over its placeholders, maps it executable and calls its entry point. Returns its ops table, or NULL (and says why in the log). A shell stays
 * loaded for the life of the boot: there is no unloading, a different choice takes effect at the next start. */
const purr_shell_ops_t *purr_shell_module_load(const char *id)
{
    char path[64];
    snprintf(path, sizeof(path), "/ui/shells/%s/shell.cat", id);
    int is_dir = 0;
    uint32_t file_size = 0;
    if (purr_fs_stat(&s_fs, path, &is_dir, &file_size) != 0 || is_dir || file_size == 0 || file_size > PURR_SHELL_READ_CAP) {
        ESP_LOGW("shell", "%s: missing or not a usable size", path);
        return NULL;
    }
    size_t flen = 0;
    uint8_t *rb = read_shell_file(path, file_size, &flen);
    if (rb == NULL) {
        ESP_LOGW("shell", "%s: could not be read, or does not match its own hash", path);
        return NULL;
    }
    appinstall_read_ctx_t rc = {rb, file_size, (uint32_t)flen};
    uint8_t *databuf;
    void *exec_ptr;
    uint32_t entry_offset;
    if (load_relocatable_image_ex(rb, rc.len, path, "shell", PURR_SHELL_LOAD_MAX_PAGES, PURR_IMG_MODULE, PURR_MOD_SHELL, &databuf, &exec_ptr, &entry_offset, NULL, NULL) != PURR_LOAD_OK) {
        return NULL;
    }
    purr_shell_module_main_t entry = (purr_shell_module_main_t)((uint8_t *)exec_ptr + entry_offset);
    const purr_shell_ops_t *ops = entry();
    if (ops == NULL || ops->size < sizeof(purr_shell_ops_t) || ops->abi_version < PURR_SHELL_ABI_MIN || ops->abi_version > PURR_SHELL_ABI_VERSION || ops->start == NULL || ops->id == NULL) {
        ESP_LOGW("shell", "%s: the entry point gave no usable ops table", path);
        module_unmap(exec_ptr);
        free(databuf);
        return NULL;
    }
    return ops;
}

/* ---------------------------------------------------------------- themes and drivers from a paired device (purr_share_rx.c)
 *
 * A shared theme or driver is taken only with a real signature by a key whose role may sign it (developer mode's "unsigned" way in does not apply here), for this
 * chip, from an administrator's yes, and never older than the one installed. */

static int share_name_ok(const char *name, size_t max)
{
    size_t n = strlen(name);
    if (n == 0 || n > max) {
        return 0;
    }
    for (size_t i = 0; i < n; i++) {
        char c = name[i];
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-')) {
            return 0;
        }
    }
    return 1;
}

static int share_verify(const uint8_t *data, uint32_t len, purr_image_header_t *hdr, uint8_t *role)
{
    purr_cfg_t cfg;
    purr_flash_t fl;
    if (purr_cfgstore_open(&fl) != 0 || purr_cfg_load(&fl, &cfg, NULL) < 0) {
        purr_cfg_defaults(&cfg);
    }
    purr_cfg_t view;
    os_cfg_view(&cfg, &view);
    static EXT_RAM_BSS_ATTR purr_keybag_t bag;
    purr_keybag_build(&bag, purr_default_keys, purr_default_keys_count, &view);
    purr_verify_env_t env = {.chip_id = NET_INSTALL_CHIP, .bag = &bag, .crypto = &purr_crypto_mbedtls};
    purr_mem_read_ctx_t mrc = {(uint8_t *)data, len};
    if (purr_image_verify(&env, purr_mem_read, &mrc, len, hdr) != PURR_V_OK) {
        return -1;
    }
    const purr_key_t *key = purr_keybag_find(&bag, hdr->key_id);
    *role = key != NULL ? key->role : PURR_ROLE_NONE;
    return 0;
}

static void share_path(uint8_t kind, const char *name, char *path, size_t cap)
{
    if (kind == PURR_SHARE_KIND_THEME) {
        snprintf(path, cap, "/ui/shells/%s/shell.cat", name);
    } else {
        snprintf(path, cap, PURR_DRIVERS_DIR "/%s.cat", name);
    }
}

/* 1 when `path` holds a newer version than `version`. */
static int share_is_older(const char *path, const char *version)
{
    int is_dir = 0;
    uint32_t size = 0;
    if (purr_fs_stat(&s_fs, path, &is_dir, &size) != 0 || is_dir || size < sizeof(purr_image_header_t) || size > PURR_SHELL_READ_CAP) {
        return 0;
    }
    size_t flen = 0;
    uint8_t *rb = read_shell_file(path, size, &flen);
    if (rb == NULL) {
        return 0;
    }
    purr_image_header_t h;
    memcpy(&h, rb, sizeof(h));
    free(rb);
    uint32_t have = 0, got = 0;
    return flen >= sizeof(h) && h.magic == PURR_IMAGE_MAGIC && purr_version_parse(h.version, sizeof(h.version), &have) == 0 &&
           purr_version_parse(version, strlen(version), &got) == 0 && got < have;
}

/* A driver the firmware brings itself (built in, or in the drivers partition), by file name or by the package's own name. The boot guard never sets those aside after
 * a crash (without the display or the input there is nothing to show), so another device may not hand one over: they arrive with signed system updates. */
static int pack_has_name_cb(void *vctx, const char *file, const uint8_t *cat, uint32_t len)
{
    (void)file;
    purr_image_header_t h;
    if (len < sizeof(h)) {
        return 0;
    }
    memcpy(&h, cat, sizeof(h));
    return strncmp(h.name, (const char *)vctx, PURR_NAME_LEN) == 0;
}

static int firmware_own_driver(const char *name)
{
    char file[PURR_NAME_LEN + 8], want[PURR_NAME_LEN + 1] = {0};
    snprintf(file, sizeof(file), "%s.cat", name);
    strncpy(want, name, PURR_NAME_LEN);
    return builtin_driver_file(file) || purr_drvpart_each(pack_has_name_cb, want) > 0;
}

int purr_share_check(uint8_t kind, const uint8_t *data, uint32_t len, purr_app_entry_t *out, char *why, size_t cap)
{
    if (purr_share_kind_of(data, len) != kind) {
        snprintf(why, cap, "it is not what was offered");
        return -1;
    }
    if (kind == PURR_SHARE_KIND_APP) {
        return purr_apps_check_shared(data, len, out, why, cap);
    }
    if (!purr_fs_mounted(&s_fs) || !is_admin()) {
        snprintf(why, cap, "only an administrator can install that");
        return -1;
    }
    purr_image_header_t hdr;
    uint8_t role = PURR_ROLE_NONE;
    if (share_verify(data, len, &hdr, &role) != 0) {
        snprintf(why, cap, "not signed by a key this device trusts, or not for this chip");
        return -1;
    }
    memset(out, 0, sizeof(*out));
    memcpy(out->name, hdr.name, sizeof(out->name) - 1);
    memcpy(out->version, hdr.version, sizeof(out->version) - 1);
    out->size = len;
    out->signer_role = role;
    out->verified = 1;
    if (!share_name_ok(out->name, kind == PURR_SHARE_KIND_THEME ? 23 : 31)) {
        snprintf(why, cap, "its name cannot be used");
        return -1;
    }
    if (kind == PURR_SHARE_KIND_THEME) {
        char built_for[24] = "";
        int chk = shell_bytes_check(data, len, out->name, built_for, sizeof(built_for));
        if (chk != PURR_SHELL_CHECK_OK) {
            snprintf(why, cap, chk == PURR_SHELL_CHECK_INCOMPATIBLE ? "that theme is for another system version (%s)" : "that theme is damaged%s",
                     chk == PURR_SHELL_CHECK_INCOMPATIBLE ? built_for : "");
            return -1;
        }
    }
    if (kind == PURR_SHARE_KIND_DRIVER && firmware_own_driver(out->name)) {
        snprintf(why, cap, "that driver comes only with system updates");
        return -1;
    }
    char path[72];
    share_path(kind, out->name, path, sizeof(path));
    if (share_is_older(path, out->version)) {
        snprintf(why, cap, "it is older than the one installed");
        return -1;
    }
    return 0;
}

/* shell.conf is what Settings lists. A name or skin already there (the Store writes a nicer one) is kept; the version follows the module. */
static void share_theme_conf(const char *name, const char *version, const char *from)
{
    char path[64], title[64] = "", skin[16] = "w10m", text[220];
    snprintf(path, sizeof(path), "/ui/shells/%s/shell.conf", name);
    int is_dir = 0;
    uint32_t size = 0;
    size_t n = 0;
    uint8_t *old = purr_fs_stat(&s_fs, path, &is_dir, &size) == 0 && !is_dir && size > 0 && size < 512 ? read_shell_file(path, size + 1, &n) : NULL;
    if (old != NULL) {
        old[n < size ? n : size] = '\0';
        char *save = NULL;
        for (char *line = strtok_r((char *)old, "\n", &save); line != NULL; line = strtok_r(NULL, "\n", &save)) {
            if (strncmp(line, "name=", 5) == 0) {
                snprintf(title, sizeof(title), "%s", line + 5);
            } else if (strncmp(line, "skin=", 5) == 0) {
                snprintf(skin, sizeof(skin), "%s", line + 5);
            }
        }
        free(old);
    }
    if (title[0] == '\0') {
        snprintf(title, sizeof(title), "%s", name);
        title[0] = (char)toupper((unsigned char)title[0]);
    }
    char who[40];
    snprintf(who, sizeof(who), "%s", from);
    for (char *c = who; *c; c++) {
        if ((unsigned char)*c < 32) {
            *c = ' ';
        }
    }
    int len = snprintf(text, sizeof(text), "name=%s\nauthor=%s\nversion=%s\nskin=%s\n", title, who, version, skin);
    purr_fs_write(&s_fs, path, text, (size_t)len);
}

int purr_share_install(uint8_t kind, const uint8_t *data, uint32_t len, const char *from, char *why, size_t cap)
{
    if (kind == PURR_SHARE_KIND_APP) {
        return purr_apps_install_shared(data, len, why, cap);
    }
    purr_app_entry_t info;
    if (purr_share_check(kind, data, len, &info, why, cap) != 0) {       /* again: a person may have taken a while to answer */
        return -1;
    }
    char path[72], tmp[80], bak[80], dir[48];
    share_path(kind, info.name, path, sizeof(path));
    snprintf(tmp, sizeof(tmp), "%s.new", path);
    snprintf(bak, sizeof(bak), "%s.bak", path);
    if (kind == PURR_SHARE_KIND_THEME) {
        purr_fs_mkdir(&s_fs, "/ui");
        purr_fs_mkdir(&s_fs, "/ui/shells");
        snprintf(dir, sizeof(dir), "/ui/shells/%s", info.name);
        purr_fs_mkdir(&s_fs, dir);
    } else {
        purr_fs_mkdir(&s_fs, "/boot");
        purr_fs_mkdir(&s_fs, PURR_DRIVERS_DIR);
    }
    if (purr_fs_write(&s_fs, tmp, data, len) != 0) {
        purr_fs_remove(&s_fs, tmp);
        snprintf(why, cap, "could not write it (is storage full?)");
        return -1;
    }
    purr_fs_remove(&s_fs, bak);
    int had = purr_fs_rename(&s_fs, path, bak) == 0;                    /* the one replaced is kept beside it */
    if (purr_fs_rename(&s_fs, tmp, path) != 0) {
        if (had) {
            purr_fs_rename(&s_fs, bak, path);
        }
        snprintf(why, cap, "could not put it in place");
        return -1;
    }
    if (kind == PURR_SHARE_KIND_THEME) {
        char good[64];
        snprintf(good, sizeof(good), "/ui/shells/%s/good.conf", info.name);
        purr_fs_remove(&s_fs, good);                                    /* not known good until it has started once */
        share_theme_conf(info.name, info.version, from);
    }
    return 0;
}
#endif

/* One page each, same as before this function was pulled out of load_one_module_file()/
 * load_one_kernelmod_file() -- a future CoreOS loader (PurrOS/SPEC.md section 6) is the reason
 * load_relocatable_file() takes a page budget at all, but neither existing caller needs more
 * than it always has. */
#define PURR_MODULE_LOAD_MAX_PAGES 1
#define PURR_KERNELMOD_LOAD_MAX_PAGES 1

/* An app's code and variables (.bss) together, in 64 KB pages: purrstrap's `modules build` refuses an app over this. */
#define PURR_APP_LOAD_MAX_PAGES 4              /* code and variables together: Meshtastic is 53 KB of code and 25 KB of variables */

/* purr_app_env_t's console_print has no cli/handle of its own (purr_app_abi.h's reasoning:
 * the whole run is synchronous on the calling task), so the cli it should write to is
 * stashed here for the duration of one app_run() call instead. Not safe across concurrent
 * calls -- there is only ever one instance running at a time in this minimal runtime, so
 * there is no concurrency to be unsafe against yet; revisit the moment a second one exists. */
static purr_cli_t *s_apprt_cli;

static void apprt_console_print(const char *s)
{
    if (s_apprt_cli != NULL) {
        purr_cli_puts(s_apprt_cli, s);
    }
}

static int kernel_table_app_run(purr_cli_t *cli, const char *name)
{
    if (!need_fs(cli)) return 1;
    char root[64];
    user_apps_root(root, sizeof(root), purr_login_current()->name);
    char path[96];
    snprintf(path, sizeof(path), "%s/%s/package.cat", root, name);

    uint8_t *databuf;
    void *exec_ptr;
    uint32_t entry_offset;
    purr_load_result_t r = load_relocatable_file(path, "apprt", APP_SCRATCH_CAP,
                                                 PURR_APP_LOAD_MAX_PAGES, PURR_IMG_APP,
                                                 &databuf, &exec_ptr, &entry_offset, NULL);
    if (r != PURR_LOAD_OK) {
        purr_cli_printf(cli, "run: no such app '%s', or it failed to load\n", name);
        return 1;
    }

    purr_app_entry_fn entry = (purr_app_entry_fn)((uint8_t *)exec_ptr + entry_offset);
    const purr_app_table_t *table = entry();
    if (table == NULL || table->abi_version != PURR_APP_ABI_VERSION || table->on_create == NULL) {
        purr_cli_printf(cli, "run: '%s' is not compatible with this runtime\n", name);
        module_unmap(exec_ptr);
        free(databuf);
        return 1;
    }

    /* Minimal-first (AppRuntime/SPEC.md section 1): no event loop, no sched catcall, no
     * foreground/background state -- the whole "run" is on_create(), then an immediate
     * on_destroy(). Enough to prove the real pipeline (load, relocate, call, lifecycle) end
     * to end before any multitasking is built. */
    purr_app_env_t env = {.console_print = apprt_console_print};
    s_apprt_cli = cli;
    int cr = table->on_create(&env, NULL, 0);
    purr_cli_printf(cli, "%s: on_create returned %d\n", name, cr);
    if (table->on_destroy != NULL) {
        table->on_destroy(PURR_APP_DESTROY_NORMAL);
    }
    s_apprt_cli = NULL;

    module_unmap(exec_ptr);
    free(databuf);
    return 0;
}

/* ---------------------------------------------------------------- app runtime platform (plan6.md)
 * What purr_catrt.c runs on: loading a signed .cat, saved state, the console, and a few files.
 *
 * An app that is not signed by a trusted key never runs. load_relocatable_file() runs
 * purr_image_verify() first, which needs a key id, a role that may sign an app, the payload hash
 * and the signature to all check out, whatever the secure mode is (the mode only decides the
 * version floor), so an unsigned or altered app comes back PURR_LOAD_UNTRUSTED and is refused here
 * before a byte of it is relocated or called. */

typedef struct {
    uint8_t *databuf;
    void *exec_ptr;
    size_t len;                       /* the size of the image's block (what the allocator gave: code and variables), for the pointer rule */
    size_t code_len;                  /* the mapped executable view of it */
    purr_catrt_pkg_t pkg;             /* who signed it and what it declares */
} catrt_loaded_t;

static int catrt_try_load(const char *path, const purr_app_table_t **table, void **handle)
{
    uint8_t *databuf;
    void *exec_ptr;
    uint32_t entry_offset;
    uint32_t exec_len = 0;
    purr_catrt_pkg_t pkg = {0};
    purr_load_result_t r = load_relocatable_file_ex(path, "apprt", APP_SCRATCH_CAP,
                                                    PURR_APP_LOAD_MAX_PAGES, PURR_IMG_APP, &databuf,
                                                    &exec_ptr, &entry_offset, &exec_len, &pkg);
    if (r == PURR_LOAD_UNTRUSTED) {
        ESP_LOGW("apprt", "%s: refused (not signed by a trusted key, or altered)", path);
        return PURR_RT_HOST_UNTRUSTED;
    }
    if (r == PURR_LOAD_BLOCKED) {
        return PURR_RT_HOST_BLOCKED;
    }
    if (r != PURR_LOAD_OK) {
        return -1;
    }
    purr_app_entry_fn entry = (purr_app_entry_fn)((uint8_t *)exec_ptr + entry_offset);
    const purr_app_table_t *t = entry();
    if (t == NULL || t->on_create == NULL ||
        (t->abi_version != PURR_APP_ABI_VERSION && t->abi_version != PURR_APP_ABI_VERSION_2 && t->abi_version != PURR_APP_ABI_VERSION_3)) {
        ESP_LOGW("apprt", "%s: not compatible with this runtime", path);
        module_unmap(exec_ptr);
        free(databuf);
        return -1;
    }
    catrt_loaded_t *l = malloc(sizeof(*l));
    if (l == NULL) {
        module_unmap(exec_ptr);
        free(databuf);
        return -1;
    }
    l->databuf = databuf;
    l->exec_ptr = exec_ptr;
    l->len = heap_caps_get_allocated_size(databuf);
    l->code_len = exec_len;
    l->pkg = pkg;
    *table = t;
    *handle = l;
    return 0;
}

/* A user's own copy of an app wins over the system one, and a refused user copy is not quietly
 * replaced by the system one: there is no fallback past a refusal. */
static int catrt_platform_load(const char *name, const purr_app_table_t **table, void **handle)
{
    if (name == NULL || name[0] == '\0' || strchr(name, '/') != NULL || strstr(name, "..") != NULL) {
        return -1;
    }
    char path[112];
    const purr_user_t *u = purr_login_current();
    if (u != NULL && u->name[0] != '\0' && purr_security_dev_active()) {
        /* the developer folder wins while developer mode is on, so a build under test can stand in for an
         * installed app of the same name (the installed one is untouched on disk) */
        snprintf(path, sizeof(path), "/home/%s/devapps/%s/package.cat", u->name, name);
        int r = catrt_try_load(path, table, handle);
        if (r == 0 || r == PURR_RT_HOST_UNTRUSTED || r == PURR_RT_HOST_BLOCKED) {
            return r;
        }
    }
    if (u != NULL && u->name[0] != '\0') {
        snprintf(path, sizeof(path), "/home/%s/apps/%s/package.cat", u->name, name);
        int r = catrt_try_load(path, table, handle);
        if (r == 0 || r == PURR_RT_HOST_UNTRUSTED || r == PURR_RT_HOST_BLOCKED) {
            return r;
        }
    }
    snprintf(path, sizeof(path), "/apps/%s/package.cat", name);
    return catrt_try_load(path, table, handle);
}

static int catrt_platform_image(void *handle, void **data, size_t *data_len, void **code, size_t *code_len)
{
    const catrt_loaded_t *l = handle;
    if (l == NULL) {
        return -1;
    }
    *data = l->databuf;
    *data_len = l->len;
    *code = l->exec_ptr;
    *code_len = l->code_len;
    return 0;
}

static int catrt_platform_package(void *handle, purr_catrt_pkg_t *out)
{
    const catrt_loaded_t *l = handle;
    if (l == NULL) {
        return -1;
    }
    *out = l->pkg;
    return 0;
}

static void catrt_platform_unload(void *handle)
{
    catrt_loaded_t *l = handle;
    if (l == NULL) {
        return;
    }
    module_unmap(l->exec_ptr);
    free(l->databuf);
    free(l);
}

static void catrt_state_path(char *out, size_t cap, const char *name)
{
    snprintf(out, cap, "/var/state/%s.bin", name);
}

static int catrt_save_state(const char *name, const void *buf, uint32_t len)
{
    purr_fs_mkdir(&s_fs, "/var");
    purr_fs_mkdir(&s_fs, "/var/state");
    char path[64];
    catrt_state_path(path, sizeof(path), name);
    return purr_fs_write(&s_fs, path, buf, len);
}

static int catrt_load_state(const char *name, void *buf, uint32_t cap)
{
    char path[64];
    catrt_state_path(path, sizeof(path), name);
    appinstall_read_ctx_t rc = {buf, cap, 0};
    if (purr_fs_read(&s_fs, path, appinstall_accumulate, &rc) < 0) {
        return 0;                               /* nothing saved (or too big to hand back) */
    }
    return (int)rc.len;
}

static void catrt_console_write(const char *buf, size_t len)
{
    for (size_t i = 0; i < len; i++) {
        purr_console_put(NULL, buf[i]);
    }
    purr_console_flush();
}

static int catrt_read_file(const char *path, char *buf, size_t cap)
{
    if (cap < 2) {
        return -1;
    }
    appinstall_read_ctx_t rc = {(uint8_t *)buf, (uint32_t)cap - 1, 0};
    if (purr_fs_read(&s_fs, path, appinstall_accumulate, &rc) < 0) {
        return -1;
    }
    buf[rc.len] = '\0';
    return (int)rc.len;
}

static int catrt_write_file(const char *path, const void *buf, size_t len)
{
    char dir[96];
    for (size_t i = 1; path[i] != '\0' && i < sizeof(dir) - 1; i++) {
        if (path[i] == '/') {
            memcpy(dir, path, i);
            dir[i] = '\0';
            purr_fs_mkdir(&s_fs, dir);          /* an existing directory is just an ignored error */
        }
    }
    return purr_fs_write(&s_fs, path, buf, (uint32_t)len);
}

static int catrt_file_exists(const char *path)
{
    int is_dir = 0;
    uint32_t size = 0;
    return purr_fs_stat(&s_fs, path, &is_dir, &size) == 0;
}

void purr_catrt_setup(purr_cli_t *cli)
{
    if (!purr_fs_mounted(&s_fs)) {
        return;
    }
    static const purr_catrt_platform_t plat = {
        .load = catrt_platform_load,
        .image = catrt_platform_image,
        .package = catrt_platform_package,
        .unload = catrt_platform_unload,
        .save_state = catrt_save_state,
        .load_state = catrt_load_state,
        .console_write = catrt_console_write,
        .read_file = catrt_read_file,
        .write_file = catrt_write_file,
        .file_exists = catrt_file_exists,
    };
    purr_fs_mkdir(&s_fs, "/apps");
    purr_catrt_storage_init();
    purr_catrt_files_init();
    purr_catrt_net_init();
    purr_catrt_location_init();
#if CONFIG_PURR_PROFILE_FULL
    purr_catrt_msg_init();
#endif
    purr_catrt_devices_init();
    STORE_INIT();
    purr_catrt_power_init();
    purr_netguard_init();                             /* downloads only for who may use the network (D18); the permissions are purr_catrt_power's */
    purr_catrt_media_init();
    purr_catrt_audio_init();
    purr_catrt_radio_init();
#if CONFIG_PURR_BOARD_COLOR_LCD
    purr_catrt_link_init();                 /* the `link` catcall: the Nodes app (plan1.md "Pivot") */
    purr_catrt_settings_init();             /* the `settings` catcall: an app asks for a page of Settings */
#endif
    purr_audit_plat_start();                         /* record what apps do (D22); it only records */
    esp_err_t e = purr_catrt_start(&plat);
    purr_cli_printf(cli, "apps: runtime %s\n", e == ESP_OK ? "up" : "did not start");
}

static module_load_result_t load_one_module_file(const char *path)
{
    uint8_t *databuf;
    void *exec_ptr;
    uint32_t entry_offset;
    purr_load_result_t r = load_relocatable_file(path, "modules", PURR_MODULE_READ_CAP,
                                                 PURR_MODULE_LOAD_MAX_PAGES, PURR_IMG_MODULE,
                                                 &databuf, &exec_ptr, &entry_offset, NULL);
    if (r == PURR_LOAD_TRANSIENT) {
        return MODULE_LOAD_TRANSIENT;
    }
    if (r == PURR_LOAD_UNTRUSTED) {
        return MODULE_LOAD_UNTRUSTED;
    }

    if (s_loaded_module_count >= PURR_MODULE_MAX) {
        ESP_LOGW("modules", "%s: too many modules already loaded", path);
        module_unmap(exec_ptr);
        free(databuf);
        return MODULE_LOAD_TRANSIENT;
    }

    purr_module_entry_fn entry = (purr_module_entry_fn)(uintptr_t)((uint8_t *)exec_ptr + entry_offset);
    const purr_module_table_t *table = entry(&s_core_table);
    if (table == NULL || table->abi_version != PURR_MODULE_ABI_VERSION) {
        ESP_LOGW("modules", "%s: bad module table (abi mismatch or NULL)", path);
        module_unmap(exec_ptr);
        free(databuf);
        return MODULE_LOAD_INCOMPATIBLE;
    }

    s_loaded_modules[s_loaded_module_count].databuf = databuf;
    s_loaded_modules[s_loaded_module_count].table = table;
    s_loaded_module_count++;
    ESP_LOGI("modules", "%s: loaded, %u command(s)", path, (unsigned)table->cmd_count);
    return MODULE_LOAD_OK;
}

/* Where a rejected/incompatible file goes instead of staying in /system forever failing the
 * same way (Modules/SPEC.md section 7.1) -- quarantined, not deleted, so it stays around as
 * evidence of what got rejected and why. */
#define PURR_QUARANTINE_DIR PURR_MODULES_DIR "/.rejected"

static void quarantine_module_file(purr_cli_t *cli, const char *dir, const char *name, const char *why)
{
    purr_fs_mkdir(&s_fs, PURR_QUARANTINE_DIR);   /* idempotent; ignore "already exists" */
    char from[80], to[96];
    snprintf(from, sizeof(from), "%s/%s", dir, name);
    snprintf(to, sizeof(to), "%s/%s", PURR_QUARANTINE_DIR, name);
    if (purr_fs_rename(&s_fs, from, to) == 0) {
        purr_cli_printf(cli, "system: %s %s -- quarantined\n", from, why);
    } else {
        /* Couldn't move it (fs error) -- still say so; it'll be tried again next boot. */
        purr_cli_printf(cli, "system: %s %s -- could not quarantine, will retry next boot\n", from, why);
    }
}

/* The boot-time sweep (Modules/SPEC.md section 7.1): every file directly under `dir` is
 * attempted, same verify-then-load path load_one_module_file() has always used. A file whose
 * own bytes can never pass -- failed verification, or an ABI this core doesn't speak -- is
 * quarantined so it's never retried or silently re-logged every boot. A transient failure
 * (out of memory, a mapping failure) is just logged and left in place: not the file's fault,
 * and it may well load next boot. One bad file never stops the rest from loading. */
static void load_modules_from(purr_cli_t *cli, const char *dir)
{
    module_listing_t l = {.count = 0};
    if (purr_fs_list(&s_fs, dir, collect_module_row, &l) != 0) {
        return; /* no modules folder yet: nothing to load, not an error */
    }
    for (int i = 0; i < l.count; i++) {
        if (l.is_dir[i]) {
            continue;
        }
        size_t n = strlen(l.names[i]);
        if (n < 4 || strcmp(l.names[i] + n - 4, ".cat") != 0) {
            continue;
        }
        char path[80];
        snprintf(path, sizeof(path), "%s/%s", dir, l.names[i]);
#if CONFIG_PURR_VERBOSE_BOOT
        purr_cli_printf(cli, "system: checking %s...\n", path);
#endif
        module_load_result_t r = load_one_module_file(path);
        if (r == MODULE_LOAD_UNTRUSTED) {
            quarantine_module_file(cli, dir, l.names[i], "rejected (failed verification)");
        } else if (r == MODULE_LOAD_INCOMPATIBLE) {
            quarantine_module_file(cli, dir, l.names[i], "incompatible (abi mismatch)");
        } else if (r == MODULE_LOAD_OK) {
#if CONFIG_PURR_VERBOSE_BOOT
            purr_cli_printf(cli, "system: %s verified, loaded (%u command(s))\n", path,
                            (unsigned)s_loaded_modules[s_loaded_module_count - 1].table->cmd_count);
#endif
        } else {
#if CONFIG_PURR_VERBOSE_BOOT
            purr_cli_printf(cli, "system: %s skipped for now (resource issue, will retry next boot)\n", path);
#endif
        }
    }
}

/*
 * load_one_kernelmod_file()/load_kernelmods_from(): the same verify/relocate/map/call
 * pipeline as load_one_module_file()/load_modules_from() above, duplicated rather than
 * parameterized, because the two boundaries they load against are genuinely different types
 * (purr_kernel_table_t vs purr_core_table_t) -- keeping them as separate functions keeps that
 * distinction visible in the code, not just in a comment. /kernelmods is not yet given the
 * same eager quarantine treatment /system got (Modules/SPEC.md section 7.1): this boundary is
 * still a prototype (PurrOS/components/coreos/SPEC.md section 4.1/10), not production, so a
 * failure here is just logged and skipped for now. Hardening it is real future work once a
 * real kernel binary exists.
 */
static int load_one_kernelmod_file(const char *path)
{
    uint8_t *databuf;
    void *exec_ptr;
    uint32_t entry_offset;
    purr_load_result_t r = load_relocatable_file(path, "kernelmods", PURR_MODULE_READ_CAP,
                                                 PURR_KERNELMOD_LOAD_MAX_PAGES, PURR_IMG_MODULE,
                                                 &databuf, &exec_ptr, &entry_offset, NULL);
    if (r != PURR_LOAD_OK) {
        return -1;
    }

    if (s_loaded_kernelmod_count >= PURR_KERNELMOD_MAX) {
        ESP_LOGW("kernelmods", "%s: too many kernelmods already loaded", path);
        module_unmap(exec_ptr);
        free(databuf);
        return -1;
    }

    purr_kernel_module_entry_fn entry =
        (purr_kernel_module_entry_fn)(uintptr_t)((uint8_t *)exec_ptr + entry_offset);
    const purr_kernel_module_table_t *table = entry(&s_kernel_table);
    if (table == NULL || table->abi_version != PURR_KERNEL_TABLE_ABI_VERSION) {
        ESP_LOGW("kernelmods", "%s: bad kernelmod table (abi mismatch or NULL)", path);
        module_unmap(exec_ptr);
        free(databuf);
        return -1;
    }

    s_loaded_kernelmods[s_loaded_kernelmod_count].databuf = databuf;
    s_loaded_kernelmods[s_loaded_kernelmod_count].table = table;
    s_loaded_kernelmod_count++;
    ESP_LOGI("kernelmods", "%s: loaded, %u command(s)", path, (unsigned)table->cmd_count);
    return 0;
}

static void load_kernelmods_from(purr_cli_t *cli, const char *dir)
{
    module_listing_t l = {.count = 0};
    if (purr_fs_list(&s_fs, dir, collect_module_row, &l) != 0) {
        return; /* no kernelmods folder yet: nothing to load, not an error */
    }
    for (int i = 0; i < l.count; i++) {
        if (l.is_dir[i]) {
            continue;
        }
        size_t n = strlen(l.names[i]);
        if (n < 4 || strcmp(l.names[i] + n - 4, ".cat") != 0) {
            continue;
        }
        char path[80];
        snprintf(path, sizeof(path), "%s/%s", dir, l.names[i]);
#if CONFIG_PURR_VERBOSE_BOOT
        purr_cli_printf(cli, "kernelmods: checking %s...\n", path);
#endif
        int r = load_one_kernelmod_file(path);
#if CONFIG_PURR_VERBOSE_BOOT
        if (r == 0) {
            purr_cli_printf(cli, "kernelmods: %s verified, loaded (%u command(s))\n", path,
                            (unsigned)s_loaded_kernelmods[s_loaded_kernelmod_count - 1].table->cmd_count);
        } else {
            purr_cli_printf(cli, "kernelmods: %s rejected or skipped (see serial log)\n", path);
        }
#else
        (void)r;
#endif
    }
}

/* ---------------------------------------------------------------- driver modules
 *
 * First proof of the loadable-driver mechanism (Drivers/SPEC.md section 4, kernel/SPEC.md
 * section 5's "separate driver modules... come later" -- now that the module mechanism itself
 * has long since passed, that condition is met). s_hello_driver_module/load_one_driver_file()
 * below are still the standalone proof -- harmless, touches no real hardware, reachable only
 * via `testdriverload` -- but the mechanism itself is real now: load_drivers_from() further
 * down (purr_modules_setup()'s own call) uses this exact same load_one_driver_file() for the
 * real keyboard, touch (gt911), and display (st7789) modules -- all three now
 * purr_driver_register()'d into actual boot, nothing compiled into purr_kernel.c's static
 * `s_drivers[]` anymore except epd1in54 (a different board's panel). st7789 needed main.c's
 * own hard halt-on-missing-display to move from right after purr_kernel_init() to right after
 * purr_modules_setup() (main.c's own comment on why), since it can only load after the
 * filesystem mounts, unlike the compiled-in version it replaced. */
#if CONFIG_PURR_DEV_COMMANDS
static const uint8_t s_hello_driver_module[] = {
    0x52, 0x52, 0x55, 0x50, 0x01, 0xad, 0x00, 0x09, 0x00, 0x03, 0x02, 0x05,
    0x00, 0x68, 0x65, 0x6c, 0x6c, 0x6f, 0x5f, 0x64, 0x72, 0x69, 0x76, 0x65,
    0x72, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x30, 0x2e, 0x31,
    0x2e, 0x30, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xad, 0x00, 0x00,
    0x00, 0x68, 0x00, 0x00, 0x00, 0x66, 0xee, 0xe8, 0x11, 0x01, 0x00, 0xa8,
    0x40, 0x03, 0xa4, 0xbf, 0x0d, 0xf7, 0xed, 0x52, 0x58, 0x25, 0x75, 0xdb,
    0xbf, 0x78, 0x26, 0x33, 0xc4, 0x19, 0x75, 0x5b, 0x35, 0x7a, 0x33, 0x90,
    0xeb, 0x94, 0x1e, 0x25, 0xd6, 0x1a, 0x2b, 0xd7, 0x40, 0x15, 0x48, 0xcb,
    0x37, 0x5a, 0xed, 0x79, 0xe5, 0xd4, 0x37, 0xa7, 0xbb, 0xeb, 0x24, 0x5f,
    0xfc, 0x99, 0x07, 0x46, 0xc3, 0x2d, 0xbf, 0xc8, 0x2f, 0xd5, 0xdc, 0x33,
    0x13, 0xb3, 0xe5, 0x5d, 0xf4, 0x26, 0xe0, 0xec, 0x02, 0x1a, 0xe6, 0x9c,
    0x26, 0x69, 0xc5, 0x3f, 0x6b, 0x80, 0x73, 0x8e, 0xe7, 0x95, 0x5b, 0xf4,
    0x6a, 0x86, 0x99, 0x73, 0x3c, 0x04, 0x00, 0x00, 0x00, 0x03, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x30, 0x00, 0x00, 0x00, 0x34, 0x00, 0x00,
    0x00, 0x02, 0x00, 0x00, 0x00, 0x38, 0x00, 0x00, 0x00, 0x3c, 0x00, 0x00,
    0x00, 0x30, 0x00, 0x00, 0x00, 0x36, 0x41, 0x00, 0x21, 0xfe, 0xff, 0x1d,
    0xf0, 0x36, 0x41, 0x00, 0x0c, 0x02, 0x29, 0x04, 0x1d, 0xf0, 0x00, 0x00,
    0x00, 0x36, 0x41, 0x00, 0x1d, 0xf0, 0x00, 0x00, 0x00, 0x68, 0x65, 0x6c,
    0x6c, 0x6f, 0x5f, 0x64, 0x72, 0x69, 0x76, 0x65, 0x72, 0x00, 0x00, 0x00,
    0x00, 0x20, 0x00, 0x00, 0x00, 0x20, 0x00, 0x00, 0x00, 0x0c, 0x00, 0x00,
    0x00, 0x18, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x04, 0x00, 0x00,
    0x00,
};
#endif

/* Same verify/relocate/map/call pipeline as load_one_kernelmod_file() above, against the
 * driver boundary (purr_driver_bus_table_t) instead of the kernel-table one. The driver's own
 * bus_abi must match this kernel's bus table, and the pointer is also validated by shape:
 * non-NULL, with a real name/compatible/probe. */
/* The part after the module is mapped: ask it for its driver, and refuse a bad one or one built for another bus table. */
static int driver_from_loaded(const char *path, uint8_t *databuf, void *exec_ptr, uint32_t entry_offset,
                              const purr_driver_t **out_driver)
{
    purr_driver_entry_fn entry =
        (purr_driver_entry_fn)(uintptr_t)((uint8_t *)exec_ptr + entry_offset);
    const purr_driver_t *drv = entry(purr_driver_bus_table());
    if (drv == NULL || drv->name == NULL || drv->compatible == NULL || drv->probe == NULL) {
        ESP_LOGW("drivers", "%s: bad driver (NULL or missing required fields)", path);
        module_unmap(exec_ptr);
        free(databuf);
        return -1;
    }
    if (drv->bus_abi < PURR_DRIVER_BUS_ABI_MIN || drv->bus_abi > PURR_DRIVER_BUS_ABI_VERSION) {
        /* A module built against another bus table calls the wrong slots (a now_us() landing on
         * delay_ms() put the UI task to sleep for 12.8 days, 2026-10-25). Refuse it by name. */
        ESP_LOGE("drivers", "%s: '%s' was built for driver bus ABI %u, this kernel serves %u to %u: "
                 "rebuild it (or get a version for this ABI)", path, drv->name, (unsigned)drv->bus_abi,
                 (unsigned)PURR_DRIVER_BUS_ABI_MIN, (unsigned)PURR_DRIVER_BUS_ABI_VERSION);
        module_unmap(exec_ptr);
        free(databuf);
        return -1;
    }

    /* databuf/exec_ptr are deliberately leaked for this proof (never unmapped/freed on
     * success) -- the loaded driver's probe()/remove() function pointers live inside that
     * mapped memory for as long as anything might call them, same as every other loaded
     * module in this file keeps its mapping alive indefinitely once bound. */
    *out_driver = drv;
    return 0;
}

static int load_one_driver_file(const char *path, const purr_driver_t **out_driver)
{
    uint8_t *databuf;
    void *exec_ptr;
    uint32_t entry_offset;
    purr_load_result_t r = load_relocatable_file(path, "drivers", PURR_MODULE_READ_CAP,
                                                 PURR_KERNELMOD_LOAD_MAX_PAGES, PURR_IMG_MODULE,
                                                 &databuf, &exec_ptr, &entry_offset, NULL);
    if (r != PURR_LOAD_OK) {
        return -1;
    }
    return driver_from_loaded(path, databuf, exec_ptr, entry_offset, out_driver);
}

/* The same, from a module already in memory (a baked-in one). */
static int load_one_driver_image(const char *label, const uint8_t *image, size_t len, const purr_driver_t **out_driver)
{
    uint8_t *rb = malloc(len);
    if (rb == NULL) {
        return -1;
    }
    memcpy(rb, image, len);
    uint8_t *databuf;
    void *exec_ptr;
    uint32_t entry_offset;
    purr_load_result_t r = load_relocatable_image(rb, len, label, "drivers", PURR_KERNELMOD_LOAD_MAX_PAGES, PURR_IMG_MODULE,
                                                  &databuf, &exec_ptr, &entry_offset, NULL);
    if (r != PURR_LOAD_OK) {
        return -1;
    }
    return driver_from_loaded(label, databuf, exec_ptr, entry_offset, out_driver);
}

/* The real boot-time sweep (unlike load_kernelmods_from()'s own sibling, this is not
 * "still a prototype boundary" -- real hardware depends on it now). Same loop shape as
 * load_modules_from()/load_kernelmods_from() above, but each successfully loaded driver is
 * purr_driver_register()'d immediately instead of collected into a table for one bulk bind at
 * the end -- register() does its own matching against the board right there (purr_driver.h's
 * own comment on why: a device already bound is never stolen, so loading drivers in any order
 * is safe). One bad file never stops the rest, same "log and skip, don't quarantine" treatment
 * kernelmods get -- this boundary is still young enough that quarantine feels premature. */
/* ---------------------------------------------------------------- driver crash bookkeeping: moved to services/drvguard.c */

/* Loads (verifies, relocates) one driver file and registers it with the board profile. For the hardware setup, which adds drivers after boot. */
int purr_driver_load_file(const char *path)
{
    const purr_driver_t *drv = NULL;
    if (load_one_driver_file(path, &drv) != 0) {
        return -1;
    }
    note_driver_file(drv->name, path);
    purr_driver_register(purr_board(), drv);
    return 0;
}

#if !CONFIG_PURR_BOARD_COLOR_LCD
void purr_node_logo(int progress, const char *line);             /* purr_node_logo.c */
__attribute__((weak)) void purr_node_logo(int progress, const char *line) { (void)progress; (void)line; }   /* KittenOS on a board with no colour screen (the Waveshare) links neither purr_node_logo.c nor purr_headless.c: the real one wins where it exists */
static int s_boot_display_done;

/* A board with a small screen: its display driver first, before anything else is loaded, so the boot logo is up in about two seconds (the other drivers and the modules take ten more). */
static void boot_display_first(void)
{
    const purr_driver_t *drv = NULL;
    if (load_one_driver_file(PURR_DRIVERS_DIR "/ssd1306.cat", &drv) == 0) {
        note_driver_file(drv->name, PURR_DRIVERS_DIR "/ssd1306.cat");
        purr_driver_register(purr_board(), drv);
        s_boot_display_done = 1;
        purr_node_logo(8, "starting");
    }
}
#endif

int purr_temp_driver_has(const char *file)
{
    for (size_t i = 0; i < sizeof(s_temp_drivers) / sizeof(s_temp_drivers[0]); i++) {
        if (strcmp(file, s_temp_drivers[i].filename) == 0) {
            return 1;
        }
    }
    return 0;
}

static void load_drivers_from(purr_cli_t *cli, const char *dir)
{
    int main_dir = strcmp(dir, PURR_DRIVERS_DIR) == 0;
    if (main_dir && s_drv_mode != 2) {
        quarantine_crashed_driver(cli, dir);
        quarantine_all_drivers(cli, dir);
    }
    module_listing_t l = {.count = 0};
    if (purr_fs_list(&s_fs, dir, collect_module_row, &l) != 0) {
        return; /* no drivers folder yet: nothing to load, not an error */
    }
    for (int i = 0; i < l.count; i++) {
        if (l.is_dir[i]) {
            continue;
        }
        size_t n = strlen(l.names[i]);
        if (n < 4 || strcmp(l.names[i] + n - 4, ".cat") != 0) {
            continue;
        }
        if (main_dir && s_drv_mode != 0 && core_driver_file(l.names[i]) != (s_drv_mode == 1)) {
            continue;                                   /* the other phase's */
        }
        if (main_dir && purr_vm_info()->present && strcmp(l.names[i], "lora-sx126x.cat") == 0) {
            continue;                                   /* a virtual device has no LoRa radio (the proximity link does run there, over its wired network: a VM is a peer) */
        }
#if !CONFIG_PURR_BOARD_COLOR_LCD
        if (main_dir && s_boot_display_done && strcmp(l.names[i], "ssd1306.cat") == 0) {
            continue;                                   /* already loaded first */
        }
#endif
        char path[80];
        snprintf(path, sizeof(path), "%s/%s", dir, l.names[i]);
#if CONFIG_PURR_VERBOSE_BOOT
        purr_cli_printf(cli, "drivers: checking %s...\n", path);
#endif
        const purr_driver_t *drv = NULL;
        if (load_one_driver_file(path, &drv) == 0) {
            note_driver_file(drv->name, path);
            purr_driver_register(purr_board(), drv);
#if CONFIG_PURR_VERBOSE_BOOT
            purr_cli_printf(cli, "drivers: %s verified, loaded ('%s')\n", path, drv->name);
#endif
        } else {
#if CONFIG_PURR_VERBOSE_BOOT
            purr_cli_printf(cli, "drivers: %s rejected or skipped (see serial log)\n", path);
#endif
        }
    }
}

#if CONFIG_PURR_DEV_COMMANDS
static int cmd_testdriverload(purr_cli_t *cli, int argc, char **argv)
{
    (void)argc; (void)argv;
    if (!need_fs(cli)) return 1;

    purr_fs_mkdir(&s_fs, "/boot");
    purr_fs_mkdir(&s_fs, PURR_DRIVERS_DIR);
    char path[64];
    snprintf(path, sizeof(path), "%s/hello_driver.cat", PURR_DRIVERS_DIR);
    if (purr_fs_write(&s_fs, path, s_hello_driver_module, sizeof(s_hello_driver_module)) < 0) {
        purr_cli_printf(cli, "testdriverload: could not stage %s\n", path);
        return 1;
    }
    purr_cli_printf(cli, "testdriverload: staged %s (%u bytes)\n", path,
                    (unsigned)sizeof(s_hello_driver_module));

    const purr_driver_t *drv = NULL;
    if (load_one_driver_file(path, &drv) != 0) {
        purr_cli_printf(cli, "testdriverload: FAILED to load/verify/relocate\n");
        return 1;
    }
    purr_cli_printf(cli, "testdriverload: loaded driver '%s' (compatible=\"%s\")\n",
                    drv->name, drv->compatible);

    void *handle = (void *)0x1;    /* non-NULL so a real probe() bug (forgetting to set it)
                                     * would be visible as a wrong value, not a false pass */
    int pr = drv->probe(NULL, NULL, &handle);
    if (pr != 0) {
        purr_cli_printf(cli, "testdriverload: probe() FAILED (%d)\n", pr);
        return 1;
    }
    purr_cli_printf(cli, "testdriverload: probe() ok, handle=%p\n", handle);
    drv->remove(handle);
    purr_cli_printf(cli, "testdriverload: remove() ran, PASS\n");
    return 0;
}
#endif /* CONFIG_PURR_DEV_COMMANDS */

#if CONFIG_PURR_DEV_COMMANDS
/* The keyboard driver is the real, boot-loaded one, planted from the drivers partition (purr_drvpart_plat.h) by purr_modules_setup(). testkbdmodule stays useful on its own: it
 * exercises the module's probe()/read() directly, independent of whatever the real boot path already bound it to. */
static int cmd_testkbdmodule(purr_cli_t *cli, int argc, char **argv)
{
    (void)argc; (void)argv;
    if (!need_fs(cli)) return 1;

    char path[64];
    snprintf(path, sizeof(path), "%s/kbd_i2c.cat", PURR_DRIVERS_DIR);          /* planted at boot from the drivers partition */
    if (purr_fs_stat(&s_fs, path, NULL, NULL) != 0) {
        purr_cli_printf(cli, "testkbdmodule: %s is not there (the drivers partition has no keyboard driver on this board)\n", path);
        return 1;
    }
    purr_cli_printf(cli, "testkbdmodule: using the planted %s\n", path);

    const purr_driver_t *drv = NULL;
    if (load_one_driver_file(path, &drv) != 0) {
        purr_cli_printf(cli, "testkbdmodule: FAILED to load/verify/relocate\n");
        return 1;
    }
    purr_cli_printf(cli, "testkbdmodule: loaded driver '%s' (compatible=\"%s\")\n",
                    drv->name, drv->compatible);

    const purr_board_t *b = purr_board();
    purr_device_t dev;
    memset(&dev, 0, sizeof(dev));
    dev.name = "keyboard-test";
    dev.compatible = "kbd-i2c";
    dev.cfg = &b->keyboard;
    for (int i = 0; i < PURR_MAX_EXTRA_PINS; i++) {
        dev.extra_pins[i] = PURR_PIN_NONE;
    }

    void *handle = NULL;
    if (drv->probe(&dev, b, &handle) != 0) {
        purr_cli_printf(cli, "testkbdmodule: probe() FAILED -- this board may have no keyboard\n");
        return 1;
    }
    purr_cli_printf(cli, "testkbdmodule: probe() ok, handle=%p -- press some keys, polling for 5s\n",
                    handle);

    int seen = 0;
    int64_t until = esp_timer_get_time() + 5000000;
    while (esp_timer_get_time() < until) {
        uint8_t c = 0;
        if (drv->read(handle, &c, 1) == 1 && c != 0) {
            purr_cli_printf(cli, "testkbdmodule: read byte 0x%02x\n", (unsigned)c);
            seen++;
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    drv->remove(handle);
    purr_cli_printf(cli, "testkbdmodule: remove() ran, saw %d byte(s) -- %s\n", seen,
                    seen > 0 ? "PASS" : "no keys seen (press keys while it's polling, next time?)");
    return 0;
}
#endif /* CONFIG_PURR_DEV_COMMANDS */

/* Called once during boot setup (main.c, right after purr_fs_setup), before login or the
 * shell exist -- not lazily on the first shell command anymore (Modules/SPEC.md section 7.1).
 * That's the whole point: /system is swept and enforced before anything can even reach a
 * prompt, the same way both KittenOS and PURR OS already report the fs mount and Wi-Fi status
 * on `cli` at this point in boot. */
#if CONFIG_PURR_PROFILE_FULL
static void settle_task(void *arg)
{
    (void)arg;
    vTaskDelay(pdMS_TO_TICKS(30000));
    purr_fs_remove(&s_fs, DRIVER_SETTLE_FILE);          /* the device ran 30 s with every driver loaded: whatever stops it later is not a start-up fault */
    vTaskDelete(NULL);
}

static void late_quiet_put(void *ctx, char c) { (void)ctx; (void)c; }

/* After sign-in, once the device has run settled (the 30 s window of settle_task), the drivers that were set aside only because a start did not settle are put back one at
 * a time, with no restart: move the file back, load and bind it, then give the device 20 s before the next. A driver that stops the device is found by DRIVER_RETRY_FILE
 * at the next start and stays set aside. Drivers already listed as bad are left alone. */
#define PUTBACK_SETTLE_MS 20000

static void recover_drivers_task(void *arg)
{
    (void)arg;
    static purr_cli_t cli;
    purr_cli_init(&cli, NULL, 0, late_quiet_put, NULL, "");
    for (int i = 0; i < 60; i++) {                       /* wait for the start-up settle window to close (it does after 30 s of running) */
        int isdir = 0;
        uint32_t sz = 0;
        if (purr_fs_stat(&s_fs, DRIVER_SETTLE_FILE, &isdir, &sz) != 0) {
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
    module_listing_t l = {.count = 0};
    if (purr_fs_list(&s_fs, DRIVER_CRASHED_DIR, collect_module_row, &l) != 0 || l.count == 0) {
        vTaskDelete(NULL);
        return;
    }
    int candidates = 0;
    for (int i = 0; i < l.count; i++) {
        size_t n = strlen(l.names[i]);
        if (!l.is_dir[i] && n >= 4 && strcmp(l.names[i] + n - 4, ".cat") == 0 && !driver_is_bad(l.names[i]) && !builtin_driver_file(l.names[i])) {
            candidates++;
        }
    }
    if (candidates == 0) {
        vTaskDelete(NULL);
        return;
    }
    purr_shell_notify("System", "The system is still setting itself up in the background.");
    int back = 0, stay = 0;
    for (int i = 0; i < l.count; i++) {
        size_t n = strlen(l.names[i]);
        if (l.is_dir[i] || n < 4 || strcmp(l.names[i] + n - 4, ".cat") != 0 || builtin_driver_file(l.names[i])) {
            continue;
        }
        if (driver_is_bad(l.names[i])) {
            stay++;
            continue;
        }
        char from[96], to[96];
        snprintf(from, sizeof(from), "%s/%s", DRIVER_CRASHED_DIR, l.names[i]);
        snprintf(to, sizeof(to), "%s/%s", PURR_DRIVERS_DIR, l.names[i]);
        purr_fs_write(&s_fs, DRIVER_RETRY_FILE, l.names[i], (uint32_t)strlen(l.names[i]));      /* before anything can go wrong */
        if (purr_fs_rename(&s_fs, from, to) != 0) {
            purr_fs_remove(&s_fs, DRIVER_RETRY_FILE);
            stay++;
            continue;
        }
        if (purr_driver_load_file(to) != 0) {            /* does not verify or relocate: it is not a good file, so it goes back and is not tried again */
            purr_fs_remove(&s_fs, from);
            purr_fs_rename(&s_fs, to, from);
            driver_mark_bad(l.names[i]);
            purr_fs_remove(&s_fs, DRIVER_RETRY_FILE);
            stay++;
            continue;
        }
        purr_hwsetup_boot(&cli);                          /* bind the device it is for */
        vTaskDelay(pdMS_TO_TICKS(PUTBACK_SETTLE_MS));
        purr_fs_remove(&s_fs, DRIVER_RETRY_FILE);         /* the device ran on: this one is fine */
        back++;
    }
    char msg[120];
    snprintf(msg, sizeof(msg), "Setup finished: %d driver(s) are back%s.", back, stay ? ", the others stay set aside (Device Manager > Drivers)" : "");
    purr_shell_notify("System", msg);
    vTaskDelete(NULL);
}


#if CONFIG_PURR_PROFILE_FULL && (defined(PURR_EMBED_MESHTASTIC) || defined(PURR_EMBED_MESSAGES))
/* The apps the image carries go into the signed-in user's own apps, the folder the launcher lists, by the same install any app takes; an older copy is replaced. */
static void install_carried_app(const char *name, const uint8_t *data, uint32_t len)
{
    const purr_user_t *u = purr_login_current();
    if (u == NULL || u->name[0] == '\0') {
        return;
    }
    char path[96], src[64], msg[96];
    snprintf(path, sizeof(path), "/home/%s/apps/%s/package.cat", u->name, name);
    snprintf(src, sizeof(src), "/apps/%s/package.cat", name);
    int isdir = 0;
    uint32_t sz = 0;
    int have = purr_fs_stat(&s_fs, path, &isdir, &sz) == 0;
    if (have && !fs_file_is(path, data, len)) {
        purr_apps_remove(name);                                       /* a different version is carried: replace the installed one (its folder of data stays) */
        have = 0;
    }
    if (!have) {
        int r = purr_apps_install(src, msg, sizeof(msg));
        ESP_LOGI("apps", "carried app %s: %s (%s); internal RAM free %u, largest block %u", name, r == 0 ? "installed" : "not installed", msg,
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL), (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
    }
}
#endif

/* An app the release installed for the whole device (/apps/<name>/package.cat, netinstall's type=app entries): copy it into the signed-in user's own apps, the folder
 * the launcher lists, by the same install any app takes. A different version replaces the user's copy (the app's data folder stays). Nothing happens with no user
 * signed in (the next start does it) or on a build with no colour screen. */
void purr_system_app_sync(const char *name)
{
#if CONFIG_PURR_BOARD_COLOR_LCD
    const purr_user_t *u = purr_login_current();
    if (u == NULL || u->name[0] == '\0') {
        return;
    }
    char path[96], src[64], msg[96];
    snprintf(path, sizeof(path), "/home/%s/apps/%s/package.cat", u->name, name);
    snprintf(src, sizeof(src), "/apps/%s/package.cat", name);
    int isdir = 0;
    uint32_t sz = 0;
    if (purr_fs_stat(&s_fs, src, &isdir, &sz) != 0 || isdir || sz == 0 || sz > 256 * 1024) {
        return;
    }
    uint8_t *buf = heap_caps_malloc(sz, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (buf == NULL) {
        return;
    }
    if (fs_read_head(src, buf, sz) == sz && !fs_file_is(path, buf, sz)) {
        if (purr_fs_stat(&s_fs, path, &isdir, &sz) == 0) {
            purr_apps_remove(name);
        }
        int r = purr_apps_install(src, msg, sizeof(msg));
        ESP_LOGI("apps", "release app %s: %s (%s)", name, r == 0 ? "installed" : "not installed", msg);
    }
    free(buf);
#else
    (void)name;
#endif
}

#if !CONFIG_PURR_BOARD_COLOR_LCD
/* Bench aid for the Heltec (no PSRAM, heap damage hunted on 2026-11-26): says in the log whether the heap is still whole at this step. */
void purr_heap_step(const char *where)
{
    bool ok = heap_caps_check_integrity_all(true);
    ESP_LOGW("heap", "%s: %s; internal free %u, largest %u, executable largest %u", where, ok ? "whole" : "DAMAGED", (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL), (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_EXEC));
}
#define HEAP_STEP(w) purr_heap_step(w)
#else
void purr_heap_step(const char *where) { (void)where; }
#define HEAP_STEP(w) ((void)0)
#endif

static void late_drivers_task(void *arg)
{
    (void)arg;
    static purr_cli_t cli;
    purr_cli_init(&cli, NULL, 0, late_quiet_put, NULL, "");
    vTaskDelay(pdMS_TO_TICKS(5000));                    /* let the home screen finish drawing first (with automatic sign-in the session starts at boot, with nothing to wait for) */
    purr_fs_write(&s_fs, DRIVER_SETTLE_FILE, "1\n", 2);  /* gone again after 30 s; still here at the next start means the device stopped inside that time */
    s_drv_mode = 2;
    HEAP_STEP("before the late drivers");
    load_drivers_from(&cli, PURR_DRIVERS_DIR);
    HEAP_STEP("after the late drivers");
    s_drv_mode = 0;
    purr_verify_cache_commit();                         /* what the late drivers proved is remembered too: without this each of them cost a full check (about 290 ms) at every start */
    purr_hwsetup_boot(&cli);                            /* bind the devices whose drivers have just arrived */
    HEAP_STEP("after the hardware setup");
#if defined(PURR_EMBED_MESHTASTIC) && CONFIG_PURR_BOARD_COLOR_LCD     /* a node does not install it: the loadable app (54 KB of code, a 60 KB install buffer) does not fit its memory; it is built into the node's firmware (plan9.md) */
    install_carried_app("meshtastic", _binary_meshtastic_cat_start, (uint32_t)(_binary_meshtastic_cat_end - _binary_meshtastic_cat_start));
#endif
#if defined(PURR_EMBED_MESSAGES) && CONFIG_PURR_BOARD_COLOR_LCD          /* Messages is a screen app: a node with no colour screen does not take it */
    install_carried_app("messages", _binary_messages_cat_start, (uint32_t)(_binary_messages_cat_end - _binary_messages_cat_start));
#endif
    purr_system_app_sync("messages");                   /* from the release, when it is not carried in the image */
    HEAP_STEP("after the carried apps");
    if (xTaskCreate(settle_task, "drv-settle", 4096, NULL, 3, NULL) != pdPASS) {
        purr_fs_remove(&s_fs, DRIVER_SETTLE_FILE);
    }
    xTaskCreate(recover_drivers_task, "drv-back", 12288, NULL, 3, NULL);     /* puts back what was set aside only because a start did not settle */
    vTaskDelete(NULL);
}

/* Once, after the first sign-in of this start: loads the drivers that were held back (see s_drv_mode). On its own task with the stack a driver load needs. */
void purr_drivers_load_deferred(void)
{
    static int started;
    if (started || !purr_fs_mounted(&s_fs)) {
        return;
    }
    started = 1;
    if (xTaskCreate(late_drivers_task, "drv-late", 12288, NULL, 4, NULL) != pdPASS) {
        started = 0;
    }
}
#else
void purr_drivers_load_deferred(void) {}
void purr_heap_step(const char *where) { (void)where; }       /* the loader and KittenOS call it too (load_relocatable_image_ex, main.c); the real one is in the full profile above */
#endif

void purr_modules_setup(purr_cli_t *cli)
{
    if (!purr_fs_mounted(&s_fs)) {
        return;
    }
    /* plant_temp_modules_ex() with only_if_missing=1, not the old unconditional-overwrite
     * automatic call (OTA/SPEC.md sections 3 and 6.1, PurrOS/components/coreos/SPEC.md
     * section 10): the real replacement for most of these is "netinstall modules", fetching
     * each one from the module index -- this only fills in what is missing, or what is older
     * than the built-in copy (planted_copy_stands()), and never steps back something netinstall
     * or a user provided, so a board with no way to fetch yet still has its commands.
     * `plantmodules`
     * (cmd_plantmodules, manual) keeps its own always-overwrite behavior for explicit local
     * testing. */
    plant_temp_modules_ex(cli, 1);
#if CONFIG_PURR_BOARD_COLOR_LCD
    load_modules_from(cli, PURR_MODULES_DIR);
    load_kernelmods_from(cli, PURR_KERNELMODS_DIR);
#else
    boot_display_first();                   /* the boot logo; and no command modules: a node has no shell to use them in, and each takes a second to check */
#endif
    /* Neither keyboard nor touch is read anywhere until well after this point (main.c's own
     * call order -- the space-bar shell-escape poll, every login prompt, and LVGL's input
     * polling all happen later), so both are safe to load here, after the filesystem mounts.
     * display is the one exception -- purr_kernel_init() must still bind it synchronously
     * before this function even runs (main.c's own hard halt otherwise), so it stays
     * compiled in. */
#if CONFIG_PURR_PROFILE_FULL
    s_drv_mode = 1;                         /* the input drivers now; the rest after sign-in (purr_drivers_load_deferred) */
#endif
    load_drivers_from(cli, PURR_DRIVERS_DIR);
    s_drv_mode = 0;
#if !CONFIG_PURR_BOARD_COLOR_LCD
    purr_node_logo(60, "drivers");
#endif
#if CONFIG_PURR_PROFILE_FULL
    purr_hwsetup_boot(cli);                 /* the discovered profile (/etc/board.conf): bind its devices to the drivers just loaded */
#endif
    if (purr_device_state("keyboard") != PURR_DEV_BOUND) {
        purr_cli_printf(cli, "drivers: WARNING -- keyboard did not bind "
                             "(no loaded driver matched)\n");
    }
    if (purr_device_state("touch") != PURR_DEV_BOUND) {
        /* Optional priority on this board profile (purr_board.h) -- a missing touch driver
         * degrades to no tap input, not a dead shell, so this is a note, not a WARNING. */
        purr_cli_printf(cli, "drivers: touch did not bind (no loaded driver matched)\n");
    }
}


typedef struct {
    int *bound;
} load_drv_t;

static int load_slot_cb(void *vctx, const char *file, const uint8_t *cat, uint32_t len)
{
    load_drv_t *c = vctx;
    const purr_driver_t *drv = NULL;
    if (load_one_driver_image(file, cat, len, &drv) == 0) {
        purr_driver_register(purr_board(), drv);
        (*c->bound)++;
    }
    return 0;                                            /* one that does not load (a bad signature, an ABI it does not match) does not stop the others */
}

/* The recovery loader has no filesystem, so it cannot load its display, keyboard and touch drivers from /boot/drivers the way
 * purr_modules_setup() does. It loads the same baked-in modules (each verified like any other) straight from memory instead.
 * Without this the loader never gets a screen: the display became a loadable module (commit 45c46edc). Returns how many bound. */
int purr_loader_load_drivers(void)
{
    int bound = 0;
    for (size_t i = 0; i < sizeof(s_temp_drivers) / sizeof(s_temp_drivers[0]); i++) {
        const purr_driver_t *drv = NULL;
        if (!temp_driver_wanted(s_temp_drivers[i].filename)) {
            continue;
        }
        if (load_one_driver_image(s_temp_drivers[i].filename, s_temp_drivers[i].data, s_temp_drivers[i].len, &drv) == 0) {
            purr_driver_register(purr_board(), drv);
            bound++;
        }
    }
    load_drv_t ld = {&bound};
    purr_drvpart_each(load_slot_cb, &ld);                /* the slots of the drivers partition: no file system here, so straight from flash */
    return bound;
}

/* The commands that only an administrator may run, checked before the handler (purr_cli.h); each of these also checks inside, and tools/check_commands.py fails when a name here has no check inside. */
static const char *const s_admin_cmds[] = {"grant", "revoke", "trust", "approllback", "verifycache", "secdb"};

const purr_cmd_t *purr_commands(int *count)
{
    static purr_cmd_t *combined = NULL;
    purr_cli_set_admin_gate(s_admin_cmds, (int)(sizeof(s_admin_cmds) / sizeof(s_admin_cmds[0])), is_admin);
    static int combined_count = 0;

    if (combined == NULL) {
        /* Modules are no longer loaded lazily here: purr_modules_setup() (main.c, boot time,
         * before login) already swept and loaded everything in /system (Modules/SPEC.md
         * section 7.1). This just combines whatever's already in s_loaded_modules with the
         * built-ins. */
        int base_n = (int)(sizeof(s_cmds) / sizeof(s_cmds[0]));
        int total = base_n;
        for (int i = 0; i < s_loaded_module_count; i++) {
            total += (int)s_loaded_modules[i].table->cmd_count;
        }
        for (int i = 0; i < s_loaded_kernelmod_count; i++) {
            total += (int)s_loaded_kernelmods[i].table->cmd_count;
        }
        combined = malloc(sizeof(purr_cmd_t) * (size_t)total);
        if (combined == NULL) {
            *count = base_n;
            return s_cmds;             /* out of memory: fall back to just the built-ins */
        }
        memcpy(combined, s_cmds, sizeof(purr_cmd_t) * (size_t)base_n);
        int pos = base_n;
        for (int i = 0; i < s_loaded_module_count; i++) {
            const purr_module_table_t *t = s_loaded_modules[i].table;
            memcpy(combined + pos, t->cmds, sizeof(purr_cmd_t) * t->cmd_count);
            pos += (int)t->cmd_count;
        }
        for (int i = 0; i < s_loaded_kernelmod_count; i++) {
            const purr_kernel_module_table_t *t = s_loaded_kernelmods[i].table;
            memcpy(combined + pos, t->cmds, sizeof(purr_cmd_t) * t->cmd_count);
            pos += (int)t->cmd_count;
        }
        combined_count = total;
    }
    *count = combined_count;
    return combined;
}
