#pragma once
// SHA-256 on both mbedTLS lines: 4.x (IDF 6) only has the PSA API.

#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <mbedtls/version.h>
#if MBEDTLS_VERSION_MAJOR >= 4
#include <psa/crypto.h>
#else
#include <mbedtls/sha256.h>
#endif

// Hash of a followed by b. On failure returns false and out is not a hash.
inline bool sha256Of(const uint8_t* a, size_t na, const uint8_t* b, size_t nb, uint8_t out[32]) {
#if MBEDTLS_VERSION_MAJOR >= 4
  psa_hash_operation_t op = PSA_HASH_OPERATION_INIT;
  size_t n = 0;
  const bool ok = psa_crypto_init() == PSA_SUCCESS &&
                  psa_hash_setup(&op, PSA_ALG_SHA_256) == PSA_SUCCESS &&
                  psa_hash_update(&op, a, na) == PSA_SUCCESS &&
                  psa_hash_update(&op, b, nb) == PSA_SUCCESS &&
                  psa_hash_finish(&op, out, 32, &n) == PSA_SUCCESS && n == 32;
  if (!ok) psa_hash_abort(&op);
  return ok;
#else
  mbedtls_sha256_context c;
  mbedtls_sha256_init(&c);
  mbedtls_sha256_starts(&c, 0);
  mbedtls_sha256_update(&c, a, na);
  mbedtls_sha256_update(&c, b, nb);
  mbedtls_sha256_finish(&c, out);
  mbedtls_sha256_free(&c);
  return true;
#endif
}
