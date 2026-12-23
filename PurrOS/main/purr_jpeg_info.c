/* purr_jpeg_info.c - LVGL's TJPGD decoder keeps a 4 KB work buffer on the stack of its "what is this picture" step (lv_tjpgd.c decoder_info(): a frame of 4,272 bytes).
 * LVGL asks every decoder about every image source, so every icon set or drawn on the UI task reached 4 KB further down its 12 KB stack, even for a picture that is not a
 * JPEG. When the drawing was already deep that went past the end: the windowed-register spill below the frame then wrote a return address over whatever heap block sits under
 * the stack, which was LVGL's input device (the lv_indev_t panics of plan7.md; the stack's high-water mark never showed it, because the untouched buffer was in between).
 * This puts the same answers in place of that step, with the buffer on the heap and only for a JPEG file. Opening and decoding already use the heap. */
#include "purr_jpeg_info.h"

#include "lvgl.h"

#if LV_USE_TJPGD

#include <string.h>

#include "draw/lv_image_decoder_private.h"
#include "libs/tjpgd/tjpgd.h"

#define WORK_BYTES 4096                                   /* lv_tjpgd.c's TJPGD_WORKBUFF_SIZE */

static size_t read_input(JDEC *jd, uint8_t *buf, size_t n)
{
    lv_fs_file_t *f = jd->device;
    if (f == NULL) {
        return 0;
    }
    if (buf != NULL) {
        uint32_t got = 0;
        lv_fs_read(f, buf, (uint32_t)n, &got);
        return got;
    }
    uint32_t pos = 0;                                     /* a skip */
    lv_fs_tell(f, &pos);
    lv_fs_seek(f, (uint32_t)(n + pos), LV_FS_SEEK_SET);
    return n;
}

static lv_result_t jpeg_info(lv_image_decoder_t *decoder, lv_image_decoder_dsc_t *dsc, lv_image_header_t *header)
{
    LV_UNUSED(decoder);
    if (dsc->src_type == LV_IMAGE_SRC_VARIABLE) {
        static const uint8_t jfif[] = {0xFF, 0xD8, 0xFF, 0xE0, 0x00, 0x10, 0x4A, 0x46, 0x49, 0x46};
        const lv_image_dsc_t *img = dsc->src;
        if (img->data_size < sizeof(jfif) || memcmp(img->data, jfif, sizeof(jfif)) != 0) {
            return LV_RESULT_INVALID;
        }
#if LV_USE_FS_MEMFS
        header->cf = LV_COLOR_FORMAT_RAW;
        header->w = img->header.w;
        header->h = img->header.h;
        header->stride = img->header.w * 3;
        return LV_RESULT_OK;
#else
        return LV_RESULT_INVALID;
#endif
    }
    if (dsc->src_type != LV_IMAGE_SRC_FILE) {
        return LV_RESULT_INVALID;
    }
    const char *ext = lv_fs_get_ext((const char *)dsc->src);
    if (lv_strcmp(ext, "jpg") != 0 && lv_strcmp(ext, "jpeg") != 0) {
        return LV_RESULT_INVALID;
    }
    uint8_t *work = lv_malloc(WORK_BYTES);
    if (work == NULL) {
        return LV_RESULT_INVALID;
    }
    JDEC jd;
    JRESULT rc = jd_prepare(&jd, read_input, work, WORK_BYTES, &dsc->file);
    lv_free(work);
    if (rc != JDR_OK) {
        return LV_RESULT_INVALID;
    }
    header->cf = LV_COLOR_FORMAT_RAW;
    header->w = jd.width;
    header->h = jd.height;
    header->stride = jd.width * 3;
    return LV_RESULT_OK;
}

int purr_jpeg_info_install(void)
{
    for (lv_image_decoder_t *d = lv_image_decoder_get_next(NULL); d != NULL; d = lv_image_decoder_get_next(d)) {
        if (d->name != NULL && lv_strcmp(d->name, "TJPGD") == 0) {
            lv_image_decoder_set_info_cb(d, jpeg_info);
            return 0;
        }
    }
    return -1;
}

#else

int purr_jpeg_info_install(void)
{
    return 0;
}

#endif
