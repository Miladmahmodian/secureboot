#ifndef FLASH_OPS_H
#define FLASH_OPS_H

#include <stddef.h>
#include <stdint.h>

/* Layout from the contract (136 KiB + 0 spare = 139264 bytes) */
#define SLOT_SIZE        65536u
#define SLOT_A_OFFSET    0u
#define SLOT_B_OFFSET    65536u
#define META0_OFFSET     131072u
#define META1_OFFSET     135168u
#define FLASH_SIZE       139264u
#define FLASH_ERASE_SIZE 4096u
#define FLASH_ERASED     0xFFu

/*
 * All functions return 0 on success, -1 on failure.
 * The app talks only to this interface, so replacing flash_file.c with the
 * real adapter later does not touch any other file.
 */
int flash_open(const char *path);   /* creates a blank (0xFF) file if missing */
void flash_close(void);
int flash_read(uint32_t off, void *buf, size_t len);
int flash_erase(uint32_t off, size_t len);          /* off, len: multiples of 4096 */
int flash_program(uint32_t off, const void *buf, size_t len);
int flash_sync(void);

#endif
