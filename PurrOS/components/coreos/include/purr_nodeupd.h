/* purr_nodeupd.h - a node takes a new system from its administrator over the proximity link, without ever writing the slot it runs from (plan9.md "Node updates").
 *
 * The package is [loader header][kernel header][payload]: both headers are signed and name the same payload. The node writes the payload into its empty loader slot
 * with the loader header, then restarts into it once (the trial). When the administrator's paired device has a session with the new system, the new system copies
 * itself into the kernel slot with the kernel header and restarts there. A new system that does not start, or that nobody reaches in PURR_NODEUPD_TRIAL_MS, is
 * left by the next restart: the old one in the kernel slot was not touched.
 *
 * Pure: the header checks, the stream of the package and what to do at a start. The kernel (purr_node_update.c) does the flash, the files and the link. The frames are
 * those of purr_share.h with PURR_SHARE_KIND_SYSTEM, in pieces of at most PURR_NODEUPD_CHUNK bytes (a node's link driver takes messages up to 512 bytes). */
#ifndef PURR_NODEUPD_H
#define PURR_NODEUPD_H

#include <stdint.h>

#include "purr_abi.h"

#define PURR_NODEUPD_HDRS       ((uint32_t)(2u * sizeof(purr_image_header_t)))
#define PURR_NODEUPD_CHUNK      400u
#define PURR_NODEUPD_TRIAL_MS   (10u * 60u * 1000u)

/* NULL when the two headers make an update this node can take, otherwise why not (said to the sender). total: the whole package; slot_room: the loader slot's room for a
 * payload; running: the running system's version. The signatures are checked later, against the payload as written. */
const char *purr_nodeupd_check(const purr_image_header_t *loader, const purr_image_header_t *kernel, uint32_t total, uint32_t slot_room, const char *running);

typedef struct {
    uint32_t total;                     /* from the offer */
    uint32_t got;
    uint8_t hdrs[PURR_NODEUPD_HDRS];    /* the two headers, as they came */
} purr_nodeupd_rx_t;

/* 0, or -1: total is not a package size (no payload, or more than the headers and slot_room). */
int purr_nodeupd_rx_start(purr_nodeupd_rx_t *r, uint32_t total, uint32_t slot_room);

/* The next bytes of the package (offset must be what has come). The header bytes are kept in r->hdrs; the payload bytes, if any, are given back to be written at
 * *payload_off of the slot. Check the headers before writing the first payload byte (they are complete whenever *payload_n is not 0). 0, or -1: out of order, past the
 * end, or an impossible size: the transfer is over. */
int purr_nodeupd_rx_feed(purr_nodeupd_rx_t *r, uint32_t offset, const uint8_t *data, uint32_t n, const uint8_t **payload, uint32_t *payload_off, uint32_t *payload_n);

static inline int purr_nodeupd_rx_complete(const purr_nodeupd_rx_t *r)
{
    return r->total != 0 && r->got == r->total;
}

/* What the node keeps about an update between restarts (/etc/node-update). */
#define PURR_NODEUPD_MAGIC 0x31554e50u  /* "PNU1" */

typedef enum {
    PURR_NODEUPD_TRIAL = 1,             /* in the loader slot, not yet confirmed */
    PURR_NODEUPD_MOVED = 2,             /* copied into the kernel slot */
    PURR_NODEUPD_ROLLED_BACK = 3,       /* the trial was not confirmed: the old system runs; kept to be told to the administrator */
} purr_nodeupd_phase_t;

typedef struct {
    uint32_t magic;
    uint8_t phase;                      /* purr_nodeupd_phase_t */
    uint8_t tries;                      /* moves that failed */
    uint8_t zero[2];
    purr_image_header_t kernel;         /* the kernel slot's signature trailer for the move */
} __attribute__((packed)) purr_nodeupd_state_t;

/* 1 when buf holds a whole, well formed state. */
int purr_nodeupd_state_ok(const void *buf, uint32_t len);

typedef enum {
    PURR_NODEUPD_BOOT_NOTHING = 0,
    PURR_NODEUPD_BOOT_TRIAL,            /* on the loader slot: wait for the administrator, then move */
    PURR_NODEUPD_BOOT_ROLLED_BACK,      /* the old system is back: mark it so */
    PURR_NODEUPD_BOOT_DONE,             /* the new system runs from the kernel slot: forget the update */
} purr_nodeupd_boot_t;

/* What a start has to do, from the state's phase, the slot it runs from, and whether the kernel slot verifies (asked only when it matters). */
purr_nodeupd_boot_t purr_nodeupd_boot(uint8_t phase, int on_loader_slot, int kernel_slot_ok, int kernel_slot_is_new);

#endif
