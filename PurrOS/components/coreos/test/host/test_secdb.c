#include <stdio.h>
#include <string.h>

#include "purr_abi.h"
#include "purr_secdb.h"
#include "purr_util.h"
#include "testkit.h"

static int parse(purr_secdb_t *db, const char *text)
{
    char why[64];
    return purr_secdb_parse(db, text, strlen(text), why, sizeof(why));
}

#define HEAD "purrsecdb 1\nserial 3\nissued 2026-12-24\n"

static void test_a_database_with_no_blocks(void)
{
    purr_secdb_t db;
    CHECK_EQ(parse(&db, HEAD), 0);
    CHECK_EQ(db.serial, 3);
    CHECK(strcmp(db.issued, "2026-12-24") == 0);
    CHECK_EQ(db.blocks, 0);
    CHECK_EQ(db.flood, 0);
    CHECK_EQ(db.denied, 0);
    CHECK_EQ(purr_secdb_blocks(&db, "maps", "1.0.0", NULL, NULL, 0), 0);
}

static void test_a_name_and_version_block(void)
{
    purr_secdb_t db;
    char reason[64] = "";
    CHECK_EQ(parse(&db, "# a comment\r\n\r\n" HEAD "block cheattool * It sends your files away.\r\nblock notes 1.2 Loses notes.\n"), 0);
    CHECK_EQ(db.blocks, 2);
    CHECK_EQ(purr_secdb_blocks(&db, "cheattool", "9.9.9", NULL, reason, sizeof(reason)), 1);
    CHECK(strcmp(reason, "It sends your files away.") == 0);
    CHECK_EQ(purr_secdb_blocks(&db, "CheatTool", "0.1", NULL, NULL, 0), 1);        /* capitals do not get round a block */
    CHECK_EQ(purr_secdb_blocks(&db, "cheattools", "1.0", NULL, NULL, 0), 0);
    CHECK_EQ(purr_secdb_blocks(&db, "notes", "1.2.0", NULL, NULL, 0), 1);          /* 1.2 and 1.2.0 are one version */
    CHECK_EQ(purr_secdb_blocks(&db, "notes", "1.3.0", NULL, NULL, 0), 0);
    CHECK_EQ(purr_secdb_blocks(&db, "notes", NULL, NULL, NULL, 0), 0);
    CHECK_EQ(purr_secdb_blocks(&db, NULL, "1.2", NULL, NULL, 0), 0);
}

static void test_the_reason_is_cut_to_fit(void)
{
    purr_secdb_t db;
    char reason[8];
    CHECK_EQ(parse(&db, HEAD "block a * A long reason indeed.\n"), 0);
    CHECK_EQ(purr_secdb_blocks(&db, "a", "1", NULL, reason, sizeof(reason)), 1);
    CHECK(strcmp(reason, "A long ") == 0);
}

/* A signed-image shaped buffer: the database looks at the header's name and version and at the payload bytes themselves. */
static uint32_t make_image(uint8_t *out, const char *name, const char *version, const char *payload)
{
    purr_image_header_t h;
    memset(&h, 0, sizeof(h));
    h.magic = PURR_IMAGE_MAGIC;
    h.image_type = PURR_IMG_APP;
    snprintf(h.name, sizeof(h.name), "%s", name);
    snprintf(h.version, sizeof(h.version), "%s", version);
    h.payload_offset = sizeof(h);
    h.payload_size = (uint32_t)strlen(payload);
    memcpy(out, &h, sizeof(h));
    memcpy(out + sizeof(h), payload, h.payload_size);
    return (uint32_t)sizeof(h) + h.payload_size;
}

static void test_a_hash_block_follows_the_code_not_the_name(void)
{
    uint8_t img[sizeof(purr_image_header_t) + 16], digest[32];
    purr_sha256("evil-code", 9, digest);
    char hex[65];
    for (int i = 0; i < 32; i++) {
        snprintf(hex + 2 * i, 3, "%02X", digest[i]);      /* capitals are read too */
    }
    char text[256];
    snprintf(text, sizeof(text), HEAD "blockhash %s Drains the battery.\n", hex);
    purr_secdb_t db;
    CHECK_EQ(parse(&db, text), 0);
    CHECK_EQ(db.blocks, 1);
    uint32_t n = make_image(img, "innocent", "4.0.0", "evil-code");
    char reason[64] = "";
    CHECK_EQ(purr_secdb_blocks_image(&db, img, n, reason, sizeof(reason)), 1);
    CHECK(strcmp(reason, "Drains the battery.") == 0);
    n = make_image(img, "innocent", "4.0.0", "good-code");
    CHECK_EQ(purr_secdb_blocks_image(&db, img, n, NULL, 0), 0);
    /* The header's own hash is not believed: it is the bytes that are hashed. */
    purr_image_header_t h;
    memcpy(&h, img, sizeof(h));
    memcpy(h.payload_sha256, digest, sizeof(h.payload_sha256));
    memcpy(img, &h, sizeof(h));
    CHECK_EQ(purr_secdb_blocks_image(&db, img, n, NULL, 0), 0);
}

static void test_an_image_name_and_malformed_images(void)
{
    uint8_t img[sizeof(purr_image_header_t) + 16];
    purr_secdb_t db;
    CHECK_EQ(parse(&db, HEAD "block spy * Watches you.\n"), 0);
    uint32_t n = make_image(img, "spy", "1.0.0", "x");
    CHECK_EQ(purr_secdb_blocks_image(&db, img, n, NULL, 0), 1);
    CHECK_EQ(purr_secdb_blocks_image(&db, img, sizeof(purr_image_header_t) - 1, NULL, 0), 0);
    purr_image_header_t h;
    memcpy(&h, img, sizeof(h));
    h.payload_size = 1000;                                 /* runs past the file */
    memcpy(img, &h, sizeof(h));
    CHECK_EQ(purr_secdb_blocks_image(&db, img, n, NULL, 0), 0);
}

static void test_limits(void)
{
    purr_secdb_t db;
    CHECK_EQ(parse(&db, HEAD "limit flood 400\nlimit denied 5\nlimit something-new 9\n"), 0);
    CHECK_EQ(db.flood, 400);
    CHECK_EQ(db.denied, 5);
    CHECK(parse(&db, HEAD "limit flood 10\n") != 0);       /* too low to mean anything */
    CHECK(parse(&db, HEAD "limit flood 100000\n") != 0);
    CHECK(parse(&db, HEAD "limit denied 0\n") != 0);
}

static void test_a_later_database_may_say_more(void)
{
    purr_secdb_t db;
    CHECK_EQ(parse(&db, HEAD "warnkey 12 something a later build reads\nblock a * Why.\n"), 0);
    CHECK_EQ(db.blocks, 1);
}

static void test_damaged_databases_are_refused_whole(void)
{
    static const char *const BAD[] = {
        "",
        "serial 3\nissued 2026-12-24\n",                                    /* no first line */
        "purrsecdb 2\nserial 3\nissued 2026-12-24\n",                       /* a format this build does not read */
        "purrsecdb 1\nissued 2026-12-24\n",                                 /* no serial */
        "purrsecdb 1\nserial 3\n",                                          /* no date */
        "purrsecdb 1\nserial 0\nissued 2026-12-24\n",
        "purrsecdb 1\nserial 3\nserial 4\nissued 2026-12-24\n",
        "purrsecdb 1\nserial 99999999999\nissued 2026-12-24\n",
        "purrsecdb 1\nserial 3\nissued 24-12-2026\n",
        "purrsecdb 1\nserial 3\nissued 2026-13-01\n",
        HEAD "block ../etc * Why.\n",
        HEAD "block a *\n",                                                 /* a block has to say why */
        HEAD "block a one.two Why.\n",
        HEAD "blockhash 1234 Why.\n",
        HEAD "block a * Why \x01.\n",
    };
    purr_secdb_t db;
    for (size_t i = 0; i < sizeof(BAD) / sizeof(BAD[0]); i++) {
        CHECK(parse(&db, BAD[i]) != 0);
    }
    static char big[PURR_SECDB_MAX_BYTES + 64];
    memset(big, '#', sizeof(big) - 1);
    big[sizeof(big) - 1] = '\0';
    CHECK(parse(&db, big) != 0);
}

static void test_the_text_need_not_end_in_a_nul(void)
{
    static const char TEXT[] = HEAD "block a * Why.\nblock b * Not read.\n";
    purr_secdb_t db;
    char why[64];
    size_t n = strlen(HEAD) + strlen("block a * Why.\n");
    CHECK_EQ(purr_secdb_parse(&db, TEXT, n, why, sizeof(why)), 0);
    CHECK_EQ(purr_secdb_blocks(&db, "a", "1", NULL, NULL, 0), 1);
    CHECK_EQ(purr_secdb_blocks(&db, "b", "1", NULL, NULL, 0), 0);
}

static void test_which_copy_is_used(void)
{
    purr_secdb_t built = {0}, newer = {0}, older = {0};
    built.text = newer.text = older.text = "x";
    built.serial = 3;
    newer.serial = 5;
    older.serial = 2;
    CHECK(purr_secdb_choose(&built, &newer, 0) == &newer);
    CHECK(purr_secdb_choose(&built, &older, 0) == &built);
    CHECK(purr_secdb_choose(&built, &built, 0) == &built);
    CHECK(purr_secdb_choose(&built, &newer, 6) == &built);     /* one older than what was once installed is not taken back */
    CHECK(purr_secdb_choose(&built, &newer, 5) == &newer);
    CHECK(purr_secdb_choose(&built, NULL, 0) == &built);
}

/* The copy built into the kernel (main/secdb/default.secdb) has to read, or the device starts with no database at all. */
static void test_the_built_in_database_reads(void)
{
    char path[512];
    snprintf(path, sizeof(path), "%s", __FILE__);
    char *slash = strrchr(path, '/');
    snprintf(slash != NULL ? slash + 1 : path, sizeof(path) - (size_t)(slash != NULL ? slash + 1 - path : 0), "%s",
             "../../../../main/secdb/default.secdb");
    FILE *f = fopen(path, "rb");
    CHECK(f != NULL);
    if (f == NULL) {
        return;
    }
    static char text[PURR_SECDB_MAX_BYTES + 1];
    size_t n = fread(text, 1, sizeof(text), f);
    fclose(f);
    purr_secdb_t db;
    char why[64] = "";
    CHECK_EQ(purr_secdb_parse(&db, text, n, why, sizeof(why)), 0);
    CHECK(db.serial >= 1);
}

int main(void)
{
    test_a_database_with_no_blocks();
    test_a_name_and_version_block();
    test_the_reason_is_cut_to_fit();
    test_a_hash_block_follows_the_code_not_the_name();
    test_an_image_name_and_malformed_images();
    test_limits();
    test_a_later_database_may_say_more();
    test_damaged_databases_are_refused_whole();
    test_the_text_need_not_end_in_a_nul();
    test_which_copy_is_used();
    test_the_built_in_database_reads();
    TK_DONE("secdb");
}
