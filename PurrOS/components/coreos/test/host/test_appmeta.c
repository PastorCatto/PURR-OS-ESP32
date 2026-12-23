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

/* Loads a whole fixture file into g_file and returns its header. */
static purr_image_header_t load(const unsigned char *blob, uint32_t len)
{
    purr_image_header_t hd;
    memset(g_file, 0, sizeof g_file);
    memcpy(g_file, blob, len);
    g_len = len;
    memcpy(&hd, g_file, sizeof hd);
    return hd;
}

/* What an app may ask for (header flag PURR_IMGF_APP_PERMS): as purrstrap writes it, older packages, and broken ones */
static void test_declarations(void)
{
    const uint32_t want = 1u << 12 | 1u << 5;                                  /* network and install-apps */
    uint32_t perms = 77;
    purr_image_header_t hd = load(am_declared, sizeof am_declared);
    CHECK_EQ(purr_appmeta_read_decl(rd, NULL, &hd, g_len, &perms), PURR_APPMETA_OK);
    CHECK_EQ(perms, want);
    hd = load(am_declared_meta, sizeof am_declared_meta);
    CHECK_EQ(purr_appmeta_read_decl(rd, NULL, &hd, g_len, &perms), PURR_APPMETA_OK);
    CHECK_EQ(perms, want);
    purr_appmeta_t m;
    CHECK_EQ(purr_appmeta_read(rd, NULL, &hd, g_len, &m), PURR_APPMETA_OK);        /* the launcher's footer is still read */
    CHECK(strcmp(m.generic, "store") == 0);

    hd = load(am_with_picture, sizeof am_with_picture);                          /* made before declarations */
    perms = 77;
    CHECK_EQ(purr_appmeta_read_decl(rd, NULL, &hd, g_len, &perms), PURR_APPMETA_NONE);
    CHECK_EQ(perms, 0);

    hd = load(am_declared, sizeof am_declared);
    uint32_t end = hd.payload_offset + hd.payload_size;                       /* the block is the 16 bytes before the trailer */
    uint32_t at = end - 8 - PURR_APPDECL_SIZE;
    static const struct { int off; uint8_t v; } broken[] = {{0, 'Q'}, {4, 2}, {5, 1}, {7, 1}, {12, 1}};
    for (size_t i = 0; i < sizeof(broken) / sizeof(broken[0]); i++) {
        uint8_t old = g_file[at + broken[i].off];
        g_file[at + broken[i].off] = broken[i].v;
        perms = 77;
        CHECK_EQ(purr_appmeta_read_decl(rd, NULL, &hd, g_len, &perms), PURR_APPMETA_BAD_FOOTER);
        CHECK_EQ(perms, 0);                                                      /* a broken declaration declares nothing */
        g_file[at + broken[i].off] = old;
    }
    CHECK_EQ(purr_appmeta_read_decl(rd, NULL, &hd, end - 1, &perms), PURR_APPMETA_BAD_FOOTER);      /* the file is shorter than the payload says */
    hd.payload_size = 8 + PURR_APPDECL_SIZE - 1;                                 /* too short to hold the block and the trailer */
    CHECK_EQ(purr_appmeta_read_decl(rd, NULL, &hd, g_len, &perms), PURR_APPMETA_BAD_FOOTER);
    hd.payload_offset = 0xFFFFFFF0u; hd.payload_size = 300;
    CHECK_EQ(purr_appmeta_read_decl(rd, NULL, &hd, g_len, &perms), PURR_APPMETA_BAD_FOOTER);
    hd = load(am_declared_meta, sizeof am_declared_meta);
    hd.payload_size = PURR_APPMETA_SIZE - 1;
    CHECK_EQ(purr_appmeta_read_decl(rd, NULL, &hd, g_len, &perms), PURR_APPMETA_BAD_FOOTER);
    CHECK_EQ(purr_appmeta_read_decl(NULL, NULL, &hd, g_len, &perms), PURR_APPMETA_BAD_FOOTER);
}

/* What the loader copies into memory: never the footer or the "PBSS" trailer, which would be the app's first variables */
static void test_program_size(void)
{
    static uint8_t c[256];
    memset(c, 0x11, sizeof c);
    memcpy(c + 100, "PBSS", 4);
    uint32_t n = 40;
    memcpy(c + 104, &n, 4);
    uint32_t bss = 0;
    int has = 0;
    CHECK_EQ(purr_appmeta_program_size(PURR_IMG_APP, 0, c, 108, &bss, &has), 100);
    CHECK(has == 1 && bss == 40);
    CHECK_EQ(purr_appmeta_program_size(PURR_IMG_APP, PURR_IMGF_APP_META, c, 108 + PURR_APPMETA_SIZE, &bss, &has), 100);      /* a footer after the trailer */
    CHECK(has == 1 && bss == 40);
    CHECK_EQ(purr_appmeta_program_size(PURR_IMG_APP, 0, c, 108 + PURR_APPMETA_SIZE, &bss, &has), 108 + PURR_APPMETA_SIZE);   /* no flag: left alone */
    CHECK(has == 0 && bss == 0);
    CHECK_EQ(purr_appmeta_program_size(PURR_IMG_MODULE, PURR_IMGF_APP_META, c, 108 + PURR_APPMETA_SIZE, &bss, &has), 108 + PURR_APPMETA_SIZE);
    CHECK_EQ(purr_appmeta_program_size(PURR_IMG_APP, PURR_IMGF_APP_META, c, 40, &bss, &has), 40);                            /* shorter than a footer */
    CHECK_EQ(purr_appmeta_program_size(PURR_IMG_APP, 0, c, 6, NULL, NULL), 6);
    CHECK_EQ(purr_appmeta_program_size(PURR_IMG_APP, 0, NULL, 108, &bss, &has), 108);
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
    test_declarations();
    test_program_size();
    TK_DONE("appmeta");
}
