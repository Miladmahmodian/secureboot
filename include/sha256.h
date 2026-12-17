#ifndef SHA256_H
#define SHA256_H

#include <stddef.h>
#include <stdint.h>

/* SHA-256 (FIPS 180-4). Verified against the NIST vectors in tests/test_crypto.c. */

typedef struct {
    uint32_t h[8];
    uint64_t total;          /* bytes hashed so far */
    uint8_t  block[64];
    size_t   used;
} sha256_ctx;

void sha256_init(sha256_ctx *c);
void sha256_update(sha256_ctx *c, const void *data, size_t len);
void sha256_final(sha256_ctx *c, uint8_t out[32]);

void sha256(const void *data, size_t len, uint8_t out[32]);

#endif
