#!/usr/bin/env python3
"""Test image and flash generator (stdlib only).

Signature is 64 zero bytes until step 7 (the real Fixture Generator / Ed25519
signing is added then). Keyword overrides let tests build deliberately broken
images.
"""
import argparse
import hashlib
import struct

FLASH_SIZE = 139264
SLOT_SIZE = 65536


def build_image(version=1, counter=1, step=10, health=1, payload_size=256,
                board=b"FG-GW-001", magic=b"FGIM", fmt=1, header_len=144,
                reserved=bytes(8), desc_magic=b"FGFW", desc_version=None,
                declared_size=None, sig=bytes(64), cut=None, extra=b""):
    if desc_version is None:
        desc_version = version
    desc = desc_magic + struct.pack("<III", desc_version, step, health)
    filler = bytes((i * 7 + version) & 0xFF for i in range(max(payload_size - 16, 0)))
    payload = (desc + filler)[:payload_size]
    if declared_size is None:
        declared_size = len(payload)
    board16 = board.ljust(16, b"\0")
    header = struct.pack("<4sHH16sIQI32s8s", magic, fmt, header_len, board16,
                         version, counter, declared_size,
                         hashlib.sha256(payload).digest(), reserved) + sig
    assert len(header) == 144, len(header)
    img = header + payload + extra
    return img[:cut] if cut is not None else img


def payload_sha_hex(img):
    return hashlib.sha256(img[144:]).hexdigest()


def make_flash(path, slot_a=None, slot_b=None):
    data = bytearray(b"\xff" * FLASH_SIZE)
    if slot_a:
        data[0:len(slot_a)] = slot_a
    if slot_b:
        data[SLOT_SIZE:SLOT_SIZE + len(slot_b)] = slot_b
    with open(path, "wb") as f:
        f.write(data)


def main():
    ap = argparse.ArgumentParser()
    sub = ap.add_subparsers(dest="cmd", required=True)
    pi = sub.add_parser("image")
    pi.add_argument("out")
    pi.add_argument("--version", type=int, default=1)
    pi.add_argument("--counter", type=int, default=1)
    pi.add_argument("--step", type=int, default=10)
    pi.add_argument("--health", type=int, default=1)
    pi.add_argument("--payload-size", type=int, default=256)
    pf = sub.add_parser("flash")
    pf.add_argument("out")
    pf.add_argument("base_image", help="image placed in slot A")
    a = ap.parse_args()
    if a.cmd == "image":
        with open(a.out, "wb") as f:
            f.write(build_image(a.version, a.counter, a.step, a.health, a.payload_size))
    else:
        make_flash(a.out, open(a.base_image, "rb").read())


if __name__ == "__main__":
    main()
