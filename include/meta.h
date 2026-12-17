#ifndef META_H
#define META_H

#include <stdint.h>

/*
 * Persistent metadata: two 4 KiB pages, used alternately (A/B).
 *
 * Page layout (little-endian). A record is 112 bytes at the start of the page;
 * the rest of the page MUST stay erased (0xFF), so corruption anywhere in the
 * page makes it invalid.
 *
 *   off  size  field
 *     0    4   magic "FGMD"
 *     4    2   layout_version = 1
 *     6    2   record_len     = 112
 *     8    8   sequence       (higher = newer)
 *    16    1   state          1 confirmed, 2 pending, 3 trial
 *    17    1   confirmed_slot 0 = A, 1 = B
 *    18    1   candidate_slot (pending/trial only, else 0)
 *    19    1   reserved = 0
 *    20    4   confirmed_version
 *    24    8   confirmed_counter
 *    32   32   confirmed_payload_sha256
 *    64    4   candidate_version   (0 when none)
 *    68    8   candidate_counter   (0 when none)
 *    76   32   candidate_payload_sha256 (zeros when none)
 *   108    4   CRC-32 (IEEE) over bytes 0..107
 *
 * Commit = erase the page that does NOT hold the newest valid record, program
 * the new record (sequence + 1), sync. The previous record stays intact in the
 * other page until the next commit, so an interrupted commit leaves either the
 * old record or the new one, never a mix.
 */

#define META_RECORD_LEN 112u

typedef enum {
    META_CONFIRMED = 1,
    META_PENDING   = 2,
    META_TRIAL     = 3
} meta_state_t;

typedef struct {
    uint64_t     seq;
    meta_state_t state;
    uint8_t      confirmed_slot;
    uint32_t     confirmed_version;
    uint64_t     confirmed_counter;
    uint8_t      confirmed_sha256[32];
    uint8_t      candidate_slot;
    uint32_t     candidate_version;
    uint64_t     candidate_counter;
    uint8_t      candidate_sha256[32];
} meta_record_t;

typedef enum {
    META_LOAD_OK,        /* *rec / *page hold the newest valid record         */
    META_LOAD_FACTORY,   /* never initialised (or first-boot init interrupted) */
    META_LOAD_CORRUPT,   /* pages are not blank but hold no valid record       */
    META_LOAD_IO         /* flash read error                                   */
} meta_load_t;

meta_load_t meta_load(meta_record_t *rec, int *page);

/* Writes `next` (its seq field is ignored) as the new newest record.
 * On success *cur and *cur_page describe the record just written. */
int meta_commit(meta_record_t *cur, int *cur_page, const meta_record_t *next,
        const char *mid_hook);

/* First boot: writes the same record to both pages (seq 1 in page 0, seq 2 in page 1). */
int meta_init(const meta_record_t *first, meta_record_t *cur, int *cur_page);

#endif
