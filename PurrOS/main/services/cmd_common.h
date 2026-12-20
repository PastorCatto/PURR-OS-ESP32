/* services/cmd_common.h - the few helpers of commands.c that the files split out of it share. Each is defined in commands.c until its owner moves into a service of its own (plan1.md, "1.2 design" D3). */
#ifndef PURR_SVC_CMD_COMMON_H
#define PURR_SVC_CMD_COMMON_H

#include <stdint.h>

#include "purr_abi.h"
#include "purr_cfg.h"
#include "purr_cli.h"

int fs_allowed(const char *path, uint8_t need);       /* may the signed-in user reach this path (purr_fs_* permission mode need) */
#define PURR_MODULE_MAX 8
typedef struct {
    char names[PURR_MODULE_MAX][48];
    int is_dir[PURR_MODULE_MAX];
    int count;
} module_listing_t;
void collect_module_row(void *ctx, const char *name, int is_dir, uint32_t size);   /* a purr_fs_list callback filling a module_listing_t */
int purr_temp_driver_has(const char *file);   /* is this file name one of the drivers baked into the firmware */
int purr_net_install_run(purr_cli_t *cli, const char *component);   /* netinstall <component> (services/netinstall.c) */
uint32_t find_floor(const purr_cfg_t *cfg, uint8_t comp_id);
void raise_floor(purr_cfg_t *cfg, uint8_t comp_id, uint32_t version);
int load_cfg(purr_cli_t *cli, purr_flash_t *fl, purr_cfg_t *cfg);   /* open purrcfg and read it (0 read, 1 blank, -1 error) */
int purr_bl_read_file(const char *path, uint8_t **out, uint32_t *len);   /* a small file into a malloc'd buffer (services/bootswap.c) */

#endif
