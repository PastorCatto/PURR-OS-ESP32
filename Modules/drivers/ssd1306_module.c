/* ssd1306_module.c - a loadable display driver for the 128 x 64 SSD1306 OLED on I2C (the Heltec WiFi LoRa 32 V3's screen; plan9.md "The Heltec V3 as a PURR OS node").
 *
 * It offers the same display interface as the colour panel (purr_display_v2_t: get_info, blit, fill, set_brightness, set_power), so the text console and the pairing screen draw
 * on it unchanged: the colour pixels they send are turned into on or off by their brightness, kept in a 1 KB picture of the panel in RAM, and only the pages (bands of 8 rows) a call touched are sent.
 * Configured by named values (purr_kv_cfg_t) from the board file: sda, scl, rst (the reset pin), vext (the active-LOW switch of the screen's supply), addr (0x3C), port, hz.
 * Freestanding: no libc, the picture comes from the bus's dma_alloc(). */
#include "purr_driver.h"
#include "purr_driver_bus.h"

#define D_MAJOR 2
#define D_MINOR 0
#define D_F_BRIGHTNESS (1u << 0)
#define D_F_POWER      (1u << 1)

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

#define W 128
#define H 64
#define PAGES (H / 8)

static const purr_driver_bus_table_t *s_bus;
static uint32_t s_i2c;
static uint8_t *s_fb;                 /* PAGES * W bytes: byte x of page p holds the 8 rows p*8 .. p*8+7 of column x, bit 0 on top */
static volatile int s_power;

static int send(uint8_t control, const uint8_t *d, size_t n)
{
    uint8_t b[17];
    while (n > 0) {
        size_t k = n > 16 ? 16 : n;
        b[0] = control;
        for (size_t i = 0; i < k; i++) {
            b[1 + i] = d[i];
        }
        if (s_bus->i2c_write(s_i2c, b, 1 + k, 50) != 0) {
            return -1;
        }
        d += k;
        n -= k;
    }
    return 0;
}

static int cmd1(uint8_t c) { return send(0x00, &c, 1); }

static int cmdn(const uint8_t *c, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        if (cmd1(c[i]) != 0) return -1;
    }
    return 0;
}

/* Sends the columns x0..x1 of the pages p0..p1 from the picture. */
static int flush(int x0, int x1, int p0, int p1)
{
    uint8_t w[6] = {0x21, (uint8_t)x0, (uint8_t)x1, 0x22, (uint8_t)p0, (uint8_t)p1};
    if (s_power != 0) {
        return 0;
    }
    if (cmdn(w, sizeof(w)) != 0) {
        return -1;
    }
    for (int p = p0; p <= p1; p++) {
        if (send(0x40, s_fb + p * W + x0, (size_t)(x1 - x0 + 1)) != 0) {
            return -1;
        }
    }
    return 0;
}

/* a colour pixel is on when it is bright: the console draws its text light on dark */
static int px_on(uint16_t p)
{
    int r = (p >> 11) & 31, g = (p >> 5) & 63, b = p & 31;
    return r * 2 + g + b * 2 >= 70;
}

static void set_px(int x, int y, int on)
{
    uint8_t *byte = s_fb + (y >> 3) * W + x;
    uint8_t bit = (uint8_t)(1u << (y & 7));
    if (on) {
        *byte |= bit;
    } else {
        *byte &= (uint8_t)~bit;
    }
}

static int clip(int *x, int *y, int *w, int *h)
{
    if (*x < 0) { *w += *x; *x = 0; }
    if (*y < 0) { *h += *y; *y = 0; }
    if (*x + *w > W) *w = W - *x;
    if (*y + *h > H) *h = H - *y;
    return *w > 0 && *h > 0;
}

static int d_get_info(display_info_t *o)
{
    o->width = W;
    o->height = H;
    o->max_chunk_pixels = W * 8;
    o->bits_per_pixel = 1;
    const char *n = "ssd1306 128x64";
    int i = 0;
    for (; n[i] && i < 23; i++) o->name[i] = n[i];
    o->name[i] = '\0';
    return 0;
}

static int d_blit(int x, int y, int w, int h, const uint16_t *px)
{
    int stride = w, x0 = x, y0 = y;
    if (!clip(&x, &y, &w, &h)) {
        return 0;
    }
    for (int r = 0; r < h; r++) {
        for (int c = 0; c < w; c++) {
            set_px(x + c, y + r, px_on(px[(y - y0 + r) * stride + (x - x0 + c)]));
        }
    }
    return flush(x, x + w - 1, y >> 3, (y + h - 1) >> 3);
}

static int d_fill(int x, int y, int w, int h, uint16_t color)
{
    if (!clip(&x, &y, &w, &h)) {
        return 0;
    }
    int on = px_on(color);
    for (int r = 0; r < h; r++) {
        for (int c = 0; c < w; c++) {
            set_px(x + c, y + r, on);
        }
    }
    return flush(x, x + w - 1, y >> 3, (y + h - 1) >> 3);
}

static int d_set_brightness(uint8_t level)
{
    uint8_t c[2] = {0x81, level};
    return cmdn(c, sizeof(c));                                   /* the contrast register */
}

static int d_set_power(int on)
{
    if (on) {
        s_power = 0;
        cmd1(0xAF);
        return flush(0, W - 1, 0, PAGES - 1);
    }
    s_power = 1;
    return cmd1(0xAE);
}

static display_v2_t s_ops = {
    .struct_size = sizeof(display_v2_t),
    .major = D_MAJOR,
    .minor = D_MINOR,
    .features = D_F_BRIGHTNESS | D_F_POWER,
    .get_info = d_get_info,
    .blit = d_blit,
    .fill = d_fill,
    .set_brightness = d_set_brightness,
    .set_power = d_set_power,
};

static int o_probe(const purr_device_t *dev, const purr_board_t *board, void **out_handle)
{
    (void)board;
    const purr_kv_cfg_t *k = (const purr_kv_cfg_t *)dev->cfg;
    int sda = (int)purr_kv(k, "sda", 17), scl = (int)purr_kv(k, "scl", 18), rst = (int)purr_kv(k, "rst", 21), vext = (int)purr_kv(k, "vext", 36);
    int addr = (int)purr_kv(k, "addr", 0x3C), port = (int)purr_kv(k, "port", 0), hz = (int)purr_kv(k, "hz", 400000);

    s_fb = (uint8_t *)s_bus->dma_alloc(PAGES * W);
    if (s_fb == NULL) {
        return -1;
    }
    for (int i = 0; i < PAGES * W; i++) {
        s_fb[i] = 0;
    }
    if (vext >= 0) {
        s_bus->gpio_set_output(vext, 0);                        /* Vext is active LOW: it powers the screen */
        s_bus->delay_ms(60);
    }
    if (rst >= 0) {
        s_bus->gpio_set_output(rst, 0);
        s_bus->delay_ms(20);
        s_bus->gpio_write(rst, 1);
        s_bus->delay_ms(20);
    }
    s_i2c = s_bus->i2c_add_device(port, sda, scl, (uint16_t)addr, hz);
    if (s_i2c == 0) {
        return -1;
    }
    if (s_bus->i2c_probe != NULL && s_bus->i2c_probe(s_i2c, 50) != 0) {
        s_bus->i2c_remove_device(s_i2c);
        return -1;                                              /* nothing answers at that address */
    }
    static const uint8_t init[] = {
        0xAE,             /* display off */
        0xD5, 0x80,       /* clock */
        0xA8, 0x3F,       /* 64 rows */
        0xD3, 0x00,       /* no offset */
        0x40,             /* start line 0 */
        0x8D, 0x14,       /* charge pump on */
        0x20, 0x00,       /* horizontal addressing */
        0xA1,             /* column 127 on the left: the Heltec's screen is mounted flipped */
        0xC8,             /* scan from the bottom */
        0xDA, 0x12,       /* COM pins */
        0x81, 0xCF,       /* contrast */
        0xD9, 0xF1,       /* pre-charge */
        0xDB, 0x40,       /* VCOM level */
        0xA4,             /* follow RAM */
        0xA6,             /* not inverted */
        0xAF,             /* on */
    };
    if (cmdn(init, sizeof(init)) != 0 || flush(0, W - 1, 0, PAGES - 1) != 0) {
        return -1;
    }
    *out_handle = (void *)&s_ops;
    return 0;
}

static void o_remove(void *handle)
{
    (void)handle;
}

static const purr_driver_t s_driver = {
    .name = "ssd1306", .compatible = "ssd1306",
    .probe = o_probe, .remove = o_remove,
    .bus_abi = PURR_DRIVER_BUS_ABI_VERSION,
};

__attribute__((used))
const purr_driver_t *ssd1306_entry(const purr_driver_bus_table_t *bus)
{
    s_bus = bus;
    return &s_driver;
}
