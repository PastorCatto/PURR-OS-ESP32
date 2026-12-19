#ifndef PURR_CRYPTO_MBEDTLS_H
#define PURR_CRYPTO_MBEDTLS_H

#include "purr_verify.h"

extern const purr_crypto_t purr_crypto_mbedtls;

/* The verify cache (see purr_crypto_mbedtls.c). commit is called once a start reached healthy; allowed is a weak hook the firmware overrides (a DEV_LOCKED device says no). */
int purr_verify_cache_allowed(void);
void purr_verify_cache_commit(void);
void purr_verify_cache_clear(void);
void purr_verify_cache_stats(unsigned *hits, unsigned *checked, int *state);

#endif
