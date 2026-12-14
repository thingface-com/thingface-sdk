#ifndef TEST_P256_H
#define TEST_P256_H

/* P-256 for the tests of the trust orders (F2 T10.3), by OpenSSL 3, as the POSIX port: the crypto HAL's sha256 and
 * verify, and what the tests need to make orders (the vectors' disposable keys, a signature). */

#include <stddef.h>
#include <stdint.h>

int test_p256_sha256(void *ctx, const uint8_t *data, size_t n, uint8_t out[32]);
/* devui_crypto_t.verify: sig NULL checks the point only */
int test_p256_verify(void *ctx, const uint8_t key[65], const uint8_t hash[32], const uint8_t *sig);
/* The vectors' disposable key of a label (gen_vectors.py Key): d = SHA-256("devui.1 vetores: chave descartavel " +
 * label) mod n, and its point. 0 on success. */
int test_p256_vector_key(const char *label, uint8_t d[32], uint8_t pub[65]);
/* ECDSA P-256 over hash with the scalar d, r || s. 0 on success. */
int test_p256_sign(const uint8_t d[32], const uint8_t hash[32], uint8_t sig[64]);
/* The same with the deterministic nonce of RFC 6979 (HMAC-SHA-256), as the ports' sign and gen_vectors.py ecdsa_sign:
 * the vectors' signatures byte for byte (the UNPAIR's, F3 T4.13). 0 on success. */
int test_p256_sign_det(const uint8_t d[32], const uint8_t hash[32], uint8_t sig[64]);

/* The point of the scalar d (32 B, big-endian, below n), uncompressed. 0 on success. */
int test_p256_pub(const uint8_t d[32], uint8_t pub[65]);

#endif
