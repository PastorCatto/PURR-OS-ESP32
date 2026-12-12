/* Warm restart (plan3.md): the token and the bootloader's decision. Every "no" must stay a no. */
#include <string.h>

#include "purr_abi.h"
#include "purr_cfg.h"
#include "testkit.h"

static purr_warm_ctx_t good_ctx(uint32_t fp)
{
    purr_warm_ctx_t c;
    memset(&c, 0, sizeof(c));
    c.cfg_flags = PURR_CFGF_WARM_RESTART;
    c.sw_restart = 1;
    c.fail_count = 1;
    c.update_state = PURR_UPD_NONE;
    c.secure_mode = PURR_SECURE_ENFORCE;
    c.slot = 0;
    c.fingerprint = fp;
    c.bootloader_version = 0x00050100u;
    return c;
}

static purr_warm_t armed_token(uint32_t fp)
{
    purr_warm_t t;
    purr_warm_make(&t, 0, fp, 0x00050100u);
    CHECK_EQ(purr_warm_arm(&t), 0);
    return t;
}

static void test_token(void)
{
    purr_warm_t t;
    purr_warm_make(&t, 0, 0x1234u, 7);
    CHECK_EQ(purr_warm_valid(&t), 1);
    CHECK_EQ(t.armed, 0);                         /* fresh tokens are never armed */
    CHECK_EQ(purr_warm_arm(&t), 0);
    CHECK_EQ(t.armed, 1);
    CHECK_EQ(purr_warm_valid(&t), 1);             /* arming reseals */
    t.fingerprint ^= 1;
    CHECK_EQ(purr_warm_valid(&t), 0);             /* any bit flipped breaks the seal */
    CHECK_EQ(purr_warm_arm(&t), -1);              /* and an invalid token cannot be armed */
    memset(&t, 0, sizeof(t));
    CHECK_EQ(purr_warm_valid(&t), 0);             /* cleared memory is no token */
    memset(&t, 0xA5, sizeof(t));
    CHECK_EQ(purr_warm_valid(&t), 0);             /* nor is garbage from a power-up */
}

static void test_allow(void)
{
    purr_warm_t t = armed_token(0xCAFEu);
    purr_warm_ctx_t c = good_ctx(0xCAFEu);
    CHECK_EQ(purr_warm_allow(&t, &c), 1);

    purr_warm_ctx_t x = c;
    x.cfg_flags = 0;                                           CHECK_EQ(purr_warm_allow(&t, &x), 0);   /* toggle off */
    x = c; x.dev_locked = 1;                                   CHECK_EQ(purr_warm_allow(&t, &x), 0);   /* locked device: never */
    x = c; x.sw_restart = 0;                                   CHECK_EQ(purr_warm_allow(&t, &x), 0);   /* power-up, watchdog, ... */
    x = c; x.fail_count = 2;                                   CHECK_EQ(purr_warm_allow(&t, &x), 0);   /* last start never got healthy */
    x = c; x.fail_count = 0;                                   CHECK_EQ(purr_warm_allow(&t, &x), 0);
    x = c; x.secure_mode = PURR_SECURE_OFF;                    CHECK_EQ(purr_warm_allow(&t, &x), 0);
    x = c; x.slot = 1;                                         CHECK_EQ(purr_warm_allow(&t, &x), 0);   /* another slot */
    x = c; x.fingerprint = 0xCAFFu;                            CHECK_EQ(purr_warm_allow(&t, &x), 0);   /* header or signature rewritten */
    x = c; x.bootloader_version = 0x00050000u;                 CHECK_EQ(purr_warm_allow(&t, &x), 0);   /* another bootloader */
    uint8_t blocking[] = {PURR_UPD_STAGED, PURR_UPD_REQUESTED, PURR_UPD_MOVING, PURR_UPD_UNCONFIRMED};
    for (unsigned i = 0; i < sizeof(blocking); i++) {
        x = c; x.update_state = blocking[i];                   CHECK_EQ(purr_warm_allow(&t, &x), 0);   /* an update in flight */
    }
    x = c; x.update_state = PURR_UPD_CONFIRMED;                CHECK_EQ(purr_warm_allow(&t, &x), 1);
    uint32_t oneshot[] = {PURR_CFGF_SHOW_MENU, PURR_CFGF_FORCE_RECOVERY, PURR_CFGF_FORCE_LOADER, PURR_CFGF_CONTINUE_INSTALL,
                          PURR_CFGF_IGNORE_ONCE, PURR_CFGF_SECURE_OFF_ONCE};
    for (unsigned i = 0; i < sizeof(oneshot) / sizeof(oneshot[0]); i++) {
        x = c; x.cfg_flags |= oneshot[i];                      CHECK_EQ(purr_warm_allow(&t, &x), 0);   /* a deliberate request: full check */
    }

    purr_warm_t u;                                             /* not armed: the OS did not ask for a quick restart */
    purr_warm_make(&u, 0, 0xCAFEu, 0x00050100u);
    CHECK_EQ(purr_warm_allow(&u, &c), 0);
    u = t; u.slot = 3;                                         /* tampered without resealing */
    CHECK_EQ(purr_warm_allow(&u, &c), 0);
}

static void test_handoff_flag(void)
{
    purr_handoff_t h;
    purr_handoff_make(&h, PURR_BOOT_UNCHECKED, 0xFF, 0, 0x00050100u, PURR_SECURE_ENFORCE);
    CHECK_EQ(h.startflags, 0);
    purr_handoff_set_warm(&h);
    CHECK_EQ(h.startflags, PURR_HOF_WARM);
    CHECK_EQ(purr_handoff_valid(&h), 1);                       /* resealed */
    h.startflags = 0;
    CHECK_EQ(purr_handoff_valid(&h), 0);                       /* the flag is covered by the CRC */
}

int main(void)
{
    test_token();
    test_allow();
    test_handoff_flag();
    TK_DONE("test_warm");
}
