# FG-GW-001 secure update model (PC, file as flash)

Boot installation and firmware recovery logic for the industrial gateway, running on a PC.
Flash is a 139264-byte file. Failures are simulated by killing the process.
C17 + Python tooling. Report: `REPORT.md`. Commands and JSON: `API_USAGE.md`. AI use: `AI_USAGE.md`.

## Build and test (fresh Ubuntu)

Needs `gcc`, `make`, `python3` (3.8+). pip cryptography package, no network.

**Eclipse CDT / PyCharm**: add all `*.c` / `*.h` (including `vendor/monocypher/`) to the project;
exclude `tests/`, `tools/`, `keys/` from the C build. The Python tests default to
`./Debug/secureboot`; run them from the project root, or set `FG_DEVICE=path/to/binary`.

```sh
python3 tests/test_step5.py          # one suite, verbose
FG_QUIET=1 python3 tests/test_step5.py   # summary only
```

## Try it by hand

```sh
python3 tools/imagegen.py image base.bin && python3 tools/imagegen.py flash flash.bin base.bin
python3 tools/imagegen.py image v2.bin --version 2 --counter 2
printf 'STATUS\nINSTALL v2.bin\nRESTART\nSAMPLE\nCONFIRM\nSTATUS\nQUIT\n' | ./fg_device --flash flash.bin
python3 tools/metadump.py flash.bin          # limited metadata dump
```

## Layout

| Path                                        | What                                                                                            |
| ------------------------------------------- | ----------------------------------------------------------------------------------------------- |
| `main.c`, `device.c`                        | command loop, boot logic, INSTALL / CONFIRM / SAMPLE                                            |
| `meta.c`                                    | two-page metadata: record, CRC, commit                                                          |
| `image.c`, `sha256.c`, `vendor/monocypher/` | header + payload checks, SHA-256, Ed25519 verify                                                |
| `flash_file.c`                              | file-backed flash: 4 KiB erase to 0xFF, program only clears bits                                |
| `hooks.c`                                   | interruption points F1..F4 and `--crash-after`                                                  |
| `pubkey.h`                                  | trusted public key (lab demo key), injected at build time                                       |
| `tools/`                                    | image/flash generator, Python cryptography package Ed25519 signer, key generator, metadata dump |
| `tests/`                                    | one suite per step, plus flash and crypto known-answer tests                                    |
| `evidence/`                                 | raw evidence for E01, E07, E08, E09 (see below)                                                 |

## Changing the trusted key (blind test)

Lab keys only: `python3 tools/genkey.py demo|alt` (seeds in `keys/`, deterministic, not secret).

## Evidence

`make evidence` writes one folder per scenario in `evidence/<test>/`:
`evidence.json` (input image + hash, interruption point, command log, STATUS after restart,
slot hashes, metadata dump at the interruption and after the restart), `commands.log`,
`flash_at_interruption.bin`, `flash_after_restart.bin`.
Failed runs are kept the same way: nothing is deleted.

## Release (local Git)

```sh
git init && git add -A && git commit -m "final"
git tag -a final -m "assessment delivery" && git rev-parse HEAD   # Commit ID for the delivery form
zip -r delivery.zip . -x '.git/*'
```

## Assumptions to confirm

Signed range is header bytes 0..79 (contract.md; the brief says header..payload, the payload is
bound through the hash inside the range). Anti-rollback compares the counter only. `active_slot`
is reported as `"A"`/`"B"`. Details in `REPORT.md` section 5.
