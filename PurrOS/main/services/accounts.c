/* services/accounts.c - the sign-in, the accounts commands and the kernel table's login and console entries, moved out of commands.c (plan1.md, "1.2 design" D3). Behaviour unchanged. */

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <unistd.h>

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

extern const purr_key_t purr_default_keys[];
extern const size_t purr_default_keys_count;


#define PURR_MODULES_DIR "/system"
#define PURR_KERNELMODS_DIR "/kernelmods"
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


#include "services/accounts.h"
#include "services/cmd_common.h"

/* ---------------------------------------------------------------- accounts */

void console_puts_raw(const char *s)
{
    while (*s) {
        purr_console_put(NULL, *s++);
    }
    purr_console_flush();
}

/* A masked line read directly from the keyboard, bypassing the shell's own line editor
 * (which would echo it in the clear). Used for passwords typed mid-command. */
void read_masked_line(char *buf, size_t cap)
{
    size_t len = 0;
    for (;;) {
        char c = purr_kernel_key();
        if (c == 0) {
            vTaskDelay(pdMS_TO_TICKS(15));
            continue;
        }
        if (c == '\r' || c == '\n') {
            break;
        }
        if ((c == '\b' || c == 0x7F) && len > 0) {
            len--;
            console_puts_raw("\b \b");
            continue;
        }
        if (c >= 0x20 && c <= 0x7E && len < cap - 1) {
            buf[len++] = c;
            console_puts_raw("*");
        }
    }
    buf[len] = '\0';
    console_puts_raw("\n");
}

/* whoami/id/su/passwd/useradd/userdel/usermod/logout used to be inline commands here --
 * they're now Modules/coreos/login_module.c, the third real slice ported onto the prototype
 * kernel table (purr_kernel_table.h's login_* entries). Unlike the filesystem sweep, every
 * one of these except whoami/id is security-sensitive, so each stays a single opaque,
 * cli-aware kernel_table_login_* function below (same shape as netinstall's net_install and
 * fs_format) -- the module is just argument parsing and dispatch, never touching a password,
 * the shadow file, or an admin check directly. Bodies are unchanged from the old inline
 * commands, just taking their target/role as a plain parameter instead of parsing argv
 * themselves. */

/* F-10: the one shared boolean every admin-only check (accounts, and the destructive
 * whole-device commands in the kernel/core tables below) is built on. Root and an admin
 * acting on their own behalf both count -- same rule fs_allowed() uses for file ownership,
 * above. */
int is_admin(void)
{
    return purr_login_is_root() || purr_login_current()->role == PURR_ROLE_USER_ADMIN;
}

int require_admin(purr_cli_t *cli)
{
    if (is_admin()) {
        return 1;
    }
    purr_cli_puts(cli, "only an admin can do that\n");
    return 0;
}

void kernel_table_login_whoami(purr_klogin_who_t *out)
{
    const purr_user_t *u = purr_login_current();
    snprintf(out->name, sizeof(out->name), "%s", u->name);
    out->uid = u->uid;
    out->role = u->role;
    out->is_root = purr_login_is_root();
}

void kernel_table_login_logout(void)
{
    purr_login_set_root(0);
    purr_login_request_logout();
}

/* The login gate itself (login.c), not a shell command: main.c's run_login()/run_shell() call
 * these instead of purr_login_run()/purr_login_skip()/purr_login_take_logout() directly, same
 * reasoning as every other login_* entry -- first-time setup and the login loop both read
 * passwords straight off the keyboard and check them against the shadow file, exactly the kind
 * of thing a module (or, eventually, CoreOS itself, loaded the same way) is never handed
 * directly. Bodies are unchanged from what main.c already called. */
void kernel_table_login_run(void)
{
    purr_login_run();
}

void kernel_table_login_skip(const char *name, purr_user_role_t role)
{
    purr_login_skip(name, role);
}

int kernel_table_login_take_logout(void)
{
    return purr_login_take_logout();
}

/* The raw keyboard driver, same tier as console_clear/console_flush below: main.c's shell
 * loop reads through this instead of calling purr_kernel_key() directly. */
char kernel_table_read_key(void)
{
    return purr_kernel_key();
}

/* F-02 follow-up: raw serial read/write for the optional debug module -- see
 * purr_kernel_table.h's own comment on why this exists and why it's narrow on purpose. Plain
 * stdio over the console's own fd, not a second driver install: ESP-IDF's console subsystem
 * already owns the USB-Serial-JTAG peripheral (it's how every ESP_LOGI call already reaches
 * the serial terminal), so installing usb_serial_jtag's own driver again here would conflict
 * with that, not add a second path to the same wire. */
int kernel_table_serial_write(const void *buf, int len)
{
    int n = (int)write(fileno(stdout), buf, (size_t)len);
    fflush(stdout);
    return n;
}

/* FreeRTOS wants void(*)(void*) with its own task-handle out-param; the kernel table's own
 * shape is simpler (no handle, nothing ever stops this task) since the one real caller
 * (the debug module) just wants "run forever in the background" with nothing to tear down. */
int kernel_table_task_create(void (*entry)(void *arg), const char *name,
                                    uint32_t stack_words, void *arg, int priority)
{
    TaskHandle_t h = NULL;
    BaseType_t ok = xTaskCreate(entry, name, stack_words, arg, priority, &h);
    return (ok == pdPASS && h != NULL) ? 0 : -1;
}

int kernel_table_serial_read(void *buf, int max, int timeout_ms)
{
#if CONFIG_PURR_TEST_DEBUG
    /* The test console (purr_testdbg.c) owns the serial input: the debug module's reader would take bytes from it. */
    (void)buf;
    (void)max;
    (void)timeout_ms;
    vTaskDelay(pdMS_TO_TICKS(20));
    return 0;
#endif
    fd_set rfds;
    FD_ZERO(&rfds);
    FD_SET(fileno(stdin), &rfds);
    struct timeval tv = {.tv_sec = timeout_ms / 1000, .tv_usec = (timeout_ms % 1000) * 1000};
    int r = select(fileno(stdin) + 1, &rfds, NULL, NULL, &tv);
    if (r <= 0) {
        /* Found live: the USB-Serial-JTAG VFS's select() does not reliably block for the
         * full timeout -- a caller polling in a tight loop (the debug module's serial
         * console task) never yielded long enough for the idle task to reset its own
         * watchdog, which fired repeatedly. This guarantees a real yield every call
         * regardless of select()'s own blocking fidelity, capped so a caller that passes a
         * short timeout still gets a short wait, not always the full cap. */
        TickType_t cap = pdMS_TO_TICKS(20);
        TickType_t want = pdMS_TO_TICKS(timeout_ms > 0 ? timeout_ms : 0);
        vTaskDelay(want < cap ? (want == 0 ? 1 : want) : cap);
        return 0;               /* nothing arrived within the timeout -- not an error */
    }
    int n = (int)read(fileno(stdin), buf, (size_t)max);
    return n < 0 ? -1 : n;
}

int kernel_table_login_su(purr_cli_t *cli)
{
    if (purr_login_is_root()) {
        purr_cli_puts(cli, "already root\n");
        return 0;
    }
    if (!require_admin(cli)) {        /* F-10: one shared check, not a third inline copy */
        return 1;
    }
    purr_cli_puts(cli, "password: ");
    purr_console_flush();
    char pass[64];
    read_masked_line(pass, sizeof(pass));
    int ok = purr_shadow_check(purr_login_shadow(), purr_login_current()->name, pass);
    memset(pass, 0, sizeof(pass));
    if (!ok) {
        purr_cli_puts(cli, "su: incorrect password\n");
        return 1;
    }
    purr_login_set_root(1);
    return 0;
}

int kernel_table_login_passwd(purr_cli_t *cli, const char *target_or_null)
{
    const char *target = target_or_null ? target_or_null : purr_login_current()->name;
    int is_self = strcmp(target, purr_login_current()->name) == 0;
    if (!is_self && !require_admin(cli)) {    /* F-10: one shared check, not a third inline copy */
        return 1;
    }
    if (purr_user_list_find(purr_login_users(), target) == NULL) {
        purr_cli_printf(cli, "passwd: no such user '%s'\n", target);
        return 1;
    }
    if (is_self) {
        purr_cli_puts(cli, "current password: ");
        purr_console_flush();
        char current[64];
        read_masked_line(current, sizeof(current));
        int ok = purr_shadow_check(purr_login_shadow(), target, current);
        memset(current, 0, sizeof(current));
        if (!ok) {
            purr_cli_puts(cli, "passwd: incorrect password\n");
            return 1;
        }
    }
    purr_cli_puts(cli, "new password: ");
    purr_console_flush();
    char pass1[64], pass2[64];
    read_masked_line(pass1, sizeof(pass1));
    purr_cli_puts(cli, "confirm: ");
    purr_console_flush();
    read_masked_line(pass2, sizeof(pass2));
    if (strcmp(pass1, pass2) != 0 || pass1[0] == '\0') {
        memset(pass1, 0, sizeof(pass1));
        memset(pass2, 0, sizeof(pass2));
        purr_cli_puts(cli, "passwd: those did not match, or were empty\n");
        return 1;
    }
    uint8_t salt[PURR_SALT_LEN];
    purr_login_random_salt(salt);
    purr_shadow_set(purr_login_shadow(), target, pass1, salt, PURR_PBKDF2_ITERATIONS);
    memset(pass1, 0, sizeof(pass1));
    memset(pass2, 0, sizeof(pass2));
    if (purr_login_persist() != 0) {
        purr_cli_puts(cli, "passwd: could not save\n");
        return 1;
    }
    purr_cli_puts(cli, "password changed\n");
    return 0;
}

int kernel_table_login_useradd(purr_cli_t *cli, const char *name, int as_admin)
{
    if (!require_admin(cli)) {
        return 1;
    }
    purr_user_role_t role = as_admin ? PURR_ROLE_USER_ADMIN : PURR_ROLE_USER_STANDARD;
    uint8_t uid = purr_user_next_uid(purr_login_users());
    int r = purr_user_list_add(purr_login_users(), name, uid, role);
    if (r != PURR_USER_ADDED) {
        purr_cli_printf(cli, "useradd: %s\n", r == PURR_USER_EXISTS ? "already exists" :
                        r == PURR_USER_FULL ? "too many accounts" : "invalid name");
        return 1;
    }
    purr_cli_puts(cli, "set their password:\n");
    purr_console_flush();
    char pass1[64], pass2[64];
    purr_cli_puts(cli, "new password: ");
    purr_console_flush();
    read_masked_line(pass1, sizeof(pass1));
    purr_cli_puts(cli, "confirm: ");
    purr_console_flush();
    read_masked_line(pass2, sizeof(pass2));
    if (strcmp(pass1, pass2) != 0 || pass1[0] == '\0') {
        memset(pass1, 0, sizeof(pass1));
        memset(pass2, 0, sizeof(pass2));
        purr_user_list_remove(purr_login_users(), name);
        purr_cli_puts(cli, "useradd: those did not match, or were empty; not created\n");
        return 1;
    }
    uint8_t salt[PURR_SALT_LEN];
    purr_login_random_salt(salt);
    purr_shadow_set(purr_login_shadow(), name, pass1, salt, PURR_PBKDF2_ITERATIONS);
    memset(pass1, 0, sizeof(pass1));
    memset(pass2, 0, sizeof(pass2));
    if (purr_login_persist() != 0) {
        purr_cli_puts(cli, "useradd: could not save\n");
        return 1;
    }
    purr_cli_printf(cli, "%s created (uid %u, %s)\n", name, uid, role == PURR_ROLE_USER_ADMIN ? "admin" : "standard");
    return 0;
}

int kernel_table_login_userdel(purr_cli_t *cli, const char *name)
{
    if (!require_admin(cli)) {
        return 1;
    }
    if (strcmp(name, purr_login_current()->name) == 0) {
        purr_cli_puts(cli, "userdel: cannot delete the account you are logged in as\n");
        return 1;
    }
    if (purr_user_is_last_admin(purr_login_users(), name)) {
        purr_cli_puts(cli, "userdel: refusing to remove the last admin\n");
        return 1;
    }
    if (!purr_user_list_remove(purr_login_users(), name)) {
        purr_cli_printf(cli, "userdel: no such user '%s'\n", name);
        return 1;
    }
    purr_shadow_list_remove(purr_login_shadow(), name);
    if (purr_login_persist() != 0) {
        purr_cli_puts(cli, "userdel: could not save\n");
        return 1;
    }
    purr_cli_printf(cli, "%s removed\n", name);
    return 0;
}

int kernel_table_login_usermod(purr_cli_t *cli, const char *name, int as_admin)
{
    if (!require_admin(cli)) {
        return 1;
    }
    purr_user_t *u = purr_user_list_find(purr_login_users(), name);
    if (u == NULL) {
        purr_cli_printf(cli, "usermod: no such user '%s'\n", name);
        return 1;
    }
    purr_user_role_t role = as_admin ? PURR_ROLE_USER_ADMIN : PURR_ROLE_USER_STANDARD;
    if (role == PURR_ROLE_USER_STANDARD && purr_user_is_last_admin(purr_login_users(), name)) {
        purr_cli_puts(cli, "usermod: refusing to demote the last admin\n");
        return 1;
    }
    u->role = role;
    if (purr_login_persist() != 0) {
        purr_cli_puts(cli, "usermod: could not save\n");
        return 1;
    }
    purr_cli_printf(cli, "%s is now %s\n", name, role == PURR_ROLE_USER_ADMIN ? "admin" : "standard");
    return 0;
}

