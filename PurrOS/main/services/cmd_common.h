/* services/cmd_common.h - the few helpers of commands.c that the files split out of it share. Each is defined in commands.c until its owner moves into a service of its own (plan1.md, "1.2 design" D3). */
#ifndef PURR_SVC_CMD_COMMON_H
#define PURR_SVC_CMD_COMMON_H

#include <stdint.h>

#include "purr_abi.h"
#include "purr_cfg.h"
#include "purr_cli.h"

int fs_allowed(const char *path, uint8_t need);       /* may the signed-in user reach this path (purr_fs_* permission mode need) */
int load_cfg(purr_cli_t *cli, purr_flash_t *fl, purr_cfg_t *cfg);   /* open purrcfg and read it (0 read, 1 blank, -1 error) */
int purr_bl_read_file(const char *path, uint8_t **out, uint32_t *len);   /* a small file into a malloc'd buffer (services/bootswap.c) */

#endif
