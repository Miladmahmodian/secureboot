/*
 * Known-answer tests for the two primitives behind image_verify_crypto():
 *   - SHA-256 against FIPS 180-4 / NIST vectors
 *   - Ed25519 verification (Monocypher) against RFC 8032 section 7.1 vectors
 * Exit code is non-zero if any check fails.
 */
#include <stdio.h>
#include <string.h>

#include "sha256.h"
#include "monocypher-ed25519.h"

static int g_fail = 0;

#define CHECK(cond)                                                         \
    do {                                                                    \
        if (!(cond)) {                                                      \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            g_fail++;                                                       \
        }                                                                   \
    } while (0)

static int unhex(const char *hex, uint8_t *out, size_t max)
{
    size_t n = strlen(hex) / 2;
    if (n > max) {
        return -1;
    }
    for (size_t i = 0; i < n; i++) {
        unsigned v;
        if (sscanf(hex + 2 * i, "%2x", &v) != 1) {
            return -1;
        }
        out[i] = (uint8_t)v;
    }
    return (int)n;
}

static void check_sha(const char *msg, size_t repeat, const char *want_hex)
{
    uint8_t want[32], got[32];
    sha256_ctx c;

    CHECK(unhex(want_hex, want, sizeof want) == 32);
    sha256_init(&c);
    for (size_t i = 0; i < repeat; i++) {
        sha256_update(&c, msg, strlen(msg));
    }
    sha256_final(&c, got);
    CHECK(memcmp(got, want, 32) == 0);
}

static void test_sha256(void)
{
    check_sha("", 1, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    check_sha("abc", 1, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    check_sha("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq", 1,
              "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
    check_sha("a", 1000000,
              "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");

    /* one-shot == byte-at-a-time, around the 55/56/64-byte padding boundaries */
    uint8_t data[300];
    for (size_t i = 0; i < sizeof data; i++) {
        data[i] = (uint8_t)(i * 31 + 7);
    }
    for (size_t len = 0; len <= sizeof data; len++) {
        uint8_t a[32], b[32];
        sha256_ctx c;
        sha256(data, len, a);
        sha256_init(&c);
        for (size_t i = 0; i < len; i++) {
            sha256_update(&c, data + i, 1);
        }
        sha256_final(&c, b);
        CHECK(memcmp(a, b, 32) == 0);
    }
}

typedef struct { const char *pk, *msg, *sig; } ed_vec;

static void test_ed25519(void)
{
    static const ed_vec v[] = {
        { "d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a", "",
          "e5564300c360ac729086e2cc806e828a84877f1eb8e5d974d873e065224901555fb8821590a33bacc61e39701cf9b46bd25bf5f0595bbe24655141438e7a100b" },
        { "3d4017c3e843895a92b70aa74d1b7ebc9c982ccf2ec4968cc0cd55f12af4660c", "72",
          "92a009a9f0d4cab8720e820b5f642540a2b27b5416503f8fb3762223ebdb69da085ac1e43e15996e458f3613d0f11d8c387b2eaeb4302aeeb00d291612bb0c00" },
        { "fc51cd8e6218a1a38da47ed00230f0580816ed13ba3303ac5deb911548908025", "af82",
          "6291d657deec24024827e69c3abe01a30ce548a284743a445e3680d7db5ac3ac18ff9b538d16f290ae67f760984dc6594a7c15e9716ed28dc027beceea1ec40a" },
    };

    for (size_t i = 0; i < sizeof v / sizeof v[0]; i++) {
        uint8_t pk[32], sig[64], msg[8];
        int mlen = unhex(v[i].msg, msg, sizeof msg);
        CHECK(unhex(v[i].pk, pk, sizeof pk) == 32);
        CHECK(unhex(v[i].sig, sig, sizeof sig) == 64);
        CHECK(mlen >= 0);

        CHECK(crypto_ed25519_check(sig, pk, msg, (size_t)mlen) == 0);       /* valid */

        uint8_t bad[64];
        memcpy(bad, sig, 64);
        bad[0] ^= 1;                                                        /* R */
        CHECK(crypto_ed25519_check(bad, pk, msg, (size_t)mlen) != 0);
        memcpy(bad, sig, 64);
        bad[63] ^= 1;                                                       /* S */
        CHECK(crypto_ed25519_check(bad, pk, msg, (size_t)mlen) != 0);

        if (mlen > 0) {
            uint8_t other[8];
            memcpy(other, msg, (size_t)mlen);
            other[0] ^= 1;                                                  /* message */
            CHECK(crypto_ed25519_check(sig, pk, other, (size_t)mlen) != 0);
        }
        uint8_t other_pk[32];
        memcpy(other_pk, pk, 32);
        other_pk[1] ^= 1;                                                   /* wrong key */
        CHECK(crypto_ed25519_check(sig, other_pk, msg, (size_t)mlen) != 0);
    }
}

int main(void)
{
    test_sha256();
    test_ed25519();
    if (g_fail != 0) {
        fprintf(stderr, "%d check(s) failed\n", g_fail);
        return 1;
    }
    printf("all crypto tests passed\n");
    return 0;
}
