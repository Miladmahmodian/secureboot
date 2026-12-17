/*
 * fg_device --flash flash.bin
 * Reads commands from stdin (STATUS, INSTALL path, RESTART, CONFIRM, SAMPLE,
 * QUIT) and prints one JSON object per response.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "device.h"
#include "flash_ops.h"
#include "hooks.h"

int main(int argc, char **argv)
{
    const char *flash_path = NULL;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--flash") == 0 && i + 1 < argc) {
            flash_path = argv[++i];
        } else if (strcmp(argv[i], "--hook") == 0 && i + 1 < argc) {
            if (hook_arm(argv[++i]) != 0) {
                fprintf(stderr, "bad --hook value (expected F1..F4 or F1@n)\n");
                return 2;
            }
        } else if (strcmp(argv[i], "--crash-after") == 0 && i + 1 < argc) {
            char *end;
            long n = strtol(argv[++i], &end, 10);
            if (*end != '\0' || n < 1) {
                fprintf(stderr, "bad --crash-after value\n");
                return 2;
            }
            hook_crash_after(n);
        }
    }
    if (flash_path == NULL) {
        fprintf(stderr, "usage: %s --flash flash.bin [--hook F1..F4[@n]] [--crash-after N]\n",
                argv[0]);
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
