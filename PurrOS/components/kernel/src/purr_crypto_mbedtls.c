// The app-side P-256 backend for purr_verify (the bootloader uses micro-ecc; this uses
// mbedtls, which the app already links for HTTPS).
#include <string.h>

#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "mbedtls/ecdsa.h"
#include "mbedtls/ecp.h"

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
    xSemaphoreTake(s_lock, portMAX_DELAY);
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

    int64_t t0 = esp_timer_get_time();
    int ok = mbedtls_ecp_point_read_binary(&s_grp, &q, uncompressed, sizeof(uncompressed)) == 0 &&
             mbedtls_mpi_read_binary(&r, sig, PURR_SIG_LEN / 2) == 0 &&
             mbedtls_mpi_read_binary(&s, sig + PURR_SIG_LEN / 2, PURR_SIG_LEN / 2) == 0 &&
             mbedtls_ecdsa_verify(&s_grp, hash, PURR_SHA256_LEN, &q, &r, &s) == 0;

    ESP_LOGI("verify", "P-256 verify %u ms", (unsigned)((esp_timer_get_time() - t0) / 1000));   /* TEMP: boot-time measurement */
    mbedtls_mpi_free(&s);
    mbedtls_mpi_free(&r);
    mbedtls_ecp_point_free(&q);
    xSemaphoreGive(s_lock);
    vTaskDelay(1);
    return ok;
}

const purr_crypto_t purr_crypto_mbedtls = {verify_p256};
