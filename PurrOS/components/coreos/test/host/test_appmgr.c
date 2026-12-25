#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "purr_appmgr.h"
#include "purr_fs.h"
#include "purr_util.h"
#include "testcrypto.h"
#include "testkit.h"

/* ---------------------------------------------------------------- a RAM disk, like test_fs.c */

#define BLOCKS 128
#define BSIZE  4096
static uint8_t s_ram[BLOCKS * BSIZE];

static int ram_read(void *ctx, uint32_t block, uint32_t off, void *buf, uint32_t size)
{
    (void)ctx;
    if (block >= BLOCKS || off + size > BSIZE) return -1;
    memcpy(buf, s_ram + block * BSIZE + off, size);
    return 0;
}
static int ram_prog(void *ctx, uint32_t block, uint32_t off, const void *buf, uint32_t size)
{
    (void)ctx;
    if (block >= BLOCKS || off + size > BSIZE) return -1;
    uint8_t *dst = s_ram + block * BSIZE + off;
    const uint8_t *src = buf;
    for (uint32_t i = 0; i < size; i++) dst[i] &= src[i];
    return 0;
}
static int ram_erase(void *ctx, uint32_t block)
{
    (void)ctx;
    if (block >= BLOCKS) return -1;
    memset(s_ram + block * BSIZE, 0xFF, BSIZE);
    return 0;
}

static purr_fs_t fs;

static void fresh_fs(void)
{
    memset(s_ram, 0xFF, sizeof(s_ram));
    purr_bd_t bd = {ram_read, ram_prog, ram_erase, NULL, NULL, BSIZE, BLOCKS};
    CHECK_EQ(purr_fs_format(&fs, &bd), 0);
}

/* purr_appmgr no longer takes a raw purr_fs_t* (purr_appmgr.h's purr_appmgr_fs_t); these just
 * close back over the test fixture's `fs` the same way commands.c's kernel_table_fs_* wrappers
 * close over the real one. */
static int test_fs_list(const char *path, purr_fs_list_fn cb, void *ctx) { return purr_fs_list(&fs, path, cb, ctx); }
static int test_fs_read(const char *path, purr_fs_read_fn cb, void *ctx) { return purr_fs_read(&fs, path, cb, ctx); }
static int test_fs_write(const char *path, const void *data, uint32_t len) { return purr_fs_write(&fs, path, data, len); }
static int test_fs_mkdir(const char *path) { return purr_fs_mkdir(&fs, path); }
static int test_fs_remove(const char *path) { return purr_fs_remove(&fs, path); }
static int test_fs_rename(const char *from, const char *to) { return purr_fs_rename(&fs, from, to); }
static int test_fs_stat(const char *path, int *is_dir, uint32_t *size) { return purr_fs_stat(&fs, path, is_dir, size); }

static const purr_appmgr_fs_t s_test_fs = {
    .list = test_fs_list,
    .read = test_fs_read,
    .write = test_fs_write,
    .mkdir = test_fs_mkdir,
    .remove = test_fs_remove,
    .rename = test_fs_rename,
    .stat = test_fs_stat,
};

/* ---------------------------------------------------------------- signing */

enum { K_SYS = 0, K_OTHER = 1, K_COUNT = 2 };
static uint8_t g_pub[K_COUNT][64], g_priv[K_COUNT][32];
static purr_keybag_t g_bag;

static void setup_keys(void)
{
    purr_key_t defaults[K_COUNT];
    tc_seed(0xA9CAFEu);
    static const uint8_t roles[K_COUNT] = {PURR_ROLE_DEVELOPER, PURR_ROLE_DEVELOPER};
    for (int i = 0; i < K_COUNT; i++) {
        tc_make_key(g_pub[i], g_priv[i]);
        defaults[i].key_id = (uint8_t)i;
        defaults[i].role = roles[i];
        memcpy(defaults[i].pub, g_pub[i], 64);
    }
    purr_keybag_build(&g_bag, defaults, K_COUNT, NULL);
}

static purr_appmgr_env_t env_for(uint16_t chip)
{
    purr_appmgr_env_t e = {chip, &g_bag, &purr_crypto_uecc, NULL};
    return e;
}

typedef struct {
    const char *name, *version;
    uint16_t chip;
    uint32_t payload_len;
    int key;                   /* -1 = leave unsigned (all-zero signature, key id 0) */
} appspec_t;

/* Builds a signed (or deliberately unsigned) .cat image into `out`, returning its size. */
static uint32_t build_app(const appspec_t *s, uint8_t *out)
{
    purr_image_header_t h;
    memset(&h, 0, sizeof(h));
    h.magic = PURR_IMAGE_MAGIC;
    h.header_version = PURR_IMAGE_HEADER_VERSION;
    h.header_size = sizeof(h);
    h.chip_id = s->chip;
    h.image_type = PURR_IMG_APP;
    h.key_id = s->key >= 0 ? (uint8_t)s->key : 0;
    strncpy(h.name, s->name, sizeof(h.name) - 1);
    strncpy(h.version, s->version, sizeof(h.version) - 1);
    h.payload_offset = sizeof(h);
    h.payload_size = s->payload_len;

    for (uint32_t i = 0; i < s->payload_len; i++) {
        out[sizeof(h) + i] = (uint8_t)(i * 17u + 3u);
    }
    purr_sha256(out + sizeof(h), s->payload_len, h.payload_sha256);
    if (s->key >= 0) {
        uint8_t digest[32];
        purr_sha256(&h, PURR_IMAGE_SIGNED_LEN, digest);
        tc_sign(g_priv[s->key], digest, h.signature);
    }
    memcpy(out, &h, sizeof(h));
    return (uint32_t)sizeof(h) + s->payload_len;
}

static uint8_t s_img[8192];
static uint8_t s_scratch[8192];

/* ---------------------------------------------------------------- add */

static void test_add_then_scan(void)
{
    fresh_fs();
    purr_appmgr_env_t env = env_for(PURR_CHIP_ESP32S3);
    purr_cfg_t cfg;
    purr_cfg_defaults(&cfg);

    appspec_t s = {"paint", "1.0.0", PURR_CHIP_ESP32S3, 200, K_SYS};
    uint32_t len = build_app(&s, s_img);

    purr_app_registry_t reg;
    memset(&reg, 0, sizeof(reg));
    purr_app_result_t r = purr_appmgr_add(&s_test_fs, "/", &env, &cfg, &reg, s_img, len);
    CHECK_EQ(r, PURR_APP_OK);

    purr_appmgr_scan(&s_test_fs, "/", &env, s_scratch, sizeof(s_scratch), &reg);
    CHECK_EQ(reg.count, 1);
    CHECK_EQ(reg.dropped, 0);
    const purr_app_entry_t *e = purr_appmgr_find(&reg, "paint");
    CHECK(e != NULL);
    CHECK(strcmp(e->version, "1.0.0") == 0);
    CHECK_EQ(e->size, len);
    CHECK_EQ(e->chip_ok, 1);
    CHECK_EQ(e->verified, 1);
    CHECK_EQ(e->signer_role, PURR_ROLE_DEVELOPER);

    /* the package comes back exactly as installed, by name only */
    static uint8_t back[sizeof(s_img)];
    uint32_t got = 0;
    CHECK_EQ(purr_appmgr_read(&s_test_fs, "/", "paint", back, sizeof(back), &got), 0);
    CHECK(got == len && memcmp(back, s_img, len) == 0);
    CHECK_EQ(purr_appmgr_read(&s_test_fs, "/", "paint", back, len - 1, &got), -1);       /* does not fit */
    CHECK_EQ(purr_appmgr_read(&s_test_fs, "/", "nope", back, sizeof(back), &got), -1);
    CHECK_EQ(purr_appmgr_read(&s_test_fs, "/", "../paint", back, sizeof(back), &got), -1);
    CHECK_EQ(purr_appmgr_read(&s_test_fs, "/", "", back, sizeof(back), &got), -1);
}

static void test_the_security_database_blocks_an_app(void)
{
    fresh_fs();
    purr_appmgr_env_t env = env_for(PURR_CHIP_ESP32S3);
    purr_cfg_t cfg;
    purr_cfg_defaults(&cfg);
    static const char DB[] = "purrsecdb 1\nserial 1\nissued 2026-12-24\nblock spy * Watches you.\n";
    purr_secdb_t db;
    char why[64];
    CHECK_EQ(purr_secdb_parse(&db, DB, strlen(DB), why, sizeof(why)), 0);

    appspec_t spy = {"spy", "1.0.0", PURR_CHIP_ESP32S3, 200, K_SYS};
    uint32_t len = build_app(&spy, s_img);
    purr_app_registry_t reg;
    memset(&reg, 0, sizeof(reg));
    /* installed before the database knew about it: it stays, and the scan marks it */
    CHECK_EQ(purr_appmgr_add(&s_test_fs, "/", &env, &cfg, &reg, s_img, len), PURR_APP_OK);
    env.secdb = &db;
    purr_appmgr_scan(&s_test_fs, "/", &env, s_scratch, sizeof(s_scratch), &reg);
    const purr_app_entry_t *e = purr_appmgr_find(&reg, "spy");
    CHECK(e != NULL && e->blocked == 1 && e->verified == 1);

    /* a newer copy is refused, and so is it on a device that allows unsigned apps */
    appspec_t newer = {"spy", "2.0.0", PURR_CHIP_ESP32S3, 200, K_SYS};
    len = build_app(&newer, s_img);
    CHECK_EQ(purr_appmgr_add(&s_test_fs, "/", &env, &cfg, &reg, s_img, len), PURR_APP_BLOCKED);
    purr_app_entry_t seen;
    CHECK_EQ(purr_appmgr_inspect(&env, &cfg, &reg, s_img, len, &seen), PURR_APP_BLOCKED);
    cfg.secure_mode = PURR_SECURE_OFF;
    CHECK_EQ(purr_appmgr_add(&s_test_fs, "/", &env, &cfg, &reg, s_img, len), PURR_APP_BLOCKED);

    appspec_t other = {"paint", "1.0.0", PURR_CHIP_ESP32S3, 200, K_SYS};
    len = build_app(&other, s_img);
    CHECK_EQ(purr_appmgr_add(&s_test_fs, "/", &env, &cfg, &reg, s_img, len), PURR_APP_OK);
    purr_appmgr_scan(&s_test_fs, "/", &env, s_scratch, sizeof(s_scratch), &reg);
    e = purr_appmgr_find(&reg, "paint");
    CHECK(e != NULL && e->blocked == 0);
}

static void test_add_rejects_bad_magic(void)
{
    fresh_fs();
    purr_appmgr_env_t env = env_for(PURR_CHIP_ESP32S3);
    purr_cfg_t cfg;
    purr_cfg_defaults(&cfg);
    purr_app_registry_t reg = {0};

    uint8_t junk[64];
    memset(junk, 0x42, sizeof(junk));
    CHECK_EQ(purr_appmgr_add(&s_test_fs, "/", &env, &cfg, &reg, junk, sizeof(junk)), PURR_APP_BAD_MAGIC);
}

static void test_add_rejects_wrong_type(void)
{
    fresh_fs();
    purr_appmgr_env_t env = env_for(PURR_CHIP_ESP32S3);
    purr_cfg_t cfg;
    purr_cfg_defaults(&cfg);
    purr_app_registry_t reg = {0};

    appspec_t s = {"notanapp", "1.0.0", PURR_CHIP_ESP32S3, 50, K_SYS};
    uint32_t len = build_app(&s, s_img);
    purr_image_header_t *h = (purr_image_header_t *)s_img;
    h->image_type = PURR_IMG_OS;                  /* claim to be a system image instead */
    uint8_t digest[32];
    purr_sha256(h, PURR_IMAGE_SIGNED_LEN, digest);
    tc_sign(g_priv[K_SYS], digest, h->signature);

    CHECK_EQ(purr_appmgr_add(&s_test_fs, "/", &env, &cfg, &reg, s_img, len), PURR_APP_BAD_TYPE);
}

static void test_add_rejects_wrong_chip(void)
{
    fresh_fs();
    purr_appmgr_env_t env = env_for(PURR_CHIP_ESP32S3);
    purr_cfg_t cfg;
    purr_cfg_defaults(&cfg);
    purr_app_registry_t reg = {0};

    appspec_t s = {"other_chip", "1.0.0", PURR_CHIP_ESP32, 50, K_SYS};   /* built for esp32, not s3 */
    uint32_t len = build_app(&s, s_img);
    CHECK_EQ(purr_appmgr_add(&s_test_fs, "/", &env, &cfg, &reg, s_img, len), PURR_APP_BAD_CHIP);
}

static void test_chip_any_is_accepted(void)
{
    fresh_fs();
    purr_appmgr_env_t env = env_for(PURR_CHIP_ESP32S3);
    purr_cfg_t cfg;
    purr_cfg_defaults(&cfg);
    purr_app_registry_t reg = {0};

    appspec_t s = {"universal", "1.0.0", PURR_CHIP_ANY, 50, K_SYS};
    uint32_t len = build_app(&s, s_img);
    CHECK_EQ(purr_appmgr_add(&s_test_fs, "/", &env, &cfg, &reg, s_img, len), PURR_APP_OK);
}

static void test_unsigned_rules(void)
{
    fresh_fs();
    purr_appmgr_env_t env = env_for(PURR_CHIP_ESP32S3);
    appspec_t s = {"sketchy", "1.0.0", PURR_CHIP_ESP32S3, 50, -1};      /* unsigned */
    uint32_t len = build_app(&s, s_img);

    purr_cfg_t cfg;
    purr_cfg_defaults(&cfg);
    cfg.secure_mode = PURR_SECURE_WARN;
    purr_app_registry_t reg = {0};
    CHECK_EQ(purr_appmgr_add(&s_test_fs, "/", &env, &cfg, &reg, s_img, len), PURR_APP_BAD_VERIFY);

    cfg.secure_mode = PURR_SECURE_OFF;
    CHECK_EQ(purr_appmgr_add(&s_test_fs, "/", &env, &cfg, &reg, s_img, len), PURR_APP_OK);
}

/* What a package would install, checked without writing: what the receiver of a shared app shows before anyone says yes. */
static void test_inspect(void)
{
    fresh_fs();
    purr_appmgr_env_t env = env_for(PURR_CHIP_ESP32S3);
    purr_cfg_t cfg;
    purr_cfg_defaults(&cfg);
    cfg.secure_mode = PURR_SECURE_WARN;
    purr_app_registry_t reg = {0};
    purr_app_entry_t e;

    appspec_t s = {"paint", "1.2.0", PURR_CHIP_ESP32S3, 200, K_SYS};
    uint32_t len = build_app(&s, s_img);
    CHECK_EQ(purr_appmgr_inspect(&env, &cfg, &reg, s_img, len, &e), PURR_APP_OK);
    CHECK(strcmp(e.name, "paint") == 0 && strcmp(e.version, "1.2.0") == 0 && e.verified && e.chip_ok && e.size == len);
    CHECK_EQ(e.signer_role, PURR_ROLE_DEVELOPER);
    purr_appmgr_scan(&s_test_fs, "/", &env, s_scratch, sizeof(s_scratch), &reg);
    CHECK_EQ(reg.count, 0);                                              /* nothing was written */

    s_img[len - 1] ^= 1;                                                 /* one bit of the payload changed */
    CHECK_EQ(purr_appmgr_inspect(&env, &cfg, &reg, s_img, len, &e), PURR_APP_BAD_VERIFY);
    CHECK(!e.verified && e.signer_role == PURR_ROLE_NONE);

    appspec_t u = {"sketchy", "1.0.0", PURR_CHIP_ESP32S3, 50, -1};
    len = build_app(&u, s_img);
    CHECK_EQ(purr_appmgr_inspect(&env, &cfg, &reg, s_img, len, &e), PURR_APP_BAD_VERIFY);
    CHECK(strcmp(e.name, "sketchy") == 0 && !e.verified);
    CHECK_EQ(purr_appmgr_inspect(&env, &cfg, &reg, s_img, 4, &e), PURR_APP_BAD_MAGIC);
    CHECK_EQ(e.name[0], '\0');

    len = build_app(&s, s_img);                                          /* installed: the same again is not offered */
    CHECK_EQ(purr_appmgr_add(&s_test_fs, "/", &env, &cfg, &reg, s_img, len), PURR_APP_OK);
    purr_appmgr_scan(&s_test_fs, "/", &env, s_scratch, sizeof(s_scratch), &reg);
    CHECK_EQ(purr_appmgr_inspect(&env, &cfg, &reg, s_img, len, &e), PURR_APP_EXISTS_NEWER);
    appspec_t newer = {"paint", "1.3.0", PURR_CHIP_ESP32S3, 210, K_SYS};
    len = build_app(&newer, s_img);
    CHECK_EQ(purr_appmgr_inspect(&env, &cfg, &reg, s_img, len, &e), PURR_APP_OK);
}

static void test_update_rules(void)
{
    fresh_fs();
    purr_appmgr_env_t env = env_for(PURR_CHIP_ESP32S3);
    purr_cfg_t cfg;
    purr_cfg_defaults(&cfg);

    appspec_t v1 = {"editor", "1.0.0", PURR_CHIP_ESP32S3, 100, K_SYS};
    uint32_t len1 = build_app(&v1, s_img);
    purr_app_registry_t reg = {0};
    CHECK_EQ(purr_appmgr_add(&s_test_fs, "/", &env, &cfg, &reg, s_img, len1), PURR_APP_OK);
    purr_appmgr_scan(&s_test_fs, "/", &env, s_scratch, sizeof(s_scratch), &reg);

    /* The same version again: rejected. */
    appspec_t v1_again = {"editor", "1.0.0", PURR_CHIP_ESP32S3, 90, K_SYS};
    uint32_t lenA = build_app(&v1_again, s_img);
    CHECK_EQ(purr_appmgr_add(&s_test_fs, "/", &env, &cfg, &reg, s_img, lenA), PURR_APP_EXISTS_NEWER);

    /* An older version: rejected. */
    appspec_t v0 = {"editor", "0.9.0", PURR_CHIP_ESP32S3, 90, K_SYS};
    uint32_t len0 = build_app(&v0, s_img);
    CHECK_EQ(purr_appmgr_add(&s_test_fs, "/", &env, &cfg, &reg, s_img, len0), PURR_APP_EXISTS_NEWER);

    /* A newer version: replaces it. */
    appspec_t v2 = {"editor", "2.0.0", PURR_CHIP_ESP32S3, 300, K_SYS};
    uint32_t len2 = build_app(&v2, s_img);
    CHECK_EQ(purr_appmgr_add(&s_test_fs, "/", &env, &cfg, &reg, s_img, len2), PURR_APP_OK);

    purr_appmgr_scan(&s_test_fs, "/", &env, s_scratch, sizeof(s_scratch), &reg);
    CHECK_EQ(reg.count, 1);                       /* still one app, not two */
    const purr_app_entry_t *e = purr_appmgr_find(&reg, "editor");
    CHECK(e != NULL);
    CHECK(strcmp(e->version, "2.0.0") == 0);
    CHECK_EQ(e->size, len2);
}

static void test_registry_full(void)
{
    fresh_fs();
    purr_appmgr_env_t env = env_for(PURR_CHIP_ESP32S3);
    purr_cfg_t cfg;
    purr_cfg_defaults(&cfg);
    purr_app_registry_t reg = {0};

    for (int i = 0; i < PURR_APP_MAX; i++) {
        char name[16];
        snprintf(name, sizeof(name), "app%d", i);
        appspec_t s = {name, "1.0.0", PURR_CHIP_ESP32S3, 20, K_SYS};
        uint32_t len = build_app(&s, s_img);
        CHECK_EQ(purr_appmgr_add(&s_test_fs, "/", &env, &cfg, &reg, s_img, len), PURR_APP_OK);
        reg.count++;                              /* fill() has no scan; fake the count as
                                                    * the real caller would after a real scan */
        strncpy(reg.apps[reg.count - 1].name, name, sizeof(reg.apps[0].name) - 1);
        strncpy(reg.apps[reg.count - 1].version, "1.0.0", sizeof(reg.apps[0].version) - 1);
    }
    appspec_t one_more = {"one_more", "1.0.0", PURR_CHIP_ESP32S3, 20, K_SYS};
    uint32_t len = build_app(&one_more, s_img);
    CHECK_EQ(purr_appmgr_add(&s_test_fs, "/", &env, &cfg, &reg, s_img, len), PURR_APP_REGISTRY_FULL);

    purr_app_registry_t rescanned;
    purr_appmgr_scan(&s_test_fs, "/", &env, s_scratch, sizeof(s_scratch), &rescanned);
    CHECK_EQ(rescanned.count, PURR_APP_MAX);
}

static void test_name_too_long(void)
{
    /* purr_image_header_t.name is a fixed char[32] with no guaranteed terminator. A name
     * that fits (<=31 characters plus the implicit null) is never "too long" by
     * construction; the real case this check exists for is a header with no terminator
     * in the field at all, hand-crafted here since build_app() cannot produce one. */
    fresh_fs();
    purr_appmgr_env_t env = env_for(PURR_CHIP_ESP32S3);
    purr_cfg_t cfg;
    purr_cfg_defaults(&cfg);
    purr_app_registry_t reg = {0};

    appspec_t s = {"placeholder", "1.0.0", PURR_CHIP_ESP32S3, 20, K_SYS};
    uint32_t len = build_app(&s, s_img);
    purr_image_header_t *h = (purr_image_header_t *)s_img;
    memset(h->name, 'a', sizeof(h->name));         /* every byte non-zero: no terminator */
    uint8_t digest[32];
    purr_sha256(h, PURR_IMAGE_SIGNED_LEN, digest);
    tc_sign(g_priv[K_SYS], digest, h->signature);

    CHECK_EQ(purr_appmgr_add(&s_test_fs, "/", &env, &cfg, &reg, s_img, len), PURR_APP_NAME_TOO_LONG);
}

static void test_empty_name_rejected(void)
{
    fresh_fs();
    purr_appmgr_env_t env = env_for(PURR_CHIP_ESP32S3);
    purr_cfg_t cfg;
    purr_cfg_defaults(&cfg);
    purr_app_registry_t reg = {0};

    appspec_t s = {"", "1.0.0", PURR_CHIP_ESP32S3, 20, K_SYS};
    uint32_t len = build_app(&s, s_img);
    CHECK_EQ(purr_appmgr_add(&s_test_fs, "/", &env, &cfg, &reg, s_img, len), PURR_APP_NAME_TOO_LONG);
}

static void test_path_traversal_name_rejected(void)
{
    /* F-11: a signed header's name is not under the signer's control to keep safe -- it has
     * to be checked here, since it goes straight into a path join. "../../etc" would escape
     * the apps directory entirely if this check didn't exist. */
    fresh_fs();
    purr_appmgr_env_t env = env_for(PURR_CHIP_ESP32S3);
    purr_cfg_t cfg;
    purr_cfg_defaults(&cfg);
    purr_app_registry_t reg = {0};

    appspec_t s = {"../../etc", "1.0.0", PURR_CHIP_ESP32S3, 20, K_SYS};
    uint32_t len = build_app(&s, s_img);
    CHECK_EQ(purr_appmgr_add(&s_test_fs, "/", &env, &cfg, &reg, s_img, len), PURR_APP_BAD_NAME);

    appspec_t s2 = {"ok-name_2", "1.0.0", PURR_CHIP_ESP32S3, 20, K_SYS};
    uint32_t len2 = build_app(&s2, s_img);
    CHECK_EQ(purr_appmgr_add(&s_test_fs, "/", &env, &cfg, &reg, s_img, len2), PURR_APP_OK);
}

/* ---------------------------------------------------------------- remove */

static void test_remove(void)
{
    fresh_fs();
    purr_appmgr_env_t env = env_for(PURR_CHIP_ESP32S3);
    purr_cfg_t cfg;
    purr_cfg_defaults(&cfg);
    purr_app_registry_t reg = {0};

    appspec_t s = {"gone_soon", "1.0.0", PURR_CHIP_ESP32S3, 40, K_SYS};
    uint32_t len = build_app(&s, s_img);
    purr_appmgr_add(&s_test_fs, "/", &env, &cfg, &reg, s_img, len);
    purr_appmgr_scan(&s_test_fs, "/", &env, s_scratch, sizeof(s_scratch), &reg);
    CHECK_EQ(reg.count, 1);

    CHECK_EQ(purr_appmgr_remove(&s_test_fs, "/", "gone_soon"), 0);
    purr_appmgr_scan(&s_test_fs, "/", &env, s_scratch, sizeof(s_scratch), &reg);
    CHECK_EQ(reg.count, 0);
    CHECK_EQ(purr_appmgr_remove(&s_test_fs, "/", "gone_soon"), -1);   /* already gone */
    CHECK_EQ(purr_appmgr_remove(&s_test_fs, "/", "never_existed"), -1);
}

/* ---------------------------------------------------------------- recovery of a cut install */

static void test_recover_cleans_tmp_folders(void)
{
    fresh_fs();
    purr_appmgr_env_t env = env_for(PURR_CHIP_ESP32S3);
    purr_cfg_t cfg;
    purr_cfg_defaults(&cfg);
    purr_app_registry_t reg = {0};

    /* Simulate a cut install: a ".tmp" folder with a package inside, never renamed. */
    purr_fs_mkdir(&fs, "/half_installed.tmp");
    purr_fs_write(&fs, "/half_installed.tmp/package.cat", "x", 1);

    purr_appmgr_scan(&s_test_fs, "/", &env, s_scratch, sizeof(s_scratch), &reg);
    CHECK_EQ(reg.count, 0);                       /* a .tmp folder is never a real app */

    purr_appmgr_recover(&s_test_fs, "/");
    int is_dir;
    CHECK(purr_fs_stat(&fs, "/half_installed.tmp", &is_dir, NULL) < 0);   /* gone */

    /* A real app survives recovery untouched. */
    appspec_t s = {"survivor", "1.0.0", PURR_CHIP_ESP32S3, 30, K_SYS};
    uint32_t len = build_app(&s, s_img);
    purr_appmgr_add(&s_test_fs, "/", &env, &cfg, &reg, s_img, len);
    purr_appmgr_recover(&s_test_fs, "/");
    purr_appmgr_scan(&s_test_fs, "/", &env, s_scratch, sizeof(s_scratch), &reg);
    CHECK_EQ(reg.count, 1);
}

static void test_recover_restores_old_version_if_update_never_landed(void)
{
    /* F-34: simulates a power cut between purr_appmgr_add() parking the old version at
     * ".old" and renaming the new one into its place -- the real name is missing, so the
     * one complete version that exists (the old one) has to come back, not get discarded
     * the way a ".tmp" staging leftover would be. */
    fresh_fs();
    purr_appmgr_env_t env = env_for(PURR_CHIP_ESP32S3);
    purr_cfg_t cfg;
    purr_cfg_defaults(&cfg);
    purr_app_registry_t reg = {0};

    purr_fs_mkdir(&fs, "/survivor.old");
    purr_fs_write(&fs, "/survivor.old/package.cat", "old-version-bytes", 18);

    purr_appmgr_recover(&s_test_fs, "/");

    int is_dir = 0;
    uint32_t size = 0;
    CHECK(purr_fs_stat(&fs, "/survivor.old", &is_dir, NULL) < 0);          /* gone */
    CHECK_EQ(purr_fs_stat(&fs, "/survivor/package.cat", &is_dir, &size), 0);
    CHECK_EQ(size, 18u);                                                   /* the old content */
    (void)env; (void)cfg; (void)reg;
}

static int append_to_buf(void *ctx, const void *data, uint32_t len)
{
    memcpy(ctx, data, len);
    return 0;
}

static void test_recover_cleans_old_version_if_update_landed(void)
{
    /* F-34: the opposite timing -- the new version's rename already succeeded, so ".old" is
     * just leftover cleanup, and the real name (already the NEW version) must not be
     * touched or replaced by the stale one sitting in ".old". */
    fresh_fs();
    purr_appmgr_env_t env = env_for(PURR_CHIP_ESP32S3);
    purr_cfg_t cfg;
    purr_cfg_defaults(&cfg);
    purr_app_registry_t reg = {0};

    purr_fs_mkdir(&fs, "/survivor");
    purr_fs_write(&fs, "/survivor/package.cat", "new-version-bytes", 18);
    purr_fs_mkdir(&fs, "/survivor.old");
    purr_fs_write(&fs, "/survivor.old/package.cat", "old-version-bytes", 18);

    purr_appmgr_recover(&s_test_fs, "/");

    int is_dir = 0;
    uint32_t size = 0;
    CHECK(purr_fs_stat(&fs, "/survivor.old", &is_dir, NULL) < 0);          /* gone */
    CHECK_EQ(purr_fs_stat(&fs, "/survivor/package.cat", &is_dir, &size), 0);
    CHECK_EQ(size, 18u);
    uint8_t buf[32] = {0};
    CHECK_EQ(purr_fs_read(&fs, "/survivor/package.cat", append_to_buf, buf), 0);
    CHECK(memcmp(buf, "new-version-bytes", 18) == 0);                      /* not overwritten */
    (void)env; (void)cfg; (void)reg;
}

static void test_update_survives_a_cut_between_park_and_replace(void)
{
    /* F-34 end to end: a real purr_appmgr_add() update, with the crash simulated by hand
     * right where it would land (old parked at ".old", new still at ".tmp", the real name
     * missing) -- then recover() and a fresh scan must still show exactly one app, the old
     * version, not zero. */
    fresh_fs();
    purr_appmgr_env_t env = env_for(PURR_CHIP_ESP32S3);
    purr_cfg_t cfg;
    purr_cfg_defaults(&cfg);
    purr_app_registry_t reg = {0};

    appspec_t s1 = {"survivor", "1.0.0", PURR_CHIP_ESP32S3, 30, K_SYS};
    uint32_t len1 = build_app(&s1, s_img);
    CHECK_EQ(purr_appmgr_add(&s_test_fs, "/", &env, &cfg, &reg, s_img, len1), PURR_APP_OK);

    /* Hand-simulate the cut: what purr_appmgr_add() would have done up through parking the
     * old version, stopping just before renaming the new one into place. */
    purr_fs_rename(&fs, "/survivor", "/survivor.old");
    purr_fs_mkdir(&fs, "/survivor.tmp");
    purr_fs_write(&fs, "/survivor.tmp/package.cat", "unverified-new-bytes", 21);

    purr_appmgr_recover(&s_test_fs, "/");
    purr_appmgr_scan(&s_test_fs, "/", &env, s_scratch, sizeof(s_scratch), &reg);
    CHECK_EQ(reg.count, 1);                           /* the old version, not zero apps */
    CHECK(purr_appmgr_find(&reg, "survivor") != NULL);
}

static void test_scan_skips_too_large_for_scratch(void)
{
    fresh_fs();
    purr_appmgr_env_t env = env_for(PURR_CHIP_ESP32S3);
    purr_cfg_t cfg;
    purr_cfg_defaults(&cfg);
    purr_app_registry_t reg = {0};

    appspec_t s = {"big", "1.0.0", PURR_CHIP_ESP32S3, 4000, K_SYS};
    uint32_t len = build_app(&s, s_img);
    CHECK_EQ(purr_appmgr_add(&s_test_fs, "/", &env, &cfg, &reg, s_img, len), PURR_APP_OK);

    uint8_t tiny_scratch[64];
    purr_appmgr_scan(&s_test_fs, "/", &env, tiny_scratch, sizeof(tiny_scratch), &reg);
    CHECK_EQ(reg.count, 0);
    CHECK_EQ(reg.dropped, 1);
}

static void test_scan_ignores_stray_files_and_incoming(void)
{
    fresh_fs();
    purr_appmgr_env_t env = env_for(PURR_CHIP_ESP32S3);
    purr_app_registry_t reg = {0};

    purr_fs_write(&fs, "/readme.txt", "hi", 2);    /* a stray file, not a folder */
    purr_fs_mkdir(&fs, "/incoming");                /* the transport drop folder */
    purr_fs_write(&fs, "/incoming/something.cat", "x", 1);

    purr_appmgr_scan(&s_test_fs, "/", &env, s_scratch, sizeof(s_scratch), &reg);
    CHECK_EQ(reg.count, 0);
    CHECK_EQ(reg.dropped, 0);                       /* neither counts as a bad app: skipped outright */
}

/* ---------------------------------------------------------------- per-user root (Users/SPEC.md) */

static void test_nested_root_is_isolated_from_filesystem_root(void)
{
    fresh_fs();
    purr_appmgr_env_t env = env_for(PURR_CHIP_ESP32S3);
    purr_cfg_t cfg;
    purr_cfg_defaults(&cfg);
    const char *root = "/home/admin/apps";

    /* A real caller creates the home folder first (Users/SPEC.md's job, not appmgr's); the
     * test does the same, since LittleFS needs parent directories to already exist. */
    purr_fs_mkdir(&fs, "/home");
    purr_fs_mkdir(&fs, "/home/admin");
    purr_fs_mkdir(&fs, root);

    purr_app_registry_t reg = {0};
    appspec_t s = {"mine", "1.0.0", PURR_CHIP_ESP32S3, 30, K_SYS};
    uint32_t len = build_app(&s, s_img);
    CHECK_EQ(purr_appmgr_add(&s_test_fs, root, &env, &cfg, &reg, s_img, len), PURR_APP_OK);

    /* Shows up scanning the user's own root... */
    purr_appmgr_scan(&s_test_fs, root, &env, s_scratch, sizeof(s_scratch), &reg);
    CHECK_EQ(reg.count, 1);
    CHECK(purr_appmgr_find(&reg, "mine") != NULL);

    /* ...and is invisible scanning the bare filesystem root: a nested root is a real
     * boundary, not just a naming convention. */
    purr_app_registry_t root_reg = {0};
    purr_appmgr_scan(&s_test_fs, "/", &env, s_scratch, sizeof(s_scratch), &root_reg);
    CHECK_EQ(root_reg.count, 0);

    /* Removing it only ever touches the user's own folder. */
    CHECK_EQ(purr_appmgr_remove(&s_test_fs, root, "mine"), 0);
    purr_appmgr_scan(&s_test_fs, root, &env, s_scratch, sizeof(s_scratch), &reg);
    CHECK_EQ(reg.count, 0);
}

static void test_recover_works_under_a_nested_root(void)
{
    fresh_fs();
    const char *root = "/home/admin/apps";
    purr_fs_mkdir(&fs, "/home");
    purr_fs_mkdir(&fs, "/home/admin");
    purr_fs_mkdir(&fs, root);

    char tmp_dir[64], tmp_file[96];
    snprintf(tmp_dir, sizeof(tmp_dir), "%s/half_installed.tmp", root);
    snprintf(tmp_file, sizeof(tmp_file), "%s/package.cat", tmp_dir);
    purr_fs_mkdir(&fs, tmp_dir);
    purr_fs_write(&fs, tmp_file, "x", 1);

    purr_appmgr_recover(&s_test_fs, root);
    int is_dir;
    CHECK(purr_fs_stat(&fs, tmp_dir, &is_dir, NULL) < 0);   /* gone */
}

static int append_to_buf(void *ctx, const void *data, uint32_t len);
static int exists(const char *path)
{
    int is_dir = 0;
    return purr_fs_stat(&fs, path, &is_dir, NULL) == 0;
}

static void test_a_receipt_appears_together_with_the_package(void)
{
    fresh_fs();
    purr_appmgr_env_t env = env_for(PURR_CHIP_ESP32S3);
    purr_cfg_t cfg;
    purr_cfg_defaults(&cfg);
    purr_app_registry_t reg = {0};
    appspec_t v1 = {"notes", "1.0.0", PURR_CHIP_ESP32S3, 100, K_SYS};
    uint32_t len1 = build_app(&v1, s_img);
    const uint8_t rc1[] = "repo=a\nidx=1\nsha=2\n";
    CHECK_EQ(purr_appmgr_add_ex(&s_test_fs, "/", &env, &cfg, &reg, s_img, len1, "receipt", rc1, sizeof(rc1) - 1), PURR_APP_OK);
    CHECK(exists("/notes/package.cat"));
    CHECK(exists("/notes/receipt"));                       /* in the folder the moment the app is */
    CHECK(!exists("/notes.tmp"));                          /* nothing of the staging is left */

    /* A cut after the staging and before the rename leaves only the staging folder, receipt and all: recover() clears it, and nothing half-installed shows. */
    purr_fs_mkdir(&fs, "/half.tmp");
    purr_fs_write(&fs, "/half.tmp/package.cat", "x", 1);
    purr_fs_write(&fs, "/half.tmp/receipt", "y", 1);
    purr_appmgr_recover(&s_test_fs, "/");
    CHECK(!exists("/half.tmp"));                           /* the folder with its receipt is removed, not left behind */
    CHECK(exists("/notes/receipt"));

    /* An update: the new receipt comes with the new package, and the old folder, receipt too, is gone, not parked for ever. */
    purr_appmgr_scan(&s_test_fs, "/", &env, s_scratch, sizeof(s_scratch), &reg);
    appspec_t v2 = {"notes", "2.0.0", PURR_CHIP_ESP32S3, 120, K_SYS};
    uint32_t len2 = build_app(&v2, s_img);
    const uint8_t rc2[] = "repo=a\nidx=9\nsha=8\n";
    CHECK_EQ(purr_appmgr_add_ex(&s_test_fs, "/", &env, &cfg, &reg, s_img, len2, "receipt", rc2, sizeof(rc2) - 1), PURR_APP_OK);
    CHECK(!exists("/notes.old"));
    char got[40] = {0};
    CHECK_EQ(purr_fs_read(&fs, "/notes/receipt", append_to_buf, got), 0);
    CHECK(strncmp(got, "repo=a\nidx=9\nsha=8\n", sizeof(rc2) - 1) == 0);

    /* A bad extra name is refused before anything is written. */
    CHECK_EQ(purr_appmgr_add_ex(&s_test_fs, "/", &env, &cfg, &reg, s_img, len2, "a/b", rc2, sizeof(rc2) - 1), PURR_APP_IO_ERROR);
    CHECK_EQ(purr_appmgr_add_ex(&s_test_fs, "/", &env, &cfg, &reg, s_img, len2, "package.cat", rc2, sizeof(rc2) - 1), PURR_APP_IO_ERROR);
    CHECK(!exists("/notes.tmp"));
}

static void test_remove_takes_the_receipt_and_the_folder(void)
{
    fresh_fs();
    purr_appmgr_env_t env = env_for(PURR_CHIP_ESP32S3);
    purr_cfg_t cfg;
    purr_cfg_defaults(&cfg);
    purr_app_registry_t reg = {0};
    appspec_t v1 = {"gone", "1.0.0", PURR_CHIP_ESP32S3, 50, K_SYS};
    uint32_t len = build_app(&v1, s_img);
    CHECK_EQ(purr_appmgr_add_ex(&s_test_fs, "/", &env, &cfg, &reg, s_img, len, "receipt", (const uint8_t *)"r", 1), PURR_APP_OK);
    CHECK_EQ(purr_appmgr_remove(&s_test_fs, "/", "gone"), 0);
    CHECK(!exists("/gone"));                               /* the folder used to stay behind, holding the receipt, and every scan counted it as dropped */
    purr_appmgr_scan(&s_test_fs, "/", &env, s_scratch, sizeof(s_scratch), &reg);
    CHECK_EQ(reg.dropped, 0);
    CHECK(purr_appmgr_remove(&s_test_fs, "/", "gone") != 0);       /* nothing there: still an error */
}

static void test_a_full_folder_with_leftovers_loses_nothing(void)
{
    fresh_fs();
    purr_appmgr_env_t env = env_for(PURR_CHIP_ESP32S3);
    purr_cfg_t cfg;
    purr_cfg_defaults(&cfg);
    purr_app_registry_t reg = {0};
    /* The apps are after thirty leftovers in the listing order (names sort: "a.." before "z.."): the listing used to stop at 32 entries. */
    for (int i = 0; i < 30; i++) {
        char d[32];
        snprintf(d, sizeof(d), "/a%02d.tmp", i);
        purr_fs_mkdir(&fs, d);
    }
    for (int i = 0; i < 5; i++) {
        char name[16];
        snprintf(name, sizeof(name), "zapp%d", i);
        appspec_t sp = {name, "1.0.0", PURR_CHIP_ESP32S3, 40, K_SYS};
        uint32_t len = build_app(&sp, s_img);
        CHECK_EQ(purr_appmgr_add(&s_test_fs, "/", &env, &cfg, &reg, s_img, len), PURR_APP_OK);
        purr_appmgr_scan(&s_test_fs, "/", &env, s_scratch, sizeof(s_scratch), &reg);
    }
    CHECK_EQ(reg.count, 5);                                /* all five found past thirty leftovers */
    purr_appmgr_recover(&s_test_fs, "/");
    CHECK(!exists("/a00.tmp"));
    CHECK(!exists("/a29.tmp"));                            /* and every leftover cleaned, not just the first ones */
}

static void test_a_listing_that_overflows_is_reported(void)
{
    fresh_fs();
    purr_appmgr_env_t env = env_for(PURR_CHIP_ESP32S3);
    for (int i = 0; i < 70; i++) {
        char d[32];
        snprintf(d, sizeof(d), "/junk%02d", i);
        purr_fs_mkdir(&fs, d);
    }
    purr_app_registry_t reg;
    purr_appmgr_scan(&s_test_fs, "/", &env, s_scratch, sizeof(s_scratch), &reg);
    CHECK(reg.dropped >= 70 - 48);                         /* the entries that did not fit are counted as dropped, not lost silently */
}


/* ---------------------------------------------------------------- rollback to the kept version */

static void test_an_update_can_be_rolled_back_and_forward(void)
{
    fresh_fs();
    purr_appmgr_env_t env = env_for(PURR_CHIP_ESP32S3);
    purr_cfg_t cfg;
    purr_cfg_defaults(&cfg);
    purr_app_registry_t reg = {0};
    appspec_t v1 = {"editor", "1.0.0", PURR_CHIP_ESP32S3, 100, K_SYS};
    uint32_t len1 = build_app(&v1, s_img);
    CHECK_EQ(purr_appmgr_add(&s_test_fs, "/", &env, &cfg, &reg, s_img, len1), PURR_APP_OK);
    CHECK(!exists("/editor.prev"));                                  /* nothing replaced yet: nothing kept */
    CHECK_EQ(purr_appmgr_rollback(&s_test_fs, "/", &env, &cfg, "editor", s_scratch, sizeof(s_scratch)), PURR_APP_IO_ERROR);

    purr_appmgr_scan(&s_test_fs, "/", &env, s_scratch, sizeof(s_scratch), &reg);
    appspec_t v2 = {"editor", "2.0.0", PURR_CHIP_ESP32S3, 300, K_SYS};
    uint32_t len2 = build_app(&v2, s_img);
    CHECK_EQ(purr_appmgr_add(&s_test_fs, "/", &env, &cfg, &reg, s_img, len2), PURR_APP_OK);
    CHECK(exists("/editor.prev/package.cat"));                       /* the replaced version is kept */
    CHECK(!exists("/editor.old"));
    purr_appmgr_scan(&s_test_fs, "/", &env, s_scratch, sizeof(s_scratch), &reg);
    CHECK_EQ(reg.count, 1);                                          /* the kept folder is not an app of its own */
    CHECK(strcmp(purr_appmgr_find(&reg, "editor")->version, "2.0.0") == 0);

    CHECK_EQ(purr_appmgr_rollback(&s_test_fs, "/", &env, &cfg, "editor", s_scratch, sizeof(s_scratch)), PURR_APP_OK);
    purr_appmgr_scan(&s_test_fs, "/", &env, s_scratch, sizeof(s_scratch), &reg);
    CHECK_EQ(reg.count, 1);
    CHECK(strcmp(purr_appmgr_find(&reg, "editor")->version, "1.0.0") == 0);      /* back to 1.0.0 */
    CHECK(exists("/editor.prev/package.cat") && !exists("/editor.old"));         /* and 2.0.0 is the one kept */

    CHECK_EQ(purr_appmgr_rollback(&s_test_fs, "/", &env, &cfg, "editor", s_scratch, sizeof(s_scratch)), PURR_APP_OK);
    purr_appmgr_scan(&s_test_fs, "/", &env, s_scratch, sizeof(s_scratch), &reg);
    CHECK(strcmp(purr_appmgr_find(&reg, "editor")->version, "2.0.0") == 0);      /* and forward again */

    /* a third update keeps only the last replaced version */
    appspec_t v3 = {"editor", "3.0.0", PURR_CHIP_ESP32S3, 50, K_SYS};
    uint32_t len3 = build_app(&v3, s_img);
    CHECK_EQ(purr_appmgr_add(&s_test_fs, "/", &env, &cfg, &reg, s_img, len3), PURR_APP_OK);
    CHECK_EQ(purr_appmgr_rollback(&s_test_fs, "/", &env, &cfg, "editor", s_scratch, sizeof(s_scratch)), PURR_APP_OK);
    purr_appmgr_scan(&s_test_fs, "/", &env, s_scratch, sizeof(s_scratch), &reg);
    CHECK(strcmp(purr_appmgr_find(&reg, "editor")->version, "2.0.0") == 0);      /* 2.0.0, not 1.0.0 */

    /* a cut after the first rename of a rollback is resolved by recover(): the current version comes back */
    purr_fs_rename(&fs, "/editor", "/editor.old");
    purr_appmgr_recover(&s_test_fs, "/");
    purr_appmgr_scan(&s_test_fs, "/", &env, s_scratch, sizeof(s_scratch), &reg);
    CHECK(strcmp(purr_appmgr_find(&reg, "editor")->version, "2.0.0") == 0);
    CHECK(exists("/editor.prev/package.cat"));                                   /* the kept one is untouched by recovery */

    /* removing the app takes the kept version with it */
    CHECK_EQ(purr_appmgr_remove(&s_test_fs, "/", "editor"), 0);
    CHECK(!exists("/editor") && !exists("/editor.prev"));
}

static void test_a_kept_version_that_no_longer_verifies_is_not_restored(void)
{
    fresh_fs();
    purr_appmgr_env_t env = env_for(PURR_CHIP_ESP32S3);
    purr_cfg_t cfg;
    purr_cfg_defaults(&cfg);
    purr_app_registry_t reg = {0};
    appspec_t v1 = {"editor", "1.0.0", PURR_CHIP_ESP32S3, 100, K_SYS};
    uint32_t len1 = build_app(&v1, s_img);
    CHECK_EQ(purr_appmgr_add(&s_test_fs, "/", &env, &cfg, &reg, s_img, len1), PURR_APP_OK);
    purr_appmgr_scan(&s_test_fs, "/", &env, s_scratch, sizeof(s_scratch), &reg);
    appspec_t v2 = {"editor", "2.0.0", PURR_CHIP_ESP32S3, 300, K_SYS};
    uint32_t len2 = build_app(&v2, s_img);
    CHECK_EQ(purr_appmgr_add(&s_test_fs, "/", &env, &cfg, &reg, s_img, len2), PURR_APP_OK);

    /* the kept package is damaged in flash: its payload no longer matches its header */
    uint8_t bad[8192];
    uint32_t n = build_app(&v1, bad);
    bad[n - 1] ^= 0xFF;
    CHECK_EQ(purr_fs_write(&fs, "/editor.prev/package.cat", bad, n), 0);
    CHECK_EQ(purr_appmgr_rollback(&s_test_fs, "/", &env, &cfg, "editor", s_scratch, sizeof(s_scratch)), PURR_APP_BAD_VERIFY);
    purr_appmgr_scan(&s_test_fs, "/", &env, s_scratch, sizeof(s_scratch), &reg);
    CHECK(strcmp(purr_appmgr_find(&reg, "editor")->version, "2.0.0") == 0);      /* nothing changed */

    /* a kept folder that holds another app's package, and a bad name, are refused */
    appspec_t other = {"other", "1.0.0", PURR_CHIP_ESP32S3, 100, K_SYS};
    uint32_t no = build_app(&other, bad);
    CHECK_EQ(purr_fs_write(&fs, "/editor.prev/package.cat", bad, no), 0);
    CHECK_EQ(purr_appmgr_rollback(&s_test_fs, "/", &env, &cfg, "editor", s_scratch, sizeof(s_scratch)), PURR_APP_BAD_NAME);
    CHECK_EQ(purr_appmgr_rollback(&s_test_fs, "/", &env, &cfg, "../etc", s_scratch, sizeof(s_scratch)), PURR_APP_BAD_NAME);
}

int main(void)
{
    setup_keys();
    test_a_receipt_appears_together_with_the_package();
    test_remove_takes_the_receipt_and_the_folder();
    test_a_full_folder_with_leftovers_loses_nothing();
    test_a_listing_that_overflows_is_reported();
    test_add_then_scan();
    test_the_security_database_blocks_an_app();
    test_add_rejects_bad_magic();
    test_add_rejects_wrong_type();
    test_add_rejects_wrong_chip();
    test_chip_any_is_accepted();
    test_unsigned_rules();
    test_update_rules();
    test_registry_full();
    test_name_too_long();
    test_empty_name_rejected();
    test_path_traversal_name_rejected();
    test_remove();
    test_recover_cleans_tmp_folders();
    test_recover_restores_old_version_if_update_never_landed();
    test_recover_cleans_old_version_if_update_landed();
    test_update_survives_a_cut_between_park_and_replace();
    test_scan_skips_too_large_for_scratch();
    test_scan_ignores_stray_files_and_incoming();
    test_nested_root_is_isolated_from_filesystem_root();
    test_recover_works_under_a_nested_root();
    test_inspect();
    test_an_update_can_be_rolled_back_and_forward();
    test_a_kept_version_that_no_longer_verifies_is_not_restored();
    TK_DONE("test_appmgr");
}
