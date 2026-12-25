#include "login.h"

#include <stdio.h>
#include <string.h>

#include "esp_log.h"
#include "esp_random.h"
#include "sdkconfig.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "commands.h"
#include "purr_abi.h"
#include "purr_cfgstore.h"
#include "purr_console.h"
#include "purr_kernel.h"
#include "purr_resetnote.h"
#include "purr_resetnote_os.h"
#include "purr_settings.h"
#include "purr_userstore.h"

static purr_user_list_t s_users;
static purr_shadow_list_t s_shadow;
static purr_user_t s_current;
static int s_is_root;
static int s_elevated;
static int s_logout_requested;

purr_user_list_t *purr_login_users(void) { return &s_users; }
purr_shadow_list_t *purr_login_shadow(void) { return &s_shadow; }
const purr_user_t *purr_login_current(void) { return &s_current; }
int purr_login_is_root(void) { return s_is_root; }
void purr_login_set_root(int is_root) { s_is_root = is_root; }
void purr_login_request_logout(void) { s_logout_requested = 1; }

int purr_login_take_logout(void)
{
    int r = s_logout_requested;
    s_logout_requested = 0;
    return r;
}

void purr_login_random_salt(uint8_t salt[PURR_SALT_LEN])
{
    esp_fill_random(salt, PURR_SALT_LEN);
}

/* The account list could not be read (a file is there and it and its backup both failed): it is never "no accounts yet", and nothing is saved while this is set. */
static int s_store_unreadable;
int purr_login_store_unreadable(void) { return s_store_unreadable; }

static void load_store(void)
{
    int rc = PURR_USERSTORE_READ_ERROR;
    for (int i = 0; i < 4 && rc == PURR_USERSTORE_READ_ERROR; i++) {
        rc = purr_userstore_load(purr_login_fs(), &s_users, &s_shadow);
        if (rc == PURR_USERSTORE_READ_ERROR) {
            vTaskDelay(pdMS_TO_TICKS(250));
        }
    }
    s_store_unreadable = (rc == PURR_USERSTORE_READ_ERROR);
    if (s_store_unreadable) {
        ESP_LOGE("login", "the account list could not be read: nothing will be created or saved over it");
    } else if (rc == PURR_USERSTORE_FROM_BACKUP) {
        ESP_LOGW("login", "the account list was read from its backup copy");
    }
}

int purr_login_persist(void)
{
    if (s_store_unreadable) {
        ESP_LOGE("login", "not saving: the account list could not be read, and saving would overwrite it");
        return -1;
    }
    return purr_userstore_save(purr_login_fs(), &s_users, &s_shadow);
}

/* ---------------------------------------------------------------- console I/O */

static void put_str(const char *s)
{
    while (*s) {
        purr_console_put(NULL, *s++);
    }
    purr_console_flush();
}

static void read_line(char *buf, size_t cap, int mask)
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
            put_str("\b \b");
            continue;
        }
        if (c >= 0x20 && c <= 0x7E && len < cap - 1) {
            buf[len++] = c;
            char echo[2] = {(char)(mask ? '*' : c), 0};
            put_str(echo);
        }
    }
    buf[len] = '\0';
    put_str("\n");
}

/* ---------------------------------------------------------------- setup and login */

static void create_account(const char *name, const char *password, purr_user_role_t role)
{
    uint8_t uid = purr_user_next_uid(&s_users);
    purr_user_list_add(&s_users, name, uid, role);
    uint8_t salt[PURR_SALT_LEN];
    purr_login_random_salt(salt);
    purr_shadow_set(&s_shadow, name, password, salt, PURR_PBKDF2_ITERATIONS);
}

/* PURR_CFGF_UNATTENDED_SETUP (purr_abi.h): set only by run_auto_mode()'s unattended install,
 * read and cleared here. True means first_time_setup() below must not block on a typed
 * username -- nothing summoned anyone to answer one. */
static int unattended_setup_pending(void)
{
    purr_flash_t fl;
    purr_cfg_t cfg;
    if (purr_cfgstore_open(&fl) != 0 || purr_cfg_load(&fl, &cfg, NULL) < 0) {
        return 0;
    }
    if (!purr_cfg_take_flag(&cfg, PURR_CFGF_UNATTENDED_SETUP)) {
        return 0;
    }
    purr_cfg_store(&fl, &cfg);   /* best-effort: worst case this asks again next boot */
    return 1;
}

/* The default account (owner, 2026-11-05): a device that was set up with nobody there, and left alone, gets an administrator called MEOW whose password is MEOW, so it can
 * always be signed in to. It is a known password on purpose, so it is marked (DEFAULT_ACCOUNT_FILE) for as long as it is in force: the sign-in screen says what it is and the
 * first session is told to change it. Changing that account's password, or removing it, clears the mark. */
#define DEFAULT_ACCOUNT_NAME "MEOW"
#define DEFAULT_ACCOUNT_PASS "MEOW"
#define DEFAULT_ACCOUNT_FILE "/etc/default-account"

static void default_account_clear(const char *name)
{
    if (name != NULL && strcmp(name, DEFAULT_ACCOUNT_NAME) == 0) {
        purr_fs_remove(purr_login_fs(), DEFAULT_ACCOUNT_FILE);
    }
}

int purr_login_default_account(char *name, size_t cap)
{
    int is_dir = 0;
    uint32_t size = 0;
    if (purr_fs_stat(purr_login_fs(), DEFAULT_ACCOUNT_FILE, &is_dir, &size) != 0 ||
        purr_user_list_find(&s_users, DEFAULT_ACCOUNT_NAME) == NULL) {
        return 0;
    }
    if (name != NULL && cap > 0) {
        snprintf(name, cap, "%s", DEFAULT_ACCOUNT_NAME);
    }
    return 1;
}

/* No one is known to be present to answer first_time_setup()'s prompts (an unattended recovery install just finished): create the default administrator, MEOW with the
 * password MEOW, instead of blocking forever on a typed username that will never arrive, and say so on the console. */
static void count_home(void *ctx, const char *name, int is_dir, uint32_t size)
{
    (void)name;
    (void)size;
    if (is_dir) {
        (*(int *)ctx)++;
    }
}

/* Makes the default administrator and marks it (DEFAULT_ACCOUNT_FILE). Nobody is signed in by this. */
static void make_default_account(void)
{
    int homes = 0;
    purr_fs_list(purr_login_fs(), "/home", count_home, &homes);
    if (homes > 0) {                                   /* user folders but no account list: say so, it is probably not a fresh device (plan7.md) */
        purr_resetnote_record(PURR_RESET_DEFAULT_OVER_HOMES, homes, 1);
    }
    create_account(DEFAULT_ACCOUNT_NAME, DEFAULT_ACCOUNT_PASS, PURR_ROLE_USER_ADMIN);
    purr_login_persist();
    purr_fs_mkdir(purr_login_fs(), "/etc");
    purr_fs_write(purr_login_fs(), DEFAULT_ACCOUNT_FILE, DEFAULT_ACCOUNT_NAME "\n", sizeof(DEFAULT_ACCOUNT_NAME));
}

/* For a board that cannot type a name (its only input is a gamepad): the text first-time setup would wait for ever, so the default administrator is made, as for an
 * unattended install, and the sign-in screen says what it is. Only on a device with no accounts and a readable account list. 1 if it made it. */
int purr_login_make_default_account(void)
{
    if (purr_login_has_accounts() || s_store_unreadable) {
        return 0;
    }
    make_default_account();
    return 1;
}

static void unattended_first_account(void)
{
    make_default_account();
    purr_user_t *u = purr_user_list_find(&s_users, DEFAULT_ACCOUNT_NAME);
    s_current = *u;

    put_str("Unattended install: created the default administrator account.\n");
    put_str("  login: " DEFAULT_ACCOUNT_NAME "\n");
    put_str("  password: " DEFAULT_ACCOUNT_PASS "\n");
    put_str("Change the password in Settings > Accounts, or create your own account.\n");
}

static void first_time_setup(void)
{
    if (unattended_setup_pending()) {
        unattended_first_account();
        return;
    }
    put_str("No accounts yet. Let's create the first one (an admin).\n");
    char name[PURR_USER_NAME_LEN], pass[64], confirm[64];
    for (;;) {
        put_str("Name: ");
        read_line(name, sizeof(name), 0);
        /* F-11: letters, digits, '-', '_' only, not "root" -- that account's login is
         * always refused, so creating it here would lock the device out until someone
         * wiped it from the PC by hand. purr_user_list_add() would already have refused
         * it (PURR_USER_INVALID), but checking here means a bad name never reaches
         * create_account() at all, not just that it would have been rejected silently. */
        if (purr_user_name_valid(name)) {
            break;
        }
        put_str("That name will not work. Try again.\n");
    }
    for (;;) {
        put_str("Password: ");
        read_line(pass, sizeof(pass), 1);
        put_str("Confirm password: ");
        read_line(confirm, sizeof(confirm), 1);
        if (strcmp(pass, confirm) == 0 && pass[0] != '\0') {
            break;
        }
        put_str("Those did not match, or were empty. Try again.\n");
    }
    memset(confirm, 0, sizeof(confirm));

    create_account(name, pass, PURR_ROLE_USER_ADMIN);
    memset(pass, 0, sizeof(pass));
    purr_login_persist();

    purr_user_t *u = purr_user_list_find(&s_users, name);
    s_current = *u;
    put_str("Account created. You are logged in.\n");
}

static void login_prompt(void)
{
    for (;;) {
        char name[PURR_USER_NAME_LEN], pass[64];
        put_str("login: ");
        read_line(name, sizeof(name), 0);
        purr_user_t *u = purr_user_list_find(&s_users, name);

        if (u != NULL && u->fail_count > 0) {
            uint32_t wait = purr_login_delay_seconds(u->fail_count);
            char msg[48];
            snprintf(msg, sizeof(msg), "waiting %u second%s...\n", (unsigned)wait, wait == 1 ? "" : "s");
            put_str(msg);
            vTaskDelay(pdMS_TO_TICKS(wait * 1000));
        }

        put_str("password: ");
        read_line(pass, sizeof(pass), 1);

        /* "root" is never a stored account; its login is always refused (Users/SPEC.md). */
        int ok = (u != NULL) && strcmp(name, "root") != 0 && purr_shadow_check(&s_shadow, name, pass);
        memset(pass, 0, sizeof(pass));

        if (ok) {
            u->fail_count = 0;
            purr_login_persist();
            s_current = *u;
            s_is_root = 0;
            put_str("\n");
            return;
        }
        if (u != NULL) {
            u->fail_count++;
            purr_login_persist();
        }
        put_str("login incorrect\n\n");
    }
}

static int s_store_loaded;
static uint32_t s_lock_until_ms[PURR_USER_MAX];
static uint8_t s_lock_armed[PURR_USER_MAX];

static void ensure_loaded(void)
{
    if (!s_store_loaded) {
        load_store();
        s_store_loaded = 1;
    }
}

int purr_login_has_accounts(void)
{
    ensure_loaded();
    return s_users.count > 0;
}

static uint32_t s_remote_fails;
static int64_t s_remote_until_us;

uint32_t purr_login_remote_wait(void)
{
    int64_t left = s_remote_until_us - esp_timer_get_time();
    return left > 0 ? (uint32_t)((left + 999999) / 1000000) : 0;
}

void purr_login_remote_result(int ok)
{
    if (ok) {
        s_remote_fails = 0;
        s_remote_until_us = 0;
        return;
    }
    if (s_remote_fails < 1000) {
        s_remote_fails++;
    }
    s_remote_until_us = esp_timer_get_time() + (int64_t)purr_login_delay_seconds(s_remote_fails) * 1000000;
}

purr_login_result_t purr_login_try(const char *name, const char *password, uint32_t *wait_s)
{
    ensure_loaded();
    if (wait_s) {
        *wait_s = 0;
    }
    uint32_t now = (uint32_t)(esp_timer_get_time() / 1000);
    purr_user_t *u = (name != NULL) ? purr_user_list_find(&s_users, name) : NULL;
    int idx = (u != NULL) ? (int)(u - s_users.users) : -1;

    /* A user with earlier failures starts the first attempt of a boot already waiting, as the text
     * prompt does after the name is typed. */
    if (idx >= 0 && u->fail_count > 0) {
        if (!s_lock_armed[idx]) {
            s_lock_armed[idx] = 1;
            s_lock_until_ms[idx] = now + purr_login_delay_seconds(u->fail_count) * 1000u;
        }
        if ((int32_t)(s_lock_until_ms[idx] - now) > 0) {
            if (wait_s) {
                *wait_s = (s_lock_until_ms[idx] - now + 999) / 1000;
            }
            return PURR_LOGIN_WAIT;
        }
    }

    /* "root" is never a stored account; its login is always refused (Users/SPEC.md). */
    int ok = (u != NULL) && strcmp(name, "root") != 0 && password != NULL &&
             purr_shadow_check(&s_shadow, name, password);
    if (ok) {
        u->fail_count = 0;
        s_lock_armed[idx] = 0;
        purr_login_persist();
        s_current = *u;
        s_is_root = 0;
        return PURR_LOGIN_OK;
    }
    if (u != NULL) {
        u->fail_count++;
        s_lock_armed[idx] = 1;
        s_lock_until_ms[idx] = now + purr_login_delay_seconds(u->fail_count) * 1000u;
        purr_login_persist();
    }
    return PURR_LOGIN_BAD;
}

void purr_login_run(void)
{
    s_store_loaded = 1;
    load_store();
    while (s_store_unreadable) {                      /* never "no accounts yet" (and so never the default account) over a list that could not be read */
        put_str("The account list could not be read. Your files are safe and nothing was changed. Trying again...\n");
        vTaskDelay(pdMS_TO_TICKS(3000));
        load_store();
    }
    if (s_users.count == 0) {
        first_time_setup();
    } else {
        login_prompt();
    }
}

void purr_login_skip(const char *name, purr_user_role_t role)
{
    load_store();
    memset(&s_current, 0, sizeof(s_current));
    strncpy(s_current.name, name, sizeof(s_current.name) - 1);
    s_current.role = role;
    s_is_root = 0;
}

/* Recovery's own user: KittenOS starts as "kitten", a standard account that exists only in memory, so recovery is never
 * an unknown or absent user. uid 254 is not an account and never gets a home folder. */
void purr_login_kitten(void)
{
    purr_login_skip("kitten", PURR_ROLE_USER_STANDARD);
    s_current.uid = 254;
    s_elevated = 0;
}

int purr_login_elevated(void) { return s_elevated; }

/* User account control: an administrator proves who they are and this session becomes theirs, for as long as the device stays
 * on (the session is memory only; a restart is a logout). A wrong password, or an account that is not an administrator, leaves
 * the session exactly as it was. */
purr_login_result_t purr_login_elevate(const char *name, const char *password, uint32_t *wait_s)
{
    purr_user_t before = s_current;
    int root_before = s_is_root;
    purr_login_result_t r = purr_login_try(name, password, wait_s);
    if (r == PURR_LOGIN_OK && s_current.role != PURR_ROLE_USER_ADMIN) {
        s_current = before;
        s_is_root = root_before;
        return PURR_LOGIN_BAD;
    }
    if (r == PURR_LOGIN_OK) {
        s_elevated = 1;
    }
    return r;
}


/* ---------------------------------------------------------------- account changes without a prompt */

static int acting_admin(void)
{
    return purr_login_is_root() || purr_login_current()->role == PURR_ROLE_USER_ADMIN;
}

static void set_password_for(const char *name, const char *password)
{
    uint8_t salt[PURR_SALT_LEN];
    purr_login_random_salt(salt);
    purr_shadow_set(purr_login_shadow(), name, password, salt, PURR_PBKDF2_ITERATIONS);
}

static purr_acct_result_t add_account(const char *name, const char *password, int admin)
{
    if (!purr_user_name_valid(name)) {
        return PURR_ACCT_INVALID;
    }
    if (password == NULL || password[0] == '\0') {
        return PURR_ACCT_BADPASS;
    }
    uint8_t uid = purr_user_next_uid(purr_login_users());
    int r = purr_user_list_add(purr_login_users(), name, uid,
                               admin ? PURR_ROLE_USER_ADMIN : PURR_ROLE_USER_STANDARD);
    if (r == PURR_USER_EXISTS) return PURR_ACCT_EXISTS;
    if (r == PURR_USER_FULL) return PURR_ACCT_FULL;
    if (r != PURR_USER_ADDED) return PURR_ACCT_INVALID;
    set_password_for(name, password);
    if (purr_login_persist() != 0) {
        purr_user_list_remove(purr_login_users(), name);
        purr_shadow_list_remove(purr_login_shadow(), name);
        return PURR_ACCT_SAVE;
    }
    return PURR_ACCT_OK;
}

purr_acct_result_t purr_login_account_add(const char *name, const char *password, int admin)
{
    if (!acting_admin()) {
        return PURR_ACCT_DENIED;
    }
    return add_account(name, password, admin);
}

/* The very first account, from the setup wizard: nobody is signed in yet, so there is no administrator to ask. Allowed only while
 * the device has no accounts at all; it is an administrator. Hashes the password: call it from a worker task. */
purr_acct_result_t purr_login_account_add_first(const char *name, const char *password)
{
    if (purr_login_has_accounts()) {
        return PURR_ACCT_DENIED;
    }
    return add_account(name, password, 1);
}

purr_acct_result_t purr_login_account_set_password(const char *name, const char *new_password,
                                                   const char *current_password)
{
    int is_self = strcmp(name, purr_login_current()->name) == 0;
    if (!is_self && !acting_admin()) {
        return PURR_ACCT_DENIED;
    }
    if (purr_user_list_find(purr_login_users(), name) == NULL) {
        return PURR_ACCT_NOUSER;
    }
    if (new_password == NULL || new_password[0] == '\0') {
        return PURR_ACCT_BADPASS;
    }
    if (is_self && !purr_shadow_check(purr_login_shadow(), name, current_password ? current_password : "")) {
        return PURR_ACCT_BADPASS;
    }
    set_password_for(name, new_password);
    default_account_clear(name);
    return purr_login_persist() == 0 ? PURR_ACCT_OK : PURR_ACCT_SAVE;
}

purr_acct_result_t purr_login_account_remove(const char *name)
{
    if (!acting_admin()) {
        return PURR_ACCT_DENIED;
    }
    if (strcmp(name, purr_login_current()->name) == 0) {
        return PURR_ACCT_SELF;
    }
    if (purr_user_list_find(purr_login_users(), name) == NULL) {
        return PURR_ACCT_NOUSER;
    }
    if (purr_user_is_last_admin(purr_login_users(), name)) {
        return PURR_ACCT_LAST_ADMIN;
    }
    purr_user_list_remove(purr_login_users(), name);
    purr_shadow_list_remove(purr_login_shadow(), name);
    default_account_clear(name);
    return purr_login_persist() == 0 ? PURR_ACCT_OK : PURR_ACCT_SAVE;
}

purr_acct_result_t purr_login_account_set_admin(const char *name, int admin)
{
    if (!acting_admin()) {
        return PURR_ACCT_DENIED;
    }
    purr_user_t *u = purr_user_list_find(purr_login_users(), name);
    if (u == NULL) {
        return PURR_ACCT_NOUSER;
    }
    if (!admin && purr_user_is_last_admin(purr_login_users(), name)) {
        return PURR_ACCT_LAST_ADMIN;
    }
    u->role = admin ? PURR_ROLE_USER_ADMIN : PURR_ROLE_USER_STANDARD;
    return purr_login_persist() == 0 ? PURR_ACCT_OK : PURR_ACCT_SAVE;
}

const char *purr_login_account_error(purr_acct_result_t r)
{
    switch (r) {
    case PURR_ACCT_OK:         return "done";
    case PURR_ACCT_DENIED:     return "only an administrator can do that";
    case PURR_ACCT_INVALID:    return "names use letters, digits, - and _";
    case PURR_ACCT_EXISTS:     return "that name is taken";
    case PURR_ACCT_FULL:       return "too many accounts";
    case PURR_ACCT_NOUSER:     return "no such account";
    case PURR_ACCT_LAST_ADMIN: return "that is the last administrator";
    case PURR_ACCT_SELF:       return "you are signed in as that account";
    case PURR_ACCT_BADPASS:    return "password empty, or the current one is wrong";
    case PURR_ACCT_SAVE:       return "could not save";
    case PURR_ACCT_DEVMODE:    return "automatic sign-in needs developer mode, active this boot";
    }
    return "failed";
}


/* ---------------------------------------------------------------- automatic sign-in */

#if CONFIG_PURR_TEST_AUTOLOGIN && !CONFIG_PURR_NET_ETH_W5500
#error "PURR_TEST_AUTOLOGIN puts a known password in the image; it is only allowed in the VM flavor"
#endif

static int s_auto_used;

void purr_login_autologin_user(char *out, size_t cap)
{
    if (purr_settings_kv_get("login.autologin", out, cap) != 0) {
        out[0] = '\0';
    }
}

int purr_login_autologin_used(void) { return s_auto_used; }

#if CONFIG_PURR_NODE_SERVICE_SESSION
/* 1 once the device has an account of its own (anything but "setup"). */
int purr_login_node_is_set_up(void)
{
    ensure_loaded();
    for (int i = 0; i < s_users.count; i++) {
        if (strcmp(s_users.users[i].name, "setup") != 0) {
            return 1;
        }
    }
    return 0;
}

/* The end of a remote setup (plan9.md "Node sessions"): the administrator's account is made, a service account "node" with a random password nobody is shown, and "setup" is removed.
 * Only while the device is not set up, and only from the setup code of the node (the setup session has no rights of its own to do this). 0 on success. */
int purr_login_node_provision(const char *admin, const char *pass)
{
    ensure_loaded();
    if (admin == NULL || pass == NULL || admin[0] == '\0' || pass[0] == '\0' || strlen(admin) >= PURR_USER_NAME_LEN) {
        return -1;
    }
    if (strcmp(admin, "setup") == 0 || strcmp(admin, "node") == 0 || strcmp(admin, "root") == 0 || purr_login_node_is_set_up()) {
        return -1;
    }
    create_account(admin, pass, PURR_ROLE_USER_ADMIN);
    char rp[33];
    for (int i = 0; i < 4; i++) {
        snprintf(rp + i * 8, sizeof(rp) - (size_t)i * 8, "%08x", (unsigned)esp_random());
    }
    create_account("node", rp, PURR_ROLE_USER_STANDARD);
    memset(rp, 0, sizeof(rp));
    purr_user_list_remove(&s_users, "setup");
    purr_shadow_list_remove(&s_shadow, "setup");
    return purr_login_persist();
}
#endif

int purr_login_autologin(void)
{
#if CONFIG_PURR_NODE_SERVICE_SESSION
    /* A server-class device (plan9.md "Node sessions"): no screen and nobody at the keyboard, so the services must start by themselves, in developer mode or not.
     * Set up (an account called "node" exists): it signs in as "node", a service account whose password is random and never shown; people reach the device
     * through the administrator account made during setup, remotely. Not set up (no account at all, or "setup" alone): it signs in as "setup", password "setup",
     * the account the setup procedure runs in (pairing in person comes first). Anything else (accounts made by hand and no "node"): the normal rules below. */
    ensure_loaded();
    purr_user_t *nu = purr_user_list_find(&s_users, "node");
    purr_user_t *su = purr_user_list_find(&s_users, "setup");
    if (nu == NULL && su == NULL && s_users.count == 0 && !s_store_unreadable) {
        create_account("setup", "setup", PURR_ROLE_USER_STANDARD);
        purr_login_persist();
        su = purr_user_list_find(&s_users, "setup");
    }
    purr_user_t *svc = nu != NULL ? nu : (su != NULL && s_users.count == 1 ? su : NULL);
    if (svc != NULL) {
        s_current = *svc;
        s_is_root = 0;
        s_auto_used = 1;
        ESP_LOGW("login", "NODE SESSION as %s (server-class device)", svc->name);
        return 1;
    }
#endif
    /* Only with developer mode active for THIS boot, as the bootloader's handoff reports it. A secure
     * device, or one whose signed trust block locks developer mode out, therefore never signs in on its
     * own, whatever a file says. */
    if (purr_settings_kv_int("login.skip_once", 0)) {       /* a remote administrator's session ended (purr_admin.c): this start asks who is there */
        (void)purr_settings_kv_set("login.skip_once", "0");
        return 0;
    }
    int dev = purr_security_dev_active();
    ESP_LOGI("login", "automatic sign-in check: developer mode active this boot = %d", dev);
    if (!dev) {
        return 0;
    }
    ensure_loaded();
    char want[PURR_USER_NAME_LEN];
    purr_login_autologin_user(want, sizeof(want));
    purr_user_t *u = (want[0] != '\0' && strcmp(want, "root") != 0) ? purr_user_list_find(&s_users, want) : NULL;
#if CONFIG_PURR_TEST_AUTOLOGIN
    if (u == NULL) {
        u = purr_user_list_find(&s_users, CONFIG_PURR_TEST_AUTOLOGIN_USER);
        if (u == NULL) {
            create_account(CONFIG_PURR_TEST_AUTOLOGIN_USER, CONFIG_PURR_TEST_AUTOLOGIN_PASSWORD, PURR_ROLE_USER_ADMIN);
            purr_login_persist();
            u = purr_user_list_find(&s_users, CONFIG_PURR_TEST_AUTOLOGIN_USER);
        }
    }
#endif
    if (u == NULL) {
        return 0;
    }
    s_current = *u;
    s_is_root = 0;
    s_auto_used = 1;
    ESP_LOGW("login", "AUTOMATIC SIGN-IN as %s (no password asked)", u->name);
    return 1;
}

/* A remote administrator's session (purr_admin.c). The password is checked first, without signing in; the switch happens after the warning. */
int purr_login_check_admin(const char *name, const char *password)
{
    ensure_loaded();
    purr_user_t *u = name != NULL && strcmp(name, "root") != 0 ? purr_user_list_find(&s_users, name) : NULL;
    return u != NULL && u->role == PURR_ROLE_USER_ADMIN && password != NULL && purr_shadow_check(&s_shadow, name, password);
}

int purr_login_take_over(const char *name)
{
    ensure_loaded();
    purr_user_t *u = name != NULL ? purr_user_list_find(&s_users, name) : NULL;
    if (u == NULL || u->role != PURR_ROLE_USER_ADMIN) {
        return 0;
    }
    s_current = *u;                                     /* memory only: the session ends with a restart */
    s_is_root = 0;
    s_elevated = 0;
    return 1;
}

purr_acct_result_t purr_login_set_autologin(const char *name, const char *admin_password)
{
    if (!acting_admin()) {
        return PURR_ACCT_DENIED;
    }
    if (name != NULL) {
        if (!purr_security_dev_active()) {
            return PURR_ACCT_DEVMODE;                   /* turning it on needs developer mode, active now */
        }
        if (strcmp(name, "root") == 0 || purr_user_list_find(purr_login_users(), name) == NULL) {
            return PURR_ACCT_NOUSER;
        }
        if (admin_password != NULL && !purr_login_is_root() &&
            !purr_shadow_check(purr_login_shadow(), purr_login_current()->name, admin_password)) {
            return PURR_ACCT_BADPASS;                   /* turning it ON needs the administrator's password */
        }
    }
    return purr_settings_kv_set("login.autologin", name ? name : "") == 0 ? PURR_ACCT_OK : PURR_ACCT_SAVE;
}
