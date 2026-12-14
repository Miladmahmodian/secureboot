#include "device.h"

#include <ctype.h>
#include <inttypes.h>
#include <stdio.h>
#include <string.h>

#include "flash_ops.h"

/* One slot-sized work buffer, shared by boot and INSTALL. */
static uint8_t g_img[SLOT_SIZE];

static uint32_t slot_off(int slot)
{
    return slot == 0 ? SLOT_A_OFFSET : SLOT_B_OFFSET;
}

static char slot_ch(int slot)
{
    return slot == 0 ? 'A' : 'B';
}

/* ---- JSON output helpers ------------------------------------------------ */

static void reply_err(const char *code, const char *msg)
{
    printf("{\"ok\":false,\"code\":\"%s\",\"message\":\"%s\"}\n", code, msg);
    fflush(stdout);
}

static void print_hex(const uint8_t *p, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        printf("%02x", p[i]);
    }
}

static const char *state_name(dev_state_t s)
{
    switch (s) {
    case ST_CONFIRMED:         return "confirmed";
    case ST_PENDING:           return "pending";
    case ST_TRIAL:             return "trial";
    case ST_RECOVERY_REQUIRED: return "recovery_required";
    }
    return "recovery_required";
}

/* ---- Boot --------------------------------------------------------------- */

/* Reads a slot back from flash and runs the full structural check on it. */
static img_err_t load_slot(int slot, image_info_t *info)
{
    uint8_t hdr[IMG_HEADER_LEN];

    if (flash_read(slot_off(slot), hdr, sizeof hdr) != 0) {
        return IMG_ERR_TRUNCATED;
    }
    uint32_t psize = image_peek_payload_size(hdr);
    if (psize < IMG_PAYLOAD_MIN || psize > IMG_PAYLOAD_MAX) {
        return IMG_ERR_SIZE;
    }
    size_t total = (size_t)IMG_HEADER_LEN + psize;
    if (flash_read(slot_off(slot), g_img, total) != 0) {
        return IMG_ERR_TRUNCATED;
    }
    img_err_t e = image_parse(g_img, total, info);
    if (e != IMG_OK) {
        return e;
    }
    return image_verify_crypto(g_img, total, info);
}

void device_boot(device_t *d)
{
    memset(d, 0, sizeof *d);

    if (load_slot(0, &d->active) == IMG_OK) {
        d->state = ST_CONFIRMED;
        d->active_slot = 0;
        d->confirmed_counter = d->active.security_counter;
    } else {
        d->state = ST_RECOVERY_REQUIRED;
    }
}

/* ---- Commands ----------------------------------------------------------- */

static void cmd_status(const device_t *d)
{
    if (d->state == ST_RECOVERY_REQUIRED) {
        puts("{\"ok\":true,\"state\":\"recovery_required\",\"active_slot\":null,"
             "\"firmware_version\":null,\"confirmed_counter\":null,"
             "\"payload_sha256\":null}");
        fflush(stdout);
        return;
    }
    printf("{\"ok\":true,\"state\":\"%s\",\"active_slot\":\"%c\","
           "\"firmware_version\":%" PRIu32 ",\"confirmed_counter\":%" PRIu64
           ",\"payload_sha256\":\"",
           state_name(d->state), slot_ch(d->active_slot),
           d->active.firmware_version, d->confirmed_counter);
    print_hex(d->active.payload_sha256, 32);
    puts("\"}");
    fflush(stdout);
}

/* 0 = ok, 1 = cannot read, 2 = larger than a slot */
static int read_image_file(const char *path, size_t *len_out)
{
    FILE *fp = fopen(path, "rb");
    if (fp == NULL) {
        return 1;
    }
    if (fseek(fp, 0, SEEK_END) != 0) {
        fclose(fp);
        return 1;
    }
    long size = ftell(fp);
    if (size < 0 || fseek(fp, 0, SEEK_SET) != 0) {
        fclose(fp);
        return 1;
    }
    if ((unsigned long)size > SLOT_SIZE) {
        fclose(fp);
        return 2;
    }
    size_t n = fread(g_img, 1, (size_t)size, fp);
    fclose(fp);
    if (n != (size_t)size) {
        return 1;
    }
    *len_out = n;
    return 0;
}

static void cmd_install(device_t *d, const char *path)
{
    if (d->state == ST_RECOVERY_REQUIRED) {
        reply_err("RECOVERY_REQUIRED", "no valid image in flash");
        return;
    }
    if (d->state == ST_TRIAL) {
        reply_err("CONFLICT", "install not allowed during trial");
        return;
    }
    if (path[0] == '\0') {
        reply_err("BAD_ARG", "INSTALL needs a path");
        return;
    }

    size_t len = 0;
    int rc = read_image_file(path, &len);
    if (rc == 1) {
        reply_err("IO_ERROR", "cannot read image file");
        return;
    }
    if (rc == 2) {
        reply_err("TOO_LARGE", "image larger than a slot");
        return;
    }

    /* Everything is validated before flash is touched. */
    image_info_t info;
    img_err_t e = image_parse(g_img, len, &info);
    if (e == IMG_OK) {
        e = image_verify_crypto(g_img, len, &info);
    }
    if (e != IMG_OK) {
        reply_err(image_err_code(e), "image rejected");
        return;
    }

    /* Same image already pending: successful no-op. */
    if (d->state == ST_PENDING &&
        info.firmware_version == d->pending.firmware_version &&
        info.security_counter == d->pending.security_counter &&
        memcmp(info.payload_sha256, d->pending.payload_sha256, 32) == 0) {
        printf("{\"ok\":true,\"slot\":\"%c\",\"firmware_version\":%" PRIu32 "}\n",
               slot_ch(d->pending_slot), info.firmware_version);
        fflush(stdout);
        return;
    }

    /* Write to the inactive slot only; the active slot is never touched. */
    int target = 1 - d->active_slot;
    if (flash_erase(slot_off(target), SLOT_SIZE) != 0 ||
        flash_program(slot_off(target), g_img, len) != 0 ||
        flash_sync() != 0) {
        reply_err("IO_ERROR", "flash write failed");
        return;
    }

    d->pending = info;
    d->pending_slot = target;
    d->state = ST_PENDING;
    printf("{\"ok\":true,\"slot\":\"%c\",\"firmware_version\":%" PRIu32 "}\n",
           slot_ch(target), info.firmware_version);
    fflush(stdout);
}

static void cmd_restart(device_t *d)
{
    switch (d->state) {
    case ST_RECOVERY_REQUIRED:
        reply_err("RECOVERY_REQUIRED", "no valid image in flash");
        return;
    case ST_PENDING:
        /* Pending -> Trial. (Not persisted yet: step 5.) */
        d->active_slot = d->pending_slot;
        d->active = d->pending;
        d->state = ST_TRIAL;
        break;
    case ST_CONFIRMED:
        break;
    case ST_TRIAL:
        reply_err("NOT_IMPLEMENTED", "trial revert comes in step 4");
        return;
    }
    puts("{\"ok\":true}");
    fflush(stdout);
}

int device_handle_line(device_t *d, char *line)
{
    size_t n = strlen(line);
    while (n > 0 && isspace((unsigned char)line[n - 1])) {
        line[--n] = '\0';
    }

    char *cmd = line;
    while (isspace((unsigned char)*cmd)) {
        cmd++;
    }
    if (*cmd == '\0') {
        return 0;
    }
    char *arg = cmd;
    while (*arg != '\0' && !isspace((unsigned char)*arg)) {
        arg++;
    }
    if (*arg != '\0') {
        *arg++ = '\0';
        while (isspace((unsigned char)*arg)) {
            arg++;
        }
    }

    if (strcmp(cmd, "STATUS") == 0) {
        cmd_status(d);
    } else if (strcmp(cmd, "INSTALL") == 0) {
        cmd_install(d, arg);
    } else if (strcmp(cmd, "RESTART") == 0) {
        cmd_restart(d);
    } else if (strcmp(cmd, "CONFIRM") == 0 || strcmp(cmd, "SAMPLE") == 0) {
        reply_err("NOT_IMPLEMENTED", "comes in step 4");
    } else if (strcmp(cmd, "QUIT") == 0) {
        puts("{\"ok\":true}");
        fflush(stdout);
        return 1;
    } else {
        reply_err("UNKNOWN_COMMAND", "unknown command");
    }
    return 0;
}
