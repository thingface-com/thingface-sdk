/* Stub for tests/test_file_send.c: the mbedTLS's streaming SHA-256 over the tests' own (tests/sha256.c). */
#ifndef TEST_STUB_MBEDTLS_SHA256_H
#define TEST_STUB_MBEDTLS_SHA256_H
#include <stddef.h>
#include <stdint.h>

#include "../../sha256.h" /* the tests' own, two folders up (this file has its name) */

typedef test_sha256_ctx_t mbedtls_sha256_context;
static inline void mbedtls_sha256_init(mbedtls_sha256_context *c) { test_sha256_init(c); }
static inline void mbedtls_sha256_free(mbedtls_sha256_context *c) { (void)c; }
static inline void mbedtls_sha256_clone(mbedtls_sha256_context *dst, const mbedtls_sha256_context *src) { *dst = *src; }
static inline int mbedtls_sha256_starts(mbedtls_sha256_context *c, int is224)
{
    (void)is224;
    test_sha256_init(c);
    return 0;
}
static inline int mbedtls_sha256_update(mbedtls_sha256_context *c, const unsigned char *in, size_t n)
{
    test_sha256_update(c, in, n);
    return 0;
}
static inline int mbedtls_sha256_finish(mbedtls_sha256_context *c, unsigned char out[32])
{
    test_sha256_final(c, out);
    return 0;
}
#endif
