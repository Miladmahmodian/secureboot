/*
 * fg_device --flash flash.bin
 * Reads commands from stdin (STATUS, INSTALL path, RESTART, CONFIRM, SAMPLE,
 * QUIT) and prints one JSON object per response.
 */
#include <stdio.h>
#include <string.h>

#include "device.h"
#include "flash_ops.h"

int main(int argc, char **argv)
{
    const char *flash_path = NULL;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--flash") == 0 && i + 1 < argc) {
            flash_path = argv[++i];
        }
    }
    if (flash_path == NULL) {
        fprintf(stderr, "usage: %s --flash flash.bin\n", argv[0]);
        return 2;
    }
    if (flash_open(flash_path) != 0) {
        return 1;
    }

    device_t dev;
    device_boot(&dev);

    char line[4096];
    while (fgets(line, sizeof line, stdin) != NULL) {
        if (device_handle_line(&dev, line)) {
            break;
        }
    }

    flash_close();
    return 0;
}
