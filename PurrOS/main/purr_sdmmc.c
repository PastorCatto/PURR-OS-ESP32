/* purr_sdmmc.c - a card slot on the SDMMC host with one data line (the Waveshare ESP32-S3-ePaper-1.54), as a block device, so the OS mounts it at /sd like any
 * card. It is part of the kernel because a driver module cannot reach the SDMMC host; the pins come from the board's device entry (clk, cmd, d0). The card is
 * started the first time it is asked for: an empty slot is not an error until someone wants the card, and a card changed is found again by the next call. */
#include "sdkconfig.h"

#if CONFIG_PURR_BOARD_WAVESHARE154

#include <string.h>

#include "driver/sdmmc_host.h"
#include "sd_protocol_defs.h"
#include "sdmmc_cmd.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#include "purr_board.h"
#include "purr_driver.h"
#include "purr_driver_bus.h"
#include "purr_driver_class.h"
#include "purr_sdmmc.h"

static struct {
    sdmmc_host_t host;
    sdmmc_card_t card;
    int clk, cmd, d0;
    int host_up, card_up;
    SemaphoreHandle_t mu;
} s_sd;

static int setting(const purr_kv_cfg_t *c, const char *key, int fallback)
{
    for (int i = 0; c != NULL && i < c->count && i < PURR_KV_MAX; i++) {
        if (strncmp(c->kv[i].key, key, sizeof(c->kv[i].key)) == 0) {
            return (int)c->kv[i].val;
        }
    }
    return fallback;
}

static int host_start(void)
{
    if (s_sd.host_up) {
        return 0;
    }
    s_sd.host = (sdmmc_host_t)SDMMC_HOST_DEFAULT();
    s_sd.host.flags = SDMMC_HOST_FLAG_1BIT;
    sdmmc_slot_config_t slot = SDMMC_SLOT_CONFIG_DEFAULT();
    slot.width = 1;
    slot.clk = s_sd.clk;
    slot.cmd = s_sd.cmd;
    slot.d0 = s_sd.d0;
    slot.flags |= SDMMC_SLOT_FLAG_INTERNAL_PULLUP;
    if (sdmmc_host_init() != ESP_OK) {
        return -1;
    }
    if (sdmmc_host_init_slot(s_sd.host.slot, &slot) != ESP_OK) {
        sdmmc_host_deinit();
        return -1;
    }
    s_sd.host_up = 1;
    return 0;
}

/* With the lock held: the card there now, started. 0, or -1 when there is none or it does not answer. */
static int card_start(void)
{
    if (s_sd.card_up && sdmmc_get_status(&s_sd.card) == ESP_OK) {
        return 0;
    }
    s_sd.card_up = 0;
    if (host_start() != 0 || sdmmc_card_init(&s_sd.host, &s_sd.card) != ESP_OK) {
        return -1;
    }
    s_sd.card_up = 1;
    return 0;
}

static int op_info(void *h, purr_block_info_t *out)
{
    (void)h;
    xSemaphoreTake(s_sd.mu, portMAX_DELAY);
    int rc = card_start();
    if (rc == 0) {
        memset(out, 0, sizeof(*out));
        out->sectors = (uint32_t)s_sd.card.csd.capacity;
        out->sector_size = (uint32_t)s_sd.card.csd.sector_size;
        out->removable = 1;
        out->writable = 1;
        out->card = (s_sd.card.ocr & SD_OCR_SDHC_CAP) != 0 ? PURR_BLOCK_CARD_SDHC : PURR_BLOCK_CARD_SDSC;
    }
    xSemaphoreGive(s_sd.mu);
    return rc;
}

/* One try, and one more after starting the card again */
static int transfer(uint32_t lba, uint8_t *buf, uint32_t count, int write)
{
    xSemaphoreTake(s_sd.mu, portMAX_DELAY);
    int rc = -1;
    for (int go = 0; go < 2 && rc != 0; go++) {
        if ((!s_sd.card_up && card_start() != 0) || count == 0 || (uint64_t)lba + count > (uint64_t)s_sd.card.csd.capacity) {
            break;
        }
        esp_err_t e = write ? sdmmc_write_sectors(&s_sd.card, buf, lba, count) : sdmmc_read_sectors(&s_sd.card, buf, lba, count);
        rc = e == ESP_OK ? 0 : -1;
        if (rc != 0) {
            s_sd.card_up = 0;
        }
    }
    xSemaphoreGive(s_sd.mu);
    return rc;
}

static int op_read(void *h, uint32_t lba, uint8_t *buf, uint32_t count)
{
    (void)h;
    return transfer(lba, buf, count, 0);
}

static int op_write(void *h, uint32_t lba, const uint8_t *buf, uint32_t count)
{
    (void)h;
    return transfer(lba, (uint8_t *)buf, count, 1);
}

static int op_sync(void *h)
{
    (void)h;
    return 0;                                       /* a write returns once the card has taken it */
}

static const purr_block_ops_t s_ops = {.version = 1, .info = op_info, .read = op_read, .write = op_write, .sync = op_sync};

static int probe(const purr_device_t *dev, const purr_board_t *board, void **out_handle)
{
    (void)board;
    const purr_kv_cfg_t *c = dev->cfg;
    s_sd.clk = setting(c, "clk", -1);
    s_sd.cmd = setting(c, "cmd", -1);
    s_sd.d0 = setting(c, "d0", -1);
    if (s_sd.clk < 0 || s_sd.cmd < 0 || s_sd.d0 < 0) {
        return -1;
    }
    if (s_sd.mu == NULL) {
        s_sd.mu = xSemaphoreCreateMutex();
    }
    if (s_sd.mu == NULL) {
        return -1;
    }
    *out_handle = &s_sd;
    return 0;
}

static const purr_driver_t s_driver = {
    .name = "sdmmc", .compatible = "sdmmc", .probe = probe, .bus_abi = PURR_DRIVER_BUS_ABI_VERSION, .class_id = PURR_DRV_CLASS_BLOCK, .ops = &s_ops,
};

void purr_sdmmc_register(void)
{
    purr_driver_register(purr_board(), &s_driver);
}

#endif
