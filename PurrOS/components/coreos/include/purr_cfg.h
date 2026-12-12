/*
 * purr_cfg.h - purrcfg access (bootloader/SPEC.md section 5).
 *
 * Two 4 KB sectors hold A/B copies of purr_cfg_t. The newest copy with a valid
 * CRC wins. A store writes the other sector, so a power cut at any point
 * leaves either the old copy or the new one, never neither.
 *
 * Flash access is abstract so the same code runs on the device and on the PC.
 */
#ifndef PURR_CFG_H
#define PURR_CFG_H

#include <stdint.h>

#include "purr_abi.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    /* All return 0 on success, nonzero on error. */
    int (*read)(void *ctx, uint32_t addr, void *buf, uint32_t len);
    int (*erase)(void *ctx, uint32_t addr);    /* erase the 4 KB sector at addr */
    int (*write)(void *ctx, uint32_t addr, const void *buf, uint32_t len);
    void *ctx;
    uint32_t base;                             /* address of sector A, B follows */
} purr_flash_t;

/* Fill in defaults: valid header, secure_mode = warn, everything else zero. */
void purr_cfg_defaults(purr_cfg_t *cfg);

/* Set the CRC over the struct. */
void purr_cfg_seal(purr_cfg_t *cfg);

/* Magic, version, size and CRC are all good. */
int purr_cfg_valid(const purr_cfg_t *cfg);

/*
 * Load the newest valid copy. Returns 0 if one was found, 1 if neither was
 * valid and defaults were filled in, -1 on a read error. If which is not NULL
 * it receives the sector index (0 or 1) of the copy used, or -1 for defaults.
 */
int purr_cfg_load(const purr_flash_t *fl, purr_cfg_t *out, int *which);

/*
 * Store cfg into the sector that does not hold the newest copy. Sets seq to
 * one more than the newest copy's, seals the CRC, writes, and reads back to
 * check. Returns 0 on success, -1 on any error (the old copy is untouched).
 */
int purr_cfg_store(const purr_flash_t *fl, purr_cfg_t *cfg);

/*
 * One-shot flags (PURR_CFGF_*). Both return nonzero if the change was made, zero if the
 * flag was already in that state. Neither writes flash: the caller stores afterwards.
 */
int purr_cfg_set_flag(purr_cfg_t *cfg, uint32_t flag);
int purr_cfg_take_flag(purr_cfg_t *cfg, uint32_t flag);   /* clears it, and says it was set */

/*
 * Bootloader handoff (bootloader/SPEC.md section 7). make fills and seals one; valid says
 * whether a block of RTC memory holds a real one (magic, version, CRC). valid returns 1 or 0.
 */
void purr_handoff_make(purr_handoff_t *h, uint8_t boot_state, uint8_t key_id_used,
                       uint8_t flags_used, uint32_t bootloader_version, uint8_t secure_state);
int purr_handoff_valid(const purr_handoff_t *h);
/* Adds the recovery reasons (PURR_RR_*) to a made handoff and seals it again. */
void purr_handoff_set_reasons(purr_handoff_t *h, uint16_t reasons);
/* Marks a made handoff as a start that skipped the check (PURR_HOF_WARM) and seals it again. */
void purr_handoff_set_warm(purr_handoff_t *h);

/*
 * Warm restart (plan3.md, "Restart without a check"). A token (purr_warm_t) says "this slot was checked in full earlier in this power-up".
 * purr_warm_make seals a fresh, unarmed one; purr_warm_valid checks magic and CRC; purr_warm_arm arms a valid one (0 done, -1 not valid).
 * purr_warm_allow is the bootloader's whole decision, true only if EVERY condition holds (see the code for the list); it never says yes to a
 * device that locks development mode, or when the toggle is off, and any doubt means a full check.
 */
void purr_warm_make(purr_warm_t *t, uint8_t slot, uint32_t fingerprint, uint32_t bootloader_version);
int purr_warm_valid(const purr_warm_t *t);
int purr_warm_arm(purr_warm_t *t);
typedef struct {
    uint32_t cfg_flags;              /* purrcfg flags as read (the view is not needed: the lock is the next field) */
    int      dev_locked;             /* the SIGNED trust block locks development mode */
    int      sw_restart;             /* the chip's reset reason is a software restart */
    uint32_t fail_count;             /* boot_fail_count after this start's increment: 1 means the last start reached healthy */
    uint8_t  update_state;           /* PURR_UPD_* */
    int      secure_mode;            /* PURR_SECURE_* in force for this start */
    int      slot;                   /* the slot about to start */
    uint32_t fingerprint;            /* of that slot, read from flash now */
    uint32_t bootloader_version;     /* this bootloader */
} purr_warm_ctx_t;
int purr_warm_allow(const purr_warm_t *t, const purr_warm_ctx_t *c);

#ifdef __cplusplus
}
#endif

#endif /* PURR_CFG_H */
