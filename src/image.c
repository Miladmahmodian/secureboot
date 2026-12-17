#include "image.h"

#include <string.h>

#include "le.h"
#include "sha256.h"
#include "monocypher-ed25519.h"

/* Trusted public key: injected at build time, never taken from an image.
 * make PUBKEY=path/to/header.h swaps it (see Makefile). */
#ifndef FG_PUBKEY_HEADER
#define FG_PUBKEY_HEADER "pubkey.h"
#endif
#include FG_PUBKEY_HEADER

static const uint8_t TRUSTED_PUBKEY[32] = FG_PUBKEY_INIT;

/* Board ID: "FG-GW-001" zero padded; all 16 bytes are compared. */
static const uint8_t EXPECTED_BOARD_ID[16] = "FG-GW-001";

uint32_t image_peek_payload_size(const uint8_t *header)
{
    return le_rd32(header + IMG_OFF_PAYLOAD_SIZE);
}

/* Payload descriptor: "FGFW" | version | sample_step | health_ok (4 x 4 bytes) */
img_err_t image_parse_descriptor(const uint8_t *desc, uint32_t version,
                                 uint32_t *step, uint32_t *health)
{
    if (memcmp(desc, "FGFW", 4) != 0 || le_rd32(desc + 4) != version) {
        return IMG_ERR_DESCRIPTOR;
    }
    uint32_t s = le_rd32(desc + 8);
    uint32_t h = le_rd32(desc + 12);
    if (s < 1 || s > 100 || h > 1) {
        return IMG_ERR_DESCRIPTOR;
    }
    if (step != NULL) {
        *step = s;
    }
    if (health != NULL) {
        *health = h;
    }
    return IMG_OK;
}

img_err_t image_parse(const uint8_t *buf, size_t len, image_info_t *out)
{
    if (len < IMG_HEADER_LEN) {
        return IMG_ERR_TRUNCATED;
    }
    if (memcmp(buf + IMG_OFF_MAGIC, "FGIM", 4) != 0) {
        return IMG_ERR_MAGIC;
    }
    if (le_rd16(buf + IMG_OFF_FORMAT) != 1u) {
        return IMG_ERR_FORMAT;
    }
    if (le_rd16(buf + IMG_OFF_HEADER_LEN) != IMG_HEADER_LEN) {
        return IMG_ERR_HEADER_LEN;
    }
    if (memcmp(buf + IMG_OFF_BOARD_ID, EXPECTED_BOARD_ID, 16) != 0) {
        return IMG_ERR_BOARD;
    }

    uint32_t version = le_rd32(buf + IMG_OFF_VERSION);
    if (version == 0) {
        return IMG_ERR_VERSION;
    }
    uint64_t counter = le_rd64(buf + IMG_OFF_COUNTER);
    if (counter == 0) {
        return IMG_ERR_COUNTER;
    }

    /* Range first, then exact length, using a wider type for the sum. */
    uint32_t psize = le_rd32(buf + IMG_OFF_PAYLOAD_SIZE);
    if (psize < IMG_PAYLOAD_MIN || psize > IMG_PAYLOAD_MAX) {
        return IMG_ERR_SIZE;
    }
    uint64_t total = (uint64_t)IMG_HEADER_LEN + psize;
    if ((uint64_t)len < total) {
        return IMG_ERR_TRUNCATED;
    }
    if ((uint64_t)len > total) {
        return IMG_ERR_SIZE;
    }

    for (size_t i = 0; i < 8; i++) {
        if (buf[IMG_OFF_RESERVED + i] != 0) {
            return IMG_ERR_RESERVED;
        }
    }

    uint32_t step, health;
    img_err_t e = image_parse_descriptor(buf + IMG_HEADER_LEN, version, &step, &health);
    if (e != IMG_OK) {
        return e;
    }

    if (out != NULL) {
        out->firmware_version = version;
        out->security_counter = counter;
        out->payload_size = psize;
        memcpy(out->payload_sha256, buf + IMG_OFF_PAYLOAD_SHA, 32);
        out->sample_step = step;
        out->health_ok = health;
    }
    return IMG_OK;
}

/*
 * Authenticity and integrity of a complete image that already passed image_parse():
 *   1. SHA-256 of the payload must equal the hash in the header;
 *   2. the Ed25519 signature must verify over header bytes 0..79 (which include
 *      that hash) with the build's public key.
 * The hash alone proves nothing about who made the image, so both are required.
 */
img_err_t image_verify_crypto(const uint8_t *buf, size_t len, const image_info_t *info)
{
    uint8_t digest[32];

    if (len != (size_t)IMG_HEADER_LEN + info->payload_size) {
        return IMG_ERR_SIZE;
    }
    sha256(buf + IMG_HEADER_LEN, info->payload_size, digest);
    if (memcmp(digest, buf + IMG_OFF_PAYLOAD_SHA, sizeof digest) != 0) {
        return IMG_ERR_HASH;
    }
    if (crypto_ed25519_check(buf + IMG_OFF_SIGNATURE, TRUSTED_PUBKEY, buf,
                             IMG_OFF_SIGNATURE) != 0) {
        return IMG_ERR_SIGNATURE;
    }
    return IMG_OK;
}

const char *image_err_code(img_err_t e)
{
    switch (e) {
    case IMG_OK:            return "OK";
    case IMG_ERR_TRUNCATED: return "TRUNCATED";
    case IMG_ERR_MAGIC:     return "BAD_MAGIC";
    case IMG_ERR_FORMAT:    return "BAD_FORMAT";
    case IMG_ERR_HEADER_LEN:return "BAD_HEADER_LEN";
    case IMG_ERR_BOARD:     return "BOARD_MISMATCH";
    case IMG_ERR_VERSION:   return "BAD_VERSION";
    case IMG_ERR_COUNTER:   return "BAD_COUNTER";
    case IMG_ERR_SIZE:      return "BAD_SIZE";
    case IMG_ERR_RESERVED:  return "BAD_RESERVED";
    case IMG_ERR_DESCRIPTOR:return "BAD_DESCRIPTOR";
    case IMG_ERR_HASH:      return "HASH_MISMATCH";
    case IMG_ERR_SIGNATURE: return "BAD_SIGNATURE";
    }
    return "INTERNAL";
}
