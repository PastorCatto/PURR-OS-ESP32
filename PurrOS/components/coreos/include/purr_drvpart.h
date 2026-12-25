/*
 * purr_drvpart.h - the `drivers` partition: the drivers a board cannot start without (Drivers/SPEC.md, "The driver partition").
 *
 * The display, the keyboard, the touch panel and the like used to be byte blobs compiled into every kernel. They are ordinary signed driver modules (.cat) now, kept in
 * a small raw partition of their own that is written when the image is made, and again whenever one is added or replaced: the kernel is not rebuilt for it. The
 * recovery images (the loader and KittenOS) have no file system, and read the same partition. Only the W5500 stays inside the kernel (a virtual device's flag).
 *
 *   ten slots of 8 KB, one driver each:      slot n is at n * PURR_DRVPART_SLOT_SIZE
 *     64-byte header:   magic "PDRV", version, flags, length of the .cat, crc32 of the .cat, the file name it is planted under, reserved (0xFF)
 *     the .cat:         the signed container, exactly as it is shipped (the signature is checked when it is loaded, as for every module)
 *     the rest:         0xFF
 *   a slot that is blank (all 0xFF in its header) is empty; a slot with a header that does not hold together is damaged (and skipped).
 *
 * Plain C with no ESP-IDF dependency, tested on the PC (test_drvpart.c); purrstrap/scripts/drvpart.py writes the same bytes.
 */
#ifndef PURR_DRVPART_H
#define PURR_DRVPART_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PURR_DRVPART_SLOTS      10
#define PURR_DRVPART_SLOT_SIZE  8192u
#define PURR_DRVPART_SIZE       (PURR_DRVPART_SLOTS * PURR_DRVPART_SLOT_SIZE)     /* 0x14000: the partition's size */
#define PURR_DRVPART_HEADER     64u
#define PURR_DRVPART_MAX_CAT    (PURR_DRVPART_SLOT_SIZE - PURR_DRVPART_HEADER)
#define PURR_DRVPART_NAME_LEN   32                                                /* a file name, null-terminated */
#define PURR_DRVPART_MAGIC      0x56524450u                                       /* "PDRV" little-endian */
#define PURR_DRVPART_VERSION    1

typedef struct {
    uint32_t magic;
    uint16_t version;
    uint16_t flags;                      /* 0 for now */
    uint32_t length;                     /* bytes of .cat that follow the header */
    uint32_t crc32;                      /* purr_crc32 of those bytes */
    char file[PURR_DRVPART_NAME_LEN];    /* "gt911.cat" */
    uint8_t reserved[16];                /* 0xFF */
} purr_drvslot_hdr_t;

typedef struct {
    int slot;
    char file[PURR_DRVPART_NAME_LEN];
    uint32_t length;
} purr_drvslot_info_t;

/* Reads len bytes at `offset` of the partition into buf; 0 on success. */
typedef int (*purr_drvpart_read_fn)(void *ctx, uint32_t offset, void *buf, uint32_t len);

#define PURR_DRVPART_EMPTY    1
#define PURR_DRVPART_DAMAGED  (-1)

/* The header of one slot: 0 and *info filled, PURR_DRVPART_EMPTY for a blank slot, PURR_DRVPART_DAMAGED when the header is there but wrong (bad magic or version, a file name
 * that is not terminated or has a slash, a length of 0 or more than the slot holds), or a negative read error. */
int purr_drvpart_slot_info(purr_drvpart_read_fn rd, void *ctx, int slot, purr_drvslot_info_t *info);

/* The .cat of one slot into buf (cap bytes), its crc checked: 0 and *len, or PURR_DRVPART_EMPTY / PURR_DRVPART_DAMAGED (also for a crc that does not match, or a cap that is too
 * small), or the read error. */
int purr_drvpart_slot_read(purr_drvpart_read_fn rd, void *ctx, int slot, uint8_t *buf, uint32_t cap, uint32_t *len, purr_drvslot_info_t *info);

/* Fills one 8 KB slot image (slot_out must hold PURR_DRVPART_SLOT_SIZE bytes) for a file name and its .cat: 0, or -1 if the name or the size does not fit. */
int purr_drvpart_build_slot(uint8_t *slot_out, const char *file, const uint8_t *cat, uint32_t len);

/* The `drivers` component of a release (OTA/SPEC.md): the whole partition image, PURR_DRVPART_SIZE bytes at most (a shorter one is the slots it holds, the rest is blank), checked before
 * anything on the device is erased. Returns the number of drivers in it (0 for an image with no driver at all), or a negative error: PURR_DRVIMG_BAD_SIZE (empty, or longer than the
 * partition, or not a whole number of slots), PURR_DRVIMG_BAD_SLOT (a slot that has a header but does not hold together: bad magic, length or crc), PURR_DRVIMG_DUPLICATE (two slots
 * for one file name). An image that fails is never written: a damaged blob must not replace a working partition. */
#define PURR_DRVIMG_BAD_SIZE   (-2)
#define PURR_DRVIMG_BAD_SLOT   (-3)
#define PURR_DRVIMG_DUPLICATE  (-4)
int purr_drvpart_check_image(const uint8_t *image, uint32_t len);

/* One slot of an image, for a device that has no `drivers` partition (flash map v2) and plants the files itself: the file name and the .cat inside slot n of a checked image,
 * 0, or PURR_DRVPART_EMPTY / PURR_DRVPART_DAMAGED. `*cat` points into `image`. */
int purr_drvpart_image_slot(const uint8_t *image, uint32_t len, int slot, const char **file, const uint8_t **cat, uint32_t *cat_len);

/* Planting rule (plan1.md D25, owner 2026-12-20: "a newer driver wins over the pack"). Whether to write the pack's driver over the file already in /boot/drivers.
 * `have` is the start of that file (at least the 173-byte image header; have_len 0 = no file), `pack` the .cat from the slot. The decision looks at the image headers only;
 * the signature, the key, the version floor and the ABI range are checked when the driver loads, and a driver that fails there is quarantined, which makes the next planting
 * take the pack's. `have_blocked`: the driver index marks that version `blocked=yes` (0 when unknown). `have_same`: the caller already knows the bytes are identical.
 * Returns PURR_PLANT_KEEP_* (leave the file) or PURR_PLANT_* (write the pack's). */
#define PURR_PLANT_MISSING   1    /* no file */
#define PURR_PLANT_OLDER     2    /* the file's version is lower */
#define PURR_PLANT_TIE       3    /* same version, different bytes: the pack wins a tie */
#define PURR_PLANT_DAMAGED   4    /* the file's header is not a PURR image, or it names another driver */
#define PURR_PLANT_BLOCKED   5    /* the file's version is blocked */
#define PURR_PLANT_BADPACK   6    /* the pack's own header is wrong: never write it (the caller keeps what it has) */
#define PURR_PLANT_KEEP_SAME   (-1)   /* identical: nothing to write */
#define PURR_PLANT_KEEP_NEWER  (-2)   /* the file is newer than the pack's */
int purr_drvpart_plant_decision(const uint8_t *have, uint32_t have_len, int have_same, int have_blocked, const uint8_t *pack, uint32_t pack_len);

/* Is the package whose header starts `have` a newer version of the very package in `carried` (the same image type and name, a strictly higher version)? For the drivers
 * and apps a firmware carries: only a newer installed copy may stand in place of the carried one (the caller also checks that the device trusts it). */
int purr_carried_is_newer(const uint8_t *have, uint32_t have_len, const uint8_t *carried, uint32_t carried_len);

#ifdef __cplusplus
}
#endif

#endif /* PURR_DRVPART_H */
