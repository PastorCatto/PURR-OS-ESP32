/*
 * purr_appmgr.h - storage and registry for installed apps (AppManager/SPEC.md sections 4-5).
 *
 * Plain C over purr_fs (already host-testable against a RAM disk), so this is too. Local
 * apps only: add, remove, list. No running an app (AppRuntime's job, not built) and no
 * transport (MTP etc.; a caller hands over a package already fully in memory).
 *
 * Layout on the apps filesystem: one folder per app, `<name>/package.cat` holding the
 * signed image. The filesystem is the source of truth; the registry here is a cache built
 * by scanning it, so it is always rebuildable and never has to be migrated.
 */
#ifndef PURR_APPMGR_H
#define PURR_APPMGR_H

#include <stddef.h>
#include <stdint.h>

#include "purr_abi.h"
#include "purr_cfg.h"
#include "purr_fs.h"
#include "purr_secdb.h"
#include "purr_verify.h"

#ifdef __cplusplus
extern "C" {
#endif

#define PURR_APP_MAX      32     /* Users/SPEC.md's MAX_APPS-style cap; a fixed table, no heap */
#define PURR_APP_NAME_LEN 32

typedef struct {
    char name[PURR_APP_NAME_LEN];
    char version[PURR_VERSION_LEN];
    uint32_t size;                /* the whole .cat file, not just the payload */
    uint8_t chip_ok;               /* its chip_id matches this device, or PURR_CHIP_ANY */
    uint8_t signer_role;           /* PURR_ROLE_*, or PURR_ROLE_NONE if unsigned */
    uint8_t verified;              /* passed purr_image_verify */
    uint8_t blocked;               /* the security database blocks it: it will not open */
} purr_app_entry_t;

typedef struct {
    purr_app_entry_t apps[PURR_APP_MAX];
    int count;
    int dropped;                   /* app folders seen but not usable: unreadable or a bad
                                    * container. Never fatal; just not listed. */
} purr_app_registry_t;

/* What verification needs: the same pieces the bootloader and the kernel build. */
typedef struct {
    uint16_t chip_id;
    const purr_keybag_t *bag;
    const purr_crypto_t *crypto;
    const purr_secdb_t *secdb;   /* apps it blocks are refused and marked (purr_secdb.h); NULL = none */
} purr_appmgr_env_t;

typedef enum {
    PURR_APP_OK = 0,
    PURR_APP_BAD_MAGIC,
    PURR_APP_BAD_TYPE,             /* not image_type == PURR_IMG_APP */
    PURR_APP_BAD_CHIP,             /* no payload for this device */
    PURR_APP_BAD_VERIFY,           /* failed verification, and secure_mode is not off */
    PURR_APP_NAME_TOO_LONG,
    PURR_APP_BAD_NAME,             /* F-11: not letters/digits/-/_ -- would escape the apps dir */
    PURR_APP_EXISTS_NEWER,         /* already installed at this version or newer */
    PURR_APP_REGISTRY_FULL,
    PURR_APP_IO_ERROR,
    PURR_APP_BLOCKED,              /* the security database names it (purr_secdb.h) */
    PURR_APP_CLOSED,               /* this device installs no apps at all (PURR Studio) */
} purr_app_result_t;

const char *purr_app_result_name(purr_app_result_t r);

/* The filesystem operations purr_appmgr needs, reached through function pointers instead of a
 * raw purr_fs_t* -- found for real, 2026-09-30, trying to build this file into a relocatable
 * module for the first time (PurrOS/SPEC.md section 6): purr_fs_t is a kernel-internal type
 * (it embeds an lfs_t and the raw block device), and this file called purr_fs_list()/
 * purr_fs_remove()/purr_fs_stat()/purr_fs_read()/purr_fs_write()/purr_fs_mkdir()/
 * purr_fs_rename() directly by name -- exactly the kind of direct kernel linkage a freestanding
 * build can never resolve. Path-shaped, not purr_fs_t-shaped, on purpose: this is the same
 * shape purr_kernel_table_t's own fs_* entries already use, so a real caller backs it with
 * those same functions (commands.c); host tests back it with a fake in-memory fs the same way
 * they always have, just one call removed. */
typedef struct {
    int (*list)(const char *path, purr_fs_list_fn cb, void *ctx);
    int (*read)(const char *path, purr_fs_read_fn cb, void *ctx);
    int (*write)(const char *path, const void *data, uint32_t len);
    int (*mkdir)(const char *path);
    int (*remove)(const char *path);
    int (*rename)(const char *from, const char *to);
    int (*stat)(const char *path, int *is_dir, uint32_t *size);
} purr_appmgr_fs_t;

/* Every function below takes `root`: the folder apps live under, one subfolder per app
 * inside it. Originally always "/" (a dedicated apps-only filesystem); now that apps live
 * per-user (Users/SPEC.md's home folders, on the shared root filesystem), it is typically
 * "/home/<name>/apps". Pass it without a trailing slash except for the literal root itself
 * ("/"), which is handled as a special case so callers never produce a doubled "//". A
 * caller-owned string; not copied or retained past the call. */

#define PURR_APPMGR_ROOT_MAX 64  /* generous for "/home/<name>/apps"; checked, not assumed */

/* Deletes any "<name>.tmp" folder left over from a cut install. Call once at boot (or once
 * per user's home, wherever apps live), before purr_appmgr_scan. Never fails outright; a
 * folder it cannot remove is just left for the next boot to try again. */
void purr_appmgr_recover(const purr_appmgr_fs_t *fs, const char *root);

/*
 * Rebuilds the registry by scanning `root`: one subfolder per app, each expected to hold
 * "package.cat". A folder that does not parse as an app image, or whose package is bigger
 * than `scratch_cap`, is skipped (reg->dropped counts it), not fatal to the scan. `scratch`
 * is used to read one package at a time for verification; how big to make it is a caller
 * decision (PSRAM lets it be generous, a board with none does not).
 */
void purr_appmgr_scan(const purr_appmgr_fs_t *fs, const char *root, const purr_appmgr_env_t *env,
                      uint8_t *scratch, uint32_t scratch_cap, purr_app_registry_t *reg);

/*
 * Installs a package already read into memory, under `root`. Verifies it, checks its chip
 * has a usable payload, and, if a version of the same name is already installed, requires
 * the new one to be newer. Stages at "<root>/<name>.tmp/package.cat", checks the copy's
 * hash, then renames into place (replacing an older version atomically). `cfg` supplies
 * secure_mode for the accept-unsigned rule, same as everywhere else.
 */
purr_app_result_t purr_appmgr_add(const purr_appmgr_fs_t *fs, const char *root, const purr_appmgr_env_t *env,
                                  const purr_cfg_t *cfg, const purr_app_registry_t *reg,
                                  const uint8_t *data, uint32_t len);

/* The same, with one more file that has to appear together with the package: `extra_name` (a bare file name, at most 15 letters; a Store install's "receipt") holding `extra`, written
 * into the staging folder before the rename that makes the app visible, so a reset can never leave the package without it. A replaced version's extra file goes with the old
 * folder. NULL / 0 for none (purr_appmgr_add is this with none). */
purr_app_result_t purr_appmgr_add_ex(const purr_appmgr_fs_t *fs, const char *root, const purr_appmgr_env_t *env,
                                     const purr_cfg_t *cfg, const purr_app_registry_t *reg,
                                     const uint8_t *data, uint32_t len,
                                     const char *extra_name, const uint8_t *extra, uint32_t extra_len);

/* Removes "<root>/<name>/" entirely: the package, anything beside it (the receipt) and the folder. 0 on success, nonzero if there is no such app or it
 * could not be fully removed (a partial removal is safe: the next scan just drops it as
 * incomplete, the same as a cut install). */
int purr_appmgr_remove(const purr_appmgr_fs_t *fs, const char *root, const char *name);

/* An installed app's package file, as it was installed (for handing to a paired device). 0 and *len, or -1: no such app, or it does not fit. Nothing is verified here. */
int purr_appmgr_read(const purr_appmgr_fs_t *fs, const char *root, const char *name, uint8_t *buf, uint32_t cap, uint32_t *len);

/* An update keeps the version it replaced as "<name>.prev" (one only). Rollback swaps the two: the kept version becomes the app and the version that was current is kept in its
 * place, so a rollback can be undone the same way. The kept package is verified again by the rules of an install (a key revoked since refuses it). `scratch` is read into to verify.
 * PURR_APP_IO_ERROR when nothing is kept. Who may ask (an administrator) and the user's confirmation are the caller's. */
purr_app_result_t purr_appmgr_rollback(const purr_appmgr_fs_t *fs, const char *root, const purr_appmgr_env_t *env, const purr_cfg_t *cfg, const char *name,
                                       uint8_t *scratch, uint32_t scratch_cap);

const purr_app_entry_t *purr_appmgr_find(const purr_app_registry_t *reg, const char *name);

/* Everything purr_appmgr_add checks, with nothing written: what would be installed, and whether it may be. `out` is filled whenever the package header could be read,
 * also on a refusal. Unsigned is refused unless cfg->secure_mode is off. */
purr_app_result_t purr_appmgr_inspect(const purr_appmgr_env_t *env, const purr_cfg_t *cfg, const purr_app_registry_t *reg, const uint8_t *data, uint32_t len,
                                      purr_app_entry_t *out);

#ifdef __cplusplus
}
#endif

#endif /* PURR_APPMGR_H */
