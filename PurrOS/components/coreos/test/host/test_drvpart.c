/* The driver partition's slot format (purr_drvpart.h): ten 8 KB slots, a 64-byte header and the signed .cat in each. */
#include <stdlib.h>
#include <string.h>

#include "purr_drvpart.h"
#include "purr_util.h"
#include "purr_abi.h"
#include "testkit.h"

static uint8_t s_part[PURR_DRVPART_SIZE];

static int part_read(void *ctx, uint32_t off, void *buf, uint32_t len)
{
    (void)ctx;
    if (off + len > sizeof(s_part)) {
        return -1;
    }
    memcpy(buf, s_part + off, len);
    return 0;
}

static void blank(void)
{
    memset(s_part, 0xFF, sizeof(s_part));
}

static void put(int slot, const char *file, const uint8_t *cat, uint32_t len)
{
    CHECK_EQ(purr_drvpart_build_slot(s_part + slot * PURR_DRVPART_SLOT_SIZE, file, cat, len), 0);
}

static void test_sizes(void)
{
    CHECK_EQ(sizeof(purr_drvslot_hdr_t), PURR_DRVPART_HEADER);          /* the header is exactly 64 bytes, as the Python packer writes it */
    CHECK_EQ(PURR_DRVPART_SIZE, 0x14000u);
    CHECK_EQ(PURR_DRVPART_SLOTS, 10);
    CHECK_EQ(PURR_DRVPART_MAX_CAT, 8192u - 64u);
}

static void test_blank_partition_is_empty(void)
{
    blank();
    for (int i = 0; i < PURR_DRVPART_SLOTS; i++) {
        purr_drvslot_info_t info;
        CHECK_EQ(purr_drvpart_slot_info(part_read, NULL, i, &info), PURR_DRVPART_EMPTY);
    }
}

static void test_a_driver_round_trips(void)
{
    blank();
    uint8_t cat[1000];
    for (int i = 0; i < (int)sizeof(cat); i++) {
        cat[i] = (uint8_t)(i * 7 + 3);
    }
    put(2, "gt911.cat", cat, sizeof(cat));
    purr_drvslot_info_t info;
    CHECK_EQ(purr_drvpart_slot_info(part_read, NULL, 2, &info), 0);
    CHECK_EQ(info.slot, 2);
    CHECK_EQ(info.length, 1000u);
    CHECK(strcmp(info.file, "gt911.cat") == 0);
    CHECK_EQ(purr_drvpart_slot_info(part_read, NULL, 1, &info), PURR_DRVPART_EMPTY);       /* the neighbours stay empty */
    CHECK_EQ(purr_drvpart_slot_info(part_read, NULL, 3, &info), PURR_DRVPART_EMPTY);

    uint8_t out[PURR_DRVPART_MAX_CAT];
    uint32_t n = 0;
    CHECK_EQ(purr_drvpart_slot_read(part_read, NULL, 2, out, sizeof(out), &n, &info), 0);
    CHECK_EQ(n, 1000u);
    CHECK(memcmp(out, cat, 1000) == 0);
    CHECK_EQ(purr_drvpart_slot_read(part_read, NULL, 4, out, sizeof(out), &n, &info), PURR_DRVPART_EMPTY);
}

static void test_the_largest_driver_and_the_names(void)
{
    blank();
    static uint8_t big[PURR_DRVPART_MAX_CAT];
    memset(big, 0x5A, sizeof(big));
    put(0, "kbd-backlight.cat", big, sizeof(big));                     /* fills the slot to its last byte */
    uint8_t out[PURR_DRVPART_MAX_CAT];
    uint32_t n = 0;
    purr_drvslot_info_t info;
    CHECK_EQ(purr_drvpart_slot_read(part_read, NULL, 0, out, sizeof(out), &n, &info), 0);
    CHECK_EQ(n, (uint32_t)PURR_DRVPART_MAX_CAT);
    CHECK(strcmp(info.file, "kbd-backlight.cat") == 0);

    uint8_t slot[PURR_DRVPART_SLOT_SIZE];
    CHECK_EQ(purr_drvpart_build_slot(slot, "a.cat", big, PURR_DRVPART_MAX_CAT + 1), -1);       /* too big for a slot */
    CHECK_EQ(purr_drvpart_build_slot(slot, "a.cat", big, 0), -1);
    CHECK_EQ(purr_drvpart_build_slot(slot, "", big, 10), -1);                                    /* no name */
    CHECK_EQ(purr_drvpart_build_slot(slot, "../x.cat", big, 10), -1);                            /* a file name, never a path */
    CHECK_EQ(purr_drvpart_build_slot(slot, "a/b.cat", big, 10), -1);
    char longname[40];
    memset(longname, 'a', sizeof(longname));
    longname[39] = '\0';
    CHECK_EQ(purr_drvpart_build_slot(slot, longname, big, 10), -1);                              /* 39 letters do not fit in 32 */
    CHECK_EQ(purr_drvpart_build_slot(slot, "ok.cat", big, 10), 0);
}

static void test_damage_is_found_and_skipped(void)
{
    blank();
    uint8_t cat[200];
    memset(cat, 0x42, sizeof(cat));
    uint8_t out[PURR_DRVPART_MAX_CAT];
    uint32_t n = 0;
    purr_drvslot_info_t info;

    put(0, "a.cat", cat, sizeof(cat));
    s_part[0 * PURR_DRVPART_SLOT_SIZE + PURR_DRVPART_HEADER + 10] ^= 0x01;           /* a flipped bit in the driver: the crc says so */
    CHECK_EQ(purr_drvpart_slot_info(part_read, NULL, 0, &info), 0);                  /* the header is fine ... */
    CHECK_EQ(purr_drvpart_slot_read(part_read, NULL, 0, out, sizeof(out), &n, &info), PURR_DRVPART_DAMAGED);    /* ... the content is not */

    put(1, "b.cat", cat, sizeof(cat));
    s_part[1 * PURR_DRVPART_SLOT_SIZE] = 'X';                                         /* the magic */
    CHECK_EQ(purr_drvpart_slot_info(part_read, NULL, 1, &info), PURR_DRVPART_DAMAGED);

    put(2, "c.cat", cat, sizeof(cat));
    s_part[2 * PURR_DRVPART_SLOT_SIZE + 4] = 9;                                       /* an unknown version */
    CHECK_EQ(purr_drvpart_slot_info(part_read, NULL, 2, &info), PURR_DRVPART_DAMAGED);

    put(3, "d.cat", cat, sizeof(cat));
    s_part[3 * PURR_DRVPART_SLOT_SIZE + 8] = 0xFF;                                    /* a length longer than a slot */
    s_part[3 * PURR_DRVPART_SLOT_SIZE + 9] = 0xFF;
    CHECK_EQ(purr_drvpart_slot_info(part_read, NULL, 3, &info), PURR_DRVPART_DAMAGED);

    put(4, "e.cat", cat, sizeof(cat));
    memset(s_part + 4 * PURR_DRVPART_SLOT_SIZE + 16, 'z', 32);                        /* a file name with no end */
    CHECK_EQ(purr_drvpart_slot_info(part_read, NULL, 4, &info), PURR_DRVPART_DAMAGED);

    put(5, "f.cat", cat, sizeof(cat));
    CHECK_EQ(purr_drvpart_slot_read(part_read, NULL, 5, out, 100, &n, &info), PURR_DRVPART_DAMAGED);   /* the caller's buffer is too small */

    CHECK_EQ(purr_drvpart_slot_info(part_read, NULL, 10, &info), PURR_DRVPART_DAMAGED);   /* there is no slot 10 */
    CHECK_EQ(purr_drvpart_slot_info(part_read, NULL, -1, &info), PURR_DRVPART_DAMAGED);
    CHECK_EQ(purr_drvpart_slot_info(part_read, NULL, 9, &info), PURR_DRVPART_EMPTY);       /* the ones around the damage are not affected */
    put(6, "g.cat", cat, sizeof(cat));
    CHECK_EQ(purr_drvpart_slot_read(part_read, NULL, 6, out, sizeof(out), &n, &info), 0);
}

/* The bytes the Python packer (purrstrap/scripts/drvpart.py) must write for this driver: a golden slot, so the two sides cannot drift apart. */
static void test_the_slot_bytes(void)
{
    uint8_t slot[PURR_DRVPART_SLOT_SIZE];
    const uint8_t cat[4] = {1, 2, 3, 4};
    CHECK_EQ(purr_drvpart_build_slot(slot, "x.cat", cat, 4), 0);
    CHECK_EQ(slot[0], 'P');
    CHECK_EQ(slot[1], 'D');
    CHECK_EQ(slot[2], 'R');
    CHECK_EQ(slot[3], 'V');
    CHECK_EQ(slot[4], 1);                            /* version, little-endian u16 */
    CHECK_EQ(slot[5], 0);
    CHECK_EQ(slot[6], 0);                            /* flags */
    CHECK_EQ(slot[8], 4);                            /* length */
    CHECK_EQ(slot[9], 0);
    uint32_t crc = purr_crc32(0, cat, 4);
    CHECK_EQ(slot[12], (uint8_t)crc);
    CHECK_EQ(slot[15], (uint8_t)(crc >> 24));
    CHECK(strcmp((const char *)slot + 16, "x.cat") == 0);
    CHECK_EQ(slot[16 + 6], 0);                       /* the name is padded with zeros */
    CHECK_EQ(slot[48], 0xFF);                        /* reserved */
    CHECK_EQ(slot[63], 0xFF);
    CHECK_EQ(slot[64], 1);                           /* the .cat follows the header */
    CHECK_EQ(slot[67], 4);
    CHECK_EQ(slot[68], 0xFF);                        /* and then the erased state */
    CHECK_EQ(slot[PURR_DRVPART_SLOT_SIZE - 1], 0xFF);
    printf("golden crc32 of 01 02 03 04: %08x\n", crc);
}

static void test_a_release_image_is_checked_before_it_is_written(void)
{
    static uint8_t img[PURR_DRVPART_SIZE];
    uint8_t cat[500];
    memset(cat, 0x5A, sizeof(cat));
    memset(img, 0xFF, sizeof(img));
    CHECK_EQ(purr_drvpart_check_image(img, sizeof(img)), 0);                      /* a blank image holds no driver, and is fine */
    CHECK_EQ(purr_drvpart_build_slot(img + 0 * PURR_DRVPART_SLOT_SIZE, "st7789.cat", cat, sizeof(cat)), 0);
    CHECK_EQ(purr_drvpart_build_slot(img + 3 * PURR_DRVPART_SLOT_SIZE, "gt911.cat", cat, sizeof(cat)), 0);
    CHECK_EQ(purr_drvpart_check_image(img, sizeof(img)), 2);
    CHECK_EQ(purr_drvpart_check_image(img, 4 * PURR_DRVPART_SLOT_SIZE), 2);       /* a shorter image is the slots it holds */
    CHECK_EQ(purr_drvpart_check_image(img, 1 * PURR_DRVPART_SLOT_SIZE), 1);

    CHECK_EQ(purr_drvpart_check_image(img, 0), PURR_DRVIMG_BAD_SIZE);             /* never a size that is not whole slots, nothing, or too much */
    CHECK_EQ(purr_drvpart_check_image(img, 100), PURR_DRVIMG_BAD_SIZE);
    CHECK_EQ(purr_drvpart_check_image(img, sizeof(img) + PURR_DRVPART_SLOT_SIZE), PURR_DRVIMG_BAD_SIZE);
    CHECK_EQ(purr_drvpart_check_image(NULL, PURR_DRVPART_SLOT_SIZE), PURR_DRVIMG_BAD_SIZE);

    img[5 * PURR_DRVPART_SLOT_SIZE + 70] ^= 0x01;                                 /* a slot with a header and a bad crc: refuse the whole image */
    CHECK_EQ(purr_drvpart_check_image(img, sizeof(img)), 2);                      /* (slot 5 is blank: the flip made a header-less byte, nothing else) */
    img[5 * PURR_DRVPART_SLOT_SIZE + 70] = 0xFF;
    img[3 * PURR_DRVPART_SLOT_SIZE + 70] ^= 0x01;
    CHECK_EQ(purr_drvpart_check_image(img, sizeof(img)), PURR_DRVIMG_BAD_SLOT);
    img[3 * PURR_DRVPART_SLOT_SIZE + 70] ^= 0x01;
    CHECK_EQ(purr_drvpart_check_image(img, sizeof(img)), 2);

    img[7 * PURR_DRVPART_SLOT_SIZE + 0] = 'X';                                    /* a header that is not ours */
    CHECK_EQ(purr_drvpart_check_image(img, sizeof(img)), PURR_DRVIMG_BAD_SLOT);
    memset(img + 7 * PURR_DRVPART_SLOT_SIZE, 0xFF, 16);

    CHECK_EQ(purr_drvpart_build_slot(img + 6 * PURR_DRVPART_SLOT_SIZE, "st7789.cat", cat, sizeof(cat)), 0);   /* two slots for one file */
    CHECK_EQ(purr_drvpart_check_image(img, sizeof(img)), PURR_DRVIMG_DUPLICATE);
    memset(img + 6 * PURR_DRVPART_SLOT_SIZE, 0xFF, PURR_DRVPART_SLOT_SIZE);

    const char *file = NULL;
    const uint8_t *c = NULL;
    uint32_t n = 0;
    CHECK_EQ(purr_drvpart_image_slot(img, sizeof(img), 3, &file, &c, &n), 0);
    CHECK(strcmp(file, "gt911.cat") == 0);
    CHECK_EQ(n, 500u);
    CHECK_EQ(c[0], 0x5A);
    CHECK_EQ(purr_drvpart_image_slot(img, sizeof(img), 4, &file, &c, &n), PURR_DRVPART_EMPTY);
    CHECK_EQ(purr_drvpart_image_slot(img, 2 * PURR_DRVPART_SLOT_SIZE, 3, &file, &c, &n), PURR_DRVPART_EMPTY);     /* past the end of a short image */
}


/* the planting rule: a newer file in /boot/drivers wins over the pack's driver */
static void mk_cat(uint8_t *out, uint32_t *len, const char *name, const char *ver, int salt)
{
    purr_image_header_t h;
    memset(&h, 0, sizeof(h));
    h.magic = PURR_IMAGE_MAGIC;
    h.image_type = PURR_IMG_MODULE;
    strncpy(h.name, name, PURR_NAME_LEN);
    strncpy(h.version, ver, PURR_VERSION_LEN - 1);
    memcpy(out, &h, sizeof(h));
    out[sizeof(h)] = (uint8_t)salt;                  /* a payload byte, so two files with one version differ */
    *len = sizeof(h) + 1;
}

static void test_plant_decision(void)
{
    uint8_t pack[300], have[300];
    uint32_t pl, hl;
    mk_cat(pack, &pl, "gt911", "1.2.0", 0);
    CHECK_EQ(purr_drvpart_plant_decision(NULL, 0, 0, 0, pack, pl), PURR_PLANT_MISSING);
    CHECK_EQ(purr_drvpart_plant_decision(pack, pl, 1, 0, pack, pl), PURR_PLANT_KEEP_SAME);
    mk_cat(have, &hl, "gt911", "1.3.0", 1);
    CHECK_EQ(purr_drvpart_plant_decision(have, hl, 0, 0, pack, pl), PURR_PLANT_KEEP_NEWER);      /* a newer download stays */
    mk_cat(have, &hl, "gt911", "1.1.9", 1);
    CHECK_EQ(purr_drvpart_plant_decision(have, hl, 0, 0, pack, pl), PURR_PLANT_OLDER);
    mk_cat(have, &hl, "gt911", "1.2.0", 1);
    CHECK_EQ(purr_drvpart_plant_decision(have, hl, 0, 0, pack, pl), PURR_PLANT_TIE);             /* same version, other bytes: the pack */
    mk_cat(have, &hl, "gt911", "1.3.0", 1);
    CHECK_EQ(purr_drvpart_plant_decision(have, hl, 0, 1, pack, pl), PURR_PLANT_BLOCKED);          /* a blocked version never stays */
    mk_cat(have, &hl, "st7789", "9.0.0", 1);
    CHECK_EQ(purr_drvpart_plant_decision(have, hl, 0, 0, pack, pl), PURR_PLANT_DAMAGED);          /* another driver under this file name */
    CHECK_EQ(purr_drvpart_plant_decision(have, 20, 0, 0, pack, pl), PURR_PLANT_DAMAGED);          /* truncated header */
    memset(have, 0, sizeof(have));
    CHECK_EQ(purr_drvpart_plant_decision(have, 200, 0, 0, pack, pl), PURR_PLANT_DAMAGED);         /* not an image */
    mk_cat(have, &hl, "gt911", "1.3.0", 1);
    CHECK_EQ(purr_drvpart_plant_decision(have, hl, 0, 0, pack, 10), PURR_PLANT_BADPACK);           /* a bad pack is never written */
    mk_cat(pack, &pl, "gt911", "x.y", 0);
    CHECK_EQ(purr_drvpart_plant_decision(have, hl, 0, 0, pack, pl), PURR_PLANT_BADPACK);
    mk_cat(pack, &pl, "gt911", "1.2.0-dp10", 0);                                                   /* a suffix does not count */
    mk_cat(have, &hl, "gt911", "1.2.0", 1);
    CHECK_EQ(purr_drvpart_plant_decision(have, hl, 0, 0, pack, pl), PURR_PLANT_TIE);
}

static void test_carried_newer(void)
{
    uint8_t have[256], ours[256];
    uint32_t hl, ol;
    mk_cat(ours, &ol, "proximity", "0.9.9", 1);
    mk_cat(have, &hl, "proximity", "1.0.0", 2);
    CHECK_EQ(purr_carried_is_newer(have, hl, ours, ol), 1);
    mk_cat(have, &hl, "proximity", "0.9.9", 2);
    CHECK_EQ(purr_carried_is_newer(have, hl, ours, ol), 0);             /* the same version: the carried one (a fixed firmware replaces it) */
    mk_cat(have, &hl, "proximity", "0.9.8", 2);
    CHECK_EQ(purr_carried_is_newer(have, hl, ours, ol), 0);
    mk_cat(have, &hl, "lora", "2.0.0", 2);
    CHECK_EQ(purr_carried_is_newer(have, hl, ours, ol), 0);             /* another package under this file name */
    mk_cat(have, &hl, "proximity", "one", 2);
    CHECK_EQ(purr_carried_is_newer(have, hl, ours, ol), 0);
    mk_cat(have, &hl, "proximity", "1.0.0", 2);
    CHECK_EQ(purr_carried_is_newer(have, 20, ours, ol), 0);             /* cut short */
    CHECK_EQ(purr_carried_is_newer(have, hl, ours, 20), 0);
    CHECK_EQ(purr_carried_is_newer(NULL, hl, ours, ol), 0);
    ((purr_image_header_t *)have)->image_type = PURR_IMG_APP;
    CHECK_EQ(purr_carried_is_newer(have, hl, ours, ol), 0);             /* an app never stands for a driver */
    ((purr_image_header_t *)ours)->image_type = PURR_IMG_APP;
    CHECK_EQ(purr_carried_is_newer(have, hl, ours, ol), 1);             /* carried apps follow the same rule */
    have[0] ^= 1;
    CHECK_EQ(purr_carried_is_newer(have, hl, ours, ol), 0);
}

int main(void)
{
    test_plant_decision();
    test_carried_newer();
    test_a_release_image_is_checked_before_it_is_written();
    test_sizes();
    test_blank_partition_is_empty();
    test_a_driver_round_trips();
    test_the_largest_driver_and_the_names();
    test_damage_is_found_and_skipped();
    test_the_slot_bytes();
    TK_DONE("test_drvpart");
}
