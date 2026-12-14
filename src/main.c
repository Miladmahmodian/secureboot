/*
 * Step 1: copy an image file into a slot of the flash file.
 * No header parsing, no checks, no state, no failsafe.
 *
 * usage: fg_update flash.bin image.bin [A|B]     (default slot: B)
 */
#include <stdio.h>
#include <stdlib.h>

#include "flash_ops.h"

/* Read a whole file into memory. Returns NULL on error. */
static uint8_t *read_file(const char *path, size_t *len_out)
{
    FILE *fp = fopen(path, "rb");
    if (fp == NULL) {
        perror(path);
        return NULL;
    }
    if (fseek(fp, 0, SEEK_END) != 0) {
        fclose(fp);
        return NULL;
    }
    long len = ftell(fp);
    if (len < 0 || fseek(fp, 0, SEEK_SET) != 0) {
        fclose(fp);
        return NULL;
    }

    uint8_t *buf = malloc(len > 0 ? (size_t)len : 1);
    if (buf == NULL || fread(buf, 1, (size_t)len, fp) != (size_t)len) {
        free(buf);
        fclose(fp);
        return NULL;
    }
    fclose(fp);
    *len_out = (size_t)len;
    return buf;
}

int main(int argc, char **argv)
{
    if (argc < 3 || argc > 4) {
        fprintf(stderr, "usage: %s flash.bin image.bin [A|B]\n", argv[0]);
        return 2;
    }

    uint32_t slot_off = SLOT_B_OFFSET;
    if (argc == 4) {
        if (argv[3][0] == 'A') {
            slot_off = SLOT_A_OFFSET;
        } else if (argv[3][0] != 'B') {
            fprintf(stderr, "slot must be A or B\n");
            return 2;
        }
    }

    size_t len = 0;
    uint8_t *image = read_file(argv[2], &len);
    if (image == NULL) {
        return 1;
    }
    if (len > SLOT_SIZE) {   /* only protects the flash bounds, not an image check */
        fprintf(stderr, "image (%zu bytes) does not fit in a slot\n", len);
        free(image);
        return 1;
    }

    int rc = 1;
    if (flash_open(argv[1]) != 0) {
        goto out;
    }
    if (flash_erase(slot_off, SLOT_SIZE) != 0 ||
        flash_program(slot_off, image, len) != 0 ||
        flash_sync() != 0) {
        fprintf(stderr, "flash write failed\n");
        goto out;
    }

    printf("wrote %zu bytes to slot %c (offset %u)\n",
           len, slot_off == SLOT_A_OFFSET ? 'A' : 'B', slot_off);
    rc = 0;
out:
    flash_close();
    free(image);
    return rc;
}
