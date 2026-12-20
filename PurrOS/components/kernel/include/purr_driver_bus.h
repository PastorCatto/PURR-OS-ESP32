/*
 * purr_driver_bus.h - what a loaded driver module gets handed (Drivers/SPEC.md section 4,
 * kernel/SPEC.md section 11's own rule: "the kernel talks to the platform only through the
 * host API table", scaled down to just what a hardware driver needs).
 *
 * A driver module is freestanding (Modules/SPEC.md section 2/4): no libc, no linkage against
 * the kernel's own compiled code. It can only touch hardware through this table, the same
 * discipline purr_core_table_t already imposes on a CoreOS-side module, just scoped to raw
 * bus/pin primitives instead of filesystem/login/app calls. Plain C, no ESP-IDF types in this
 * header, so a driver module's own source can include it freely -- the real implementation
 * (purr_kernel.c) is where the ESP-IDF coupling lives.
 *
 * A device handle here is already resolved to the one bus/chip-select/address the board
 * profile granted that device -- a driver module never sees a raw pin number for its own bus
 * wiring, only the handle. GPIO is the exception (reset/backlight/interrupt lines): those are
 * raw pin numbers, meant to only ever be the pins the board profile's extra_pins gave this
 * device. Not yet enforced per call here (this table has no notion of "which driver is
 * calling" to check against) -- the real guarantee today is at bind time: purr_drivers_bind()
 * already refuses to bind two devices that claim the same pin (purr_driver.c's pin registry),
 * so a misconfigured board profile is caught before any driver runs. A misbehaving driver
 * deliberately poking a pin outside its own claim is a real, separate hardening gap, not
 * covered yet.
 */
#ifndef PURR_DRIVER_BUS_H
#define PURR_DRIVER_BUS_H

#include <stddef.h>
#include <stdint.h>

#include "purr_driver.h"

#ifdef __cplusplus
extern "C" {
#endif

#define PURR_DRIVER_BUS_ABI_VERSION 11u
/* The oldest bus table layout this kernel still serves. The table only ever grows at the end (see Drivers/SPEC.md section 4.1), so a driver
 * built against any version from this one up to the current works unchanged: the driver's version is independent of the OS's. Raise this
 * only if a slot is ever moved, which the append-only rule forbids. */
#define PURR_DRIVER_BUS_ABI_MIN     4u

typedef struct {
    uint32_t abi_version;

    /* SPI: one device handle per probe() call, already bound to the board profile's bus/cs/
     * clock for this device. 0 returned from spi_add_device on failure (never a valid handle,
     * since a handle of 0 would be indistinguishable from "no device"). */
    uint32_t (*spi_add_device)(int host, int cs_pin, int mode, int clock_hz);
    int (*spi_transfer)(uint32_t handle, const uint8_t *tx, uint8_t *rx, size_t len);

    /* I2C, same shape. timeout_ms matters on all three: a device a driver polls in a tight
     * loop (a keyboard's single-byte read, a touch controller's status/point registers via
     * write_read) needs a short, bounded timeout -- an unresponsive chip must never be able to
     * hang whatever task is polling it. */
    uint32_t (*i2c_add_device)(int port, int sda_pin, int scl_pin, uint16_t addr, int clock_hz);
    int (*i2c_write)(uint32_t handle, const uint8_t *data, size_t len, int timeout_ms);
    int (*i2c_read)(uint32_t handle, uint8_t *data, size_t len, int timeout_ms);
    int (*i2c_write_read)(uint32_t handle, const uint8_t *tx, size_t tx_len,
                          uint8_t *rx, size_t rx_len, int timeout_ms);
    /* Removes a device handle added via i2c_add_device -- a driver that probes more than one
     * possible address (GT911's primary/alt address fallback) needs to drop the failed one
     * before adding the real address, or it leaks a bus-table handle slot forever. */
    void (*i2c_remove_device)(uint32_t handle);

    /* GPIO: only ever the pins this device's own board-profile entry already claimed. */
    void (*gpio_set_output)(int pin, int level);
    void (*gpio_set_input_pullup)(int pin);
    int (*gpio_get)(int pin);
    /* gpio_set_output() above reconfigures the pin (gpio_config()) on every call -- fine for
     * a reset pulse, too slow for a line toggled per SPI chunk (a display's D/C line, flipped
     * on every command/data boundary during a blit). gpio_write() just sets the level on a
     * pin gpio_set_output() has already configured once. */
    void (*gpio_write)(int pin, int level);

    void (*delay_ms)(uint32_t ms);
    uint64_t (*now_us)(void);

    /* A DMA-capable buffer, allocated once and kept forever -- same lifetime as the module
     * itself (Modules/SPEC.md: a loaded module is never unloaded today). NULL on failure.
     * Freestanding modules have no malloc/heap_caps_malloc of their own, and the one driver
     * that needs this (a display, chunking pixel data to the panel over SPI/DMA) needs
     * memory the DMA engine can actually reach -- ordinary module .bss is not guaranteed to
     * be. No dma_free(): nothing in this project frees a loaded module's own allocations
     * today, display included. */
    void *(*dma_alloc)(size_t bytes);

    /* Display backlight PWM -- scoped to exactly this one real need (not a general PWM
     * subsystem) since it is the only driver so far that wants anything beyond plain GPIO
     * on/off. Only one backlight channel exists on any board this project targets today,
     * so there is no handle -- backlight_init() claims it, backlight_set() drives it. 0 on
     * success, nonzero if the channel could not be configured (backlight_set() is then a
     * silent no-op, same as the compiled st7789 driver's own s.backlight_ready check). */
    int (*backlight_init)(int pin);
    void (*backlight_set)(uint8_t level);

    /* ABI 5. The voltage on a GPIO that sits on an ADC input, in millivolts at the pin (calibrated where the chip allows), averaged over
     * several samples. -1 if the pin is not an ADC pin or the converter could not be set up. The pin must not be one a driver already uses
     * for something else. */
    int (*adc_read_mv)(int pin);

    /* ABI 6: a UART, for drivers of GPS receivers, modems, Bluetooth controllers and AT modules. The console UART (port 0) is not available. A handle of 0 is
     * never valid. The pins must be ones the driver's device claimed (its cfg's tx and rx), and PURR_PIN_NONE means "not connected". */
    uint32_t (*uart_open)(int port, int tx_pin, int rx_pin, int baud, size_t rx_buffer);   /* port 1 or 2; 0 on failure */
    int (*uart_write)(uint32_t handle, const uint8_t *data, size_t len);                   /* bytes written (all of them, blocking), or < 0 */
    int (*uart_read)(uint32_t handle, uint8_t *buf, size_t cap, uint32_t timeout_ms);      /* bytes read, 0 if none arrived in time, or < 0 */
    int (*uart_set_baud)(uint32_t handle, int baud);                                        /* 0 or < 0 */
    void (*uart_close)(uint32_t handle);

    /* ABI 7: holds the shared SPI bus for a whole conversation. A driver that selects its device with a GPIO instead of the hardware chip select (an SD card:
     * a command, then its answer, then the data, all with the line held low) must keep every other device off the bus until it is done, or the display's
     * next chunk of pixels lands in the middle of its command. Every spi_transfer() waits for the lock, so the others just wait their turn. Calls nest;
     * unlock as many times as you locked. Keep it short: nothing else draws while it is held. */
    void (*spi_lock)(void);
    void (*spi_unlock)(void);

    /* ABI 8: starts an SPI bus of the device's own, for a chip that is not on the board's shared bus (the Ethernet controller of a virtual device, a
     * module on a header). `host` is the SPI controller as spi_add_device() takes it (ESP-IDF's host number: SPI2 = 1, SPI3 = 2); the pins are the ones
     * the device's board entry claimed (PURR_PIN_NONE for a line the chip does not use). The board's own shared host is refused, and so is the flash's
     * (host 0). `max_transfer` is the longest single spi_transfer() the driver will make, in bytes. 0 on success or when this driver's earlier call
     * already started the same host with the same pins; < 0 otherwise. After it, spi_add_device(host, ...) adds the chip to that bus. */
    int (*spi_open_bus)(int host, int sclk, int mosi, int miso, size_t max_transfer);

    /* ABI 9: asks whether the I2C device behind `handle` answers its address, with no data and, above all, no error in the log. A module that may or may not be
     * plugged in (the gamepad) looks for itself with this instead of writing to an address that may be empty: every failed write is an ERROR line from the I2C
     * driver. 0 if it answered, < 0 if not (or on a bad handle). */
    int (*i2c_probe)(uint32_t handle, int timeout_ms);

    /* ABI 10: link services, the thin primitives the proximity driver (Modules/drivers/proximity_module.c) is built on. Everything with a decision in it
     * (who may talk to whom, pairing, encryption, what a channel carries) is in the module; these only move bytes and keep a blob. All of them are
     * non-blocking: a receive returns 0 when nothing is waiting. */
    int (*rand_bytes)(uint8_t *buf, size_t len);                                       /* hardware random bytes; 0 or < 0 */
    /* The chip's own radio link (ESP-NOW). `mac` NULL means broadcast. A frame is at most 250 bytes. */
    int (*radio_send)(const uint8_t *mac, const uint8_t *data, size_t len);            /* 0 or < 0 */
    int (*radio_recv)(uint8_t mac[6], int8_t *rssi_dbm, uint8_t *buf, size_t cap);     /* the length of one frame, 0 if none waits, < 0 on error */
    /* UDP over whatever network the OS is on (Wi-Fi, Ethernet, the virtual device's). `ip` is in network byte order as a uint32_t; 0xFFFFFFFF is broadcast. */
    int (*udp_open)(uint16_t port);                                                    /* a handle > 0, or < 0 */
    int (*udp_send)(int handle, uint32_t ip, uint16_t port, const uint8_t *data, size_t len);   /* 0 or < 0 */
    int (*udp_recv)(int handle, uint32_t *ip, uint16_t *port, uint8_t *buf, size_t cap);        /* the length, 0 if none waits, < 0 on error */
    void (*udp_close)(int handle);
    /* One small blob the module keeps across restarts (its pairings and trusted networks), up to 2048 bytes. */
    int (*store_load)(uint8_t *buf, size_t cap);                                       /* the length (0 if none yet), or < 0 */
    int (*store_save)(const uint8_t *data, size_t len);                                /* 0 or < 0 */
    /* What the network looks like now: 1 connected with an address in `ip`, 0 not; the name of the network and the channel it is on. */
    int (*net_info)(uint32_t *ip, char ssid[33], uint8_t *channel);
    /* The network the OS keeps for `ssid`, or -1 if it has none. Used to hand a trusted network to a paired device. The password is only ever copied into
     * a buffer the module seals before it leaves; it is never logged. */
    int (*net_saved_get)(const char *ssid, char pass[65]);
    /* Saves a network a paired device handed over (marked as handed over by the link, so Settings can list it). 0 or < 0. */
    int (*net_saved_add)(const char *ssid, const char *pass, const uint8_t peer_id[8]);

    /* ABI 11: I2S, for audio codecs. One handle is one I2S port running as the clock master, 16-bit stereo, Philips (standard) format, with the master clock at
     * 256 x the sample rate on `mclk_pin` (PURR_PIN_NONE for none). `dout_pin` carries sound to the codec and `din_pin` sound from it; PURR_PIN_NONE for a direction the
     * board does not wire, and that direction is then not opened. The pins must be ones the driver's device claimed. Ports 0 and 1; 0 is returned on failure
     * (a port already open, a bad pin, a rate outside 8000 to 96000). The buffers are small on purpose (about 3 KB of internal RAM for each direction), so open it when
     * sound is wanted and close it when it is not. Frames are interleaved left, right, as int16_t pairs. */
    uint32_t (*i2s_open)(int port, int mclk_pin, int bclk_pin, int ws_pin, int dout_pin, int din_pin, uint32_t rate_hz);
    int (*i2s_write)(uint32_t handle, const int16_t *frames, size_t frame_count, uint32_t timeout_ms);   /* frames taken (all of them unless the timeout hit), or < 0 */
    int (*i2s_read)(uint32_t handle, int16_t *frames, size_t frame_count, uint32_t timeout_ms);          /* frames returned (0 if none arrived in time), or < 0 */
    int (*i2s_set_rate)(uint32_t handle, uint32_t rate_hz);                                             /* 0 or < 0; the codec's own clock settings are the driver's job */
    void (*i2s_close)(uint32_t handle);
} purr_driver_bus_table_t;

/* core -> module direction (Modules/SPEC.md section 6, scoped to drivers): called once per
 * loaded driver module, right after it's relocated and mapped executable. Returns the one
 * purr_driver_t this module provides -- NULL on any failure the module wants to report before
 * ever being matched against a device. */
typedef const purr_driver_t *(*purr_driver_entry_fn)(const purr_driver_bus_table_t *bus);

/* The real one (purr_kernel.c) -- a loaded driver module's entry() is called with this. */
const purr_driver_bus_table_t *purr_driver_bus_table(void);

#ifdef __cplusplus
}
#endif

#endif /* PURR_DRIVER_BUS_H */
