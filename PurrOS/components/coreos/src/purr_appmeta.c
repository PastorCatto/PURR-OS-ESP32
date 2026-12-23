/* purr_appmeta.c - see purr_appmeta.h. */
#include "purr_appmeta.h"

#include <string.h>

#include "purr_util.h"

purr_appmeta_result_t purr_appmeta_read(purr_read_fn rd, void *ctx, const purr_image_header_t *hdr, uint32_t file_len, purr_appmeta_t *out)
{
    if (rd == NULL || hdr == NULL || out == NULL) {
        return PURR_APPMETA_BAD_FOOTER;
    }
    if (!(hdr->flags & PURR_IMGF_APP_META)) {
        return PURR_APPMETA_NONE;
    }
    uint64_t pend = (uint64_t)hdr->payload_offset + hdr->payload_size;
    if (hdr->payload_size < PURR_APPMETA_SIZE || pend > file_len) {
        return PURR_APPMETA_BAD_FOOTER;
    }
    purr_appmeta_footer_t f;
    if (rd(ctx, (uint32_t)(pend - PURR_APPMETA_SIZE), &f, sizeof(f)) != 0) {
        return PURR_APPMETA_READ_ERROR;
    }
    if (f.magic != PURR_APPMETA_MAGIC || f.version != PURR_APPMETA_VERSION) {
        return PURR_APPMETA_BAD_FOOTER;
    }
    size_t n = 0;
    while (n < PURR_APPMETA_NAME_LEN && f.generic[n] != '\0') {
        if (f.generic[n] < 'a' || f.generic[n] > 'z') {
            return PURR_APPMETA_BAD_FOOTER;
        }
        n++;
    }
    if (n == 0 || n == PURR_APPMETA_NAME_LEN) {                  /* empty, or no NUL inside the field */
        return PURR_APPMETA_BAD_FOOTER;
    }
    memset(out, 0, sizeof(*out));
    memcpy(out->generic, f.generic, n);
    out->icon_format = f.icon_format;
    if (f.icon_format == PURR_APPMETA_FMT_NONE) {
        if (f.icon_size != 0 || f.icon_w != 0 || f.icon_h != 0) {
            return PURR_APPMETA_BAD_ICON;
        }
        return PURR_APPMETA_OK;
    }
    if (f.icon_format != PURR_APPMETA_FMT_RGB565A8 || f.icon_w == 0 || f.icon_h == 0 || f.icon_w > 64 || f.icon_h > 64) {
        return PURR_APPMETA_BAD_ICON;
    }
    uint32_t want = (uint32_t)f.icon_w * f.icon_h * 3u;
    if (f.icon_size != want || want > PURR_APPMETA_ICON_MAX) {
        return PURR_APPMETA_BAD_ICON;
    }
    if ((uint64_t)f.icon_offset < pend || (uint64_t)f.icon_offset + f.icon_size > file_len) {
        return PURR_APPMETA_BAD_ICON;
    }
    out->icon_w = f.icon_w;
    out->icon_h = f.icon_h;
    out->icon_offset = f.icon_offset;
    out->icon_size = f.icon_size;
    memcpy(out->icon_sha256, f.icon_sha256, 32);
    return PURR_APPMETA_OK;
}

purr_appmeta_result_t purr_appmeta_read_icon(purr_read_fn rd, void *ctx, const purr_appmeta_t *m, void *buf, uint32_t cap)
{
    if (rd == NULL || m == NULL || buf == NULL || m->icon_format == PURR_APPMETA_FMT_NONE || m->icon_size == 0 || m->icon_size > cap) {
        return PURR_APPMETA_BAD_ICON;
    }
    if (rd(ctx, m->icon_offset, buf, m->icon_size) != 0) {
        return PURR_APPMETA_READ_ERROR;
    }
    uint8_t d[32];
    purr_sha256(buf, m->icon_size, d);
    return memcmp(d, m->icon_sha256, 32) == 0 ? PURR_APPMETA_OK : PURR_APPMETA_BAD_HASH;
}

purr_appmeta_result_t purr_appmeta_read_decl(purr_read_fn rd, void *ctx, const purr_image_header_t *hdr, uint32_t file_len, uint32_t *perms)
{
    if (perms != NULL) {
        *perms = 0;
    }
    if (rd == NULL || hdr == NULL || perms == NULL) {
        return PURR_APPMETA_BAD_FOOTER;
    }
    if (!(hdr->flags & PURR_IMGF_APP_PERMS)) {
        return PURR_APPMETA_NONE;
    }
    uint64_t start = hdr->payload_offset, end = start + hdr->payload_size;
    if (end > file_len) {
        return PURR_APPMETA_BAD_FOOTER;
    }
    if (hdr->flags & PURR_IMGF_APP_META) {
        if (end - start < PURR_APPMETA_SIZE) {
            return PURR_APPMETA_BAD_FOOTER;
        }
        end -= PURR_APPMETA_SIZE;
    }
    if (end - start >= 8) {
        uint8_t tag[4];
        if (rd(ctx, (uint32_t)(end - 8), tag, 4) != 0) {
            return PURR_APPMETA_READ_ERROR;
        }
        if (memcmp(tag, "PBSS", 4) == 0) {
            end -= 8;
        }
    }
    purr_appdecl_t d;
    if (end - start < PURR_APPDECL_SIZE) {
        return PURR_APPMETA_BAD_FOOTER;
    }
    if (rd(ctx, (uint32_t)(end - PURR_APPDECL_SIZE), &d, sizeof(d)) != 0) {
        return PURR_APPMETA_READ_ERROR;
    }
    if (d.magic != PURR_APPDECL_MAGIC || d.version != PURR_APPDECL_VERSION || d.reserved[0] != 0 || d.reserved[1] != 0 || d.reserved[2] != 0 || d.reserved2 != 0) {
        return PURR_APPMETA_BAD_FOOTER;
    }
    *perms = d.perms;
    return PURR_APPMETA_OK;
}

uint32_t purr_appmeta_program_size(uint8_t image_type, uint16_t flags, const uint8_t *code, uint32_t code_size, uint32_t *bss, int *has_trailer)
{
    if (image_type == PURR_IMG_APP && (flags & PURR_IMGF_APP_META) && code_size >= PURR_APPMETA_SIZE) {
        code_size -= PURR_APPMETA_SIZE;
    }
    int trailer = code != NULL && code_size >= 8 && memcmp(code + code_size - 8, "PBSS", 4) == 0;
    if (has_trailer != NULL) {
        *has_trailer = trailer;
    }
    if (bss != NULL) {
        *bss = 0;
        if (trailer) {
            memcpy(bss, code + code_size - 4, 4);
        }
    }
    return trailer ? code_size - 8 : code_size;
}
