// The app-side P-256 backend for purr_verify (the bootloader uses micro-ecc; this uses
// mbedtls, which the app already links for HTTPS).
#include <string.h>

#include <stdlib.h>

#include "esp_app_desc.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "mbedtls/ecdsa.h"
#include "mbedtls/ecp.h"
#include "mbedtls/sha256.h"

#include "purr_verify.h"

/* Every signed file (module, driver, app, kernel image) costs one verify at start, so this is most of the boot time. Two things keep it short:
 *  - the curve group is loaded ONCE and kept. mbedtls builds the comb table of the generator point inside the group the first time it is used (fixed-point
 *    optimisation); a group loaded per call threw that table away every time, which is about half of a verify. The table is built by the first verify and
 *    written into the group, so the group is guarded by a mutex (verifies come from the boot sequence, the app manager and the Store at once).
 *  - the task gives the CPU back for one tick afterwards: a verify is one long computation, and a boot that verifies a dozen files in a row never let the
 *    idle task feed the task watchdog (it tripped twice in every start). */
static portMUX_TYPE s_init_mux = portMUX_INITIALIZER_UNLOCKED;
static mbedtls_ecp_group s_grp;
static int s_grp_ready;
static SemaphoreHandle_t s_lock;


/* The verify cache (plan3.md, "The verify cache"). Only the first start after a wipe or an update pays for every signature; later restarts skip the P-256 maths for
 * a file whose (key, digest, signature) triple was already proven good. What it remembers: the first 16 bytes of SHA-256(device mac | build id | pub | hash | sig).
 * The payload hash, the key lookup, revocation, role and floor checks all still run (they happen before verify_p256 is called); only this one function is memoised.
 * It is trusted only when the previous start reached "healthy": the table is marked unusable the moment it is read and marked good again by
 * purr_verify_cache_commit() (called from purr_mark_boot_healthy). A start that fails leaves it unusable, so the next start checks everything again, and a new
 * kernel changes every digest. A DEV_LOCKED device never uses it (purr_verify_cache_allowed). A device without secure-boot hardware cannot defend a cache against
 * someone who can write its flash; that attacker could equally rewrite the config the checks read. */
#define VC_MAX 64
#define VC_LEN 16
static uint8_t (*s_vc)[VC_LEN];          /* the table, in PSRAM */
static uint8_t s_vc_use[VC_MAX];         /* 1 = hit or added this start (only these are saved) */
static int s_vc_n, s_vc_state;           /* state: 0 untried, 1 on, 2 loading, -1 off for this start */
static unsigned s_vc_hit, s_vc_miss;
static uint8_t s_vc_salt[14];

__attribute__((weak)) int purr_verify_cache_allowed(void) { return 1; }

/* Called by the one caller that claimed state 2 (loading), WITHOUT the verify lock: the hook asks whether the device is locked, which reads a signed file and so
 * calls verify_p256 again; verifies that arrive meanwhile (state 2) just run in full. State becomes 1 only when the table is ready. */
static void vc_load(int allowed)
{
    s_vc_state = -1;
    if (!allowed) {
        return;
    }
    esp_err_t e = nvs_flash_init();
    if (e != ESP_OK && e != ESP_ERR_NVS_NO_FREE_PAGES) {
        return;
    }
    s_vc = malloc(VC_MAX * VC_LEN);
    if (s_vc == NULL) {
        return;
    }
    esp_read_mac(s_vc_salt, ESP_MAC_WIFI_STA);
    memcpy(s_vc_salt + 6, esp_app_get_description()->app_elf_sha256, 8);
    nvs_handle_t h;
    if (nvs_open("purrvc", NVS_READWRITE, &h) != ESP_OK) {
        return;
    }
    uint8_t ok = 0;
    size_t len = VC_MAX * VC_LEN;
    if (nvs_get_u8(h, "ok", &ok) == ESP_OK && ok == 1 && nvs_get_blob(h, "tab", s_vc, &len) == ESP_OK && len % VC_LEN == 0) {
        s_vc_n = (int)(len / VC_LEN);
    }
    nvs_set_u8(h, "ok", 0);                   /* unusable until this start reaches healthy */
    nvs_commit(h);
    nvs_close(h);
    s_vc_state = 1;
}

static void vc_digest(const uint8_t *pub, const uint8_t *hash, const uint8_t *sig, uint8_t out[VC_LEN])
{
    uint8_t d[32];
    mbedtls_sha256_context c;
    mbedtls_sha256_init(&c);
    mbedtls_sha256_starts(&c, 0);
    mbedtls_sha256_update(&c, s_vc_salt, sizeof(s_vc_salt));
    mbedtls_sha256_update(&c, pub, PURR_PUBKEY_LEN);
    mbedtls_sha256_update(&c, hash, PURR_SHA256_LEN);
    mbedtls_sha256_update(&c, sig, PURR_SIG_LEN);
    mbedtls_sha256_finish(&c, d);
    mbedtls_sha256_free(&c);
    memcpy(out, d, VC_LEN);
}

static int vc_find(const uint8_t d[VC_LEN])
{
    for (int i = 0; i < s_vc_n; i++) {
        if (memcmp(s_vc[i], d, VC_LEN) == 0) {
            return i;
        }
    }
    return -1;
}

void purr_verify_cache_commit(void)
{
    if (s_vc_state != 1) {
        return;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    uint8_t keep[VC_MAX][VC_LEN];
    int n = 0;
    for (int i = 0; i < s_vc_n; i++) {
        if (s_vc_use[i]) {
            memcpy(keep[n++], s_vc[i], VC_LEN);
        }
    }
    nvs_handle_t h;
    if (n > 0 && nvs_open("purrvc", NVS_READWRITE, &h) == ESP_OK) {
        if (nvs_set_blob(h, "tab", keep, (size_t)n * VC_LEN) == ESP_OK && nvs_set_u8(h, "ok", 1) == ESP_OK) {
            nvs_commit(h);
        }
        nvs_close(h);
    }
    ESP_LOGI("verify", "cache: %u checked from cache, %u fully verified, %d saved", s_vc_hit, s_vc_miss, n);
    xSemaphoreGive(s_lock);
}

void purr_verify_cache_clear(void)
{
    nvs_handle_t h;
    if (nvs_flash_init() == ESP_OK && nvs_open("purrvc", NVS_READWRITE, &h) == ESP_OK) {
        nvs_erase_all(h);
        nvs_commit(h);
        nvs_close(h);
    }
}

void purr_verify_cache_stats(unsigned *hits, unsigned *checked, int *state)
{
    *hits = s_vc_hit;
    *checked = s_vc_miss;
    *state = s_vc_state;
}

static int verify_p256(const uint8_t pub[PURR_PUBKEY_LEN], const uint8_t hash[PURR_SHA256_LEN],
                       const uint8_t sig[PURR_SIG_LEN])
{
    if (s_lock == NULL) {
        SemaphoreHandle_t m = xSemaphoreCreateMutex();
        taskENTER_CRITICAL(&s_init_mux);
        if (s_lock == NULL) {
            s_lock = m;
            m = NULL;
        }
        taskEXIT_CRITICAL(&s_init_mux);
        if (m != NULL) {
            vSemaphoreDelete(m);
        }
        if (s_lock == NULL) {
            return 0;
        }
    }
    if (s_vc_state == 0) {
        int claim;
        taskENTER_CRITICAL(&s_init_mux);
        claim = s_vc_state == 0;
        if (claim) {
            s_vc_state = 2;
        }
        taskEXIT_CRITICAL(&s_init_mux);
        if (claim) {
            vc_load(purr_verify_cache_allowed());
        }
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    uint8_t vd[VC_LEN];
    if (s_vc_state == 1) {
        vc_digest(pub, hash, sig, vd);
        int hit = vc_find(vd);
        if (hit >= 0) {
            s_vc_use[hit] = 1;
            s_vc_hit++;
            xSemaphoreGive(s_lock);
            return 1;
        }
    }
    if (!s_grp_ready) {
        mbedtls_ecp_group_init(&s_grp);
        if (mbedtls_ecp_group_load(&s_grp, MBEDTLS_ECP_DP_SECP256R1) != 0) {
            mbedtls_ecp_group_free(&s_grp);
            xSemaphoreGive(s_lock);
            return 0;
        }
        s_grp_ready = 1;
    }

    mbedtls_ecp_point q;
    mbedtls_mpi r, s;
    mbedtls_ecp_point_init(&q);
    mbedtls_mpi_init(&r);
    mbedtls_mpi_init(&s);

    uint8_t uncompressed[1 + PURR_PUBKEY_LEN];
    uncompressed[0] = 0x04;                        /* the uncompressed point marker */
    memcpy(uncompressed + 1, pub, PURR_PUBKEY_LEN);

    int ok = mbedtls_ecp_point_read_binary(&s_grp, &q, uncompressed, sizeof(uncompressed)) == 0 &&
             mbedtls_mpi_read_binary(&r, sig, PURR_SIG_LEN / 2) == 0 &&
             mbedtls_mpi_read_binary(&s, sig + PURR_SIG_LEN / 2, PURR_SIG_LEN / 2) == 0 &&
             mbedtls_ecdsa_verify(&s_grp, hash, PURR_SHA256_LEN, &q, &r, &s) == 0;

    if (ok) {
        s_vc_miss++;
        if (s_vc_state == 1 && s_vc_n < VC_MAX) {
            memcpy(s_vc[s_vc_n], vd, VC_LEN);
            s_vc_use[s_vc_n++] = 1;
        }
    }
    mbedtls_mpi_free(&s);
    mbedtls_mpi_free(&r);
    mbedtls_ecp_point_free(&q);
    xSemaphoreGive(s_lock);
    vTaskDelay(1);
    return ok;
}

const purr_crypto_t purr_crypto_mbedtls = {verify_p256};
