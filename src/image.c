#include "image.h"

#include <string.h>

/* Board ID: "FG-GW-001" zero padded; all 16 bytes are compared. */
static const uint8_t EXPECTED_BOARD_ID[16] = "FG-GW-001";

static uint16_t rd16(const uint8_t *p)
{
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint64_t rd64(const uint8_t *p)
{
    return (uint64_t)rd32(p) | ((uint64_t)rd32(p + 4) << 32);
}

uint32_t image_peek_payload_size(const uint8_t *header)
{
    return rd32(header + IMG_OFF_PAYLOAD_SIZE);
}

img_err_t image_parse(const uint8_t *buf, size_t len, image_info_t *out)
{
    if (len < IMG_HEADER_LEN) {
        return IMG_ERR_TRUNCATED;
    }
    if (memcmp(buf + IMG_OFF_MAGIC, "FGIM", 4) != 0) {
        return IMG_ERR_MAGIC;
    }
    if (rd16(buf + IMG_OFF_FORMAT) != 1u) {
        return IMG_ERR_FORMAT;
    }
    if (rd16(buf + IMG_OFF_HEADER_LEN) != IMG_HEADER_LEN) {
        return IMG_ERR_HEADER_LEN;
    }
    if (memcmp(buf + IMG_OFF_BOARD_ID, EXPECTED_BOARD_ID, 16) != 0) {
        return IMG_ERR_BOARD;
    }

    uint32_t version = rd32(buf + IMG_OFF_VERSION);
    if (version == 0) {
        return IMG_ERR_VERSION;
    }
    uint64_t counter = rd64(buf + IMG_OFF_COUNTER);
    if (counter == 0) {
        return IMG_ERR_COUNTER;
    }

    /* Range first, then exact length, using a wider type for the sum. */
    uint32_t psize = rd32(buf + IMG_OFF_PAYLOAD_SIZE);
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

    /* Payload descriptor: FGFW | version | sample_step | health_ok */
    const uint8_t *desc = buf + IMG_HEADER_LEN;
    if (memcmp(desc, "FGFW", 4) != 0 ||
        rd32(desc + 4) != version) {
        return IMG_ERR_DESCRIPTOR;
    }
    uint32_t step = rd32(desc + 8);
    uint32_t health = rd32(desc + 12);
    if (step < 1 || step > 100 || health > 1) {
        return IMG_ERR_DESCRIPTOR;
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

/* STUB (step 7): will check SHA-256 of the payload and the Ed25519 signature
 * over bytes 0..79 using the public key injected at build time. */
img_err_t image_verify_crypto(const uint8_t *buf, size_t len, const image_info_t *info)
{
    (void)buf;
    (void)len;
    (void)info;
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
