/*
 * Board profile: Waveshare ESP32-S3-ePaper-1.54, non-touch (ESP32-S3-PICO-1-N8R8,
 * 8 MB flash, 8 MB PSRAM).
 *
 * Pins from the old archive profile (archive/DP9/code/source/devices/waveshare154/
 * device.pcat), confirmed there against the vendor's own repo (waveshareteam/
 * ESP32-S3-ePaper-1.54), not guessed from a generic SSD1681 datasheet.
 *
 * No touch, no keyboard -- only BOOT (GPIO0) and PWR (GPIO18) buttons. Those are a
 * bootpkg/shell input concern, not a kernel device: this board profile lists only the
 * display. EPD_PWR_PIN (GPIO6) is the panel's own separate power-rail enable, confirmed
 * active-low against the vendor's board_power_bsp.cpp -- unrelated to the PWR *button*
 * (GPIO18), a different pin entirely despite the name overlap.
 */
#include <stddef.h>

#include "sdkconfig.h"                      /* CONFIG_PURR_EPD_FAST below: without this include the option is silently undefined here (the first flash on the board found the bus already opened by the kernel) */

#include "purr_board.h"
#include "purr_driver.h"

static purr_board_t s_board = {
    .name = "waveshare154",
    .power_pin = PURR_PIN_NONE,         /* no shared peripheral rail on this board */
    .power_settle_ms = 0,
    .idle_high_pins = {PURR_PIN_NONE, PURR_PIN_NONE, PURR_PIN_NONE, PURR_PIN_NONE},
    /* Same pins and hold timing as bootpkg/boards/waveshare154.h's PIN_BTN_BOOT/PIN_BTN_PWR/
     * BTN_HOLD_MS -- one real convention, kept in sync by hand across the two binaries since
     * bootpkg can't link against this board profile. */
    .btn_boot_pin = 0,
    .btn_pwr_pin = 18,
    .btn_hold_ms = 500,
    /* The panel is the only device on this bus: no MISO (this driver never reads back),
     * CS handled by the SPI driver itself (spics_io_num), not board-level idle-high. */
#ifdef CONFIG_PURR_EPD_FAST
    /* The fast driver (esp32-ws154) opens and closes the panel's SPI bus itself, so the kernel brings up no bus for this board (host 0: none). */
    .spi = {.host = 0, .mosi = 13, .miso = PURR_PIN_NONE, .sclk = 12},
#else
    .spi = {.host = 1 /* SPI2_HOST */, .mosi = 13, .miso = PURR_PIN_NONE, .sclk = 12},
#endif
    /* .display/.keyboard: unused on this board (no ST7789, no I2C keyboard) -- left
     * zeroed. The registry only ever reads a device's own .cfg pointer (below), never
     * these fields directly. */
    /* .devices/.device_count: installed by purr_board() below. */
};

static const purr_epd_cfg_t s_epd_cfg = {
    .name = "Waveshare 1.54in e-paper", .compatible = "epd1in54",
    .cs = 11, .dc = 10, .rst = 9, .busy = 8, .pwr = 6,
    .spi_hz = 40 * 1000 * 1000,         /* confirmed against the vendor BSP: 40MHz, mode 0 */
};

/* The audio codec (an ES8311 with the speaker amplifier and a microphone), pins as the vendor's own XiaoZhi firmware for this board has them
 * (waveshareteam/ESP32-S3-ePaper-1.54, 02_Example/XiaoZhi, boards/waveshare-s3-epaper-1.54/config.h, V1 and V2 agree): I2C SDA 47 and SCL 48, address 0x18 (24),
 * I2S MCLK 14, BCLK 15, WS 38, data to the codec 45, data from it 16, the amplifier's enable 46 (high = on), the codec's supply switch 42 (low = on). The device's
 * extra_pins hold six pins, so the five I2S lines and the amplifier are claimed here; the I2C pair and the supply switch are only named in the config. The
 * driver ("es8311", a signed module) switches the supply and the amplifier on only while sound plays or records. Optional: with no driver it is simply absent. */
static const purr_kv_cfg_t s_codec_cfg = {.count = 12, .kv = {{"sda", 47}, {"scl", 48}, {"addr", 24}, {"i2s", 0}, {"mclk", 14}, {"bclk", 15},
                                                             {"ws", 38}, {"dout", 45}, {"din", 16}, {"pa", 46}, {"pwr", 42}, {"pwron", 0}}};

/* The card slot: SDMMC with one data line, pins as the vendor's own SD card examples have them (waveshareteam/ESP32-S3-ePaper-1.54, 02_Example, 04_SD_Card:
 * sdcard_bsp; the ESP-IDF V1 and V2 copies and the Arduino one agree). No card power switch in them. The driver is the kernel's own (main/purr_sdmmc.c). */
static const purr_kv_cfg_t s_card_cfg = {.count = 3, .kv = {{"clk", 39}, {"cmd", 41}, {"d0", 40}}};

static const purr_device_t s_devices[] = {
    {
        .name = "display", .compatible = "epd1in54", .priority = PURR_PRI_REQUIRED,
        /* cs, dc, rst, busy, pwr -- the SPI driver manages cs's actual toggling
         * (spics_io_num), but it still goes in the registry so a conflict with some
         * other device claiming GPIO11 is caught, same as st7789's own list. */
        .extra_pins = {11, 10, 9, 8, 6, PURR_PIN_NONE},
        .cfg = &s_epd_cfg,
    },
    {
        .name = "codec0", .compatible = "es8311", .priority = PURR_PRI_OPTIONAL,
        .extra_pins = {14, 15, 38, 45, 16, 46},
        .cfg = &s_codec_cfg,
    },
    {
        .name = "sd0", .compatible = "sdmmc", .priority = PURR_PRI_OPTIONAL,
        .extra_pins = {39, 41, 40, PURR_PIN_NONE, PURR_PIN_NONE, PURR_PIN_NONE},
        .cfg = &s_card_cfg,
    },
};

const purr_board_t *purr_board(void)
{
    if (s_board.devices == NULL) {
        s_board.devices = s_devices;
        s_board.device_count = sizeof(s_devices) / sizeof(s_devices[0]);
    }
    return &s_board;
}
