/*
 * Step 2 tests: prove the flash layer behaves like NOR flash.
 * Exit code is non-zero if any check fails.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "flash_ops.h"

#define TEST_FILE "test_flash.bin"

static int g_fail = 0;

#define CHECK(cond)                                                      \
    do {                                                                 \
        if (!(cond)) {                                                   \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            g_fail++;                                                    \
        }                                                                \
    } while (0)

static int all_ff(uint32_t off, size_t len)
{
    uint8_t buf[FLASH_ERASE_SIZE];
    for (size_t done = 0; done < len; ) {
        size_t n = len - done < sizeof buf ? len - done : sizeof buf;
        if (flash_read(off + (uint32_t)done, buf, n) != 0) {
            return 0;
        }
        for (size_t i = 0; i < n; i++) {
            if (buf[i] != FLASH_ERASED) {
                return 0;
            }
        }
        done += n;
    }
    return 1;
}

static void test_fresh_flash(void)
{
    remove(TEST_FILE);
    CHECK(flash_open(TEST_FILE) == 0);
    CHECK(all_ff(0, FLASH_SIZE));
    flash_close();

    FILE *fp = fopen(TEST_FILE, "rb");
    CHECK(fp != NULL);
    if (fp != NULL) {
        fseek(fp, 0, SEEK_END);
        CHECK(ftell(fp) == (long)FLASH_SIZE);
        fclose(fp);
    }
}

static void test_program_semantics(void)
{
    uint8_t b = 0;
    CHECK(flash_open(TEST_FILE) == 0);

    /* erased byte can be programmed */
    uint8_t v = 0xF0;
    CHECK(flash_program(100, &v, 1) == 0);
    CHECK(flash_read(100, &b, 1) == 0 && b == 0xF0);

    /* clearing more bits is allowed */
    v = 0x30;
    CHECK(flash_program(100, &v, 1) == 0);
    CHECK(flash_read(100, &b, 1) == 0 && b == 0x30);

    /* same value again is allowed */
    CHECK(flash_program(100, &v, 1) == 0);

    /* setting a bit back (0 -> 1) is rejected and leaves flash unchanged */
    v = 0x0F;
    CHECK(flash_program(100, &v, 1) != 0);
    CHECK(flash_read(100, &b, 1) == 0 && b == 0x30);

    /* a multi-byte write that fails late must write nothing at all */
    uint8_t before[8] = {0};
    uint8_t req[8];
    memset(req, 0x00, sizeof req);
    req[7] = 0xFF;                       /* last byte is fine (erased), */
    CHECK(flash_program(200, req, 8) == 0);  /* now 200..206 = 0, 207 = FF */
    memset(req, 0x00, sizeof req);
    req[0] = 0x55;                       /* first byte needs 0 -> 1 */
    CHECK(flash_program(200, req, 8) != 0);
    CHECK(flash_read(200, before, 8) == 0);
    CHECK(before[0] == 0x00 && before[7] == 0xFF);

    flash_close();
}

static void test_erase(void)
{
    uint8_t v = 0x00;
    CHECK(flash_open(TEST_FILE) == 0);

    /* make marks in three consecutive pages */
    CHECK(flash_program(SLOT_A_OFFSET + 5, &v, 1) == 0);
    CHECK(flash_program(SLOT_A_OFFSET + FLASH_ERASE_SIZE + 5, &v, 1) == 0);
    CHECK(flash_program(SLOT_A_OFFSET + 2 * FLASH_ERASE_SIZE + 5, &v, 1) == 0);

    /* unaligned erase is rejected */
    CHECK(flash_erase(1, FLASH_ERASE_SIZE) != 0);
    CHECK(flash_erase(0, 100) != 0);

    /* erase only the middle page */
    CHECK(flash_erase(FLASH_ERASE_SIZE, FLASH_ERASE_SIZE) == 0);
    CHECK(all_ff(FLASH_ERASE_SIZE, FLASH_ERASE_SIZE));

    uint8_t b = 0xAA;
    CHECK(flash_read(5, &b, 1) == 0 && b == 0x00);                          /* untouched */
    b = 0xAA;
    CHECK(flash_read(2 * FLASH_ERASE_SIZE + 5, &b, 1) == 0 && b == 0x00);   /* untouched */

    /* after erase it can be programmed again */
    v = 0x42;
    CHECK(flash_program(FLASH_ERASE_SIZE + 5, &v, 1) == 0);

    flash_close();
}

static void test_bounds(void)
{
    uint8_t buf[16] = {0};
    CHECK(flash_open(TEST_FILE) == 0);

    CHECK(flash_read(FLASH_SIZE, buf, 1) != 0);
    CHECK(flash_read(FLASH_SIZE - 8, buf, 16) != 0);
    CHECK(flash_read(0xFFFFFFFFu, buf, 2) != 0);            /* off + len overflows 32 bit */
    CHECK(flash_program(FLASH_SIZE - 8, buf, 16) != 0);
    CHECK(flash_program(0xFFFFFFFFu, buf, 2) != 0);
    CHECK(flash_erase(FLASH_SIZE, FLASH_ERASE_SIZE) != 0);
    CHECK(flash_erase(FLASH_SIZE - FLASH_ERASE_SIZE, 2 * FLASH_ERASE_SIZE) != 0);

    /* last valid byte works */
    CHECK(flash_read(FLASH_SIZE - 1, buf, 1) == 0);

    flash_close();
}

static void test_persistence_and_wrong_size(void)
{
    uint8_t v = 0x12, b = 0;

    CHECK(flash_open(TEST_FILE) == 0);
    CHECK(flash_erase(META0_OFFSET, FLASH_ERASE_SIZE) == 0);
    CHECK(flash_program(META0_OFFSET, &v, 1) == 0);
    CHECK(flash_sync() == 0);
    flash_close();

    CHECK(flash_open(TEST_FILE) == 0);
    CHECK(flash_read(META0_OFFSET, &b, 1) == 0 && b == 0x12);
    flash_close();

    /* wrong-size file must be rejected */
    FILE *fp = fopen("test_wrong.bin", "wb");
    CHECK(fp != NULL);
    if (fp != NULL) {
        fwrite("short", 1, 5, fp);
        fclose(fp);
        CHECK(flash_open("test_wrong.bin") != 0);
        flash_close();
        remove("test_wrong.bin");
    }

    /* operations on a closed flash fail */
    CHECK(flash_read(0, &b, 1) != 0);
    CHECK(flash_sync() != 0);
}

int main(void)
{
    test_fresh_flash();
    test_program_semantics();
    test_erase();
    test_bounds();
    test_persistence_and_wrong_size();

    remove(TEST_FILE);
    if (g_fail != 0) {
        fprintf(stderr, "%d check(s) failed\n", g_fail);
        return 1;
    }
    printf("all flash tests passed\n");
    return 0;
}
