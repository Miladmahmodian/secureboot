# API usage

The device is a line-based process. One command per line on stdin, **one JSON object per line on stdout**.
Diagnostics (`[boot] ...`, `[hook] ...`) go to stderr only.

```
fg_device --flash flash.bin [--hook F1..F4[@n]] [--crash-after N]
```

| Option | Meaning |
|---|---|
| `--flash FILE` | The flash image (139264 bytes). Created blank (0xFF) if missing. |
| `--hook F1..F4` | Kill the process (SIGKILL) at an interruption point. `@n` = the n-th time it is reached. |
| `--crash-after N` | Kill the process after the N-th durable flash step (erase, or half of a program). |

Killing the process and starting it again is the same as `RESTART`: both run the boot logic.

## Commands

| Command | Success reply | Notes |
|---|---|---|
| `STATUS` | `{"ok":true,"state":"confirmed","active_slot":"A","firmware_version":1,"confirmed_counter":1,"payload_sha256":"<hex>"}` | `state`: `confirmed`, `pending`, `trial`, `recovery_required` (then the other fields are `null`). In `trial`, version is the new one, `confirmed_counter` is still the old one. |
| `INSTALL path` | `{"ok":true,"slot":"B","firmware_version":2}` | Writes the inactive slot, then records `pending`. Same pending image again = ok, no write. A new image replaces a pending one. Not allowed in `trial`. |
| `RESTART` | `{"ok":true,"state":"trial"}` | pending -> trial; trial (no CONFIRM) -> back to the previous image; confirmed -> unchanged. Resets the SAMPLE counter. |
| `CONFIRM` | `{"ok":true,"firmware_version":2,"confirmed_counter":2}` | Only in `trial`, only if `health_ok=1`. One durable record switches version, counter and slot. |
| `SAMPLE` | `{"ok":true,"sample_step":25,"sample_counter":50}` | Adds `sample_step` (read from the active payload in flash) to a counter that starts at 0 after every restart. |
| `QUIT` | `{"ok":true}` | |

## Errors

`{"ok":false,"code":"<CODE>","message":"..."}`. Nothing is written to flash when a command fails.

| Code | When |
|---|---|
| `CONFLICT` | INSTALL during trial |
| `ROLLBACK` | image counter is not greater than the confirmed counter |
| `NOT_IN_TRIAL` | CONFIRM outside trial |
| `UNHEALTHY` | CONFIRM with `health_ok=0` |
| `RECOVERY_REQUIRED` | no valid image or no valid metadata; every command except STATUS/QUIT refuses |
| `BAD_SIGNATURE`, `HASH_MISMATCH` | signature / payload hash check failed |
| `BOARD_MISMATCH` | board_id differs (all 16 bytes compared) |
| `TRUNCATED`, `TOO_LARGE`, `BAD_SIZE` | file shorter than declared, bigger than a slot, or payload_size out of range / not matching the file length |
| `BAD_MAGIC`, `BAD_FORMAT`, `BAD_HEADER_LEN`, `BAD_VERSION`, `BAD_COUNTER`, `BAD_RESERVED`, `BAD_DESCRIPTOR` | header or payload-descriptor field out of range |
| `IO_ERROR`, `BAD_ARG`, `UNKNOWN_COMMAND` | file/flash error, missing argument, unknown command |

## Image format (contract.md)

144-byte little-endian header + payload. Signature = Ed25519 over header bytes 0..79 (which contain the payload SHA-256).
The public key is compiled in (`pubkey.h`), never read from the image.
