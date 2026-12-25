#include "purr_drvpart.h"

#include <string.h>

#include "purr_util.h"
#include "purr_abi.h"

static int name_ok(const char *file)
{
    size_t n = strnlen(file, PURR_DRVPART_NAME_LEN);
    if (n == 0 || n >= PURR_DRVPART_NAME_LEN) {
        return 0;                                   /* empty, or no terminator */
    }
    for (size_t i = 0; i < n; i++) {
        if (file[i] == '/' || file[i] == '\\' || (unsigned char)file[i] < 0x20 || (unsigned char)file[i] > 0x7E) {
            return 0;                               /* a file name, never a path */
        }
    }
    return 1;
}

int purr_drvpart_slot_info(purr_drvpart_read_fn rd, void *ctx, int slot, purr_drvslot_info_t *info)
{
    if (slot < 0 || slot >= PURR_DRVPART_SLOTS) {
        return PURR_DRVPART_DAMAGED;
    }
    purr_drvslot_hdr_t h;
    int e = rd(ctx, (uint32_t)slot * PURR_DRVPART_SLOT_SIZE, &h, sizeof(h));
    if (e != 0) {
        return e < 0 ? e : -e;
    }
    const uint8_t *raw = (const uint8_t *)&h;
    int blank = 1;
    for (size_t i = 0; i < sizeof(h); i++) {
        if (raw[i] != 0xFF) {
            blank = 0;
            break;
        }
    }
    if (blank) {
        return PURR_DRVPART_EMPTY;
    }
    if (h.magic != PURR_DRVPART_MAGIC || h.version != PURR_DRVPART_VERSION || !name_ok(h.file) || h.length == 0 || h.length > PURR_DRVPART_MAX_CAT) {
        return PURR_DRVPART_DAMAGED;
    }
    if (info != NULL) {
        info->slot = slot;
        memset(info->file, 0, sizeof(info->file));
        memcpy(info->file, h.file, strnlen(h.file, PURR_DRVPART_NAME_LEN - 1));
        info->length = h.length;
    }
    return 0;
}

int purr_drvpart_slot_read(purr_drvpart_read_fn rd, void *ctx, int slot, uint8_t *buf, uint32_t cap, uint32_t *len, purr_drvslot_info_t *info)
{
    purr_drvslot_info_t local;
    purr_drvslot_info_t *i = info != NULL ? info : &local;
    int e = purr_drvpart_slot_info(rd, ctx, slot, i);
    if (e != 0) {
        return e;
    }
    if (i->length > cap) {
        return PURR_DRVPART_DAMAGED;
    }
    purr_drvslot_hdr_t h;
    if (rd(ctx, (uint32_t)slot * PURR_DRVPART_SLOT_SIZE, &h, sizeof(h)) != 0 ||
        rd(ctx, (uint32_t)slot * PURR_DRVPART_SLOT_SIZE + PURR_DRVPART_HEADER, buf, i->length) != 0) {
        return -1;
    }
    if (purr_crc32(0, buf, i->length) != h.crc32) {
        return PURR_DRVPART_DAMAGED;
    }
    if (len != NULL) {
        *len = i->length;
    }
    return 0;
}

int purr_drvpart_build_slot(uint8_t *slot_out, const char *file, const uint8_t *cat, uint32_t len)
{
    if (file == NULL || cat == NULL || len == 0 || len > PURR_DRVPART_MAX_CAT || !name_ok(file)) {
        return -1;
    }
    memset(slot_out, 0xFF, PURR_DRVPART_SLOT_SIZE);
    purr_drvslot_hdr_t h;
    memset(&h, 0, sizeof(h));
    h.magic = PURR_DRVPART_MAGIC;
    h.version = PURR_DRVPART_VERSION;
    h.flags = 0;
    h.length = len;
    h.crc32 = purr_crc32(0, cat, len);
    memcpy(h.file, file, strlen(file));
    memset(h.reserved, 0xFF, sizeof(h.reserved));
    memcpy(slot_out, &h, sizeof(h));
    memcpy(slot_out + PURR_DRVPART_HEADER, cat, len);
    return 0;
}

/* ---- a whole partition image in memory (the `drivers` component of a release) */

typedef struct {
    const uint8_t *image;
    uint32_t len;
} mem_t;

static int mem_read(void *ctx, uint32_t off, void *buf, uint32_t len)
{
    const mem_t *m = ctx;
    if (off > m->len || len > m->len - off) {
        return -1;
    }
    memcpy(buf, m->image + off, len);
    return 0;
}

int purr_drvpart_check_image(const uint8_t *image, uint32_t len)
{
    if (image == NULL || len == 0 || len > PURR_DRVPART_SIZE || len % PURR_DRVPART_SLOT_SIZE != 0) {
        return PURR_DRVIMG_BAD_SIZE;
    }
    mem_t m = {image, len};
    uint32_t slots = len / PURR_DRVPART_SLOT_SIZE;
    char names[PURR_DRVPART_SLOTS][PURR_DRVPART_NAME_LEN];
    int count = 0;
    for (uint32_t i = 0; i < slots; i++) {
        purr_drvslot_info_t info;
        int e = purr_drvpart_slot_info(mem_read, &m, (int)i, &info);
        if (e == PURR_DRVPART_EMPTY) {
            continue;
        }
        if (e != 0) {
            return PURR_DRVIMG_BAD_SLOT;
        }
        purr_drvslot_hdr_t h;
        const uint8_t *cat = image + i * PURR_DRVPART_SLOT_SIZE + PURR_DRVPART_HEADER;
        memcpy(&h, image + i * PURR_DRVPART_SLOT_SIZE, sizeof(h));
        if (info.length > len - (i * PURR_DRVPART_SLOT_SIZE + PURR_DRVPART_HEADER) || purr_crc32(0, cat, info.length) != h.crc32) {
            return PURR_DRVIMG_BAD_SLOT;
        }
        for (int k = 0; k < count; k++) {
            if (strcmp(names[k], info.file) == 0) {
                return PURR_DRVIMG_DUPLICATE;
            }
        }
        memcpy(names[count++], info.file, PURR_DRVPART_NAME_LEN);
    }
    return count;
}

int purr_drvpart_image_slot(const uint8_t *image, uint32_t len, int slot, const char **file, const uint8_t **cat, uint32_t *cat_len)
{
    static char name[PURR_DRVPART_NAME_LEN];             /* one call at a time: the caller copies it before the next */
    mem_t m = {image, len};
    purr_drvslot_info_t info;
    if (image == NULL || slot < 0 || (uint32_t)(slot + 1) * PURR_DRVPART_SLOT_SIZE > len) {
        return PURR_DRVPART_EMPTY;
    }
    int e = purr_drvpart_slot_info(mem_read, &m, slot, &info);
    if (e != 0) {
        return e;
    }
    memcpy(name, info.file, sizeof(name));
    if (file != NULL) {
        *file = name;
    }
    if (cat != NULL) {
        *cat = image + (uint32_t)slot * PURR_DRVPART_SLOT_SIZE + PURR_DRVPART_HEADER;
    }
    if (cat_len != NULL) {
        *cat_len = info.length;
    }
    return 0;
}

/* The identity of a driver .cat from its image header: its name and packed version. 0, or -1 when the header is not a PURR image header. */
static int cat_ident(const uint8_t *cat, uint32_t len, char name[PURR_NAME_LEN + 1], uint32_t *ver)
{
    if (!cat || len < sizeof(purr_image_header_t)) {
        return -1;
    }
    purr_image_header_t h;
    memcpy(&h, cat, sizeof(h));
    if (h.magic != PURR_IMAGE_MAGIC || h.image_type != PURR_IMG_MODULE) {
        return -1;
    }
    memcpy(name, h.name, PURR_NAME_LEN);
    name[PURR_NAME_LEN] = 0;
    return purr_version_parse(h.version, strnlen(h.version, PURR_VERSION_LEN), ver) == 0 ? 0 : -1;
}

int purr_carried_is_newer(const uint8_t *have, uint32_t have_len, const uint8_t *carried, uint32_t carried_len)
{
    purr_image_header_t a, b;
    uint32_t va, vb;
    if (have == NULL || carried == NULL || have_len < sizeof(a) || carried_len < sizeof(b)) {
        return 0;
    }
    memcpy(&a, have, sizeof(a));
    memcpy(&b, carried, sizeof(b));
    if (a.magic != PURR_IMAGE_MAGIC || b.magic != PURR_IMAGE_MAGIC || a.image_type != b.image_type || strncmp(a.name, b.name, PURR_NAME_LEN) != 0 ||
        purr_version_parse(a.version, strnlen(a.version, PURR_VERSION_LEN), &va) != 0 || purr_version_parse(b.version, strnlen(b.version, PURR_VERSION_LEN), &vb) != 0) {
        return 0;
    }
    return va > vb;
}

int purr_drvpart_plant_decision(const uint8_t *have, uint32_t have_len, int have_same, int have_blocked, const uint8_t *pack, uint32_t pack_len)
{
    char pn[PURR_NAME_LEN + 1], hn[PURR_NAME_LEN + 1];
    uint32_t pv, hv;
    if (cat_ident(pack, pack_len, pn, &pv) != 0) {
        return PURR_PLANT_BADPACK;
    }
    if (have_len == 0) {
        return PURR_PLANT_MISSING;
    }
    if (have_same) {
        return PURR_PLANT_KEEP_SAME;
    }
    if (cat_ident(have, have_len, hn, &hv) != 0 || strcmp(hn, pn) != 0) {
        return PURR_PLANT_DAMAGED;
    }
    if (have_blocked) {
        return PURR_PLANT_BLOCKED;
    }
    if (hv > pv) {
        return PURR_PLANT_KEEP_NEWER;
    }
    return hv < pv ? PURR_PLANT_OLDER : PURR_PLANT_TIE;
}
