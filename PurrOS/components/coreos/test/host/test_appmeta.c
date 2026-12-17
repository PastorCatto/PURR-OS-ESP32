/* purr_appmeta: the footer an app carries for the launcher (generic icon name, own picture), good files and hostile ones. */
#include <stdlib.h>
#include <string.h>
#include "testkit.h"
#include "purr_appmeta.h"
#include "purr_util.h"
#include "appmeta_fixture.h"

static uint8_t g_file[16384];
static uint32_t g_len;
static int rd(void *ctx, uint32_t off, void *buf, uint32_t len)
{
    (void)ctx;
    if ((uint64_t)off + len > g_len) return -1;
    memcpy(buf, g_file + off, len);
    return 0;
}

#define HDRSZ 173u
/* A file: header (flags given), a fake payload of `payload` bytes ending in the footer, then `icon` bytes. */
static purr_image_header_t build(uint16_t flags, uint32_t payload, const char *name, uint8_t fmt, uint8_t w, uint8_t h, uint32_t icon_size, int32_t icon_off_delta)
{
    memset(g_file, 0, sizeof g_file);
    purr_image_header_t hd;
    memset(&hd, 0, sizeof hd);
    hd.magic = PURR_IMAGE_MAGIC;
    hd.flags = flags;
    hd.payload_offset = HDRSZ;
    hd.payload_size = payload;
    uint32_t pend = HDRSZ + payload;
    purr_appmeta_footer_t f;
    memset(&f, 0, sizeof f);
    f.magic = PURR_APPMETA_MAGIC;
    f.version = 1;
    f.icon_format = fmt;
    f.icon_w = w; f.icon_h = h;
    f.icon_size = icon_size;
    f.icon_offset = (uint32_t)((int32_t)pend + icon_off_delta);
    strncpy(f.generic, name, sizeof f.generic);
    for (uint32_t i = 0; i < icon_size; i++) g_file[pend + i] = (uint8_t)(i * 7 + 3);
    purr_sha256(g_file + pend, icon_size, f.icon_sha256);
    if (payload >= PURR_APPMETA_SIZE) memcpy(g_file + pend - PURR_APPMETA_SIZE, &f, sizeof f);
    g_len = pend + icon_size;
    return hd;
}

int main(void)
{
    purr_appmeta_t m;
    purr_image_header_t hd;

    /* whole files as purrstrap writes them */
    memcpy(g_file, am_with_picture, sizeof am_with_picture);
    g_len = sizeof am_with_picture;
    memcpy(&hd, g_file, sizeof hd);
    CHECK_EQ(purr_appmeta_read(rd, NULL, &hd, g_len, &m), PURR_APPMETA_OK);
    CHECK(strcmp(m.generic, "messages") == 0);
    CHECK_EQ(m.icon_w, 48);
    uint8_t big[48 * 48 * 3];
    CHECK_EQ(purr_appmeta_read_icon(rd, NULL, &m, big, sizeof big), PURR_APPMETA_OK);
    CHECK_EQ(big[100], (uint8_t)(100 * 11 + 7));
    memcpy(g_file, am_name_only, sizeof am_name_only);
    g_len = sizeof am_name_only;
    memcpy(&hd, g_file, sizeof hd);
    CHECK_EQ(purr_appmeta_read(rd, NULL, &hd, g_len, &m), PURR_APPMETA_OK);
    CHECK(strcmp(m.generic, "clock") == 0 && m.icon_format == PURR_APPMETA_FMT_NONE);

    /* a good app with its own 8 x 8 picture */
    hd = build(PURR_IMGF_APP_META, 300, "files", PURR_APPMETA_FMT_RGB565A8, 8, 8, 192, 0);
    CHECK_EQ(purr_appmeta_read(rd, NULL, &hd, g_len, &m), PURR_APPMETA_OK);
    CHECK(strcmp(m.generic, "files") == 0);
    CHECK_EQ(m.icon_size, 192);
    uint8_t pic[192];
    CHECK_EQ(purr_appmeta_read_icon(rd, NULL, &m, pic, sizeof pic), PURR_APPMETA_OK);
    CHECK_EQ(pic[5], (5 * 7 + 3));
    CHECK_EQ(purr_appmeta_read_icon(rd, NULL, &m, pic, 100), PURR_APPMETA_BAD_ICON);          /* buffer too small */
    g_file[HDRSZ + 300 + 10] ^= 1;                                                          /* one bit of the picture changed */
    CHECK_EQ(purr_appmeta_read_icon(rd, NULL, &m, pic, sizeof pic), PURR_APPMETA_BAD_HASH);

    /* a name only, no picture */
    hd = build(PURR_IMGF_APP_META, 300, "music", PURR_APPMETA_FMT_NONE, 0, 0, 0, 0);
    CHECK_EQ(purr_appmeta_read(rd, NULL, &hd, g_len, &m), PURR_APPMETA_OK);
    CHECK(strcmp(m.generic, "music") == 0 && m.icon_size == 0);
    CHECK_EQ(purr_appmeta_read_icon(rd, NULL, &m, pic, sizeof pic), PURR_APPMETA_BAD_ICON);

    /* an app made before this: no flag, nothing is read (the last 64 bytes of its code may be anything) */
    hd = build(0, 300, "files", PURR_APPMETA_FMT_NONE, 0, 0, 0, 0);
    CHECK_EQ(purr_appmeta_read(rd, NULL, &hd, g_len, &m), PURR_APPMETA_NONE);

    /* hostile files */
    hd = build(PURR_IMGF_APP_META, 40, "files", PURR_APPMETA_FMT_NONE, 0, 0, 0, 0);          /* payload shorter than a footer */
    CHECK_EQ(purr_appmeta_read(rd, NULL, &hd, g_len, &m), PURR_APPMETA_BAD_FOOTER);
    hd = build(PURR_IMGF_APP_META, 300, "files", PURR_APPMETA_FMT_NONE, 0, 0, 0, 0);
    CHECK_EQ(purr_appmeta_read(rd, NULL, &hd, HDRSZ + 200, &m), PURR_APPMETA_BAD_FOOTER);    /* the file is shorter than the payload says */
    g_file[HDRSZ + 300 - 64] ^= 0xFF;                                                       /* magic broken */
    CHECK_EQ(purr_appmeta_read(rd, NULL, &hd, g_len, &m), PURR_APPMETA_BAD_FOOTER);
    hd = build(PURR_IMGF_APP_META, 300, "Files", PURR_APPMETA_FMT_NONE, 0, 0, 0, 0);          /* upper case */
    CHECK_EQ(purr_appmeta_read(rd, NULL, &hd, g_len, &m), PURR_APPMETA_BAD_FOOTER);
    hd = build(PURR_IMGF_APP_META, 300, "", PURR_APPMETA_FMT_NONE, 0, 0, 0, 0);               /* empty */
    CHECK_EQ(purr_appmeta_read(rd, NULL, &hd, g_len, &m), PURR_APPMETA_BAD_FOOTER);
    hd = build(PURR_IMGF_APP_META, 300, "abcdefghijklmnop", PURR_APPMETA_FMT_NONE, 0, 0, 0, 0);   /* 16 letters: no NUL */
    CHECK_EQ(purr_appmeta_read(rd, NULL, &hd, g_len, &m), PURR_APPMETA_BAD_FOOTER);
    hd = build(PURR_IMGF_APP_META, 300, "files", PURR_APPMETA_FMT_RGB565A8, 8, 8, 192, -1);   /* picture starts inside the payload */
    CHECK_EQ(purr_appmeta_read(rd, NULL, &hd, g_len, &m), PURR_APPMETA_BAD_ICON);
    hd = build(PURR_IMGF_APP_META, 300, "files", PURR_APPMETA_FMT_RGB565A8, 8, 8, 192, 100);  /* picture runs past the end of the file */
    CHECK_EQ(purr_appmeta_read(rd, NULL, &hd, g_len, &m), PURR_APPMETA_BAD_ICON);
    hd = build(PURR_IMGF_APP_META, 300, "files", PURR_APPMETA_FMT_RGB565A8, 8, 8, 100, 0);    /* size does not match w * h * 3 */
    CHECK_EQ(purr_appmeta_read(rd, NULL, &hd, g_len, &m), PURR_APPMETA_BAD_ICON);
    hd = build(PURR_IMGF_APP_META, 300, "files", PURR_APPMETA_FMT_RGB565A8, 64, 64, 12288, 0);/* over the 8 KB cap */
    CHECK_EQ(purr_appmeta_read(rd, NULL, &hd, g_len, &m), PURR_APPMETA_BAD_ICON);
    hd = build(PURR_IMGF_APP_META, 300, "files", 9, 8, 8, 192, 0);                            /* a format nobody knows */
    CHECK_EQ(purr_appmeta_read(rd, NULL, &hd, g_len, &m), PURR_APPMETA_BAD_ICON);
    hd = build(PURR_IMGF_APP_META, 300, "files", PURR_APPMETA_FMT_NONE, 8, 8, 0, 0);          /* "no picture" but a size is given */
    CHECK_EQ(purr_appmeta_read(rd, NULL, &hd, g_len, &m), PURR_APPMETA_BAD_ICON);
    hd = build(PURR_IMGF_APP_META, 300, "files", PURR_APPMETA_FMT_NONE, 0, 0, 0, 0);
    hd.payload_offset = 0xFFFFFFF0u; hd.payload_size = 300;                                  /* offset + size wraps a 32-bit sum */
    CHECK_EQ(purr_appmeta_read(rd, NULL, &hd, g_len, &m), PURR_APPMETA_BAD_FOOTER);
    CHECK_EQ(purr_appmeta_read(NULL, NULL, &hd, g_len, &m), PURR_APPMETA_BAD_FOOTER);
    TK_DONE("appmeta");
}
