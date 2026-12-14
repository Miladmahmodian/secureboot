#ifndef DEVICE_H
#define DEVICE_H

#include <stdint.h>

#include "image.h"

typedef enum {
    ST_CONFIRMED,
    ST_PENDING,
    ST_TRIAL,
    ST_RECOVERY_REQUIRED
} dev_state_t;

/*
 * Step 3: state lives in memory only. Persistent metadata arrives in step 5,
 * so for now the boot logic simply looks for a valid image in slot A.
 */
typedef struct {
    dev_state_t  state;
    int          active_slot;        /* 0 = A, 1 = B */
    image_info_t active;
    uint64_t     confirmed_counter;
    int          pending_slot;
    image_info_t pending;
} device_t;

void device_boot(device_t *d);

/* Handles one command line (modified in place). Returns 1 on QUIT, else 0. */
int device_handle_line(device_t *d, char *line);

#endif
