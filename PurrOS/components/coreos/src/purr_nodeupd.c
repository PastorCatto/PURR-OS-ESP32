/* purr_nodeupd.c - see purr_nodeupd.h */
#include "purr_nodeupd.h"

#include <string.h>

#include "purr_util.h"

static int image_of(const purr_image_header_t *h, unsigned subtype)
{
    return h->magic == PURR_IMAGE_MAGIC && h->header_version == PURR_IMAGE_HEADER_VERSION && h->header_size >= sizeof(*h) && h->payload_offset >= h->header_size &&
           h->payload_offset <= 4096u && h->image_type == PURR_IMG_MODULE && PURR_FLAGS_SUBTYPE(h->flags) == subtype;
}

const char *purr_nodeupd_check(const purr_image_header_t *loader, const purr_image_header_t *kernel, uint32_t total, uint32_t slot_room, const char *running)
{
    if (!image_of(loader, PURR_MOD_LOADER) || !image_of(kernel, PURR_MOD_KERNEL)) {
        return "that is not a node update (a system signed for both slots)";
    }
    if (loader->chip_id != kernel->chip_id || loader->payload_size != kernel->payload_size ||
        memcmp(loader->payload_sha256, kernel->payload_sha256, PURR_SHA256_LEN) != 0 || memcmp(loader->version, kernel->version, PURR_VERSION_LEN) != 0) {
        return "its two signatures are not for the same system";
    }
    if (total < PURR_NODEUPD_HDRS || kernel->payload_size != total - PURR_NODEUPD_HDRS || kernel->payload_size == 0) {
        return "its size does not match what was offered";
    }
    if (kernel->payload_size > slot_room) {
        return "it is too big for this node";
    }
    uint32_t next, now;
    if (purr_version_parse(kernel->version, strnlen(kernel->version, PURR_VERSION_LEN), &next) != 0) {
        return "its version cannot be read";
    }
    if (running != NULL && purr_version_parse(running, strnlen(running, PURR_VERSION_LEN), &now) == 0 && next < now) {
        return "it is older than the system running";
    }
    return NULL;
}

int purr_nodeupd_rx_start(purr_nodeupd_rx_t *r, uint32_t total, uint32_t slot_room)
{
    memset(r, 0, sizeof(*r));
    if (total <= PURR_NODEUPD_HDRS || total - PURR_NODEUPD_HDRS > slot_room) {
        return -1;
    }
    r->total = total;
    return 0;
}

int purr_nodeupd_rx_feed(purr_nodeupd_rx_t *r, uint32_t offset, const uint8_t *data, uint32_t n, const uint8_t **payload, uint32_t *payload_off, uint32_t *payload_n)
{
    *payload = NULL;
    *payload_off = 0;
    *payload_n = 0;
    if (r->total == 0 || offset != r->got || n == 0 || n > PURR_NODEUPD_CHUNK || n > r->total - r->got) {
        r->total = 0;
        return -1;
    }
    uint32_t head = 0;
    if (r->got < PURR_NODEUPD_HDRS) {
        head = PURR_NODEUPD_HDRS - r->got;
        head = head < n ? head : n;
        memcpy(r->hdrs + r->got, data, head);
    }
    if (n > head) {
        *payload = data + head;
        *payload_off = r->got + head - PURR_NODEUPD_HDRS;
        *payload_n = n - head;
    }
    r->got += n;
    return 0;
}

int purr_nodeupd_state_ok(const void *buf, uint32_t len)
{
    purr_nodeupd_state_t s;
    if (buf == NULL || len != sizeof(s)) {
        return 0;
    }
    memcpy(&s, buf, sizeof(s));
    return s.magic == PURR_NODEUPD_MAGIC && s.phase >= PURR_NODEUPD_TRIAL && s.phase <= PURR_NODEUPD_ROLLED_BACK && image_of(&s.kernel, PURR_MOD_KERNEL);
}

purr_nodeupd_boot_t purr_nodeupd_boot(uint8_t phase, int on_loader_slot, int kernel_slot_ok, int kernel_slot_is_new)
{
    switch (phase) {
    case PURR_NODEUPD_TRIAL:
        if (on_loader_slot) {
            return PURR_NODEUPD_BOOT_TRIAL;
        }
        /* the move went through and the power went before it was written down: the kernel slot has the new system's own signature */
        return kernel_slot_is_new ? PURR_NODEUPD_BOOT_DONE : PURR_NODEUPD_BOOT_ROLLED_BACK;
    case PURR_NODEUPD_MOVED:
        if (on_loader_slot) {                       /* the kernel slot could not be started: move again once reached, if it really is broken */
            return kernel_slot_ok ? PURR_NODEUPD_BOOT_NOTHING : PURR_NODEUPD_BOOT_TRIAL;
        }
        return PURR_NODEUPD_BOOT_DONE;
    case PURR_NODEUPD_ROLLED_BACK:                   /* kept until the administrator has been told */
        return PURR_NODEUPD_BOOT_ROLLED_BACK;
    default:
        return PURR_NODEUPD_BOOT_NOTHING;
    }
}
