/* test_nodeupd.c - a node's update over the link (purr_nodeupd.h): the header checks, the stream of the package, the state kept between restarts and what a start does */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "purr_nodeupd.h"
#include "testkit.h"

static purr_image_header_t head(unsigned subtype, const char *ver, uint32_t size, int salt)
{
    purr_image_header_t h;
    memset(&h, 0, sizeof(h));
    h.magic = PURR_IMAGE_MAGIC;
    h.header_version = PURR_IMAGE_HEADER_VERSION;
    h.header_size = sizeof(h);
    h.chip_id = PURR_CHIP_ESP32S3;
    h.image_type = PURR_IMG_MODULE;
    h.flags = (uint16_t)subtype;
    strncpy(h.version, ver, PURR_VERSION_LEN - 1);
    h.payload_offset = sizeof(h);
    h.payload_size = size;
    memset(h.payload_sha256, salt, PURR_SHA256_LEN);
    return h;
}

#define ROOM 0x15F000u

static void test_check(void)
{
    purr_image_header_t l = head(PURR_MOD_LOADER, "1.3.1", 1000, 7), k = head(PURR_MOD_KERNEL, "1.3.1", 1000, 7);
    uint32_t total = PURR_NODEUPD_HDRS + 1000;
    CHECK(purr_nodeupd_check(&l, &k, total, ROOM, "1.3.0") == NULL);
    CHECK(purr_nodeupd_check(&l, &k, total, ROOM, "1.3.1") == NULL);                /* the same version again is allowed */
    CHECK(purr_nodeupd_check(&l, &k, total, ROOM, "1.3.2") != NULL);                /* never older */
    CHECK(purr_nodeupd_check(&l, &k, total, ROOM, NULL) == NULL);
    CHECK(purr_nodeupd_check(&k, &k, total, ROOM, "1.0") != NULL);                  /* two kernel signatures */
    CHECK(purr_nodeupd_check(&l, &l, total, ROOM, "1.0") != NULL);
    CHECK(purr_nodeupd_check(&k, &l, total, ROOM, "1.0") != NULL);                  /* swapped */
    CHECK(purr_nodeupd_check(&l, &k, total + 1, ROOM, "1.0") != NULL);
    CHECK(purr_nodeupd_check(&l, &k, total, 999, "1.0") != NULL);                   /* does not fit the slot */
    purr_image_header_t x = k;
    x.payload_sha256[5] ^= 1;
    CHECK(purr_nodeupd_check(&l, &x, total, ROOM, "1.0") != NULL);                  /* signed for another payload */
    x = k;
    strcpy(x.version, "1.3.9");
    CHECK(purr_nodeupd_check(&l, &x, total, ROOM, "1.0") != NULL);
    x = k;
    x.chip_id = PURR_CHIP_ESP32;
    CHECK(purr_nodeupd_check(&l, &x, total, ROOM, "1.0") != NULL);
    x = k;
    x.image_type = PURR_IMG_APP;
    CHECK(purr_nodeupd_check(&l, &x, total, ROOM, "1.0") != NULL);
    x = k;
    x.payload_offset = 100;                                                         /* inside its own header */
    CHECK(purr_nodeupd_check(&l, &x, total, ROOM, "1.0") != NULL);
    x = k;
    x.magic ^= 1;
    CHECK(purr_nodeupd_check(&l, &x, total, ROOM, "1.0") != NULL);
    purr_image_header_t bad_l = head(PURR_MOD_LOADER, "soon", 1000, 7), bad_k = head(PURR_MOD_KERNEL, "soon", 1000, 7);
    CHECK(purr_nodeupd_check(&bad_l, &bad_k, total, ROOM, "1.0") != NULL);
}

static void test_stream(void)
{
    static uint8_t pkg[PURR_NODEUPD_HDRS + 3000], out[3000];
    for (size_t i = 0; i < sizeof(pkg); i++) {
        pkg[i] = (uint8_t)(i * 7 + 3);
    }
    uint32_t total = sizeof(pkg);
    /* every piece size: the headers and the payload come out whole however the pieces fall */
    for (uint32_t piece = 1; piece <= PURR_NODEUPD_CHUNK; piece += 13) {
        purr_nodeupd_rx_t r;
        CHECK_EQ(purr_nodeupd_rx_start(&r, total, ROOM), 0);
        memset(out, 0, sizeof(out));
        uint32_t written = 0;
        int ok = 1;
        for (uint32_t off = 0; off < total; off += piece) {
            uint32_t n = total - off < piece ? total - off : piece;
            const uint8_t *p;
            uint32_t po, pn;
            ok &= purr_nodeupd_rx_feed(&r, off, pkg + off, n, &p, &po, &pn) == 0;
            if (pn != 0) {
                ok &= r.got >= PURR_NODEUPD_HDRS && po == written && po + pn <= sizeof(out);
                if (ok) {
                    memcpy(out + po, p, pn);
                    written += pn;
                }
            }
        }
        CHECK(ok && purr_nodeupd_rx_complete(&r));
        CHECK(written == sizeof(out) && memcmp(out, pkg + PURR_NODEUPD_HDRS, sizeof(out)) == 0);
        CHECK(memcmp(r.hdrs, pkg, PURR_NODEUPD_HDRS) == 0);
    }
    purr_nodeupd_rx_t r;
    const uint8_t *p;
    uint32_t po, pn;
    CHECK_EQ(purr_nodeupd_rx_start(&r, PURR_NODEUPD_HDRS, ROOM), -1);                /* no payload */
    CHECK_EQ(purr_nodeupd_rx_start(&r, PURR_NODEUPD_HDRS + ROOM + 1, ROOM), -1);     /* too big */
    CHECK_EQ(purr_nodeupd_rx_start(&r, 0xFFFFFFFFu, ROOM), -1);
    CHECK_EQ(purr_nodeupd_rx_feed(&r, 0, pkg, 10, &p, &po, &pn), -1);                /* nothing was started */
    CHECK_EQ(purr_nodeupd_rx_start(&r, total, ROOM), 0);
    CHECK_EQ(purr_nodeupd_rx_feed(&r, 1, pkg, 10, &p, &po, &pn), -1);                /* a gap */
    CHECK_EQ(purr_nodeupd_rx_feed(&r, 0, pkg, 10, &p, &po, &pn), -1);                /* and it stays over */
    CHECK_EQ(purr_nodeupd_rx_start(&r, total, ROOM), 0);
    CHECK_EQ(purr_nodeupd_rx_feed(&r, 0, pkg, PURR_NODEUPD_CHUNK + 1, &p, &po, &pn), -1);
    CHECK_EQ(purr_nodeupd_rx_start(&r, total, ROOM), 0);
    CHECK_EQ(purr_nodeupd_rx_feed(&r, 0, pkg, 0, &p, &po, &pn), -1);
    CHECK_EQ(purr_nodeupd_rx_start(&r, PURR_NODEUPD_HDRS + 5, ROOM), 0);
    CHECK_EQ(purr_nodeupd_rx_feed(&r, 0, pkg, PURR_NODEUPD_HDRS + 6, &p, &po, &pn), -1);      /* past the end */
    CHECK(!purr_nodeupd_rx_complete(&r));
}

static void test_state_and_boot(void)
{
    purr_nodeupd_state_t s;
    memset(&s, 0, sizeof(s));
    s.magic = PURR_NODEUPD_MAGIC;
    s.phase = PURR_NODEUPD_TRIAL;
    s.kernel = head(PURR_MOD_KERNEL, "1.3.1", 100, 1);
    CHECK(purr_nodeupd_state_ok(&s, sizeof(s)));
    CHECK(!purr_nodeupd_state_ok(&s, sizeof(s) - 1));
    CHECK(!purr_nodeupd_state_ok(NULL, sizeof(s)));
    s.phase = 0;
    CHECK(!purr_nodeupd_state_ok(&s, sizeof(s)));
    s.phase = 4;
    CHECK(!purr_nodeupd_state_ok(&s, sizeof(s)));
    s.phase = PURR_NODEUPD_MOVED;
    s.kernel = head(PURR_MOD_LOADER, "1.3.1", 100, 1);
    CHECK(!purr_nodeupd_state_ok(&s, sizeof(s)));                                   /* only a kernel signature is moved */
    s.kernel = head(PURR_MOD_KERNEL, "1.3.1", 100, 1);
    s.magic = 0;
    CHECK(!purr_nodeupd_state_ok(&s, sizeof(s)));

    CHECK_EQ(purr_nodeupd_boot(PURR_NODEUPD_TRIAL, 1, 1, 0), PURR_NODEUPD_BOOT_TRIAL);
    CHECK_EQ(purr_nodeupd_boot(PURR_NODEUPD_TRIAL, 1, 0, 0), PURR_NODEUPD_BOOT_TRIAL);
    CHECK_EQ(purr_nodeupd_boot(PURR_NODEUPD_TRIAL, 0, 1, 0), PURR_NODEUPD_BOOT_ROLLED_BACK);
    CHECK_EQ(purr_nodeupd_boot(PURR_NODEUPD_TRIAL, 0, 1, 1), PURR_NODEUPD_BOOT_DONE);        /* moved, not yet written down */
    CHECK_EQ(purr_nodeupd_boot(PURR_NODEUPD_MOVED, 0, 1, 0), PURR_NODEUPD_BOOT_DONE);
    CHECK_EQ(purr_nodeupd_boot(PURR_NODEUPD_MOVED, 1, 1, 0), PURR_NODEUPD_BOOT_NOTHING);
    CHECK_EQ(purr_nodeupd_boot(PURR_NODEUPD_MOVED, 1, 0, 0), PURR_NODEUPD_BOOT_TRIAL); /* the move was cut short: do it again once reached */
    CHECK_EQ(purr_nodeupd_boot(PURR_NODEUPD_ROLLED_BACK, 0, 1, 0), PURR_NODEUPD_BOOT_ROLLED_BACK); /* until it has been reported */
    CHECK_EQ(purr_nodeupd_boot(0, 1, 1, 0), PURR_NODEUPD_BOOT_NOTHING);
}

int main(void)
{
    test_check();
    test_stream();
    test_state_and_boot();
    TK_DONE("test_nodeupd");
}
