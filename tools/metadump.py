#!/usr/bin/env python3
"""Decode / build the two metadata pages (layout: see meta.h).

CLI:  python3 tools/metadump.py flash.bin      -> limited metadata dump
"""
import struct
import sys
import zlib

META0, META1, PAGE = 131072, 135168, 4096
RECORD_LEN = 112
BODY = struct.Struct("<4sHHQBBBBIQ32sIQ32s")          # 108 bytes, CRC follows
STATES = {1: "confirmed", 2: "pending", 3: "trial"}
STATE_IDS = {v: k for k, v in STATES.items()}
assert BODY.size == 108


def encode_record(seq, state, conf_slot, conf_ver, conf_ctr, conf_sha,
                  cand_slot=0, cand_ver=0, cand_ctr=0, cand_sha=bytes(32)):
    """Slots are 0/1, hashes are raw 32 bytes. Returns the 112-byte record."""
    body = BODY.pack(b"FGMD", 1, RECORD_LEN, seq, STATE_IDS[state], conf_slot,
                     cand_slot, 0, conf_ver, conf_ctr, conf_sha,
                     cand_ver, cand_ctr, cand_sha)
    return body + struct.pack("<I", zlib.crc32(body) & 0xFFFFFFFF)


def decode_page(page):
    """-> {'status': 'blank'|'invalid'|'valid', ...fields when valid}"""
    if page == b"\xff" * len(page):
        return {"status": "blank"}
    rec = page[:RECORD_LEN]
    body, crc = rec[:108], struct.unpack("<I", rec[108:])[0]
    (magic, layout, rlen, seq, state, cslot, kslot, rsv, cver, cctr, csha,
     kver, kctr, ksha) = BODY.unpack(body)
    if (magic != b"FGMD" or layout != 1 or rlen != RECORD_LEN or
            crc != zlib.crc32(body) & 0xFFFFFFFF or
            page[RECORD_LEN:] != b"\xff" * (len(page) - RECORD_LEN) or
            state not in STATES):
        return {"status": "invalid"}
    return {"status": "valid", "seq": seq, "state": STATES[state],
            "confirmed_slot": "AB"[cslot], "confirmed_version": cver,
            "confirmed_counter": cctr, "confirmed_sha256": csha.hex(),
            "candidate_slot": "AB"[kslot], "candidate_version": kver,
            "candidate_counter": kctr, "candidate_sha256": ksha.hex()}


def read_pages(flash_bytes):
    return [decode_page(flash_bytes[META0:META0 + PAGE]),
            decode_page(flash_bytes[META1:META1 + PAGE])]


def describe(m):
    if m["status"] != "valid":
        return m["status"]
    s = (f"valid seq={m['seq']} state={m['state']} confirmed={m['confirmed_slot']} "
         f"v{m['confirmed_version']} c{m['confirmed_counter']}")
    if m["state"] != "confirmed":
        s += (f" candidate={m['candidate_slot']} v{m['candidate_version']} "
              f"c{m['candidate_counter']}")
    return s


def main():
    with open(sys.argv[1], "rb") as f:
        data = f.read()
    for i, m in enumerate(read_pages(data)):
        print(f"meta{i}: {describe(m)}")


if __name__ == "__main__":
    main()
