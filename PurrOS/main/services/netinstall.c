/* services/netinstall.c - the network install (a component, the modules, the drivers, a UI pack), moved out of commands.c (plan1.md, D25 order f). Behaviour unchanged. */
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

#define s_fs (*purr_login_fs())

/* ---------------------------------------------------------------- net install */

typedef struct {
    const uint8_t *base;
    size_t size;
} install_mem_ctx_t;

static int install_mem_read(void *ctx, uint32_t offset, void *buf, uint32_t len)
{
    install_mem_ctx_t *m = ctx;
    if ((uint64_t)offset + len > m->size) {
        return -1;
    }
    memcpy(buf, m->base + offset, len);
    return 0;
}

/* Resolves `name` against the directory `base_url` sits in, same as the recovery loader. */
static void resolve_manifest_url(const char *base_url, const char *name, char *out, size_t cap)
{
    const char *slash = strrchr(base_url, '/');
    size_t dir_len = slash ? (size_t)(slash - base_url) + 1 : 0;
    if (dir_len >= cap) {
        dir_len = 0;
    }
    memcpy(out, base_url, dir_len);
    snprintf(out + dir_len, cap - dir_len, "%s", name);
}

/* The partition-level components net_install can write: a raw esp_partition erase+write,
 * verified as PURR_IMG_MODULE with the subtype below. purr_role_may_sign() (purr_keybag.c)
 * requires PURR_ROLE_BOOT for every one of these -- the same trust tier as the boot package
 * itself -- so this table can never be used to smuggle a SYSTEM-signed image into a boot-critical
 * slot.
 *
 * File-staged components (CoreOS, AppManager, the runtimes, the drivers bundle) go through
 * LittleFS's /boot <name>.new staging instead (OTA/SPEC.md section 3), not this table -- that
 * path isn't built yet.
 *
 * kittenos is deliberately never on this list: only the recovery loader's own
 * install_kittenos() (recovery_loader.c) may write the kittenos partition, from the one profile
 * (minimal) that never runs alongside a general shell. That keeps the fallback tier safe from
 * whatever is running above it, including a compromised or buggy full/recovery-profile system. */
typedef struct {
    const char *name;             /* net_install's component argument, and the manifest's */
    uint8_t     subtype;          /* PURR_MOD_* -- image_type is always PURR_IMG_MODULE */
    const char *partition_label;  /* esp_partition label to erase + write */
} net_install_component_t;

static const net_install_component_t s_net_install_components[] = {
    {"kernel",  PURR_MOD_KERNEL,  "kernel"},
    {"loader",  PURR_MOD_LOADER,  "loader"},
    {"bootpkg", PURR_MOD_BOOTPKG, "bootpkg"},
    /* A shell's picture pack is a FILE in LittleFS now (/ui/<shell>/pack.bin, plan1.md "Flash map v2"), written by install_ui_pack() below, so there is no partition. */
    {"ui_w10m", PURR_MOD_UIASSETS, NULL},
    {"ui_android", PURR_MOD_UIASSETS, NULL},
};

/* 1 = leave Broken Kitty as it is: the installed one is newer, or it is exactly the one on offer (a rebuild with the same version is installed). */
static int loader_is_current(purr_cli_t *cli, const purr_manifest_entry_t *entry)
{
    const esp_partition_t *p = esp_partition_find_first(ESP_PARTITION_TYPE_ANY, ESP_PARTITION_SUBTYPE_ANY, "loader");
    purr_image_header_t h;
    uint32_t have = 0, want = 0;
    if (p == NULL || purr_slot_trailer_header(p, &h) != 0) {
        return 0;
    }
    if (purr_version_parse(h.version, strnlen(h.version, sizeof(h.version)), &have) == 0 &&
        purr_version_parse(entry->version, strlen(entry->version), &want) == 0 && have > want) {
        purr_cli_printf(cli, "Broken Kitty %.*s is newer than the server's; left alone\n", (int)sizeof(h.version), h.version);
        return 1;
    }
    if (entry->have_payload_sha256 && entry->payload_size == h.payload_size && memcmp(entry->payload_sha256, h.payload_sha256, PURR_SHA256_LEN) == 0 &&
        have == want) {
        purr_cli_puts(cli, "Broken Kitty is up to date\n");
        return 1;
    }
    return 0;
}

static int is_ui_pack(const char *component)
{
    return strcmp(component, "ui_w10m") == 0 || strcmp(component, "ui_android") == 0;
}

/* File-staged components (PurrOS/SPEC.md section 6.1, purr_swap.h): CoreOS, AppManager, the
 * runtimes and the drivers bundle actually live as files in /boot, so net_install stages
 * <name>.new there and asks KittenOS to do the swap on the next boot, instead of writing a
 * partition directly. purr_role_may_sign() still requires PURR_ROLE_BOOT for coreos, same tier
 * as kernel/loader/bootpkg; appmanager/runtime/devbundle need PURR_ROLE_SYSTEM
 * (purr_keybag.c) -- net_install doesn't pick the role, purr_image_verify() already enforces
 * whichever one the subtype demands. */
typedef struct {
    const char *name;
    uint8_t     subtype;      /* PURR_MOD_* -- image_type is always PURR_IMG_MODULE */
    uint8_t     comp_id;      /* PURR_COMP_* -- purrcfg's update.target and floors[] key */
} net_install_staged_t;

static const net_install_staged_t s_net_install_staged[] = {
    {"coreos",     PURR_MOD_COREOS,     PURR_COMP_COREOS},
    {"appmanager", PURR_MOD_APPMANAGER, PURR_COMP_APPMANAGER},
    {"runtime",    PURR_MOD_RUNTIME,    PURR_COMP_RUNTIME},
    {"devbundle",  PURR_MOD_DEVBUNDLE,  PURR_COMP_DEVBUNDLE},
    {"bootloader", PURR_MOD_BOOTLOADER, PURR_COMP_BOOTLOADER},      /* staged here, written to flash 0x0 by KittenOS's swap with a backup (bootloader_swap) */
};

/* The current version floor for a component, or 0 if none is set yet (purr_cfg_t.floors,
 * purr_abi.h). Linear scan of 8 slots, not worth a better structure. */
uint32_t find_floor(const purr_cfg_t *cfg, uint8_t comp_id)
{
    for (int i = 0; i < PURR_FLOOR_SLOTS; i++) {
        if (cfg->floors[i].component == comp_id) {
            return cfg->floors[i].version;
        }
    }
    return 0;
}

/* Raises comp_id's floor to version, into an empty slot or the component's existing one.
 * Silently does nothing if every slot is already used by a different component -- floors are
 * never removed, so this should not happen with only 8 real components to track. */
void raise_floor(purr_cfg_t *cfg, uint8_t comp_id, uint32_t version)
{
    int free_slot = -1;
    for (int i = 0; i < PURR_FLOOR_SLOTS; i++) {
        if (cfg->floors[i].component == comp_id) {
            if (version > cfg->floors[i].version) {
                cfg->floors[i].version = version;
            }
            return;
        }
        if (free_slot < 0 && cfg->floors[i].component == 0) {
            free_slot = i;
        }
    }
    if (free_slot >= 0) {
        cfg->floors[free_slot].component = comp_id;
        cfg->floors[free_slot].version = version;
    }
}

/* Verifies a downloaded image as a file-staged component and stages it (PurrOS/SPEC.md section
 * 6.1, step 1-3: stage, verify, request). Writes /boot/<name>.new, records the request in
 * purrcfg (state REQUESTED) and sets FORCE_RECOVERY so the next reboot goes to KittenOS, which
 * does the actual swap (purr_swap_setup(), below). Never touches the file's final name itself
 * -- that rename is KittenOS's job alone, so a compromised or buggy full-profile session can
 * stage a bad file but can never make it live. */
static int stage_file_component(purr_cli_t *cli, const char *component,
                                const net_install_staged_t *staged,
                                const uint8_t *image, size_t image_len)
{
    if (!purr_fs_mounted(&s_fs)) {
        purr_cli_puts(cli, "no filesystem mounted (run: format --yes)\n");
        return 1;
    }

    purr_flash_t fl;
    purr_cfg_t cfg;
    if (purr_cfgstore_open(&fl) != 0 || purr_cfg_load(&fl, &cfg, NULL) < 0) {
        purr_cfg_defaults(&cfg);
    }
    purr_cfg_t view;
    os_cfg_view(&cfg, &view);
    purr_keybag_t bag;
    purr_keybag_build(&bag, purr_default_keys, purr_default_keys_count, &view);
    purr_verify_env_t env = {
        .chip_id = NET_INSTALL_CHIP, .bag = &bag, .crypto = &purr_crypto_mbedtls,
        .bootloader_version = 0,
        .version_floor = find_floor(&cfg, staged->comp_id),
        .enforce_floor = (view.secure_mode == PURR_SECURE_ENFORCE),
    };
    install_mem_ctx_t rdctx = {image, image_len};
    purr_image_header_t hdr;
    purr_verify_result_t vr = purr_image_verify(&env, install_mem_read, &rdctx, (uint32_t)image_len, &hdr);

    if (hdr.magic != PURR_IMAGE_MAGIC || hdr.image_type != PURR_IMG_MODULE ||
        PURR_FLAGS_SUBTYPE(hdr.flags) != staged->subtype) {
        purr_cli_printf(cli, "not a %s image\n", component);
        return 1;
    }
    if (vr != PURR_V_OK && view.secure_mode != PURR_SECURE_OFF) {
        purr_cli_printf(cli, "verification failed: %s\n", purr_verify_name(vr));
        return 1;
    }
    if (vr != PURR_V_OK) {
        purr_cli_printf(cli, "unverified (%s), accepted because secure mode is off\n",
                        purr_verify_name(vr));
    }

    uint32_t version = 0;
    purr_version_parse(hdr.version, sizeof(hdr.version), &version);

    char path[48];
    snprintf(path, sizeof(path), "/boot/%s.new", purr_swap_filename(staged->comp_id));
    purr_fs_mkdir(&s_fs, "/boot");   /* ignore the error if it already exists */
    if (purr_fs_write(&s_fs, path, image, image_len) != 0) {
        purr_cli_printf(cli, "could not stage %s\n", path);
        return 1;
    }

    cfg.update.target = staged->comp_id;
    cfg.update.state = PURR_UPD_REQUESTED;
    cfg.update.attempts = 0;
    cfg.update.version = version;
    purr_cfg_set_flag(&cfg, PURR_CFGF_FORCE_RECOVERY);
    if (purr_cfg_store(&fl, &cfg) != 0) {
        purr_cli_puts(cli, "purrcfg: could not record the update request\n");
        return 1;
    }
    purr_cli_printf(cli, "%s %s staged. Run: reboot\n", component, hdr.version);
    return 0;
}

static int purr_net_install_modules(purr_cli_t *cli);

/* Installs a component from the recovery manifest (Install/SPEC.md's network install, run from
 * an already-working system instead of the recovery loader). Defaults to "kernel" when called
 * with no component name.
 *
 * Stays a core-only function, never called directly by a module: it touches purr_fs_t, the
 * signing key bag, and raw esp_partition/OTA APIs, exactly what Modules/SPEC.md's
 * domain-level-only rule keeps out of a module's reach. The netinstall module
 * (Modules/netinstall/netinstall_module.c) reaches it only through the single opaque
 * core_table_net_install() wrapper below. */
static int sha_feed(void *ctx, const void *data, uint32_t len)
{
    purr_sha256_update((purr_sha256_t *)ctx, data, len);
    return 0;
}

/* Writes a shell's picture pack as /ui/<shell>/pack.bin (the component is ui_<shell>). The container's signature was checked by the caller; the pack carries its own
 * CRC, which the UI checks again at start. Skips the write when the same pack is already there, and reads the file back to compare before saying it worked. */
static int install_ui_pack(purr_cli_t *cli, const char *component, const char *version, const uint8_t *pack, uint32_t len, const uint8_t *want_hash)
{
    purr_fs_t *fs = purr_login_fs();
    if (fs == NULL || !purr_fs_mounted(fs)) {
        purr_cli_puts(cli, "the file system is not available, so the picture pack cannot be installed\n");
        return 1;
    }
    char dir[32], path[48];
    snprintf(dir, sizeof(dir), "/ui/%s", component + 3);              /* ui_w10m -> /ui/w10m */
    snprintf(path, sizeof(path), "%s/pack.bin", dir);
    uint8_t hd[PURR_SHA256_LEN];
    purr_sha256_t hs;
    purr_sha256_init(&hs);
    if (purr_fs_read(fs, path, sha_feed, &hs) == 0) {
        purr_sha256_final(&hs, hd);
        if (memcmp(hd, want_hash, sizeof(hd)) == 0) {
            purr_cli_printf(cli, "%s %s is already installed\n", component, version);
            return 0;
        }
    }
    purr_fs_mkdir(fs, "/ui");                                          /* ignored if they exist */
    purr_fs_mkdir(fs, dir);
    purr_cli_printf(cli, "writing %s...\n", path);
    purr_console_flush();
    if (purr_fs_write_kept(fs, path, pack, len) != 0) {
        purr_cli_puts(cli, "write failed\n");
        return 1;
    }
    purr_sha256_init(&hs);
    if (purr_fs_read(fs, path, sha_feed, &hs) != 0) {
        purr_cli_puts(cli, "read-back failed\n");
        return 1;
    }
    purr_sha256_final(&hs, hd);
    if (memcmp(hd, want_hash, sizeof(hd)) != 0) {
        purr_cli_puts(cli, "read-back hash mismatch: the write did not take\n");
        return 1;
    }
    purr_cli_printf(cli, "%s %s installed. It takes effect at the next start.\n", component, version);
    return 0;
}

/* `netinstall drivers`: the release's driver image (OTA/SPEC.md, the `drivers` component) into the drivers partition, or, on a board whose flash map has none (flash map v2),
 * each driver as a file in /boot/drivers. The kernel goes first (a release's drivers need its bus ABI; a newer kernel still serves every older driver, never the other way round),
 * so a blob that asks for more than this kernel serves is refused with the order to follow. Nothing is erased before the image has been downloaded, hash-checked and checked slot by slot. */
static int net_install_drivers(purr_cli_t *cli, const purr_manifest_entry_t *entry)
{
    if (entry->abi_min > PURR_DRIVER_BUS_ABI_VERSION) {
        purr_cli_printf(cli, "these drivers need driver bus ABI %u and this kernel serves %u: update the kernel first, restart, then run: netinstall drivers\n",
                        (unsigned)entry->abi_min, (unsigned)PURR_DRIVER_BUS_ABI_VERSION);
        return 1;
    }
    if (purr_drvpart_present() && purr_drvpart_matches(entry->size, entry->sha256)) {
        purr_cli_puts(cli, "the drivers are up to date\n");
        return 0;
    }
    char url[256];
    resolve_manifest_url(purr_recovery_manifest_url(), entry->file, url, sizeof(url));
    purr_cli_printf(cli, "downloading %s...\n", entry->file);
    purr_console_flush();
    uint8_t *image = NULL;
    size_t len = 0;
    esp_err_t fe = purr_fetch_alloc_checked(url, &image, &len, PURR_DRVPART_SIZE, entry->size, entry->sha256);
    if (fe != ESP_OK) {
        purr_cli_puts(cli, fe == ESP_ERR_INVALID_SIZE || fe == ESP_ERR_INVALID_CRC ? "download does not match the manifest (size or hash)\n" : "download failed\n");
        return 1;
    }
    int n = purr_drvpart_check_image(image, (uint32_t)len);
    if (n <= 0) {
        free(image);
        purr_cli_puts(cli, n == 0 ? "the drivers image holds no driver; nothing is changed\n" : "the drivers image is damaged; nothing is changed\n");
        return 1;
    }
    int rc = 0;
    if (purr_drvpart_present()) {
        char why[64];
        if (purr_drvpart_install(image, (uint32_t)len, why, sizeof(why)) != 0) {
            purr_cli_printf(cli, "%s\n", why);
            rc = 1;
        } else {
            purr_cli_printf(cli, "%d driver(s) written to the drivers partition. They take effect at the next start.\n", n);
        }
    } else {                                                     /* an older flash map: the drivers are files, planted now */
        for (int i = 0; i < PURR_DRVPART_SLOTS; i++) {
            const char *file;
            const uint8_t *cat;
            uint32_t cat_len;
            if (purr_drvpart_image_slot(image, (uint32_t)len, i, &file, &cat, &cat_len) != 0) {
                continue;
            }
            char path[64];
            snprintf(path, sizeof(path), "%s/%s", PURR_DRIVERS_DIR, file);
            if (purr_fs_write(&s_fs, path, cat, cat_len) < 0) {
                purr_cli_printf(cli, "could not write %s\n", path);
                rc = 1;
            }
        }
        if (rc == 0) {
            purr_cli_printf(cli, "%d driver(s) written to %s (this board has no drivers partition). They take effect at the next start.\n", n, PURR_DRIVERS_DIR);
        }
    }
    free(image);
    return rc;
}

int purr_net_install_run(purr_cli_t *cli, const char *component)
{
    if (strcmp(component, "modules") == 0) {
        return purr_net_install_modules(cli);
    }

    purr_cli_printf(cli, "netinstall: %s\n", component);
    purr_console_flush();

    purr_net_status_t st;
    purr_net_status(&st);
    if (!st.connected) {
        purr_cli_puts(cli, "not connected. run: wifi connect <ssid> [password]\n");
        return 1;
    }

    purr_cli_puts(cli, "fetching the recovery manifest...\n");
    purr_console_flush();
    uint8_t *manifest_buf = NULL;
    size_t manifest_len = 0;
    if (purr_fetch_alloc(purr_recovery_manifest_url(), &manifest_buf, &manifest_len,
                         32 * 1024) != ESP_OK) {
        purr_cli_puts(cli, "could not fetch the manifest\n");
        return 1;
    }
    purr_manifest_t man;
    purr_manifest_parse(&man, (const char *)manifest_buf, manifest_len);
    free(manifest_buf);

    const purr_manifest_entry_t *entry = purr_manifest_find(&man, component, CONFIG_IDF_TARGET,
                                                             purr_board()->name);
    if (entry == NULL && is_ui_pack(component)) {                    /* a release need not carry a picture pack: that is not a failure */
        purr_cli_puts(cli, "no UI pack in this release\n");
        return 0;
    }
    if (entry == NULL) {
        purr_cli_printf(cli, "no %s entry for this board in the manifest\n", component);
        return 1;
    }
    purr_cli_printf(cli, "found %s %s (%u bytes)\n", component, entry->version, (unsigned)entry->size);
    if (strcmp(component, "drivers") == 0) {
        return net_install_drivers(cli, entry);
    }

    if (strcmp(component, "loader") == 0 && loader_is_current(cli, entry)) {
        return 0;
    }

    if (strcmp(component, "bootloader") == 0 && !PURR_BOOTLOADER_OTA) {
        purr_cli_puts(cli, "bootloader updates over the air are turned off; the bootloader is left as it is\n");
        return 0;
    }
    if (strcmp(component, "bootloader") == 0) {                /* only ever replace the running bootloader with a newer one */
        purr_handoff_t hh;
        uint32_t want = 0, have = purr_kernel_handoff(&hh) == 0 ? hh.bootloader_version : 0;
        purr_version_parse(entry->version, strlen(entry->version), &want);
        if (have == 0) {                                       /* no version from the running bootloader: nothing says the one on offer is newer */
            purr_cli_puts(cli, "the running bootloader's version is unknown, so it is left as it is\n");
            return 0;
        }
        if (want <= have) {
            purr_cli_printf(cli, "the bootloader is up to date (%u.%u.%u)\n", (unsigned)(have >> 24), (unsigned)((have >> 16) & 0xFF),
                            (unsigned)(have & 0xFFFF));
            return 0;
        }
    }

    char image_url[256];
    resolve_manifest_url(purr_recovery_manifest_url(), entry->file, image_url, sizeof(image_url));
    purr_cli_printf(cli, "downloading %s...\n", entry->file);
    purr_console_flush();

    uint8_t *image = NULL;
    size_t image_len = 0;
    size_t max_len = is_ui_pack(component) ? 5 * 1024 * 1024 : 2 * 1024 * 1024;                 /* a picture pack is limited to 5 MB */
    if (is_ui_pack(component) && heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) < (size_t)entry->size + 4096) {
        /* The pack is downloaded into one block of PSRAM and checked before anything is erased; say so plainly if there is no such block (apps running). */
        purr_cli_printf(cli, "not enough free memory for the %u byte pack (largest block %u). Close apps or restart, then run: netinstall %s\n",
                        (unsigned)entry->size, (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT), component);
        return 1;
    }
    esp_err_t fe = purr_fetch_alloc_checked(image_url, &image, &image_len, max_len, entry->size, entry->sha256);       /* three tries, each checked */
    if (fe != ESP_OK) {
        purr_cli_puts(cli, fe == ESP_ERR_INVALID_SIZE || fe == ESP_ERR_INVALID_CRC ? "download does not match the manifest (size or hash)\n" : "download failed\n");
        return 1;
    }
    uint8_t got_hash[PURR_SHA256_LEN];
    purr_sha256(image, image_len, got_hash);

    purr_cli_puts(cli, "verifying...\n");
    purr_console_flush();

    const net_install_component_t *comp = NULL;
    for (size_t i = 0; i < sizeof(s_net_install_components) / sizeof(s_net_install_components[0]); i++) {
        if (strcmp(component, s_net_install_components[i].name) == 0) {
            comp = &s_net_install_components[i];
            break;
        }
    }
    if (comp == NULL) {
        const net_install_staged_t *staged = NULL;
        for (size_t i = 0; i < sizeof(s_net_install_staged) / sizeof(s_net_install_staged[0]); i++) {
            if (strcmp(component, s_net_install_staged[i].name) == 0) {
                staged = &s_net_install_staged[i];
                break;
            }
        }
        if (staged != NULL) {
            int r = stage_file_component(cli, component, staged, image, image_len);
            free(image);
            return r;
        }
        free(image);
        purr_cli_printf(cli, "netinstall: unknown component '%s'\n", component);
        return 1;
    }

    purr_flash_t fl;
    purr_cfg_t cfg;
    if (purr_cfgstore_open(&fl) != 0 || purr_cfg_load(&fl, &cfg, NULL) < 0) {
        purr_cfg_defaults(&cfg);
    }
    purr_cfg_t view;
    os_cfg_view(&cfg, &view);
    purr_keybag_t bag;
    purr_keybag_build(&bag, purr_default_keys, purr_default_keys_count, &view);
    purr_verify_env_t env = {
        .chip_id = NET_INSTALL_CHIP, .bag = &bag, .crypto = &purr_crypto_mbedtls,
        .bootloader_version = 0, .version_floor = 0, .enforce_floor = 0,
    };
    install_mem_ctx_t rdctx = {image, image_len};
    purr_image_header_t hdr;
    purr_verify_result_t vr = purr_image_verify(&env, install_mem_read, &rdctx, (uint32_t)image_len, &hdr);

    if (hdr.magic != PURR_IMAGE_MAGIC || hdr.image_type != PURR_IMG_MODULE ||
        PURR_FLAGS_SUBTYPE(hdr.flags) != comp->subtype) {
        free(image);
        purr_cli_printf(cli, "not a %s image\n", component);
        return 1;
    }
    if (vr != PURR_V_OK && view.secure_mode != PURR_SECURE_OFF) {
        free(image);
        purr_cli_printf(cli, "verification failed: %s\n", purr_verify_name(vr));
        return 1;
    }
    if (vr != PURR_V_OK) {
        purr_cli_printf(cli, "unverified (%s), accepted because secure mode is off\n",
                        purr_verify_name(vr));
    }

    if (is_ui_pack(component)) {                       /* a picture pack is a file in LittleFS, not a partition */
        int r = install_ui_pack(cli, component, hdr.version, image + hdr.payload_offset, hdr.payload_size, hdr.payload_sha256);
        free(image);
        return r;
    }
    const esp_partition_t *slot = esp_partition_find_first(ESP_PARTITION_TYPE_ANY,
                                                            ESP_PARTITION_SUBTYPE_ANY,
                                                            comp->partition_label);
    if (slot == NULL) {
        free(image);
        purr_cli_printf(cli, "no %s partition on this board\n", comp->partition_label);
        return 1;
    }
    /* documentation/FINDINGS.md F-13, fixed 2026-10-01: the boot package's own partition must
     * hold the WHOLE signed container, not just the payload -- purr_bootpkg.c's load_package()
     * reads and verifies a purr_image_header_t directly from the partition's own start, the
     * same way the module/kernelmod loaders do for a file. kernel and loader are plain ESP app
     * images with no such header, so they still get just the payload, same as before. Writing
     * the stripped payload into bootpkg's slot (the old behavior, for every component alike)
     * left the bootloader unable to find a PURR image there at all ("no PURR image (partition
     * empty?)"), quietly removing the boot menu on the very next boot. */
    int whole_container = (comp->subtype == PURR_MOD_BOOTPKG);
    const uint8_t *write_data = whole_container ? image : (image + hdr.payload_offset);
    uint32_t write_len = whole_container ? (uint32_t)image_len : hdr.payload_size;
    const uint8_t *verify_hash = whole_container ? got_hash : hdr.payload_sha256;

    /* kernel and loader also carry a signature trailer in the partition's last sector
     * (bootloader/SPEC.md section 3.1), so the image has to leave that sector free. */
    if (whole_container ? write_len > slot->size : !purr_slot_trailer_fits(slot, write_len)) {
        free(image);
        purr_cli_printf(cli, "the image is bigger than the %s partition\n", comp->partition_label);
        return 1;
    }

    purr_cli_printf(cli, "writing to %s...\n", comp->partition_label);
    purr_console_flush();
    if (purr_io_partition_erase_range(slot, 0, slot->size) != ESP_OK ||
        purr_io_partition_write(slot, 0, write_data, write_len) != ESP_OK) {
        free(image);
        purr_cli_puts(cli, "write failed\n");
        return 1;
    }

    /* Read back and compare, rather than trust the write. */
    uint8_t chunk[512];
    purr_sha256_t sha;
    uint8_t digest[PURR_SHA256_LEN];
    purr_sha256_init(&sha);
    for (uint32_t off = 0; off < write_len; off += sizeof(chunk)) {
        uint32_t n = write_len - off;
        if (n > sizeof(chunk)) {
            n = sizeof(chunk);
        }
        if (purr_io_partition_read(slot, off, chunk, n) != ESP_OK) {
            free(image);
            purr_cli_puts(cli, "read-back failed\n");
            return 1;
        }
        purr_sha256_update(&sha, chunk, n);
    }
    purr_sha256_final(&sha, digest);
    free(image);
    if (memcmp(digest, verify_hash, sizeof(digest)) != 0) {
        purr_cli_puts(cli, "read-back hash mismatch: the write did not take\n");
        return 1;
    }

    /* The signature trailer (bootloader/SPEC.md section 3.1): the signed container header,
     * copied into the partition's last sector, so the bootloader can verify this slot. The
     * boot package is the exception -- it holds the whole container from offset 0. Then check
     * the result exactly the way the bootloader will. */
    if (!whole_container) {
        if (purr_slot_trailer_write(slot, &hdr) != 0) {
            purr_cli_puts(cli, "could not write the signature trailer\n");
            return 1;
        }
        purr_verify_result_t tv = purr_slot_trailer_check(&env, slot, PURR_IMG_MODULE, comp->subtype);
        if (tv != PURR_V_OK) {
            if (view.secure_mode != PURR_SECURE_OFF) {
                purr_cli_printf(cli, "installed, but the bootloader would reject it: %s\n",
                                purr_verify_name(tv));
                return 1;
            }
            purr_cli_printf(cli, "no valid signature trailer (%s); fine while secure mode is off\n",
                            purr_verify_name(tv));
        }
    }

    /* There is no boot-target selection step: the PURR bootloader picks kernel, kittenos or
     * loader itself (bootloader/SPEC.md section 6) and the `otadata` partition that
     * esp_ota_set_boot_partition() writes was dropped from the layout on 2026-10-25 -- nothing
     * read it. The write above, with its signature trailer, is the whole install. */
    purr_cli_printf(cli, "%s %s installed. Run: reboot\n", component, hdr.version);
    return 0;
}

/* `netinstall modules` (OTA/SPEC.md sections 3 and 6.1): fetches the module index, a
 * separate, smaller manifest from the recovery one above, and installs every entry that
 * matches this chip/board straight to /system or /kernelmods, no staging/swap dance -- unlike
 * the components above, a bad write here can't brick anything (the module loader already
 * quarantines a bad file gracefully, Modules/SPEC.md section 7.1), so there's nothing a
 * rollback would protect. This is the real replacement for plant_temp_modules()'s embedded-
 * firmware stand-in (PurrOS/components/coreos/SPEC.md section 10): once this is in regular
 * use, that automatic call goes away. */
static int purr_net_install_modules(purr_cli_t *cli)
{
    if (!purr_fs_mounted(&s_fs)) {
        purr_cli_puts(cli, "no filesystem mounted (run: format --yes)\n");
        return 1;
    }
    purr_net_status_t st;
    purr_net_status(&st);
    if (!st.connected) {
        purr_cli_puts(cli, "not connected. run: wifi connect <ssid> [password]\n");
        return 1;
    }

    purr_cli_puts(cli, "fetching the module index...\n");
    purr_console_flush();
    uint8_t *idx_buf = NULL;
    size_t idx_len = 0;
    if (purr_fetch_alloc(purr_recovery_modules_url(), &idx_buf, &idx_len, 32 * 1024) != ESP_OK) {
        purr_cli_puts(cli, "could not fetch the module index\n");
        return 1;
    }
    purr_manifest_t idx;
    purr_manifest_parse(&idx, (const char *)idx_buf, idx_len);
    free(idx_buf);

    purr_flash_t fl;
    purr_cfg_t cfg;
    if (purr_cfgstore_open(&fl) != 0 || purr_cfg_load(&fl, &cfg, NULL) < 0) {
        purr_cfg_defaults(&cfg);
    }
    purr_cfg_t view;
    os_cfg_view(&cfg, &view);
    purr_keybag_t bag;
    purr_keybag_build(&bag, purr_default_keys, purr_default_keys_count, &view);
    purr_verify_env_t env = {
        .chip_id = NET_INSTALL_CHIP, .bag = &bag, .crypto = &purr_crypto_mbedtls,
        .bootloader_version = 0, .version_floor = 0, .enforce_floor = 0,
    };

    purr_fs_mkdir(&s_fs, PURR_MODULES_DIR);
    purr_fs_mkdir(&s_fs, PURR_KERNELMODS_DIR);

    int installed = 0, skipped = 0, failed = 0;
    for (int i = 0; i < idx.count; i++) {
        const purr_manifest_entry_t *e = &idx.entries[i];
        int is_module = strcmp(e->type, "module") == 0;
        int is_kernelmod = strcmp(e->type, "kernelmod") == 0;
        int is_app = strcmp(e->type, "app") == 0;               /* an app package of the release: /apps/<name>/package.cat, never a kernel module */
        if (is_app && (e->component[0] == '\0' || strspn(e->component, "abcdefghijklmnopqrstuvwxyz0123456789_") != strlen(e->component))) {
            purr_cli_puts(cli, "an app entry with a bad name is left out\n");
            failed++;
            continue;
        }
        if (!is_module && !is_kernelmod && !is_app) {
            continue;                                   /* not a module-index-shaped entry */
        }
        if ((strcmp(e->chip, "any") != 0 && strcmp(e->chip, CONFIG_IDF_TARGET) != 0) ||
            (strcmp(e->board, "any") != 0 && strcmp(e->board, purr_board()->name) != 0)) {
            skipped++;
            continue;
        }

        char url[256];
        resolve_manifest_url(purr_recovery_modules_url(), e->file, url, sizeof(url));
        purr_cli_printf(cli, "fetching %s...\n", e->component);
        purr_console_flush();
        uint8_t *data = NULL;
        size_t data_len = 0;
        if (purr_fetch_alloc(url, &data, &data_len, 256 * 1024) != ESP_OK) {
            purr_cli_printf(cli, "%s: download failed\n", e->component);
            failed++;
            continue;
        }
        uint8_t got_hash[PURR_SHA256_LEN];
        purr_sha256(data, data_len, got_hash);
        if (data_len != e->size || memcmp(got_hash, e->sha256, PURR_SHA256_LEN) != 0) {
            free(data);
            purr_cli_printf(cli, "%s: does not match the index (size or hash)\n", e->component);
            failed++;
            continue;
        }

        install_mem_ctx_t rdctx = {data, data_len};
        purr_image_header_t hdr;
        purr_verify_result_t vr = purr_image_verify(&env, install_mem_read, &rdctx, (uint32_t)data_len, &hdr);
        if (hdr.magic != PURR_IMAGE_MAGIC || hdr.image_type != (is_app ? PURR_IMG_APP : PURR_IMG_MODULE)) {
            free(data);
            purr_cli_printf(cli, "%s: not %s image\n", e->component, is_app ? "an app" : "a module");
            failed++;
            continue;
        }
        if (vr != PURR_V_OK && view.secure_mode != PURR_SECURE_OFF) {
            free(data);
            purr_cli_printf(cli, "%s: verification failed (%s)\n", e->component, purr_verify_name(vr));
            failed++;
            continue;
        }

        char path[64];
        if (is_app) {
            purr_fs_mkdir(&s_fs, "/apps");                      /* ignored if they exist */
            snprintf(path, sizeof(path), "/apps/%s", e->component);
            purr_fs_mkdir(&s_fs, path);
            snprintf(path, sizeof(path), "/apps/%s/package.cat", e->component);
        } else {
            snprintf(path, sizeof(path), "%s/%s.cat", is_module ? PURR_MODULES_DIR : PURR_KERNELMODS_DIR,
                    e->component);
        }
        if (purr_fs_write(&s_fs, path, data, data_len) != 0) {
            free(data);
            purr_cli_printf(cli, "%s: could not write %s\n", e->component, path);
            failed++;
            continue;
        }
        free(data);
        purr_cli_printf(cli, "%s %s installed to %s\n", e->component, hdr.version, path);
        installed++;
#if CONFIG_PURR_PROFILE_FULL
        if (is_app) {                                       /* KittenOS only writes it; the full system copies it into the user's apps */
            purr_system_app_sync(e->component);
        }
#endif
    }

    purr_cli_printf(cli, "modules: %d installed, %d skipped (chip/board), %d failed\n",
                    installed, skipped, failed);
    return failed != 0;
}

