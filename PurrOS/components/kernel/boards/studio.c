/*
 * Board profile: PURR Studio, a virtual machine only (plan5.md, "PURR Studio on an emulated device"). ESP32-S3, 16 MB flash, 8 MB PSRAM, a 720x1280 screen, touch,
 * keyboard, SD card and wired Ethernet. No such hardware exists: the emulator provides it, and its board file (boards/purr-studio.toml there) must say the same.
 *
 * The buses keep the T-Deck Plus's pins, so the emulator's models of its touch panel, keyboard and card are reused. The screen has no bus at all (Modules/drivers/
 * rgbfb_module.c writes to its memory), and the Ethernet controller comes from the VM's own description (purr_vm.h), on a bus of its own.
 */
#include <stddef.h>

#include "purr_board.h"
#include "purr_driver.h"

static purr_board_t s_board = {
    .name = "studio",
    .power_pin = PURR_PIN_NONE,
    .power_settle_ms = 0,
    .idle_high_pins = {39, PURR_PIN_NONE, PURR_PIN_NONE, PURR_PIN_NONE},
    .spi = {.host = 1 /* SPI2_HOST */, .mosi = 41, .miso = 38, .sclk = 40},
    .display = {
        .name = "virtual 720x1280",
        .compatible = "rgbfb",
        .cs = PURR_PIN_NONE, .dc = PURR_PIN_NONE, .rst = PURR_PIN_NONE, .backlight = PURR_PIN_NONE,
        .width = 720, .height = 1280,
    },
    .keyboard = {.port = 0, .sda = 18, .scl = 8, .addr = 0x55, .hz = 100 * 1000},
    /* The touch model answers like the T-Deck's panel, mounted the same way (gt911_module.c turns raw points by that rule): its raw x runs along the screen's height,
     * its raw y along the width, one raw step a pixel. */
    .touch = {.port = 0, .sda = 18, .scl = 8, .int_pin = PURR_PIN_NONE, .rst_pin = 17,
             .hz = 400 * 1000, .width = 720, .height = 1280,
             .native_x_max = 1280, .native_y_max = 720},
    .btn_boot_pin = PURR_PIN_NONE,
    .btn_pwr_pin = PURR_PIN_NONE,
    .btn_hold_ms = 0,
};

static const purr_kv_cfg_t s_sd_cfg = {.count = 2, .kv = {{"cs", 39}, {"hz", 20000000}}};

static const purr_device_t s_devices[] = {
    {
        .name = "display", .compatible = "rgbfb", .priority = PURR_PRI_REQUIRED,
        .extra_pins = {PURR_PIN_NONE, PURR_PIN_NONE, PURR_PIN_NONE, PURR_PIN_NONE, PURR_PIN_NONE, PURR_PIN_NONE},
        .cfg = &s_board.display,
    },
    {
        .name = "keyboard", .compatible = "kbd-i2c", .priority = PURR_PRI_OPTIONAL,
        .extra_pins = {PURR_PIN_NONE, PURR_PIN_NONE, PURR_PIN_NONE, PURR_PIN_NONE, PURR_PIN_NONE, PURR_PIN_NONE},
        .cfg = &s_board.keyboard,
    },
    {
        .name = "touch", .compatible = "gt911", .priority = PURR_PRI_OPTIONAL,
        .extra_pins = {17, PURR_PIN_NONE, PURR_PIN_NONE, PURR_PIN_NONE, PURR_PIN_NONE, PURR_PIN_NONE},
        .cfg = &s_board.touch,
    },
    {
        .name = "sd0", .compatible = "sd-spi", .priority = PURR_PRI_OPTIONAL,
        .extra_pins = {39, PURR_PIN_NONE, PURR_PIN_NONE, PURR_PIN_NONE, PURR_PIN_NONE, PURR_PIN_NONE},
        .cfg = &s_sd_cfg,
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
