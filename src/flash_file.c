#define _POSIX_C_SOURCE 200809L

#include "flash_ops.h"
#include "hooks.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

static FILE *g_fp = NULL;

/* Overflow-safe range check. */
static int in_range(uint32_t off, size_t len)
{
    return off <= FLASH_SIZE && len <= (size_t)(FLASH_SIZE - off);
}

static int fill_ff(FILE *fp, size_t total)
{
    uint8_t block[FLASH_ERASE_SIZE];
    memset(block, FLASH_ERASED, sizeof block);
    for (size_t done = 0; done < total; done += sizeof block) {
        if (fwrite(block, 1, sizeof block, fp) != sizeof block) {
            return -1;
        }
    }
    return 0;
}

int flash_open(const char *path)
{
    if (g_fp != NULL) {
        return -1;
    }

    g_fp = fopen(path, "r+b");
    if (g_fp == NULL) {
        if (errno != ENOENT) {
            perror("flash_open");
            return -1;
        }
        /* First use: create a fully erased flash image. */
        g_fp = fopen(path, "w+b");
        if (g_fp == NULL || fill_ff(g_fp, FLASH_SIZE) != 0 || fflush(g_fp) != 0) {
            perror("flash_open (create)");
            flash_close();
            return -1;
        }
        return 0;
    }

    /* Existing file: must be exactly the expected size. */
    if (fseek(g_fp, 0, SEEK_END) != 0 || ftell(g_fp) != (long)FLASH_SIZE) {
        fprintf(stderr, "flash_open: %s is not %u bytes\n", path, FLASH_SIZE);
        flash_close();
        return -1;
    }
    return 0;
}

void flash_close(void)
{
    if (g_fp != NULL) {
        fclose(g_fp);
        g_fp = NULL;
    }
}

int flash_read(uint32_t off, void *buf, size_t len)
{
    if (g_fp == NULL || !in_range(off, len)) {
        return -1;
    }
    if (fseek(g_fp, (long)off, SEEK_SET) != 0) {
        return -1;
    }
    return fread(buf, 1, len, g_fp) == len ? 0 : -1;
}

int flash_erase(uint32_t off, size_t len)
{
    if (g_fp == NULL || !in_range(off, len)) {
        return -1;
    }
    if ((off % FLASH_ERASE_SIZE) != 0 || (len % FLASH_ERASE_SIZE) != 0) {
        return -1;
    }
    if (fseek(g_fp, (long)off, SEEK_SET) != 0) {
        return -1;
    }
    if (fill_ff(g_fp, len) != 0 || fflush(g_fp) != 0) {
        return -1;
    }
    hook_flash_step();
    return 0;
}

static int program_raw(uint32_t off, const uint8_t *src, size_t len)
{
    if (fseek(g_fp, (long)off, SEEK_SET) != 0 || fwrite(src, 1, len, g_fp) != len) {
        return -1;
    }
    return fflush(g_fp) == 0 ? 0 : -1;
}

/*
 * Step 2: NOR-flash semantics. Programming can only clear bits (1 -> 0).
 * A request that would need any bit to go 0 -> 1 is a bug in the caller
 * (missing erase), so it is rejected as a whole and nothing is written.
 * Re-programming a bit pattern that is already there is allowed.
 */
int flash_program(uint32_t off, const void *buf, size_t len)
{
    const uint8_t *src = buf;
    uint8_t cur[FLASH_ERASE_SIZE];

    if (g_fp == NULL || !in_range(off, len)) {
        return -1;
    }

    /* Pass 1: verify the whole range before touching the file. */
    for (size_t done = 0; done < len; ) {
        size_t n = len - done < sizeof cur ? len - done : sizeof cur;
        if (flash_read(off + (uint32_t)done, cur, n) != 0) {
            return -1;
        }
        for (size_t i = 0; i < n; i++) {
            if ((uint8_t)(src[done + i] & ~cur[i]) != 0) {
                fprintf(stderr, "flash_program: 0->1 at offset %zu (erase first)\n",
                        (size_t)off + done + i);
                return -1;
            }
        }
        done += n;
    }

    /* Pass 2: write, in two halves, each one flushed to the file. A crash
     * between the halves (see hooks.h) leaves a half-programmed region. */
    if (len == 0) {
        return 0;
    }
    size_t half = len / 2;
    if (half > 0) {
        if (program_raw(off, src, half) != 0) {
            return -1;
        }
        hook_flash_step();
    }
    if (program_raw(off + (uint32_t)half, src + half, len - half) != 0) {
        return -1;
    }
    hook_flash_step();
    return 0;
}

int flash_sync(void)
{
    if (g_fp == NULL) {
        return -1;
    }
    if (fflush(g_fp) != 0) {
        return -1;
    }
    return fsync(fileno(g_fp));
}
