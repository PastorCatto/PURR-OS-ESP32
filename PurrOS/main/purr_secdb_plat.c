/* The security database on the device (purr_secdb_plat.h).
 *
 * A database that is in use is never freed: a check may be walking its text on another task, and a newer one comes rarely (at most a
 * handful of times between restarts, a few hundred bytes each). Which one is in use changes by one pointer write. */
#include "purr_secdb_plat.h"

#include "sdkconfig.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "commands.h"
#include "purr_abi.h"
#include "purr_board.h"
#include "purr_cfg.h"
#include "purr_cfgstore.h"
#include "purr_crypto_mbedtls.h"
#include "purr_fetch.h"
#include "purr_fs.h"
#include "purr_keybag.h"
#include "purr_manifest.h"
#include "purr_net.h"
#include "purr_recovery_src.h"
#include "purr_settings.h"
#include "purr_sysupdate.h"
#include "purr_trust_os.h"
#include "purr_verify.h"
#if CONFIG_PURR_BOARD_COLOR_LCD
#include "purr_notify.h"
#endif

static const char *TAG = "secdb";

extern const purr_key_t purr_default_keys[];
extern const size_t purr_default_keys_count;

/* secdb/default.secdb, embedded as text by CMakeLists.txt: the kernel's signature covers it. */
extern const char s_builtin_start[] asm("_binary_default_secdb_start");
extern const char s_builtin_end[] asm("_binary_default_secdb_end");

#if CONFIG_IDF_TARGET_ESP32S3
#define SECDB_CHIP PURR_CHIP_ESP32S3
#else
#define SECDB_CHIP PURR_CHIP_ESP32
#endif

#define SECDB_DIR       "/etc/security"
#define SECDB_PATH      SECDB_DIR "/secdb.cat"
#define SECDB_FILE_MAX  (PURR_SECDB_MAX_BYTES + 1024)          /* the image header around the text */
#define MANIFEST_MAX    (16 * 1024)
#define KV_SERIAL       "secdb.serial"                         /* the newest serial ever taken: nothing older is taken again */
#define KV_AUTO         "secdb.auto"                           /* only written when someone turns the switch */
#define AUTO_DEFAULT    0                                      /* off (owner, 2026-12-24): a later release over the air turns it on */

typedef struct {
    purr_secdb_t db;
    char text[];
} held_t;

static purr_secdb_t s_builtin;
static const purr_secdb_t *s_active;
static SemaphoreHandle_t s_lock;
static StaticSemaphore_t s_lock_mem;

static void lock(void)
{
    if (s_lock == NULL) {
        s_lock = xSemaphoreCreateMutexStatic(&s_lock_mem);         /* first made by purr_secdb_plat_init, at boot, on one task */
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
}

static void unlock(void) { xSemaphoreGive(s_lock); }

static void *big_alloc(size_t n)
{
    void *p = heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    return p != NULL ? p : malloc(n);
}

static uint32_t floor_serial(void)
{
    char v[16];
    return purr_settings_kv_get(KV_SERIAL, v, sizeof(v)) == 0 ? (uint32_t)strtoul(v, NULL, 10) : 0;
}

/* A downloaded database image, checked like any system module: signature, role, kind, then the text. 0 and *out, or -1 and why. */
static int open_image(uint8_t *img, size_t len, held_t **out, char *why, size_t cap)
{
    purr_cfg_t cfg, view;
    purr_flash_t fl;
    if (purr_cfgstore_open(&fl) != 0 || purr_cfg_load(&fl, &cfg, NULL) < 0) {
        purr_cfg_defaults(&cfg);
    }
    os_cfg_view(&cfg, &view);
    purr_keybag_t *bag = big_alloc(sizeof(*bag));
    if (bag == NULL) {
        snprintf(why, cap, "out of memory");
        return -1;
    }
    purr_keybag_build(bag, purr_default_keys, purr_default_keys_count, &view);
    purr_verify_env_t env = {.chip_id = SECDB_CHIP, .bag = bag, .crypto = &purr_crypto_mbedtls};
    purr_mem_read_ctx_t mrc = {img, (uint32_t)len};
    purr_image_header_t h;
    purr_verify_result_t vr = purr_image_verify(&env, purr_mem_read, &mrc, (uint32_t)len, &h);
    free(bag);
    if (vr != PURR_V_OK) {
        snprintf(why, cap, "%s", purr_verify_name(vr));
        return -1;
    }
    if (h.image_type != PURR_IMG_MODULE || PURR_FLAGS_SUBTYPE(h.flags) != PURR_MOD_SECDB || h.payload_size == 0 ||
        h.payload_size > PURR_SECDB_MAX_BYTES || (uint64_t)h.payload_offset + h.payload_size > len) {
        snprintf(why, cap, "not a security database");
        return -1;
    }
    held_t *x = big_alloc(sizeof(*x) + h.payload_size);
    if (x == NULL) {
        snprintf(why, cap, "out of memory");
        return -1;
    }
    memcpy(x->text, img + h.payload_offset, h.payload_size);
    if (purr_secdb_parse(&x->db, x->text, h.payload_size, why, cap) != 0) {
        free(x);
        return -1;
    }
    *out = x;
    return 0;
}

static void load_file(void)
{
    purr_fs_t *fs = purr_login_fs();
    if (fs == NULL || !purr_fs_mounted(fs)) {
        return;
    }
    uint8_t *buf = big_alloc(SECDB_FILE_MAX);
    uint32_t n = 0;
    held_t *x = NULL;
    char why[64];
    if (buf != NULL && purr_fs_slurp(fs, SECDB_PATH, buf, SECDB_FILE_MAX, &n) == 0) {
        if (open_image(buf, n, &x, why, sizeof(why)) != 0) {
            ESP_LOGW(TAG, "%s not used: %s", SECDB_PATH, why);
        } else if (purr_secdb_choose(s_active, &x->db, floor_serial()) == &x->db) {
            s_active = &x->db;
        } else {
            free(x);
        }
    }
    free(buf);
}

void purr_secdb_plat_init(void)
{
    lock();
    if (s_builtin.text == NULL) {
        size_t len = (size_t)(s_builtin_end - s_builtin_start);
        if (len > 0 && s_builtin_start[len - 1] == '\0') {
            len--;
        }
        char why[64];
        if (purr_secdb_parse(&s_builtin, s_builtin_start, len, why, sizeof(why)) != 0) {
            ESP_LOGE(TAG, "the built-in database does not read (%s)", why);      /* a build mistake: the host test reads it */
        }
        s_active = &s_builtin;
        load_file();
        ESP_LOGI(TAG, "database %u of %s (%s)", (unsigned)s_active->serial, s_active->issued, s_active == &s_builtin ? "built in" : "downloaded");
    }
    unlock();
}

const purr_secdb_t *purr_secdb_plat_db(void)
{
    if (s_active == NULL) {
        purr_secdb_plat_init();
    }
    return s_active;
}

void purr_secdb_plat_rules(purr_audit_rules_t *out)
{
    *out = purr_audit_default_rules;
    const purr_secdb_t *db = purr_secdb_plat_db();
    if (db->flood != 0) {
        out->flood_calls = (int)db->flood;
    }
    if (db->denied != 0) {
        out->denied_repeat = (int)db->denied;
    }
}

int purr_secdb_plat_info(char *issued, size_t cap)
{
    const purr_secdb_t *db = purr_secdb_plat_db();
    snprintf(issued, cap, "%s", db->issued);
    return db != &s_builtin;
}

int purr_secdb_plat_auto(void) { return purr_settings_kv_int(KV_AUTO, AUTO_DEFAULT) != 0; }

void purr_secdb_plat_set_auto(int on) { purr_settings_kv_set(KV_AUTO, on ? "1" : "0"); }

/* The server's database, when it is newer than the one in use. 1 taken, 0 nothing newer there, -1 could not ask. */
static int take_from(const char *manifest_url, char *why, size_t cap)
{
    uint8_t *mbuf = NULL;
    size_t mlen = 0;
    if (purr_fetch_alloc(manifest_url, &mbuf, &mlen, MANIFEST_MAX) != ESP_OK) {
        snprintf(why, cap, "could not reach the server");
        return -1;
    }
    purr_manifest_t *m = big_alloc(sizeof(*m));
    if (m == NULL) {
        free(mbuf);
        snprintf(why, cap, "out of memory");
        return -1;
    }
    purr_manifest_parse(m, (const char *)mbuf, mlen);
    free(mbuf);
    const purr_manifest_entry_t *e = purr_manifest_find(m, "secdb", CONFIG_IDF_TARGET, purr_board()->name);
    if (e == NULL) {
        free(m);
        return 0;                                             /* none published there: nothing newer */
    }
    /* The file is named next to the manifest, never an address of its own. */
    char url[200];
    const char *slash = strrchr(manifest_url, '/');
    int bad = e->size > SECDB_FILE_MAX || strpbrk(e->file, "/:\\") != NULL || strstr(e->file, "..") != NULL || slash == NULL ||
              snprintf(url, sizeof(url), "%.*s%s", (int)(slash + 1 - manifest_url), manifest_url, e->file) >= (int)sizeof(url);
    uint8_t *img = NULL;
    size_t len = 0;
    int got = !bad && purr_fetch_alloc_checked(url, &img, &len, SECDB_FILE_MAX, e->size, e->sha256) == ESP_OK;
    free(m);
    if (!got) {
        snprintf(why, cap, bad ? "the server's entry is not valid" : "the download failed");
        return -1;
    }
    held_t *x = NULL;
    if (open_image(img, len, &x, why, cap) != 0) {
        free(img);
        return -1;
    }
    int result = 0;
    lock();
    uint32_t floor = floor_serial();
    if (x->db.serial > s_active->serial && x->db.serial >= floor) {
        s_active = &x->db;                                    /* protect at once, saved or not */
        purr_fs_t *fs = purr_login_fs();
        purr_fs_mkdir(fs, "/etc");
        purr_fs_mkdir(fs, SECDB_DIR);
        char v[16];
        snprintf(v, sizeof(v), "%u", (unsigned)x->db.serial);
        if (purr_fs_write_kept(fs, SECDB_PATH, img, (uint32_t)len) < 0) {
            ESP_LOGW(TAG, "database %s could not be saved: it lasts until the restart", v);
        } else {
            purr_settings_kv_set(KV_SERIAL, v);
        }
        ESP_LOGI(TAG, "database %s of %s taken", v, x->db.issued);
        result = 1;
    } else {
        free(x);
    }
    unlock();
    free(img);
    return result;
}

int purr_secdb_plat_update(int ask_dev, char *msg, size_t cap)
{
    purr_secdb_plat_db();
    char why[64] = "";
    char moved[96];
    if (purr_recovery_check_moved(moved, sizeof(moved))) {        /* a signed move file: the official address changed */
#if CONFIG_PURR_BOARD_COLOR_LCD
        purr_notify_add("Updates have moved", moved);
#endif
    }
    int r = take_from(purr_recovery_official_manifest_url(), why, sizeof(why));
    purr_repo_server_t sv;
    if (ask_dev && purr_devsrv_get(&sv) == 0) {
        char url[160], dev_why[64];
        snprintf(url, sizeof(url), "%s/recovery/recovery.manifest", sv.base);
        if (take_from(url, dev_why, sizeof(dev_why)) == 1) {
            r = 1;                                              /* only a newer one counts: a failed official check stays reported */
        }
    }
    if (r > 0) {
        snprintf(msg, cap, "Updated.");
        purr_apps_enforce_secdb();                            /* a running app the new one blocks is closed */
    } else if (r == 0) {
        snprintf(msg, cap, "Up to date.");
    } else {
        snprintf(msg, cap, "Could not check: %s.", why);
    }
    return r;
}

#define CHECK_STACK      10240                          /* TLS and a signature check, like the system update check */
#define FIRST_CHECK_US   (2 * 60 * 1000000LL)          /* after the network comes up, so it does not crowd the start */
#define CHECK_EVERY_US   (24 * 3600 * 1000000LL)
#define RETRY_AFTER_US   (3600 * 1000000LL)

static int64_t s_next_us;
static int s_online_since_set;
static volatile int s_checking;

static void check_task(void *arg)
{
    (void)arg;
    char msg[96];
    if (purr_secdb_plat_update(0, msg, sizeof(msg)) < 0) {
        s_next_us = esp_timer_get_time() + RETRY_AFTER_US;
    }
    ESP_LOGI(TAG, "%s", msg);
    s_checking = 0;
    vTaskDelete(NULL);
}

static void watch_cb(void *arg)
{
    (void)arg;
    if (s_checking || !purr_secdb_plat_auto()) {
        return;
    }
    purr_net_status_t st;
    purr_net_status(&st);
    if (!st.connected || strcmp(st.ip, "0.0.0.0") == 0) {
        return;
    }
    int64_t now = esp_timer_get_time();
    if (!s_online_since_set) {
        s_online_since_set = 1;
        s_next_us = now + FIRST_CHECK_US;
        return;
    }
    if (now < s_next_us) {
        return;
    }
    s_next_us = now + CHECK_EVERY_US;
    s_checking = 1;
    if (xTaskCreate(check_task, "secdb", CHECK_STACK, NULL, 2, NULL) != pdPASS) {       /* no memory now: try again later */
        s_checking = 0;
        s_next_us = now + RETRY_AFTER_US;
    }
}

void purr_secdb_plat_watch(void)
{
    static esp_timer_handle_t t;
    const esp_timer_create_args_t args = {.callback = watch_cb, .name = "secdb-watch"};
    if (t == NULL && esp_timer_create(&args, &t) == ESP_OK) {
        esp_timer_start_periodic(t, 60 * 1000000LL);
    }
}
