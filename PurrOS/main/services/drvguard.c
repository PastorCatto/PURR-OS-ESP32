/* services/drvguard.c - which driver stopped the device, and the quarantine around it: moved out of commands.c (plan1.md, D25 order f). Behaviour unchanged. */
#include "commands.h"
#include "services/cmd_common.h"
#include "services/drvguard.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <unistd.h>

#include "esp_attr.h"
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
#include "purr_drvpart.h"
#include "purr_drvpart_plat.h"
#include "purr_kernel_table.h"   /* the prototype kernel<->CoreOS boundary -- see s_kernel_table */
#include "purr_module.h"
#include "purr_module_abi.h"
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
#include "purr_catrt_power.h"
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
#include "purr_netrec.h"
#include "purr_util.h"
#include "purr_verify.h"
#include "purr_wifi.h"
#include "services/accounts.h"
#include "services/cmd_common.h"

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

#define s_fs (*purr_login_fs())

/* ---- a driver that stopped the device (owner, 2026-11-05: one driver of the set crashed the whole device, and nothing said which).
 * Around each driver's probe the kernel calls purr_driver_guard(): it writes the driver's file name to /boot/drivers.trying and removes it when the probe returns.
 * If the device dies inside the probe the file is still there on the next start, and load_drivers_from() moves that driver into /boot/drivers.crashed before it loads
 * anything, so the device comes up and the Device Manager can say which one it was (and try it again on purpose). */

typedef struct {
    char name[32];                                  /* the driver's own name (purr_driver_t.name) */
    char file[48];                                  /* its file in /boot/drivers */
} drv_file_t;
static drv_file_t s_drv_files[16];
static int s_ndrv_files;

void note_driver_file(const char *drv_name, const char *path)
{
    if (drv_name == NULL || path == NULL) {
        return;
    }
    const char *base = strrchr(path, '/');
    base = base != NULL ? base + 1 : path;
    for (int i = 0; i < s_ndrv_files; i++) {
        if (strcmp(s_drv_files[i].name, drv_name) == 0) {
            snprintf(s_drv_files[i].file, sizeof(s_drv_files[i].file), "%s", base);
            return;
        }
    }
    if (s_ndrv_files < (int)(sizeof(s_drv_files) / sizeof(s_drv_files[0]))) {
        snprintf(s_drv_files[s_ndrv_files].name, sizeof(s_drv_files[0].name), "%s", drv_name);
        snprintf(s_drv_files[s_ndrv_files].file, sizeof(s_drv_files[0].file), "%s", base);
        s_ndrv_files++;
    }
}

void purr_driver_guard(const char *name, int begin)
{
    if (name == NULL || !purr_fs_mounted(&s_fs)) {
        return;
    }
    if (uxTaskGetStackHighWaterMark(NULL) * sizeof(StackType_t) < 4096) {
        return;                                         /* a small task (the Wi-Fi settle task has 3 KB): the file system needs more stack than it can spare */
    }
    if (!begin) {
        purr_fs_remove(&s_fs, DRIVER_TRY_FILE);
        return;
    }
    const char *file = name;
    for (int i = 0; i < s_ndrv_files; i++) {
        if (strcmp(s_drv_files[i].name, name) == 0) {
            file = s_drv_files[i].file;
        }
    }
    char line[64];
    int n = snprintf(line, sizeof(line), "%s\n", file);
    purr_fs_mkdir(&s_fs, "/boot");
    purr_fs_write(&s_fs, DRIVER_TRY_FILE, line, (uint32_t)n);
}

/* The drivers the firmware carries itself (s_temp_drivers: the W5500; and the slots of the drivers partition: display, touch, keyboard, battery, keyboard backlight, gamepad): planted into /boot/drivers on every start and
 * loaded first, because without the display nothing can be shown at all. They are never held back and never set aside. */
int builtin_driver_file(const char *file)
{
#if !CONFIG_PURR_BOARD_COLOR_LCD
    if (strcmp(file, "proximity.cat") == 0) {
        return 1;                                        /* a node with no screen is paired and set up through this driver (it is too big for a driver slot): never set aside */
    }
#endif
    if (purr_temp_driver_has(file)) {                    /* the drivers baked into the firmware (commands.c) */
        return 1;
    }
    if (purr_drvpart_has_file(file)) {                   /* and whatever the drivers partition carries under that name */
        return 1;
    }
    if (!purr_drvpart_present()) {
        /* A board whose flash map has no drivers partition (flash map v2: a device that took a newer kernel by update) keeps the essential drivers as files in /boot/drivers, planted by
         * the kernel it had before or by `netinstall drivers`. Those files are exempt by name, as the baked ones always were: setting the display driver aside as "unproven" is a black screen. */
        static const char *const essential[] = {"st7789.cat", "gt911.cat", "kbd_i2c.cat", "battery.cat", "kbd-backlight.cat"};
        for (size_t i = 0; i < sizeof(essential) / sizeof(essential[0]); i++) {
            if (strcmp(file, essential[i]) == 0) {
                return 1;
            }
        }
    }
    return 0;
}

/* Drivers that stopped the device are listed in /boot/drivers.bad (one file name per line): the automatic put-back after sign-in (recover_drivers_task) never tries those
 * again by itself; Device Manager > Drivers still offers them. /boot/drivers.retrying names the driver the put-back is trying right now: if the device dies while it is
 * there, the next start knows who to blame, sets it aside and lists it as bad, so the put-back can never loop on one driver. */

int driver_is_bad(const char *file)
{
    uint8_t *buf = NULL;
    uint32_t len = 0;
    if (purr_bl_read_file(DRIVER_BAD_FILE, &buf, &len) != 0) {
        return 0;
    }
    size_t fl = strlen(file);
    int hit = 0;
    for (uint32_t i = 0; i < len;) {
        uint32_t j = i;
        while (j < len && buf[j] != '\n') {
            j++;
        }
        if (j - i == fl && memcmp(buf + i, file, fl) == 0) {
            hit = 1;
        }
        i = j + 1;
    }
    free(buf);
    return hit;
}

void driver_mark_bad(const char *file)
{
    if (driver_is_bad(file)) {
        return;
    }
    uint8_t *old = NULL;
    uint32_t len = 0;
    if (purr_bl_read_file(DRIVER_BAD_FILE, &old, &len) != 0) {
        old = NULL;
        len = 0;
    }
    if (len > 1024) {                                   /* a list this long is not a real one: start it again */
        free(old);
        old = NULL;
        len = 0;
    }
    size_t fl = strlen(file);
    uint8_t *nb = malloc(len + fl + 2);
    if (nb != NULL) {
        if (len > 0) {
            memcpy(nb, old, len);
        }
        memcpy(nb + len, file, fl);
        nb[len + fl] = '\n';
        purr_fs_write(&s_fs, DRIVER_BAD_FILE, nb, (uint32_t)(len + fl + 1));
        free(nb);
    }
    free(old);
}

/* The device stopped while the automatic put-back was trying a driver: that driver is set aside again and listed as bad. */
void blame_retried_driver(purr_cli_t *cli, const char *dir)
{
    uint8_t *buf = NULL;
    uint32_t len = 0;
    if (purr_bl_read_file(DRIVER_RETRY_FILE, &buf, &len) != 0) {
        return;
    }
    char file[48];
    size_t n = len < sizeof(file) - 1 ? len : sizeof(file) - 1;
    memcpy(file, buf, n);
    file[n] = '\0';
    free(buf);
    file[strcspn(file, "\r\n")] = '\0';
    purr_fs_remove(&s_fs, DRIVER_RETRY_FILE);
    if (file[0] == '\0' || strchr(file, '/') != NULL || strstr(file, "..") != NULL || builtin_driver_file(file)) {
        return;
    }
    char from[96], to[96];
    snprintf(from, sizeof(from), "%s/%s", dir, file);
    purr_fs_mkdir(&s_fs, DRIVER_CRASHED_DIR);
    snprintf(to, sizeof(to), "%s/%s", DRIVER_CRASHED_DIR, file);
    purr_fs_remove(&s_fs, to);
    purr_fs_rename(&s_fs, from, to);
    driver_mark_bad(file);
    ESP_LOGW("drivers", "%s was being put back when the device stopped: set aside again, and not tried again by itself", file);
    purr_cli_printf(cli, "drivers: %s stopped the device when it was put back; set aside (Device Manager > Drivers)\n", file);
}

void quarantine_crashed_driver(purr_cli_t *cli, const char *dir)
{
    blame_retried_driver(cli, dir);
    uint8_t *buf = NULL;
    uint32_t len = 0;
    if (purr_bl_read_file(DRIVER_TRY_FILE, &buf, &len) != 0) {
        return;
    }
    char file[48];
    size_t n = len < sizeof(file) - 1 ? len : sizeof(file) - 1;
    memcpy(file, buf, n);
    file[n] = '\0';
    free(buf);
    file[strcspn(file, "\r\n")] = '\0';
    purr_fs_remove(&s_fs, DRIVER_TRY_FILE);
    if (file[0] == '\0' || strchr(file, '/') != NULL || strstr(file, "..") != NULL || builtin_driver_file(file)) {
        return;                                         /* (the firmware's own drivers are not set aside: without the display there is nothing to show) */
    }
    char from[96], to[96];
    snprintf(from, sizeof(from), "%s/%s", dir, file);
    purr_fs_mkdir(&s_fs, DRIVER_CRASHED_DIR);
    snprintf(to, sizeof(to), "%s/%s", DRIVER_CRASHED_DIR, file);
    purr_fs_remove(&s_fs, to);
    if (purr_fs_rename(&s_fs, from, to) == 0) {
        driver_mark_bad(file);
        ESP_LOGW("drivers", "%s was starting when the device stopped last time: set aside in " DRIVER_CRASHED_DIR, file);
        purr_cli_printf(cli, "drivers: %s stopped the device last time; set aside (Device Manager > Drivers)\n", file);
    }
}

/* Which drivers load when. Signing in needs the input drivers and nothing else, so on the full system only those load at start (mode 1); every other file in
 * /boot/drivers loads once somebody has signed in (mode 2, purr_drivers_load_deferred). A driver that stops the device during sign-in can then no longer lock
 * anybody out before they have typed a word, and the memory the late drivers need is asked for when the system is idle rather than during the busiest second of
 * the start. Wi-Fi is not a driver file and starts as before. Mode 0 loads everything (the recovery profiles, the text shell). The core list is by component
 * name: the file is "<component>-<board>.cat". */
int s_drv_mode;
static const char *const s_core_drivers[] = {"kbd-raw", "trackball-gpio"};

int core_driver_file(const char *file)
{
    if (builtin_driver_file(file)) {
        return 1;
    }
    for (size_t i = 0; i < sizeof(s_core_drivers) / sizeof(s_core_drivers[0]); i++) {
        size_t n = strlen(s_core_drivers[i]);
        if (strncmp(file, s_core_drivers[i], n) == 0 && file[n] == '-') {
            return 1;
        }
    }
    return 0;
}

/* The other half of the protection. The marker above catches a driver that dies inside its own start-up; a driver that dies later (a task or interrupt it set
 * up, a bad pin state, memory it used up) leaves no marker, and the recovery loader reinstalls the kernel without touching the file system, so the same drivers
 * load again and the loop never ends. The bootloader counts every start and the OS clears the count only once it has run to a settled state (main.c), so a count
 * of 2 or more here means the start before this one never got there. Then none of the downloaded drivers loads this time: they are all set aside, the device
 * comes up, and Device Manager > Drivers offers each one back, one at a time, to find the one that is guilty. A power cut during a start does the same, which
 * costs a few taps and nothing else. */
void quarantine_all_drivers(purr_cli_t *cli, const char *dir)
{
    purr_flash_t fl;
    purr_cfg_t cfg;
    int isdir = 0;
    uint32_t sz = 0;
    int late_died = purr_fs_stat(&s_fs, DRIVER_SETTLE_FILE, &isdir, &sz) == 0;      /* the late drivers were loading and the device stopped within 30 s of it */
    int unsettled = load_cfg(cli, &fl, &cfg) == 0 && cfg.boot_fail_count >= 2;
    if (!late_died && !unsettled) {
        return;
    }
    purr_fs_remove(&s_fs, DRIVER_SETTLE_FILE);
    module_listing_t l = {.count = 0};
    if (purr_fs_list(&s_fs, dir, collect_module_row, &l) != 0) {
        return;
    }
    int moved = 0;
    for (int i = 0; i < l.count; i++) {
        size_t n = strlen(l.names[i]);
        if (l.is_dir[i] || n < 4 || strcmp(l.names[i] + n - 4, ".cat") != 0) {
            continue;
        }
        if (builtin_driver_file(l.names[i]) || (!unsettled && core_driver_file(l.names[i]))) {
            continue;                                   /* the firmware's own drivers never move; and if only the late drivers were running, the input drivers stay */
        }
        char from[96], to[96];
        snprintf(from, sizeof(from), "%s/%s", dir, l.names[i]);
        purr_fs_mkdir(&s_fs, DRIVER_CRASHED_DIR);
        snprintf(to, sizeof(to), "%s/%s", DRIVER_CRASHED_DIR, l.names[i]);
        purr_fs_remove(&s_fs, to);
        if (purr_fs_rename(&s_fs, from, to) == 0) {
            moved++;
        }
    }
    if (moved > 0) {
        ESP_LOGW("drivers", "the last start did not settle: %d downloaded driver(s) set aside in " DRIVER_CRASHED_DIR, moved);
        purr_cli_printf(cli, "drivers: the last start did not settle; %d driver(s) set aside (Device Manager > Drivers)\n", moved);
    }
}

