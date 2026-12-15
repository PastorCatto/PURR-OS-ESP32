/* services/cmd_common.h - the few helpers of commands.c that the files split out of it share. Each is defined in commands.c until its owner moves into a service of its own (plan1.md, "1.2 design" D3). */
#ifndef PURR_SVC_CMD_COMMON_H
#define PURR_SVC_CMD_COMMON_H

#include <stdint.h>

int fs_allowed(const char *path, uint8_t need);       /* may the signed-in user reach this path (purr_fs_* permission mode need) */

#endif
