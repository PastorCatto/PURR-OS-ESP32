#include "purr_cfg.h"

#include <string.h>

#include "purr_util.h"

#define CFG_CRC_LEN  (sizeof(purr_cfg_t) - sizeof(uint32_t))

void purr_cfg_seal(purr_cfg_t *cfg)
{
    cfg->crc32 = purr_crc32(0, cfg, CFG_CRC_LEN);
}

void purr_cfg_defaults(purr_cfg_t *cfg)
{
    memset(cfg, 0, sizeof(*cfg));
    cfg->magic = PURR_CFG_MAGIC;
    cfg->version = PURR_CFG_VERSION;
    cfg->size = (uint16_t)sizeof(purr_cfg_t);
    cfg->secure_mode = PURR_SECURE_WARN;
    cfg->boot_target = PURR_TARGET_NORMAL;
    cfg->flags = PURR_CFGF_FRESH;                   /* never reached a healthy boot of the full OS yet */
    purr_cfg_seal(cfg);
}

int purr_cfg_valid(const purr_cfg_t *cfg)
{
    if (cfg->magic != PURR_CFG_MAGIC || cfg->version != PURR_CFG_VERSION ||
        cfg->size != sizeof(purr_cfg_t)) {
        return 0;
    }
    return cfg->crc32 == purr_crc32(0, cfg, CFG_CRC_LEN);
}

static uint32_t sector_addr(const purr_flash_t *fl, int idx)
{
    return fl->base + (uint32_t)idx * PURR_CFG_SECTOR_SIZE;
}

/* Read both sectors. Returns -1 on read error, else fills ok[] and copy[]. */
static int read_both(const purr_flash_t *fl, purr_cfg_t copy[2], int ok[2])
{
    for (int i = 0; i < PURR_CFG_SECTORS; i++) {
        if (fl->read(fl->ctx, sector_addr(fl, i), &copy[i], sizeof(purr_cfg_t)) != 0) {
            return -1;
        }
        ok[i] = purr_cfg_valid(&copy[i]);
    }
    return 0;
}

static int newest(const purr_cfg_t copy[2], const int ok[2])
{
    if (ok[0] && ok[1]) {
        return (copy[1].seq > copy[0].seq) ? 1 : 0;
    }
    if (ok[0]) {
        return 0;
    }
    if (ok[1]) {
        return 1;
    }
    return -1;
}

int purr_cfg_load(const purr_flash_t *fl, purr_cfg_t *out, int *which)
{
    purr_cfg_t copy[2];
    int ok[2];

    if (read_both(fl, copy, ok) != 0) {
        return -1;
    }
    int n = newest(copy, ok);
    if (which) {
        *which = n;
    }
    if (n < 0) {
        purr_cfg_defaults(out);
        return 1;
    }
    *out = copy[n];
    return 0;
}

int purr_cfg_store(const purr_flash_t *fl, purr_cfg_t *cfg)
{
    purr_cfg_t copy[2], verify;
    int ok[2];

    if (cfg->magic == PURR_CFG_VIEW_MAGIC) {
        return -1;      /* a purr_trust_view(): effective values, never to be stored back */
    }
    if (read_both(fl, copy, ok) != 0) {
        return -1;
    }
    int n = newest(copy, ok);
    int target = (n == 0) ? 1 : 0;              /* the other sector, or A if none */
    uint32_t next_seq = (n < 0) ? 1u : copy[n].seq + 1u;

    cfg->magic = PURR_CFG_MAGIC;
    cfg->version = PURR_CFG_VERSION;
    cfg->size = (uint16_t)sizeof(purr_cfg_t);
    cfg->seq = next_seq;
    purr_cfg_seal(cfg);

    uint32_t addr = sector_addr(fl, target);
    if (fl->erase(fl->ctx, addr) != 0) {
        return -1;
    }
    if (fl->write(fl->ctx, addr, cfg, sizeof(purr_cfg_t)) != 0) {
        return -1;
    }
    if (fl->read(fl->ctx, addr, &verify, sizeof(verify)) != 0) {
        return -1;
    }
    if (memcmp(&verify, cfg, sizeof(verify)) != 0) {
        return -1;
    }
    return 0;
}

int purr_cfg_set_flag(purr_cfg_t *cfg, uint32_t flag)
{
    if (cfg->flags & flag) {
        return 0;
    }
    cfg->flags |= flag;
    return 1;
}

int purr_cfg_take_flag(purr_cfg_t *cfg, uint32_t flag)
{
    if (!(cfg->flags & flag)) {
        return 0;
    }
    cfg->flags &= ~flag;
    return 1;
}

/* The bootloader's 12 KB code region is full; the bootloader's linker script (IDF's) puts anything marked .iram1 in the 28 KB loader region instead.
 * The warm-restart helpers are marked so in the bootloader build only (PURR_IN_BOOTLOADER, set in purr_bootloader_component.cmake). */
#ifdef PURR_IN_BOOTLOADER
#define PURR_COLD __attribute__((section(".iram1.purr")))
#else
#define PURR_COLD
#endif

#define HANDOFF_CRC_LEN  (sizeof(purr_handoff_t) - sizeof(uint32_t))

void purr_handoff_make(purr_handoff_t *h, uint8_t boot_state, uint8_t key_id_used,
                       uint8_t flags_used, uint32_t bootloader_version, uint8_t secure_state)
{
    memset(h, 0, sizeof(*h));
    h->magic = PURR_HANDOFF_MAGIC;
    h->version = PURR_HANDOFF_VERSION;
    h->boot_state = boot_state;
    h->key_id_used = key_id_used;
    h->flags_used = flags_used;
    h->bootloader_version = bootloader_version;
    h->secure_state = secure_state;
    h->crc32 = purr_crc32(0, h, HANDOFF_CRC_LEN);
}

void purr_handoff_set_reasons(purr_handoff_t *h, uint16_t reasons)
{
    h->recovery_reasons = reasons;
    h->crc32 = purr_crc32(0, h, HANDOFF_CRC_LEN);
}

int purr_handoff_valid(const purr_handoff_t *h)
{
    return h->magic == PURR_HANDOFF_MAGIC && h->version == PURR_HANDOFF_VERSION &&
           h->crc32 == purr_crc32(0, h, HANDOFF_CRC_LEN);
}

PURR_COLD void purr_handoff_set_warm(purr_handoff_t *h)
{
    h->startflags |= PURR_HOF_WARM;
    h->crc32 = purr_crc32(0, h, HANDOFF_CRC_LEN);
}

#define WARM_CRC_LEN  (sizeof(purr_warm_t) - sizeof(uint32_t))

PURR_COLD void purr_warm_make(purr_warm_t *t, uint8_t slot, uint32_t fingerprint, uint32_t bootloader_version)
{
    memset(t, 0, sizeof(*t));
    t->magic = PURR_WARM_MAGIC;
    t->slot = slot;
    t->fingerprint = fingerprint;
    t->bootloader_version = bootloader_version;
    t->crc32 = purr_crc32(0, t, WARM_CRC_LEN);
}

PURR_COLD int purr_warm_valid(const purr_warm_t *t)
{
    return t->magic == PURR_WARM_MAGIC && t->crc32 == purr_crc32(0, t, WARM_CRC_LEN);
}

PURR_COLD int purr_warm_arm(purr_warm_t *t)
{
    if (!purr_warm_valid(t)) {
        return -1;
    }
    t->armed = 1;
    t->crc32 = purr_crc32(0, t, WARM_CRC_LEN);
    return 0;
}

PURR_COLD int purr_warm_allow(const purr_warm_t *t, const purr_warm_ctx_t *c)
{
    if ((c->cfg_flags & PURR_CFGF_WARM_RESTART) == 0 || c->dev_locked) {
        return 0;                                   /* off, or a device that is never weakened */
    }
    const uint32_t requests = PURR_CFGF_SHOW_MENU | PURR_CFGF_FORCE_RECOVERY | PURR_CFGF_FORCE_LOADER | PURR_CFGF_CONTINUE_INSTALL |
                              PURR_CFGF_IGNORE_ONCE | PURR_CFGF_SECURE_OFF_ONCE;
    if ((c->cfg_flags & requests) != 0) {
        return 0;                                   /* someone asked for the menu, recovery or a looser check: that start is a full one */
    }
    if (!purr_warm_valid(t) || t->armed != 1) {
        return 0;                                   /* no proof of an earlier check, or the OS did not ask for a quick restart */
    }
    if (!c->sw_restart || c->secure_mode == PURR_SECURE_OFF) {
        return 0;                                   /* power-up, brown-out, watchdog, panic button; and in off mode there is nothing to skip */
    }
    if (c->fail_count != 1) {
        return 0;                                   /* the last start never reached healthy */
    }
    if (c->update_state != PURR_UPD_NONE && c->update_state != PURR_UPD_CONFIRMED && c->update_state != PURR_UPD_FAILED) {
        return 0;                                   /* an update is staged, moving or unconfirmed */
    }
    if (t->slot != c->slot || t->fingerprint != c->fingerprint || t->bootloader_version != c->bootloader_version) {
        return 0;                                   /* another slot, or the slot's header or signature changed, or another bootloader */
    }
    return 1;
}
