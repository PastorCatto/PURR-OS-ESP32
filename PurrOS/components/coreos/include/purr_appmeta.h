/*
 * purr_appmeta.h - what an app says about itself that the launcher needs while the app is NOT running: its generic icon name and its own picture
 * (plan1.md D19, "Icons"; CatFormat/SPEC.md section 12). Plain C, no dependencies, tested on the PC.
 *
 * Layout of an app's .cat file:
 *     [ image header, 173 bytes, signed ]  flags bit PURR_IMGF_APP_META says there is a footer
 *     [ payload: the module (relocations, code) ...  [ footer, PURR_APPMETA_SIZE bytes ] ]   <- covered by payload_sha256, so by the signature
 *     [ icon picture, icon_size bytes ]       <- after the payload; its SHA-256 is in the footer, so it is signed through it
 * The loader treats the footer as the last 64 bytes of code (it is never run: no relocation points into it), so the picture itself is never loaded
 * with the app. Every offset is from the start of the file and is checked against the file length before it is used: the file may be hostile.
 */
#ifndef PURR_APPMETA_H
#define PURR_APPMETA_H

#include <stdint.h>

#include "purr_abi.h"
#include "purr_verify.h"       /* purr_read_fn */

#ifdef __cplusplus
extern "C" {
#endif

#define PURR_APPMETA_MAGIC     0x54454D50u      /* "PMET" */
#define PURR_APPMETA_VERSION   1
#define PURR_APPMETA_SIZE      64
#define PURR_APPMETA_NAME_LEN  16               /* the generic name, NUL included */
#define PURR_APPMETA_ICON_MAX  8192             /* bytes of picture: 48 x 48 x 3 = 6912 fits, 64 x 64 x 3 does not */
#define PURR_APPMETA_FMT_NONE  0                /* the footer names the icon only */
#define PURR_APPMETA_FMT_RGB565A8 1             /* w*h*2 bytes RGB565 (little endian), then w*h alpha bytes: LVGL's RGB565A8 */

/* The footer on disk, little endian, 64 bytes. */
typedef struct PURR_PACKED {
    uint32_t magic;
    uint8_t  version;
    uint8_t  icon_format;
    uint8_t  icon_w, icon_h;
    uint32_t icon_offset;                       /* from the start of the file; at or after the end of the payload */
    uint32_t icon_size;
    uint8_t  icon_sha256[32];
    char     generic[PURR_APPMETA_NAME_LEN];    /* "files", "messages" ... (spec/icons/vocabulary.toml); lower case letters, NUL ended */
} purr_appmeta_footer_t;

PURR_STATIC_ASSERT(sizeof(purr_appmeta_footer_t) == PURR_APPMETA_SIZE, "app-meta footer layout changed");

/* What the kernel keeps after checking a footer. */
typedef struct {
    char generic[PURR_APPMETA_NAME_LEN];
    uint8_t  icon_format;
    uint8_t  icon_w, icon_h;
    uint32_t icon_offset, icon_size;
    uint8_t  icon_sha256[32];
} purr_appmeta_t;

typedef enum {
    PURR_APPMETA_OK = 0,
    PURR_APPMETA_NONE,          /* the header has no PURR_IMGF_APP_META bit: an app made before this, not an error */
    PURR_APPMETA_BAD_FOOTER,    /* too short, wrong magic or version, or a name that is not lower case letters */
    PURR_APPMETA_BAD_ICON,      /* a size, a format or an offset that does not fit the file */
    PURR_APPMETA_READ_ERROR,
    PURR_APPMETA_BAD_HASH       /* the picture is not the one the signed footer names */
} purr_appmeta_result_t;

/* Reads and checks the footer of the image whose header is `hdr` and whose file is `file_len` bytes. */
purr_appmeta_result_t purr_appmeta_read(purr_read_fn rd, void *ctx, const purr_image_header_t *hdr, uint32_t file_len, purr_appmeta_t *out);

/* Reads the picture (m->icon_size bytes, at most cap) into buf and checks its SHA-256 against the footer. PURR_APPMETA_OK, or why not. */
purr_appmeta_result_t purr_appmeta_read_icon(purr_read_fn rd, void *ctx, const purr_appmeta_t *m, void *buf, uint32_t cap);

/* ---- what the app may ask the user for (plan6.md, permissions; plan1.md D18). Header flag PURR_IMGF_APP_PERMS ----
 * A 16-byte block at the end of the program, laid out by the linker before the app's .bss (so an older loader sees ordinary constant data), followed by purrstrap's
 * "PBSS" trailer and then the footer above. It is part of the payload, so signed with it. */
#define PURR_APPDECL_MAGIC     0x4D524550u      /* "PERM" */
#define PURR_APPDECL_VERSION   1
#define PURR_APPDECL_SIZE      16

typedef struct PURR_PACKED {
    uint32_t magic;
    uint8_t  version;
    uint8_t  reserved[3];                       /* 0 */
    uint32_t perms;                             /* bit p: the app may ask for permission p (purr_perm.h) */
    uint32_t reserved2;                         /* 0 */
} purr_appdecl_t;

PURR_STATIC_ASSERT(sizeof(purr_appdecl_t) == PURR_APPDECL_SIZE, "permission declaration layout changed");

/* PURR_APPMETA_OK and *perms; PURR_APPMETA_NONE for a package built before declarations (no PURR_IMGF_APP_PERMS bit). Anything else is a declaration that does not
 * check out: the caller treats the app as declaring nothing (fail closed). Either way *perms is 0 unless OK. */
purr_appmeta_result_t purr_appmeta_read_decl(purr_read_fn rd, void *ctx, const purr_image_header_t *hdr, uint32_t file_len, uint32_t *perms);

/* How many bytes of an image's code go into memory: without an app's footer (left there it would be the first of the app's own variables, which the linker places right
 * after the program) and without purrstrap's "PBSS" trailer. *has_trailer says whether there was one, and *bss then holds the size of the variables it gives. */
uint32_t purr_appmeta_program_size(uint8_t image_type, uint16_t flags, const uint8_t *code, uint32_t code_size, uint32_t *bss, int *has_trailer);

#ifdef __cplusplus
}
#endif

#endif /* PURR_APPMETA_H */
