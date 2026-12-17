#include "device.h"

#include <ctype.h>
#include <inttypes.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "flash_ops.h"
#include "hooks.h"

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

/* ---- Output helpers ----------------------------------------------------- */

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

/* Diagnostics go to stderr so stdout stays "one JSON per response". */
static void boot_log(const char *fmt, ...)
{
    va_list ap;
    fputs("[boot] ", stderr);
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
}

static const char *meta_state_name(meta_state_t s)
{
    switch (s) {
    case META_CONFIRMED: return "confirmed";
    case META_PENDING:   return "pending";
    case META_TRIAL:     return "trial";
    }
    return "?";
}

static const char *state_name(const device_t *d)
{
    return d->recovery ? "recovery_required" : meta_state_name(d->rec.state);
}

/* ---- Image checks ------------------------------------------------------- */

/* Reads a slot back from flash and runs the full check on it. */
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

/* The slot must hold a valid image AND be exactly the one the record names. */
static int slot_matches(int slot, uint32_t version, uint64_t counter,
                        const uint8_t sha[32], image_info_t *info)
{
    return load_slot(slot, info) == IMG_OK &&
           info->firmware_version == version &&
           info->security_counter == counter &&
           memcmp(info->payload_sha256, sha, 32) == 0;
}

static void clear_candidate(meta_record_t *r)
{
    r->candidate_slot = 0;
    r->candidate_version = 0;
    r->candidate_counter = 0;
    memset(r->candidate_sha256, 0, sizeof r->candidate_sha256);
}

/* ---- Boot --------------------------------------------------------------- */

static int first_boot_init(device_t *d)
{
    image_info_t a;
    meta_record_t first;

    if (load_slot(0, &a) != IMG_OK) {
        boot_log("no metadata and no valid image in slot A");
        return -1;
    }
    memset(&first, 0, sizeof first);
    first.state = META_CONFIRMED;
    first.confirmed_slot = 0;
    first.confirmed_version = a.firmware_version;
    first.confirmed_counter = a.security_counter;
    memcpy(first.confirmed_sha256, a.payload_sha256, 32);

    if (meta_init(&first, &d->rec, &d->meta_page) != 0) {
        boot_log("cannot write initial metadata");
        return -1;
    }
    boot_log("first boot: metadata initialised from slot A (version %" PRIu32
             ", counter %" PRIu64 ")", a.firmware_version, a.security_counter);
    return 0;
}

/* Commit a copy of the current record with `state` and no candidate. */
static int commit_back_to_confirmed(device_t *d)
{
    meta_record_t next = d->rec;
    next.state = META_CONFIRMED;
    clear_candidate(&next);
    return meta_commit(&d->rec, &d->meta_page, &next, NULL);
}

void device_boot(device_t *d)
{
    memset(d, 0, sizeof *d);
    d->recovery = 1;                       /* until proven otherwise */

    switch (meta_load(&d->rec, &d->meta_page)) {
    case META_LOAD_OK:
        break;
    case META_LOAD_FACTORY:
        if (first_boot_init(d) != 0) {
            memset(&d->rec, 0, sizeof d->rec);
            return;
        }
        break;
    case META_LOAD_CORRUPT:
        boot_log("both metadata pages are invalid -> RECOVERY_REQUIRED");
        return;
    case META_LOAD_IO:
        boot_log("cannot read metadata -> RECOVERY_REQUIRED");
        return;
    }
    boot_log("metadata: page %d, seq %" PRIu64 ", state %s", d->meta_page,
             d->rec.seq, meta_state_name(d->rec.state));

    /* The confirmed image must always be runnable: it is the fallback. */
    image_info_t conf;
    if (!slot_matches(d->rec.confirmed_slot, d->rec.confirmed_version,
                      d->rec.confirmed_counter, d->rec.confirmed_sha256, &conf)) {
        boot_log("confirmed image in slot %c is invalid -> RECOVERY_REQUIRED",
                 slot_ch(d->rec.confirmed_slot));
        memset(&d->rec, 0, sizeof d->rec);
        return;
    }
    d->recovery = 0;
    d->active_slot = d->rec.confirmed_slot;
    d->active = conf;

    if (d->rec.state == META_PENDING) {
        image_info_t cand;
        int slot = d->rec.candidate_slot;

        if (slot_matches(slot, d->rec.candidate_version, d->rec.candidate_counter,
                         d->rec.candidate_sha256, &cand)) {
            meta_record_t next = d->rec;
            next.state = META_TRIAL;
            if (meta_commit(&d->rec, &d->meta_page, &next, NULL) == 0) {
                hook_point("F2");            /* trial marker is durable */
                d->active_slot = slot;
                d->active = cand;
                boot_log("pending image valid: trial marker committed, running slot %c",
                         slot_ch(slot));
            } else {
                boot_log("cannot write trial marker: staying on the confirmed image");
            }
        } else {
            boot_log("pending image in slot %c is not valid: dropped", slot_ch(slot));
            if (commit_back_to_confirmed(d) != 0) {
                boot_log("cannot write metadata (still pending on flash)");
            }
        }
    } else if (d->rec.state == META_TRIAL) {
        boot_log("restart during trial without CONFIRM: back to slot %c",
                 slot_ch(d->rec.confirmed_slot));
        if (commit_back_to_confirmed(d) != 0) {
            boot_log("cannot write metadata (still in trial on flash)");
        }
    }
}

/*
 * The payload descriptor is read from the active slot in flash every time it
 * is needed (not cached), so SAMPLE and CONFIRM act on the stored payload.
 */
static int read_active_descriptor(const device_t *d, uint32_t *step, uint32_t *health)
{
    uint8_t desc[IMG_DESC_LEN];

    if (flash_read(slot_off(d->active_slot) + IMG_HEADER_LEN, desc, sizeof desc) != 0) {
        return -1;
    }
    return image_parse_descriptor(desc, d->active.firmware_version, step, health) == IMG_OK
               ? 0 : -1;
}

/* ---- Commands ----------------------------------------------------------- */

static void cmd_status(const device_t *d)
{
    if (d->recovery) {
        puts("{\"ok\":true,\"state\":\"recovery_required\",\"active_slot\":null,"
             "\"firmware_version\":null,\"confirmed_counter\":null,"
             "\"payload_sha256\":null}");
        fflush(stdout);
        return;
    }
    printf("{\"ok\":true,\"state\":\"%s\",\"active_slot\":\"%c\","
           "\"firmware_version\":%" PRIu32 ",\"confirmed_counter\":%" PRIu64
           ",\"payload_sha256\":\"",
           state_name(d), slot_ch(d->active_slot),
           d->active.firmware_version, d->rec.confirmed_counter);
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
    if (d->recovery) {
        reply_err("RECOVERY_REQUIRED", "no valid image or metadata");
        return;
    }
    if (d->rec.state == META_TRIAL) {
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

    /* Anti-rollback: the counter must beat the CONFIRMED counter. */
    if (info.security_counter <= d->rec.confirmed_counter) {
        reply_err("ROLLBACK", "security counter not greater than confirmed counter");
        return;
    }

    /* Same image already pending: successful no-op. */
    if (d->rec.state == META_PENDING &&
        info.firmware_version == d->rec.candidate_version &&
        info.security_counter == d->rec.candidate_counter &&
        memcmp(info.payload_sha256, d->rec.candidate_sha256, 32) == 0) {
        printf("{\"ok\":true,\"slot\":\"%c\",\"firmware_version\":%" PRIu32 "}\n",
               slot_ch(d->rec.candidate_slot), info.firmware_version);
        fflush(stdout);
        return;
    }

    /* 1) image into the inactive slot (the confirmed slot is never touched),
     *    in two halves so a crash in the middle can be tested (F1) */
    int target = 1 - d->rec.confirmed_slot;
    size_t half = len / 2;
    if (flash_erase(slot_off(target), SLOT_SIZE) != 0 ||
        flash_program(slot_off(target), g_img, half) != 0 ||
        flash_sync() != 0) {
        reply_err("IO_ERROR", "flash write failed");
        return;
    }
    hook_point("F1");
    if (flash_program(slot_off(target) + (uint32_t)half, g_img + half, len - half) != 0 ||
        flash_sync() != 0) {
        reply_err("IO_ERROR", "flash write failed");
        return;
    }

    /* 2) only now record it: until this commit the old state stays valid */
    meta_record_t next = d->rec;
    next.state = META_PENDING;
    next.candidate_slot = (uint8_t)target;
    next.candidate_version = info.firmware_version;
    next.candidate_counter = info.security_counter;
    memcpy(next.candidate_sha256, info.payload_sha256, 32);
    if (meta_commit(&d->rec, &d->meta_page, &next, NULL) != 0) {
        reply_err("IO_ERROR", "metadata write failed");
        return;
    }

    printf("{\"ok\":true,\"slot\":\"%c\",\"firmware_version\":%" PRIu32 "}\n",
           slot_ch(target), info.firmware_version);
    fflush(stdout);
}

/* RESTART behaves exactly like killing the process and starting it again. */
static void cmd_restart(device_t *d)
{
    device_boot(d);
    if (d->recovery) {
        reply_err("RECOVERY_REQUIRED", "no valid image or metadata");
        return;
    }
    printf("{\"ok\":true,\"state\":\"%s\"}\n", state_name(d));
    fflush(stdout);
}

static void cmd_confirm(device_t *d)
{
    uint32_t step, health;

    if (d->recovery) {
        reply_err("RECOVERY_REQUIRED", "no valid image or metadata");
        return;
    }
    if (d->rec.state != META_TRIAL) {
        reply_err("NOT_IN_TRIAL", "CONFIRM is only valid during trial");
        return;
    }
    if (read_active_descriptor(d, &step, &health) != 0) {
        reply_err("IO_ERROR", "cannot read payload descriptor");
        return;
    }
    if (health == 0) {
        /* Failed confirm: nothing is written. */
        reply_err("UNHEALTHY", "health_ok=0 blocks CONFIRM");
        return;
    }

    /* One record = version, counter and slot switch together (single decision). */
    meta_record_t next = d->rec;
    next.state = META_CONFIRMED;
    next.confirmed_slot = d->rec.candidate_slot;
    next.confirmed_version = d->rec.candidate_version;
    next.confirmed_counter = d->rec.candidate_counter;
    memcpy(next.confirmed_sha256, d->rec.candidate_sha256, 32);
    clear_candidate(&next);
    if (meta_commit(&d->rec, &d->meta_page, &next, "F3") != 0) {
        reply_err("IO_ERROR", "metadata write failed");
        return;
    }
    hook_point("F4");                        /* committed, reply not sent yet */

    printf("{\"ok\":true,\"firmware_version\":%" PRIu32 ",\"confirmed_counter\":%" PRIu64 "}\n",
           d->rec.confirmed_version, d->rec.confirmed_counter);
    fflush(stdout);
}

static void cmd_sample(device_t *d)
{
    uint32_t step, health;

    if (d->recovery) {
        reply_err("RECOVERY_REQUIRED", "no valid image or metadata");
        return;
    }
    if (read_active_descriptor(d, &step, &health) != 0) {
        reply_err("IO_ERROR", "cannot read payload descriptor");
        return;
    }
    d->runtime_counter += step;
    printf("{\"ok\":true,\"sample_step\":%" PRIu32 ",\"sample_counter\":%" PRIu64 "}\n",
           step, d->runtime_counter);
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
    } else if (strcmp(cmd, "CONFIRM") == 0) {
        cmd_confirm(d);
    } else if (strcmp(cmd, "SAMPLE") == 0) {
        cmd_sample(d);
    } else if (strcmp(cmd, "QUIT") == 0) {
        puts("{\"ok\":true}");
        fflush(stdout);
        return 1;
    } else {
        reply_err("UNKNOWN_COMMAND", "unknown command");
    }
    return 0;
}
