// Verifies the signature trailer of an app slot (bootloader/SPEC.md section 3.1).
#ifndef PURR_SLOTVERIFY_H
#define PURR_SLOTVERIFY_H

#include <stdbool.h>
#include <stdint.h>

#include "bootloader_utility.h"

#include "purr_cfg.h"
#include "purr_verify.h"

// Which app slot a partition is. Decides what it is allowed to hold.
typedef enum {
    PURR_SLOT_KERNEL,     // PURR_IMG_MODULE / PURR_MOD_KERNEL
    PURR_SLOT_KITTENOS,   // PURR_IMG_RECOVERY
    PURR_SLOT_LOADER,     // PURR_IMG_MODULE / PURR_MOD_LOADER
} purr_slot_kind_t;

typedef struct {
    bool                 verified;
    purr_verify_result_t result;     // PURR_V_OK exactly when verified
    uint8_t              key_id;     // the key that signed it; meaningful when verified
} purr_slot_verdict_t;

// Reads the trailer from the last sector of the partition and verifies the image in front of
// it against the key bag (compiled-in defaults plus any overrides in cfg). Uses only the plain
// flash reader, never bootloader_mmap(), so it may run at any point in the boot.
void purr_slot_verify(const esp_partition_pos_t *pos, purr_slot_kind_t kind,
                      const purr_cfg_t *cfg, purr_slot_verdict_t *out);

// A CRC-32 of the first 256 bytes of the partition and of its last 4 KB sector (the image header and the signature trailer), read now. The
// warm-restart token (purr_warm_t) records it when a slot passes the full check; a slot whose header or signature was rewritten since gives
// another value. 0 means a read failed (never a valid fingerprint).
uint32_t purr_slot_fingerprint(const esp_partition_pos_t *pos);

#endif
