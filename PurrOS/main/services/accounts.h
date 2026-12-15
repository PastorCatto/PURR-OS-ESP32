/* services/accounts.h - what services/accounts.c gives the rest of the shell and the kernel table. */
#ifndef PURR_SVC_ACCOUNTS_H
#define PURR_SVC_ACCOUNTS_H

#include <stddef.h>
#include <stdint.h>

#include "purr_cli.h"
#include "purr_kernel_table.h"
#include "purr_users.h"

void console_puts_raw(const char *s);
void read_masked_line(char *buf, size_t cap);
int is_admin(void);
int require_admin(purr_cli_t *cli);
void kernel_table_login_whoami(purr_klogin_who_t *out);
void kernel_table_login_logout(void);
void kernel_table_login_run(void);
void kernel_table_login_skip(const char *name, purr_user_role_t role);
int kernel_table_login_take_logout(void);
char kernel_table_read_key(void);
int kernel_table_serial_write(const void *buf, int len);
int kernel_table_task_create(void (*entry)(void *arg), const char *name, uint32_t stack_words, void *arg, int priority);
int kernel_table_serial_read(void *buf, int max, int timeout_ms);
int kernel_table_login_su(purr_cli_t *cli);
int kernel_table_login_passwd(purr_cli_t *cli, const char *target_or_null);
int kernel_table_login_useradd(purr_cli_t *cli, const char *name, int as_admin);
int kernel_table_login_userdel(purr_cli_t *cli, const char *name);
int kernel_table_login_usermod(purr_cli_t *cli, const char *name, int as_admin);

#endif
