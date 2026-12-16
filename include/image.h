#ifndef IMAGE_H
#define IMAGE_H

#include <stddef.h>
#include <stdint.h>

/* Header layout (little-endian), from contract.md */
#define IMG_HEADER_LEN   144u
#define IMG_PAYLOAD_MIN  16u
#define IMG_PAYLOAD_MAX  65392u      /* 65536 - 144 */
#define IMG_DESC_LEN     16u

#define IMG_OFF_MAGIC        0u
#define IMG_OFF_FORMAT       4u
#define IMG_OFF_HEADER_LEN   6u
#define IMG_OFF_BOARD_ID     8u
#define IMG_OFF_VERSION      24u
#define IMG_OFF_COUNTER      28u
#define IMG_OFF_PAYLOAD_SIZE 36u
#define IMG_OFF_PAYLOAD_SHA  40u
#define IMG_OFF_RESERVED     72u
#define IMG_OFF_SIGNATURE    80u     /* signed range is bytes 0..79 */

typedef enum {
    IMG_OK = 0,
    IMG_ERR_TRUNCATED,
    IMG_ERR_MAGIC,
    IMG_ERR_FORMAT,
    IMG_ERR_HEADER_LEN,
    IMG_ERR_BOARD,
    IMG_ERR_VERSION,
    IMG_ERR_COUNTER,
    IMG_ERR_SIZE,
    IMG_ERR_RESERVED,
    IMG_ERR_DESCRIPTOR,
    IMG_ERR_HASH,        /* used from step 7 */
    IMG_ERR_SIGNATURE    /* used from step 7 */
} img_err_t;

typedef struct {
    uint32_t firmware_version;
    uint64_t security_counter;
    uint32_t payload_size;
    uint8_t  payload_sha256[32];
    uint32_t sample_step;
    uint32_t health_ok;
} image_info_t;

/* Structural validation of a complete image (header + payload) held in memory. */
img_err_t image_parse(const uint8_t *buf, size_t len, image_info_t *out);

/* Validates a 16-byte payload descriptor against the header version. */
img_err_t image_parse_descriptor(const uint8_t *desc, uint32_t version,
                                 uint32_t *step, uint32_t *health);

/* Reads the declared payload_size from a 144-byte header (no validation). */
uint32_t image_peek_payload_size(const uint8_t *header);

/* Hash + Ed25519 signature. STUB until step 7: always returns IMG_OK. */
img_err_t image_verify_crypto(const uint8_t *buf, size_t len, const image_info_t *info);

const char *image_err_code(img_err_t e);

#endif
