/* rgbfb: the screen of the PURR Studio virtual machine (plan5.md, "PURR Studio on an emulated device"). The emulator's QEMU carries Espressif's virtual RGB screen:
 * registers at 0x21000000 and its own video memory at 0x20000000. No real chip has anything at those addresses, so only the `studio` board names this driver.
 *
 * The screen copies a rectangle from its video memory (or from internal RAM, never from PSRAM, which is where the draw buffers live) into the picture it shows. The driver
 * keeps one whole frame in the video memory, writes each update into it and asks for the whole frame to be copied. Nothing waits for the copy: it happens when QEMU
 * refreshes its display, which may be never (no display attached), and the frame is complete whenever it does.
 *
 * An emulator may show less than the board asks (800x600 before the Studio's emulator). The OS still draws the board's full size, so it behaves and performs the same
 * on both; the screen then shows the top rows that fit.
 */
#include <stddef.h>
#include <stdint.h>

#include "purr_board.h"
#include "purr_driver.h"
#include "purr_driver_bus.h"

#define RGB_BASE    0x21000000u
#define RGB_VRAM    0x20000000u
#define VRAM_BYTES  (800u * 600u * 4u)

#define REG(off)    (*(volatile uint32_t *)(RGB_BASE + (off)))
#define R_VERSION   0x00u
#define R_SIZE      0x04u                     /* width << 16 | height */
#define R_FROM      0x08u                     /* x << 16 | y */
#define R_TO        0x0cu                     /* one past the last column and row */
#define R_SOURCE    0x10u
#define R_UPDATE    0x14u                     /* 1 asks for a copy */
#define R_BPP       0x18u

/* purr_display.h's shapes, mirrored by hand as st7789_module.c does (the header pulls in esp_err.h, which a module build does not have). */
#define D_MAJOR 2
#define D_MINOR 0

typedef struct {
    uint16_t width, height, max_chunk_pixels;
    uint8_t bits_per_pixel;
    char name[24];
} display_info_t;

typedef struct {
    uint16_t struct_size;
    uint8_t major, minor;
    uint32_t features;
    int (*get_info)(display_info_t *out);
    int (*blit)(int x, int y, int w, int h, const uint16_t *pixels);
    int (*fill)(int x, int y, int w, int h, uint16_t color);
    int (*set_brightness)(uint8_t level);
    int (*set_power)(int on);
} display_v2_t;

static struct {
    int width, height;                       /* what the OS draws */
    const char *name;
} s_state;

static uint16_t *frame(void)
{
    return (uint16_t *)(uintptr_t)RGB_VRAM;
}

static void copy_row(uint16_t *dst, const uint16_t *src, int n)
{
    if ((((uintptr_t)dst ^ (uintptr_t)src) & 2u) == 0) {             /* both can be made word aligned: two pixels at a time */
        if (n > 0 && ((uintptr_t)dst & 2u)) {
            *dst++ = *src++;
            n--;
        }
        uint32_t *d32 = (uint32_t *)(void *)dst;
        const uint32_t *s32 = (const uint32_t *)(const void *)src;
        for (int i = 0; i < n / 2; i++) {
            d32[i] = s32[i];
        }
        dst += n & ~1;
        src += n & ~1;
        n &= 1;
    }
    for (int i = 0; i < n; i++) {
        dst[i] = src[i];
    }
}

static void show(void)
{
    __asm__ __volatile__("memw" ::: "memory");          /* the pixels are in the video memory before the screen is told */
    REG(R_UPDATE) = 1;
}

/* Cuts a rectangle to the screen. `skip` is how many pixels of the source come before the first one kept in a row. */
static int clip(int *x, int *y, int *w, int *h, int *skip)
{
    int sx = 0, sy = 0, stride = *w;
    if (*x < 0) { sx = -*x; *w += *x; *x = 0; }
    if (*y < 0) { sy = -*y; *h += *y; *y = 0; }
    if (*x + *w > s_state.width) *w = s_state.width - *x;
    if (*y + *h > s_state.height) *h = s_state.height - *y;
    *skip = sy * stride + sx;
    return *w > 0 && *h > 0;
}

static int rgbfb_get_info(display_info_t *out)
{
    if (out == NULL) return -1;
    out->width = (uint16_t)s_state.width;
    out->height = (uint16_t)s_state.height;
    out->max_chunk_pixels = 0xFFFF;
    out->bits_per_pixel = 16;
    size_t i = 0;
    for (; s_state.name != NULL && s_state.name[i] != '\0' && i + 1 < sizeof(out->name); i++) {
        out->name[i] = s_state.name[i];
    }
    out->name[i] = '\0';
    return 0;
}

static int rgbfb_blit(int x, int y, int w, int h, const uint16_t *pixels)
{
    if (pixels == NULL || w <= 0 || h <= 0) return -1;
    int stride = w, skip;
    if (!clip(&x, &y, &w, &h, &skip)) return 0;
    const uint16_t *src = pixels + skip;
    uint16_t *dst = frame() + (size_t)y * (size_t)s_state.width + (size_t)x;
    for (int row = 0; row < h; row++, src += stride, dst += s_state.width) {
        copy_row(dst, src, w);
    }
    show();
    return 0;
}

static int rgbfb_fill(int x, int y, int w, int h, uint16_t color)
{
    int skip;
    if (w <= 0 || h <= 0) return -1;
    if (!clip(&x, &y, &w, &h, &skip)) return 0;
    uint16_t *dst = frame() + (size_t)y * (size_t)s_state.width + (size_t)x;
    for (int row = 0; row < h; row++, dst += s_state.width) {
        for (int i = 0; i < w; i++) {
            dst[i] = color;
        }
    }
    show();
    return 0;
}

static int rgbfb_set_brightness(uint8_t level)
{
    (void)level;
    return 0;
}

static int rgbfb_set_power(int on)
{
    (void)on;
    return 0;
}

static display_v2_t s_ops = {
    .struct_size = sizeof(display_v2_t),
    .major = D_MAJOR, .minor = D_MINOR,
    .features = 0,
    .get_info = rgbfb_get_info,
    .blit = rgbfb_blit,
    .fill = rgbfb_fill,
    .set_brightness = rgbfb_set_brightness,
    .set_power = rgbfb_set_power,
};

static int rgbfb_probe(const purr_device_t *dev, const purr_board_t *board, void **out_handle)
{
    (void)board;
    const purr_display_cfg_t *cfg = (const purr_display_cfg_t *)dev->cfg;
    if (cfg == NULL || cfg->width == 0 || cfg->height == 0 || REG(R_VERSION) == 0) {
        return -1;
    }
    REG(R_BPP) = 16;
    REG(R_SIZE) = ((uint32_t)cfg->width << 16) | cfg->height;
    uint32_t got = REG(R_SIZE);
    int shown_w = (int)(got >> 16), shown_h = (int)(got & 0xFFFFu);
    if (shown_w <= 0 || shown_h <= 0) {
        return -1;
    }
    s_state.width = shown_w < cfg->width ? shown_w : cfg->width;     /* rows must be whole in the frame: a narrower screen narrows the OS too */
    s_state.height = cfg->height;
    if ((uint32_t)s_state.width * (uint32_t)s_state.height * 2u > VRAM_BYTES) {
        s_state.height = (int)(VRAM_BYTES / ((uint32_t)s_state.width * 2u));
    }
    s_state.name = cfg->name;
    REG(R_FROM) = 0;
    REG(R_TO) = ((uint32_t)s_state.width << 16) | (uint32_t)(shown_h < s_state.height ? shown_h : s_state.height);
    REG(R_SOURCE) = RGB_VRAM;
    rgbfb_fill(0, 0, s_state.width, s_state.height, 0);
    *out_handle = &s_ops;
    return 0;
}

static void rgbfb_remove(void *handle)
{
    (void)handle;
}

static const purr_driver_t s_rgbfb_driver = {
    .name = "rgbfb", .compatible = "rgbfb",
    .probe = rgbfb_probe, .remove = rgbfb_remove,
    .bus_abi = PURR_DRIVER_BUS_ABI_VERSION,
};

__attribute__((used))
const purr_driver_t *rgbfb_entry(const purr_driver_bus_table_t *bus)
{
    (void)bus;
    return &s_rgbfb_driver;
}
