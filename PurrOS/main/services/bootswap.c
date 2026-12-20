/* services/bootswap.c - KittenOS's bootloader swap and the pending-update swap, moved out of commands.c (plan1.md, D25, order f). Behaviour unchanged. */
#include "commands.h"
#include "services/cmd_common.h"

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

/* the same in-memory reader commands.c keeps for the net install */
typedef struct { const uint8_t *base; size_t size; } install_mem_ctx_t;

static int install_mem_read(void *ctx, uint32_t offset, void *buf, uint32_t len)
{
    install_mem_ctx_t *m = ctx;
    if ((uint64_t)offset + len > m->size) {
        return -1;
    }
    memcpy(buf, m->base + offset, len);
    return 0;
}

/* the same small reader commands.c keeps for its own use */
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

/* ---------------------------------------------------------------- the bootloader swap (bootloader/SPEC.md section 9.2)
 *
 * The bootloader is the one component with no spare copy, so it gets the strictest handling. KittenOS (never the full system) does it, in this
 * order, and stops at the first thing that is wrong:
 *   1. the staged file (/boot/bootloader.kitt.new) is verified again: signature (the boot key only), the bootloader subtype, then the payload
 *      itself (purr_bootimg_check: an ESP32-S3 image whose own SHA-256 matches, which the ROM insists on);
 *   2. enough power (no battery reading, or 50 percent);
 *   3. a BACKUP: the whole bootloader area as it is now is saved to /boot/bootloader.bak and read back, byte for byte, before anything is changed;
 *   4. the write (only sectors that differ, last to first, read back); if the read-back is wrong the backup is written straight back;
 *   5. the update is recorded UNCONFIRMED and the device restarts. Reaching a healthy boot confirms it (purr_mark_boot_healthy). If it never does,
 *      the failure ladder brings KittenOS back and, after three tries, the swap rolls back to the backup.
 * What no software can undo: power lost during step 4 (well under a second) leaves a board that needs the USB flasher. */
#define BL_NEW "/boot/bootloader.kitt.new"
#define BL_BAK "/boot/bootloader.bak"

int purr_bl_read_file(const char *path, uint8_t **out, uint32_t *len)
{
    int is_dir;
    uint32_t sz;
    if (purr_fs_stat(&s_fs, path, &is_dir, &sz) != 0 || is_dir || sz == 0 || sz > 64 * 1024) {
        return -1;
    }
    uint8_t *b = malloc(sz);
    if (b == NULL) {
        return -1;
    }
    read_all_ctx_t rd = {b, sz, 0};
    if (purr_fs_read(&s_fs, path, read_all_cb, &rd) != 0 || rd.got != sz) {
        free(b);
        return -1;
    }
    *out = b;
    *len = sz;
    return 0;
}

static void bl_done(purr_cli_t *cli, purr_flash_t *fl, purr_cfg_t *cfg, uint8_t state, const char *msg, int restart)
{
    cfg->update.state = state;
    cfg->update.attempts = 0;
    purr_cfg_take_flag(cfg, PURR_CFGF_FORCE_RECOVERY);          /* staging asked for KittenOS once; that is this boot */
    purr_cfg_store(fl, cfg);
    purr_cli_printf(cli, "bootloader: %s\n", msg);
    purr_console_flush();
    if (restart) {
        vTaskDelay(pdMS_TO_TICKS(1000));
        esp_restart();
    }
}

static void bootloader_swap(purr_cli_t *cli, purr_flash_t *fl, purr_cfg_t *cfg, purr_swap_action_t action)
{
    uint8_t *cur = malloc(PURR_BOOTIMG_MAX);
    if (cur == NULL) {
        purr_cli_puts(cli, "bootloader: out of memory\n");
        return;
    }
    if (purr_bootupdate_read(cur, PURR_BOOTIMG_MAX) != 0) {
        free(cur);
        bl_done(cli, fl, cfg, PURR_UPD_FAILED, "could not read the current bootloader; nothing was changed", 0);
        return;
    }

    if (action == PURR_SWAP_ROLLBACK) {
        uint8_t *bak = NULL;
        uint32_t n = 0;
        if (purr_bl_read_file(BL_BAK, &bak, &n) != 0 || n != PURR_BOOTIMG_MAX || bak[0] != 0xE9) {
            free(bak);
            free(cur);
            bl_done(cli, fl, cfg, PURR_UPD_FAILED, "the new bootloader did not come up healthy, and there is no usable backup", 0);
            return;
        }
        purr_cli_puts(cli, "bootloader: the new one did not come up healthy; putting the old one back\n");
        purr_console_flush();
        int r = purr_bootupdate_write(bak, n);
        free(bak);
        free(cur);
        bl_done(cli, fl, cfg, PURR_UPD_FAILED, r == 0 ? "the old bootloader is back" : "putting the old bootloader back FAILED: use the USB flasher", 1);
        return;
    }

    /* DO_SWAP, or RESUME_MOVE after a restart in the middle of one. */
    if (action == PURR_SWAP_RESUME_MOVE) {                /* counted before anything is tried: purr_swap_decide() stops resuming after a few, so a write that cannot finish does not loop */
        cfg->update.attempts++;
        purr_cfg_store(fl, cfg);
    }
    uint8_t *file = NULL;
    uint32_t flen = 0;
    if (purr_bl_read_file(BL_NEW, &file, &flen) != 0) {
        free(cur);
        bl_done(cli, fl, cfg, PURR_UPD_FAILED, "the staged bootloader is missing; giving up on the update", 0);
        return;
    }
    purr_cfg_t view;
    os_cfg_view(cfg, &view);
    purr_keybag_t bag;
    purr_keybag_build(&bag, purr_default_keys, purr_default_keys_count, &view);
    purr_verify_env_t env = {
        .chip_id = NET_INSTALL_CHIP, .bag = &bag, .crypto = &purr_crypto_mbedtls,
        .bootloader_version = 0, .version_floor = 0, .enforce_floor = 0,
    };
    install_mem_ctx_t rdctx = {file, flen};
    purr_image_header_t hdr;
    purr_verify_result_t vr = purr_image_verify(&env, install_mem_read, &rdctx, flen, &hdr);
    const char *why = NULL;
    if (hdr.magic != PURR_IMAGE_MAGIC || hdr.image_type != PURR_IMG_MODULE || PURR_FLAGS_SUBTYPE(hdr.flags) != PURR_MOD_BOOTLOADER) {
        why = "the staged file is not a bootloader image";
    } else if (vr != PURR_V_OK && view.secure_mode != PURR_SECURE_OFF) {
        why = purr_verify_name(vr);
    } else if (vr != PURR_V_OK && vr != PURR_V_NO_KEY && vr != PURR_V_ROLE_MISMATCH && vr != PURR_V_BAD_SIGNATURE) {
        why = purr_verify_name(vr);                       /* secure mode off tolerates an unsigned image, never a damaged or wrong one */
    } else if ((uint64_t)hdr.payload_offset + hdr.payload_size > flen) {
        why = "the staged file is cut short";
    } else {
        why = purr_bootimg_check(file + hdr.payload_offset, hdr.payload_size, PURR_BOOTIMG_CHIP_ESP32S3);
    }
    if (why != NULL) {
        char m[96];
        snprintf(m, sizeof(m), "refused: %s", why);
        free(file);
        free(cur);
        bl_done(cli, fl, cfg, PURR_UPD_FAILED, m, 0);
        return;
    }
    const uint8_t *payload = file + hdr.payload_offset;
    size_t plen = hdr.payload_size;

    if (memcmp(cur, payload, plen) == 0) {                /* already in flash: a swap that finished but was cut off before it was recorded */
        free(file);
        free(cur);
        purr_fs_remove(&s_fs, BL_NEW);
        bl_done(cli, fl, cfg, PURR_UPD_UNCONFIRMED, "the new bootloader is in place; restarting to confirm it", 1);
        return;
    }

    char pw[96];
    if (!purr_bootupdate_power_ok(pw, sizeof(pw))) {
        free(file);
        free(cur);
        bl_done(cli, fl, cfg, PURR_UPD_FAILED, pw, 0);
        return;
    }

    /* The backup: everything below the partition table, saved and read back before anything changes. */
    purr_fs_mkdir(&s_fs, "/boot");
    uint8_t *check = NULL;
    uint32_t cn = 0;
    if (purr_fs_write(&s_fs, BL_BAK, cur, PURR_BOOTIMG_MAX) != 0 || purr_bl_read_file(BL_BAK, &check, &cn) != 0 ||
        cn != PURR_BOOTIMG_MAX || memcmp(check, cur, PURR_BOOTIMG_MAX) != 0) {
        free(check);
        free(file);
        free(cur);
        bl_done(cli, fl, cfg, PURR_UPD_FAILED, "could not save a backup of the current bootloader; nothing was changed", 0);
        return;
    }
    free(check);

    cfg->update.state = PURR_UPD_MOVING;
    purr_cfg_store(fl, cfg);                              /* recorded before the write, for crash safety */
    purr_cli_printf(cli, "bootloader: backup saved; writing %s...\n", hdr.version);
    purr_console_flush();
    if (purr_bootupdate_write(payload, plen) != 0) {
        int back = purr_bootupdate_write(cur, PURR_BOOTIMG_MAX);   /* straight back, from memory */
        free(file);
        free(cur);
        bl_done(cli, fl, cfg, PURR_UPD_FAILED, back == 0 ? "the write did not check out; the old bootloader was put back"
                                                          : "the write did not check out and the old one could not be put back: use the USB flasher", 1);
        return;
    }
    free(file);
    free(cur);
    purr_fs_remove(&s_fs, BL_NEW);
    bl_done(cli, fl, cfg, PURR_UPD_UNCONFIRMED, "installed; restarting to confirm it", 1);
}

/* KittenOS's side of PurrOS/SPEC.md section 6.1: acts on a pending system-file update that
 * stage_file_component() (above) recorded in purrcfg. Reboots (never returns) whenever it
 * actually did something; returns normally when there's nothing to do, so KittenOS's boot
 * continues into its own shell as usual. Only meaningful called from the recovery profile
 * (main.c) -- the normal system never writes any update state but NONE/CONFIRMED, so calling
 * this there would just be a no-op, but it's KittenOS's job by design (section 6.1: "KittenOS
 * performs the swap. It is never overwritten in normal use, so it can safely replace anything
 * else"). */
void purr_swap_setup(purr_cli_t *cli)
{
    purr_flash_t fl;
    purr_cfg_t cfg;
    if (load_cfg(cli, &fl, &cfg) < 0) {
        return;
    }
    purr_swap_action_t action = purr_swap_decide(&cfg.update, 3);
    if (action == PURR_SWAP_NOTHING) {
        return;
    }
    if (!purr_fs_mounted(&s_fs)) {
        purr_cli_puts(cli, "swap: no filesystem mounted, cannot act on the pending update\n");
        return;
    }

    if (cfg.update.target == PURR_COMP_BOOTLOADER && !PURR_BOOTLOADER_OTA) {      /* a request left by an earlier build: dropped, never acted on */
        cfg.update.state = PURR_UPD_FAILED;
        cfg.update.attempts = 0;
        purr_cfg_store(&fl, &cfg);
        purr_cli_puts(cli, "swap: bootloader updates over the air are turned off; the pending one is dropped\n");
        return;
    }
    if (cfg.update.target == PURR_COMP_BOOTLOADER &&
        (action == PURR_SWAP_DO_SWAP || action == PURR_SWAP_RESUME_MOVE || action == PURR_SWAP_ROLLBACK)) {
        bootloader_swap(cli, &fl, &cfg, action);          /* flash 0x0, with a backup: not a rename of files */
        return;
    }

    const char *name = purr_swap_filename(cfg.update.target);
    if (name == NULL) {
        purr_cli_puts(cli, "swap: pending update names an unknown component; giving up on it\n");
        cfg.update.state = PURR_UPD_FAILED;
        purr_cfg_store(&fl, &cfg);
        return;
    }
    char cur[40], bak[40], neu[40], bad[40];
    snprintf(cur, sizeof(cur), "/boot/%s", name);
    snprintf(bak, sizeof(bak), "/boot/%s.bak", name);
    snprintf(neu, sizeof(neu), "/boot/%s.new", name);
    snprintf(bad, sizeof(bad), "/boot/%s.bad", name);

    if (action == PURR_SWAP_ROLLBACK) {
        purr_cli_printf(cli, "swap: %s did not come up healthy, rolling back\n", name);
        purr_fs_remove(&s_fs, bad);             /* an older .bad, if any, loses to this one */
        purr_fs_rename(&s_fs, cur, bad);        /* best-effort: cur may already be gone */
        purr_fs_rename(&s_fs, bak, cur);
        cfg.update.state = PURR_UPD_FAILED;
        purr_cfg_store(&fl, &cfg);
        purr_console_flush();
        vTaskDelay(pdMS_TO_TICKS(1000));
        esp_restart();
    }

    if (action == PURR_SWAP_RETRY) {
        cfg.update.attempts++;
        purr_cli_printf(cli, "swap: %s not confirmed yet, trying again (%u/3)\n", name,
                        (unsigned)cfg.update.attempts);
        purr_cfg_store(&fl, &cfg);
        purr_console_flush();
        vTaskDelay(pdMS_TO_TICKS(1000));
        esp_restart();
    }

    /* DO_SWAP and RESUME_MOVE both end up here: verify again -- never trust a file just
     * because it was verified once before landing on flash -- then do whichever renames
     * haven't happened yet. is_bak_done distinguishes a fresh swap from one a crash caught
     * mid-way: RESUME_MOVE means a previous attempt got as far as recording MOVING before
     * being cut off, so the first rename may already have happened. */
    int is_bak_done = 0;
    if (action == PURR_SWAP_RESUME_MOVE) {
        int is_dir;
        uint32_t sz;
        is_bak_done = (purr_fs_stat(&s_fs, bak, &is_dir, &sz) == 0);
        purr_cli_printf(cli, "swap: resuming an interrupted swap of %s\n", name);
    } else {
        purr_cli_printf(cli, "swap: installing the staged %s\n", name);
    }

    int is_dir;
    uint32_t new_size;
    if (purr_fs_stat(&s_fs, neu, &is_dir, &new_size) != 0) {
        purr_cli_printf(cli, "swap: %s is missing; giving up on the update\n", neu);
        cfg.update.state = PURR_UPD_FAILED;
        purr_cfg_store(&fl, &cfg);
        return;
    }
    uint8_t *buf = malloc(new_size);
    if (buf == NULL) {
        purr_cli_puts(cli, "swap: out of memory verifying the staged file\n");
        return;
    }
    read_all_ctx_t rd = {buf, new_size, 0};
    if (purr_fs_read(&s_fs, neu, read_all_cb, &rd) != 0 || rd.got != new_size) {
        free(buf);
        purr_cli_printf(cli, "swap: could not read %s\n", neu);
        return;
    }

    purr_cfg_t view;
    os_cfg_view(&cfg, &view);
    purr_keybag_t bag;
    purr_keybag_build(&bag, purr_default_keys, purr_default_keys_count, &view);
    purr_verify_env_t env = {
        .chip_id = NET_INSTALL_CHIP, .bag = &bag, .crypto = &purr_crypto_mbedtls,
        .bootloader_version = 0, .version_floor = 0, .enforce_floor = 0,
    };
    install_mem_ctx_t rdctx = {buf, new_size};
    purr_image_header_t hdr;
    purr_verify_result_t vr = purr_image_verify(&env, install_mem_read, &rdctx, new_size, &hdr);
    free(buf);
    if (hdr.magic != PURR_IMAGE_MAGIC || (vr != PURR_V_OK && view.secure_mode != PURR_SECURE_OFF)) {
        purr_cli_printf(cli, "swap: %s failed re-verification (%s); giving up on the update\n",
                        neu, purr_verify_name(vr));
        cfg.update.state = PURR_UPD_FAILED;
        purr_cfg_store(&fl, &cfg);
        return;
    }

    cfg.update.state = PURR_UPD_MOVING;
    purr_cfg_store(&fl, &cfg);           /* recorded before either rename, for crash safety */

    if (!is_bak_done) {
        purr_fs_remove(&s_fs, bak);      /* a stale .bak from a much older cycle, if any */
        purr_fs_rename(&s_fs, cur, bak); /* cur may not exist yet (first-ever install): fine */
    }
    if (purr_fs_rename(&s_fs, neu, cur) != 0) {
        purr_cli_printf(cli, "swap: could not move %s into place\n", neu);
        return;                          /* stays MOVING; the next boot resumes it */
    }

    cfg.update.state = PURR_UPD_UNCONFIRMED;
    cfg.update.attempts = 0;
    cfg.boot_fail_count = 0;                         /* a restart that follows an update is not a failed start (the loader does the same after a flash): it must not make the next start set the downloaded drivers aside */
    purr_cfg_store(&fl, &cfg);
    purr_cli_printf(cli, "swap: %s installed, restarting to confirm it\n", name);
    purr_console_flush();
    vTaskDelay(pdMS_TO_TICKS(1000));
    esp_restart();
}
