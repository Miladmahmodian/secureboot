# Design report: secure update and recovery model (FG-GW-001)

**Result.** Install, trial, confirm, anti-rollback and recovery run on a PC with a file as flash.
E01-E10 are covered by automated tests (table in section 5). A failed check gives a non-zero exit code.
Scope: logic only. Nothing here is measured on an MCU.

## 1. Architecture

```
offset   0x00000  +---------------------------+
                  | Slot A  (64 KiB)          |  144-byte header + payload
         0x10000  +---------------------------+
                  | Slot B  (64 KiB)          |  each slot holds a complete, bootable image
         0x20000  +---------------------------+
                  | Meta page 0 (4 KiB)       |  one 112-byte record, rest stays 0xFF
         0x21000  +---------------------------+
                  | Meta page 1 (4 KiB)       |  the other copy (older or newer)
         0x22000  +---------------------------+  = 139264 bytes
```

**One record decides everything**: state (confirmed / pending / trial), the confirmed slot,
version, counter and hash, and the candidate's. It has a sequence number and a CRC-32.

**Boot is the only place state changes.** `RESTART` and "kill the process" run the same function.

| Record on flash | Boot does |
|---|---|
| confirmed | run the confirmed image |
| pending, candidate valid | write the *trial* record, run the candidate |
| pending, candidate broken | write *confirmed*, run the confirmed image |
| trial (no CONFIRM happened) | write *confirmed*, run the previous image |
| no valid record, both pages blank | first boot: build the record from slot A |
| no valid record, pages damaged / confirmed image invalid | `recovery_required`, write nothing |

```
INSTALL: check image -> write inactive slot -> commit "pending"
RESTART: pending -> trial        RESTART again: trial -> confirmed (old image)
CONFIRM: trial -> confirmed (new image), only if health_ok=1
```

## 2. Why this architecture, and where it fits

**Idea:** two full images, both bootable, plus one tiny record that says which one to run.
An update is "write the inactive slot, then flip the record". Nothing is ever copied.

Why it is good:
- **Atomic by construction.** The only thing that must be atomic is a 112-byte record, and it is
  written to the page that does *not* hold the current record. A power cut leaves the old record or the new one.
- **Rollback is one commit**, not a copy back. The old image never moved, so it is still there.
- **Less flash wear and a faster update**: each image is written once. No swap, no second copy.
- **Little logic to get wrong**: one boot function, one record, one commit routine. That is what made
  the exhaustive crash tests (every flash step) possible.

Where it fits, and where it does not (compared with a swap-based bootloader such as wolfBoot,
which keeps the running image at a fixed BOOT address and swaps or copies the update into it;
this is my reading of its documented design, so check its manual before quoting it):

| | This model (A/B slots + record) | Swap-based (wolfBoot style) |
|---|---|---|
| Where the image runs | straight from the slot the record names | always from one BOOT partition |
| Flash needed | 2 full images always | BOOT + UPDATE + a swap sector; UPDATE can sit in external flash |
| Update / rollback cost | one slot write + one commit | image copy or swap, each time |
| Flash wear | low | higher (sectors rewritten on swap) |
| Needs from the hardware | core can execute from **both** slots (same-address bank remap, or position-independent / per-slot builds) | one link address, execution only from internal flash |
| Best on | enough memory in one fast flash: dual-bank MCUs, application processors with fast memory-mapped (XIP) flash, gateways like this one | small internal flash + large external flash as storage over a slower bus; the code that runs must live in fast internal flash |

Rule of thumb: if the memory can hold two images and the core can boot either, use A/B slots.
If internal flash is the scarce resource and the update only has to be *stored* somewhere cheap,
a swap design wins, because only one image must ever live in the fast memory.

## 3. Design choices (the short version)

- **Copy, then commit, then publish.** Example from `cmd_confirm`:
  ```c
  meta_record_t next = d->rec;                 /* work on a copy */
  next.state = META_CONFIRMED;
  next.confirmed_slot = d->rec.candidate_slot; /* ... switch version, counter, hash ... */
  clear_candidate(&next);
  if (meta_commit(&d->rec, &d->meta_page, &next, "F3") != 0) { reply_err(...); return; }
  ```
  `d->rec` always equals what is on flash. `meta_commit` updates it only *after* the write succeeded.
  If the commit fails (or the process dies half way), memory and flash cannot disagree, and the error
  path needs no undo code. Editing `d->rec` first would leave a half-changed state in RAM after a failed write.
  `meta_commit` also owns the sequence number, so callers cannot get it wrong.
- **Data first, pointer second.** The image is written and synced before the record that names it.
  A cut in between leaves an unreferenced slot, which is harmless.
- **Two pages, never overwrite the only valid one.** Erase the *other* page, program, sync.
  Newest valid page wins (sequence number). Bytes after the record must stay 0xFF, so damage anywhere
  in a page is detected, not only inside the record.
- **Validate before writing, and again at boot.** INSTALL checks the image before touching flash.
  Boot re-checks the confirmed image and any candidate, and compares them with the record
  (version, counter, hash), so a slot that changed behind the device's back is not trusted.
- **Read from flash, do not cache.** `SAMPLE` and `CONFIRM` read the payload descriptor from the
  active slot each time, so they act on the stored bytes.
- **Strict flash model.** `program` fails if a bit would go 0 to 1. A missing erase becomes a test failure,
  not silent corruption.
- **Hooks do not change behaviour.** The writes are always split in two halves; a hook only decides
  whether to die between them. Tests run the same path as production.
- **Crypto.** Monocypher (Ed25519 verify) + a small SHA-256, both against known-answer vectors. The test
  signer is separate pure-Python code, so signer and verifier cross-check each other.
  The public key is compiled in; the image cannot bring its own.

## 4. How it was verified

- About 60 automated tests in layers: flash model, parser, state machine, persistence, interruptions, crypto.
- **Crash sweep**: the device is killed after every durable flash step of INSTALL -> RESTART -> CONFIRM
  (two scenarios) and of first boot. After each kill the restart must land in an allowed, consistent state,
  and both outcomes (old / new) must occur in each phase, so the sweep cannot pass by accident.
- **Mutation checks**: 13 deliberate bugs (rollback check off, trial never reverted, CRC ignored,
  hash or signature check removed, commit overwrites the current page, ...) were each caught.
- Address/UB sanitizers on every suite. `make evidence` stores raw evidence.

## 5. Acceptance tests

| ID | Where it is tested |
|---|---|
| E01 | `test_step6` `test_E01_valid_update_flow` (+ evidence) |
| E02, E03, E04 | `test_step7` `test_E02_*`, `test_E03_*`, `test_E04_*` |
| E05 | `test_step5` `test_counter_must_beat_confirmed_counter`; `test_step6` acknowledged-confirm test |
| E06 | `test_step3` `test_rejected_images` (21 cases), `test_file_larger_than_slot`, `test_max_size_image_fits` |
| E07 | `test_step6` F1 tests + crash sweeps (+ evidence) |
| E08 | `test_step4` revert / unhealthy tests; `test_step6` F2 tests (+ evidence) |
| E09 | `test_step6` F3, F4, sweeps (+ evidence) |
| E10 | `test_step5` corrupt older / newest / both copies, bit flip, padding, torn commit |

## 6. Limits and open points

- **Newest copy damaged**: the device falls back to the older valid record. That can be an older state
  (a confirmed v2 may come back as v1). The contract allows "recover from the valid copy", and torn
  commits need it, but it is a rollback a physical attacker could use. A full flash erase is out of scope (contract).
- **Anti-rollback compares the counter only** (the contract states only that rule).
- **Signed range**: `contract.md` says bytes 0..79; the brief says header..payload. Implemented as `contract.md`.
- `active_slot` is reported as `"A"` / `"B"`; the brief also says "Slot 1".
- The pure-Python signer is not constant-time. It is test tooling only.
- This model never executes the image. "Both slots bootable" is an assumption about the target hardware.
