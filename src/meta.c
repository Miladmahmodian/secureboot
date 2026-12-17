#include "meta.h"

#include <string.h>

#include "flash_ops.h"
#include "hooks.h"
#include "le.h"

#define LAYOUT_VERSION 1u
#define CRC_OFFSET     108u

typedef enum { PG_VALID, PG_BLANK, PG_INVALID, PG_IO } page_status_t;

static uint32_t crc32_ieee(const uint8_t *p, size_t n)
{
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < n; i++) {
        crc ^= p[i];
        for (int b = 0; b < 8; b++) {
            crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
        }
    }
    return ~crc;
}

static uint32_t page_off(int page)
{
    return page == 0 ? META0_OFFSET : META1_OFFSET;
}

static int all_ff(const uint8_t *p, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        if (p[i] != FLASH_ERASED) {
            return 0;
        }
    }
    return 1;
}

static int all_zero(const uint8_t *p, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        if (p[i] != 0) {
            return 0;
        }
    }
    return 1;
}

static void encode(const meta_record_t *r, uint8_t *b)
{
    memset(b, 0, META_RECORD_LEN);
    memcpy(b, "FGMD", 4);
    le_wr16(b + 4, LAYOUT_VERSION);
    le_wr16(b + 6, META_RECORD_LEN);
    le_wr64(b + 8, r->seq);
    b[16] = (uint8_t)r->state;
    b[17] = r->confirmed_slot;
    b[18] = r->candidate_slot;
    b[19] = 0;
    le_wr32(b + 20, r->confirmed_version);
    le_wr64(b + 24, r->confirmed_counter);
    memcpy(b + 32, r->confirmed_sha256, 32);
    le_wr32(b + 64, r->candidate_version);
    le_wr64(b + 68, r->candidate_counter);
    memcpy(b + 76, r->candidate_sha256, 32);
    le_wr32(b + CRC_OFFSET, crc32_ieee(b, CRC_OFFSET));
}

/* `page` is a whole 4 KiB page. Checks framing, CRC, padding and invariants. */
static int decode(const uint8_t *b, meta_record_t *r)
{
    if (memcmp(b, "FGMD", 4) != 0 ||
        le_rd16(b + 4) != LAYOUT_VERSION ||
        le_rd16(b + 6) != META_RECORD_LEN ||
        le_rd32(b + CRC_OFFSET) != crc32_ieee(b, CRC_OFFSET) ||
        !all_ff(b + META_RECORD_LEN, FLASH_ERASE_SIZE - META_RECORD_LEN)) {
        return 0;
    }

    uint8_t state = b[16];
    uint8_t cslot = b[17];
    uint8_t kslot = b[18];
    uint32_t cver = le_rd32(b + 20);
    uint64_t cctr = le_rd64(b + 24);
    uint32_t kver = le_rd32(b + 64);
    uint64_t kctr = le_rd64(b + 68);

    if (state < META_CONFIRMED || state > META_TRIAL || cslot > 1 || kslot > 1 ||
        b[19] != 0 || cver == 0 || cctr == 0) {
        return 0;
    }
    if (state == META_CONFIRMED) {
        if (kslot != 0 || kver != 0 || kctr != 0 || !all_zero(b + 76, 32)) {
            return 0;
        }
    } else {
        /* pending/trial: candidate lives in the other slot and must be newer */
        if (kslot != 1 - cslot || kver == 0 || kctr <= cctr) {
            return 0;
        }
    }

    r->seq = le_rd64(b + 8);
    r->state = (meta_state_t)state;
    r->confirmed_slot = cslot;
    r->confirmed_version = cver;
    r->confirmed_counter = cctr;
    memcpy(r->confirmed_sha256, b + 32, 32);
    r->candidate_slot = kslot;
    r->candidate_version = kver;
    r->candidate_counter = kctr;
    memcpy(r->candidate_sha256, b + 76, 32);
    return 1;
}

static page_status_t classify(int page, meta_record_t *out)
{
    static uint8_t buf[FLASH_ERASE_SIZE];

    if (flash_read(page_off(page), buf, sizeof buf) != 0) {
        return PG_IO;
    }
    if (all_ff(buf, sizeof buf)) {
        return PG_BLANK;
    }
    return decode(buf, out) ? PG_VALID : PG_INVALID;
}

meta_load_t meta_load(meta_record_t *rec, int *page)
{
    meta_record_t r[2];
    page_status_t s[2];

    for (int p = 0; p < 2; p++) {
        s[p] = classify(p, &r[p]);
        if (s[p] == PG_IO) {
            return META_LOAD_IO;
        }
    }

    if (s[0] == PG_VALID || s[1] == PG_VALID) {
        int best;
        if (s[0] == PG_VALID && s[1] == PG_VALID) {
            best = r[1].seq > r[0].seq ? 1 : 0;
        } else {
            best = s[0] == PG_VALID ? 0 : 1;
        }
        *rec = r[best];
        *page = best;
        return META_LOAD_OK;
    }

    /* No valid record. Never initialised, or the very first initialisation
     * (page 0 is written first) was interrupted: safe to start over. */
    if (s[0] == PG_BLANK && s[1] == PG_BLANK) {
        return META_LOAD_FACTORY;
    }
    if (s[0] == PG_INVALID && s[1] == PG_BLANK) {
        return META_LOAD_FACTORY;
    }
    return META_LOAD_CORRUPT;
}

int meta_commit(meta_record_t *cur, int *cur_page, const meta_record_t *next,
                const char *mid_hook)
{
    int target = 1 - *cur_page;
    meta_record_t rec = *next;
    uint8_t buf[META_RECORD_LEN];

    rec.seq = cur->seq + 1;
    encode(&rec, buf);

    const size_t half = META_RECORD_LEN / 2;
    uint32_t off = page_off(target);

    if (flash_erase(off, FLASH_ERASE_SIZE) != 0 ||
        flash_program(off, buf, half) != 0 ||
        flash_sync() != 0) {
        return -1;
    }
    hook_point(mid_hook);                    /* half a record on flash, no CRC yet */
    if (flash_program(off + (uint32_t)half, buf + half, sizeof buf - half) != 0 ||
        flash_sync() != 0) {
        return -1;
    }
    *cur = rec;
    *cur_page = target;
    return 0;
}

int meta_init(const meta_record_t *first, meta_record_t *cur, int *cur_page)
{
    meta_record_t tmp;
    int page = 1;               /* so the first commit lands in page 0 */

    memset(&tmp, 0, sizeof tmp);
    if (meta_commit(&tmp, &page, first, NULL) != 0 ||
        meta_commit(&tmp, &page, first, NULL) != 0) {
        return -1;
    }
    *cur = tmp;
    *cur_page = page;
    return 0;
}
