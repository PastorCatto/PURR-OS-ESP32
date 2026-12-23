/* purr_jpeg_info.h - asking LVGL's JPEG decoder about a picture without a 4 KB stack frame (purr_jpeg_info.c).
 *
 * Call once after lv_init(), before anything draws a picture. Does nothing (and returns 0) in a build without LVGL's JPEG decoder; returns -1 when the decoder is not
 * there to change (an LVGL that registers it under another name). */
#ifndef PURR_JPEG_INFO_H
#define PURR_JPEG_INFO_H

int purr_jpeg_info_install(void);

#endif
