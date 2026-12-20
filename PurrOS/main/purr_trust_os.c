#include "purr_trust_os.h"

#include <string.h>

#include "esp_partition.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sdkconfig.h"
#if CONFIG_BOOTLOADER_CUSTOM_RESERVE_RTC
#include "bootloader_common.h"
#endif
#include "purr_util.h"

#include "purr_cfgstore.h"
#include "purr_crypto_mbedtls.h"
#include "purr_kernel.h"
#include "purr_keybag.h"

extern const purr_key_t purr_default_keys[];
extern const size_t purr_default_keys_count;

/* The trust of one config, remembered. purr_trust_eval checks the config's signature against every boot key in turn, and a key that did not sign it costs a whole
 * P-256 check (about 280 ms) every time, because only a good check is kept by the verify cache. Every module, driver and app load asks for the trust, so a start with
 * a dozen files paid several seconds for answers that cannot change. The answer is a pure function of the config's bytes (the default keys are constants), so it is
 * kept together with the exact bytes it was computed from and used only when the config read now is byte for byte the same: any change of the config, by anyone,
 * is a different byte string and is evaluated in full. Nothing about it is trusted from flash; it lives in RAM for this start. */
static portMUX_TYPE s_trust_mux = portMUX_INITIALIZER_UNLOCKED;
static purr_cfg_t s_trust_raw;
static purr_trust_t s_trust_val;
static int s_trust_have;

void os_trust(const purr_cfg_t *raw, purr_trust_t *t)
{
    int hit = 0;
    taskENTER_CRITICAL(&s_trust_mux);
    if (s_trust_have && memcmp(&s_trust_raw, raw, sizeof(*raw)) == 0) {
        *t = s_trust_val;
        hit = 1;
    }
    taskEXIT_CRITICAL(&s_trust_mux);
    if (hit) {
        return;
    }
    purr_trust_eval(raw, purr_default_keys, purr_default_keys_count, &purr_crypto_mbedtls, t);
    taskENTER_CRITICAL(&s_trust_mux);
    s_trust_raw = *raw;
    s_trust_val = *t;
    s_trust_have = 1;
    taskEXIT_CRITICAL(&s_trust_mux);
}

void os_cfg_view(const purr_cfg_t *raw, purr_cfg_t *view)
{
    purr_trust_t t;
    os_trust(raw, &t);
    purr_trust_view(raw, &t, view);
}

const char *purr_secure_level_name(purr_secure_level_t l)
{
    switch (l) {
    case PURR_SECURE_LEVEL_GENUINE:     return "GENUINE";
    case PURR_SECURE_LEVEL_DEVELOPMENT: return "DEVELOPMENT";
    default:                            return "UNVERIFIED";
    }
}

void purr_secure_status(purr_secure_status_t *out)
{
    memset(out, 0, sizeof(*out));
    out->key_id = 0xFF;
    out->mode_at_boot = PURR_SECURE_WARN;

    purr_flash_t fl;
    purr_cfg_t cfg;
    purr_trust_t now;
    if (purr_cfgstore_open(&fl) != 0 || purr_cfg_load(&fl, &cfg, NULL) < 0) {
        purr_cfg_defaults(&cfg);
    }
    os_trust(&cfg, &now);
    out->mode_now = now.mode;
    out->dev_now = now.dev;
    out->signed_now = now.signature_ok;

    purr_handoff_t h;
    if (purr_kernel_handoff(&h) == 0) {
        out->have_handoff = 1;
        out->mode_at_boot = PURR_SECST_MODE(h.secure_state) < 3 ? PURR_SECST_MODE(h.secure_state)
                                                                : PURR_SECURE_WARN;
        out->dev_at_boot = (h.secure_state & PURR_SECST_DEV) != 0;
        out->signed_at_boot = (h.secure_state & PURR_SECST_SIGNED) != 0;
        out->key_id = h.key_id_used;
        out->boot_state = h.boot_state;
        out->slot_verified = h.key_id_used != 0xFF && h.boot_state != PURR_BOOT_FAILED_WARNED;
        out->warm_start = (h.startflags & PURR_HOF_WARM) != 0;
    }

    if (out->dev_now || out->dev_at_boot) {
        out->level = PURR_SECURE_LEVEL_DEVELOPMENT;
    } else if (out->have_handoff && out->mode_at_boot == PURR_SECURE_ENFORCE && out->slot_verified) {
        out->level = PURR_SECURE_LEVEL_GENUINE;
    } else {
        out->level = PURR_SECURE_LEVEL_UNVERIFIED;
    }
}

const char *purr_role_label(uint8_t role)
{
    switch (role) {
    case PURR_ROLE_BOOT:      return "PURR OS boot key";
    case PURR_ROLE_SYSTEM:    return "System key";
    case PURR_ROLE_OWNER:     return "Owner key";
    case PURR_ROLE_DEVELOPER: return "Developer key";
    case PURR_ROLE_VENDOR:    return "Vendor key";
    default:                  return "Unknown key";
    }
}

void purr_secure_signer(uint8_t key_id, purr_signer_t *out)
{
    memset(out, 0, sizeof(*out));
    out->key_id = key_id;
    if (key_id == 0xFF) {
        return;
    }
    purr_flash_t fl;
    purr_cfg_t cfg, view;
    if (purr_cfgstore_open(&fl) != 0 || purr_cfg_load(&fl, &cfg, NULL) < 0) {
        purr_cfg_defaults(&cfg);
    }
    os_cfg_view(&cfg, &view);                                     /* signed overrides count, unsigned ones do not */
    static purr_keybag_t bag;                                     /* ~600 bytes: not on the caller's stack */
    purr_keybag_build(&bag, purr_default_keys, purr_default_keys_count, &view);
    const purr_key_t *k = purr_keybag_find(&bag, key_id);
    if (k != NULL) {
        out->known = 1;
        out->role = k->role;
        out->revoked = purr_keybag_is_revoked(&bag, key_id);
    }
}

int purr_secure_dev_locked(void)
{
    purr_flash_t fl;
    purr_cfg_t cfg;
    purr_trust_t t;
    if (purr_cfgstore_open(&fl) != 0 || purr_cfg_load(&fl, &cfg, NULL) < 0) {
        return 0;
    }
    os_trust(&cfg, &t);
    return t.signature_ok && (cfg.trust_flags & PURR_TRUSTF_DEV_LOCKED) != 0;
}

int purr_secure_set_dev(int on)
{
    purr_flash_t fl;
    purr_cfg_t cfg;
    purr_trust_t t;
    if (purr_cfgstore_open(&fl) != 0 || purr_cfg_load(&fl, &cfg, NULL) < 0) {
        return -1;
    }
    os_trust(&cfg, &t);
    if (on && t.signature_ok && (cfg.trust_flags & PURR_TRUSTF_DEV_LOCKED)) {
        return -2;
    }
    if (on) {
        cfg.flags |= PURR_CFGF_DEV_MODE | PURR_CFGF_DEV_RECOVERY;      /* recovery may use a dev server only while developer mode is on */
    } else {
        cfg.flags &= ~(PURR_CFGF_DEV_MODE | PURR_CFGF_DEV_RECOVERY);
    }
    return purr_cfg_store(&fl, &cfg) == 0 ? 0 : -1;
}

int purr_secure_request_reinstall(int force)
{
    purr_flash_t fl;
    purr_cfg_t cfg;
    if (purr_cfgstore_open(&fl) != 0 || purr_cfg_load(&fl, &cfg, NULL) < 0) {
        return -1;
    }
    cfg.flags |= PURR_CFGF_FORCE_LOADER | PURR_CFGF_AUTO_REINSTALL;
    if (force) {
        cfg.flags |= PURR_CFGF_BAD_KERNEL | PURR_CFGF_BAD_KITTENOS;
    }
    return purr_cfg_store(&fl, &cfg) == 0 ? 0 : -1;
}

static int cfg_flag_get(uint32_t flag)
{
    purr_flash_t fl;
    purr_cfg_t cfg;
    if (purr_cfgstore_open(&fl) != 0 || purr_cfg_load(&fl, &cfg, NULL) < 0) {
        return 0;
    }
    return (cfg.flags & flag) != 0;
}

static int cfg_flag_put(uint32_t flag, int on)
{
    purr_flash_t fl;
    purr_cfg_t cfg;
    if (purr_cfgstore_open(&fl) != 0 || purr_cfg_load(&fl, &cfg, NULL) < 0) {
        return -1;
    }
    if (on) {
        cfg.flags |= flag;
    } else {
        cfg.flags &= ~flag;
    }
    return purr_cfg_store(&fl, &cfg) == 0 ? 0 : -1;
}

int purr_boot_fast_get(void) { return cfg_flag_get(PURR_CFGF_FAST_START); }

/* Fast startup is not allowed for now (owner, 2026-11-04): it hid the boot screens and went with start-up trouble. Turning it off always works; turning it on is refused. */
int purr_boot_fast_set(int on) { return on ? -1 : cfg_flag_put(PURR_CFGF_FAST_START, 0); }

/* Clears the flag if a device still has it set (it was turned on before this was disallowed, and a restore keeps it). Called early on every start, so the next
 * start shows the boot screens again. Writes only when the flag is set. */
void purr_boot_fast_clear(void)
{
    if (purr_boot_fast_get() == 1) {
        purr_boot_fast_set(0);
    }
}
int purr_boot_request_menu(void) { return cfg_flag_put(PURR_CFGF_SHOW_MENU, 1); }

/* ---------------------------------------------------------------- warm restart (plan3.md) */

int purr_warm_get(void) { return cfg_flag_get(PURR_CFGF_WARM_RESTART); }

int purr_warm_set(int on)
{
    if (!on) {
        purr_boot_session_invalidate();
        return cfg_flag_put(PURR_CFGF_WARM_RESTART, 0);
    }
    if (purr_secure_dev_locked()) {
        return -2;                                  /* a locked device is never weakened on the device */
    }
    return cfg_flag_put(PURR_CFGF_WARM_RESTART, 1);
}

#if CONFIG_BOOTLOADER_CUSTOM_RESERVE_RTC
static uint8_t *warm_rtc(void)
{
    return bootloader_common_get_rtc_retain_mem()->custom + PURR_WARM_OFFSET;
}

/* The same fingerprint the bootloader takes (purr_slotverify.c): CRC-32 of the first 256 bytes of the slot and of its last 4 KB sector. */
static uint32_t slot_fingerprint(const esp_partition_t *p)
{
    static uint8_t buf[4096];                       /* only the restart path and the settings thread call this */
    if (p == NULL || p->size < sizeof(buf) || esp_partition_read(p, 0, buf, 256) != ESP_OK) {
        return 0;
    }
    uint32_t crc = purr_crc32(0, buf, 256);
    if (esp_partition_read(p, p->size - sizeof(buf), buf, sizeof(buf)) != ESP_OK) {
        return 0;
    }
    crc = purr_crc32(crc, buf, sizeof(buf));
    return crc != 0 ? crc : 1;
}
#endif

void purr_boot_session_invalidate(void)
{
#if CONFIG_BOOTLOADER_CUSTOM_RESERVE_RTC
    memset(warm_rtc(), 0, sizeof(purr_warm_t));
#endif
}

int purr_warm_arm_restart(void)
{
#if CONFIG_BOOTLOADER_CUSTOM_RESERVE_RTC
    if (purr_warm_get() != 1 || purr_secure_dev_locked()) {
        return 0;
    }
    purr_warm_t t;
    memcpy(&t, warm_rtc(), sizeof(t));
    if (!purr_warm_valid(&t) || t.slot != 0) {
        return 0;
    }
    const esp_partition_t *k = esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_OTA_0, NULL);
    if (k == NULL || slot_fingerprint(k) != t.fingerprint) {
        purr_boot_session_invalidate();             /* the slot changed since it was checked: no proof any more */
        return 0;
    }
    if (purr_warm_arm(&t) != 0) {
        return 0;
    }
    memcpy(warm_rtc(), &t, sizeof(t));
    return 1;
#else
    return 0;
#endif
}
