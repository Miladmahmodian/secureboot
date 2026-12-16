#ifndef DEVICE_H
#define DEVICE_H

#include <stdint.h>

#include "image.h"
#include "meta.h"

/*
 * Step 5: the state lives in flash (two metadata pages). device_boot() rebuilds
 * everything from there, so killing the process and starting it again is the
 * same as the RESTART command: both simply run device_boot().
 *
 *   durable record      what boot does with it
 *   ------------------  -------------------------------------------------------
 *   confirmed           run the confirmed image
 *   pending             candidate valid  -> commit "trial", run the candidate
 *                       candidate broken -> commit "confirmed", run confirmed
 *   trial               restart without CONFIRM -> commit "confirmed", run confirmed
 *
 *   INSTALL:  write inactive slot, then commit "pending"
 *   CONFIRM:  commit "confirmed" with the candidate as the new confirmed image
 */
typedef struct {
    int           recovery;          /* 1 = RECOVERY_REQUIRED, nothing is run   */
    meta_record_t rec;               /* newest durable record                   */
    int           meta_page;         /* page that holds rec                     */
    int           active_slot;       /* 0 = A, 1 = B: the image that is running */
    image_info_t  active;
    uint64_t      runtime_counter;   /* SAMPLE counter, zero after every boot   */
} device_t;

void device_boot(device_t *d);

/* Handles one command line (modified in place). Returns 1 on QUIT, else 0. */
int device_handle_line(device_t *d, char *line);

#endif
