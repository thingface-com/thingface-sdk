#ifndef TEST_SHA256_H
#define TEST_SHA256_H

#include <stddef.h>
#include <stdint.h>

void test_sha256(const uint8_t *data, size_t n, uint8_t out[32]);

/* The same, a piece at a time (the firmware's stream, P87). */
typedef struct {
    uint32_t h[8];
    uint8_t buf[64];
    size_t fill;
    uint64_t len;
} test_sha256_ctx_t;
void test_sha256_init(test_sha256_ctx_t *c);
void test_sha256_update(test_sha256_ctx_t *c, const uint8_t *data, size_t n);
void test_sha256_final(test_sha256_ctx_t *c, uint8_t out[32]);

#endif
