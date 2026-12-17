#!/usr/bin/env python3
"""Step 7 tests: payload hash + Ed25519 signature (E02, E03, E04) and the boot-time re-check.

Images are signed by tools/ed25519.py (pure Python, RFC 8032) and verified by
Monocypher in the device: two independent implementations.
"""
import os
import shutil
import subprocess

from common import (Dev, FlashTest, SLOT_A, SLOT_B, ig, log, run_tests)

sys_ed = ig.ed25519
ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")
SOURCES = ["main.c", "device.c", "image.c", "meta.c", "hooks.c", "sha256.c", "flash_file.c",
           "vendor/monocypher/monocypher.c", "vendor/monocypher/monocypher-ed25519.c"]


def flip(data, offset, mask=0x01):
    b = bytearray(data)
    b[offset] ^= mask
    return bytes(b)


class Step7(FlashTest):
    # ---- helper: a rejected INSTALL changes nothing -------------------------

    def reject(self, label, data, code):
        path = self.put(label.replace(" ", "_") + ".bin", data)
        flash_before = self.flash_bytes()
        with self.quiet():
            status_before = self.dev.cmd("STATUS")
            r = self.dev.cmd("INSTALL " + path)
            status_after = self.dev.cmd("STATUS")
        self.assertEqual((r["ok"], r.get("code")), (False, code), label)
        self.assertEqual(self.flash_bytes(), flash_before, f"{label}: flash changed")
        self.assertEqual(status_after, status_before, f"{label}: status changed")
        log(f"[ok] {label:<46} -> {code:<15} flash + status unchanged")

    # ---- E02: modified after signing ----------------------------------------------

    def test_E02_modified_image_with_the_previous_signature(self):
        good = ig.build_image(version=2, counter=2, step=25)
        health = ig.build_image(version=2, counter=2, step=25, health=0)    # signed unhealthy
        self.reject("payload bit flipped (hash+sig stale)", flip(good, 144 + 30), "HASH_MISMATCH")
        self.reject("last payload byte flipped", flip(good, len(good) - 1), "HASH_MISMATCH")
        self.reject("unhealthy image patched to healthy",
                    health[:144 + 12] + (1).to_bytes(4, "little") + health[144 + 16:],
                    "HASH_MISMATCH")
        self.reject("counter 2 -> 9 in header, old signature", flip(good, 28, 0x0B),
                    "BAD_SIGNATURE")
        self.reject("payload changed, hash fixed, old signature",
                    ig.rehash(flip(good, 144 + 30)), "BAD_SIGNATURE")
        self.expect_status("confirmed", "A", 1, 1, self.base)

    # ---- E03: invalid signature, correct hash ---------------------------------------

    def test_E03_invalid_signature_with_a_correct_hash(self):
        good = ig.build_image(version=2, counter=2, step=25)
        other = ig.build_image(version=3, counter=3, step=40)
        sig = good[80:144]
        s_plus_l = int.from_bytes(sig[32:], "little") + sys_ed.Q

        cases = [
            ("signature R byte flipped", flip(good, 80), "BAD_SIGNATURE"),
            ("signature S byte flipped", flip(good, 143), "BAD_SIGNATURE"),
            ("signature all zeros", good[:80] + bytes(64) + good[144:], "BAD_SIGNATURE"),
            ("signature all 0xFF", good[:80] + b"\xff" * 64 + good[144:], "BAD_SIGNATURE"),
            ("signature of another image", good[:80] + other[80:144] + good[144:],
             "BAD_SIGNATURE"),
            ("signed by a key the build does not trust",
             ig.build_image(version=2, counter=2, step=25, key=ig.ALT_SEED), "BAD_SIGNATURE"),
            ("non-canonical S (S + L)",
             good[:112] + s_plus_l.to_bytes(32, "little") + good[144:], "BAD_SIGNATURE"),
        ]
        for label, data, code in cases:
            self.assertEqual(data[40:72], good[40:72], "test bug: hash field must stay correct")
            self.reject(label, data, code)

    # ---- E04: valid signature, wrong destination ----------------------------------------

    def test_E04_valid_signature_but_wrong_destination(self):
        self.reject("board FG-GW-002 (validly signed)",
                    ig.build_image(version=2, counter=2, board=b"FG-GW-002"), "BOARD_MISMATCH")
        self.reject("board id with dirty padding (validly signed)",
                    ig.build_image(version=2, counter=2, board=b"FG-GW-001" + bytes(6) + b"X"),
                    "BOARD_MISMATCH")
        self.reject("board id truncated (validly signed)",
                    ig.build_image(version=2, counter=2, board=b"FG-GW-00"), "BOARD_MISMATCH")

    # ---- a rejected image must not disturb a pending one ----------------------------------

    def test_rejected_image_leaves_a_pending_image_alone(self):
        path, v2 = self.img("v2.bin", version=2, counter=2, step=25)
        self.expect("pending v2 installed", self.dev.cmd("INSTALL " + path)["ok"], True)
        self.reject("bad signature over a pending image",
                    flip(ig.build_image(version=3, counter=3), 90), "BAD_SIGNATURE")
        self.expect_slot("slot B still holds v2", SLOT_B, v2)
        self.expect_status("pending", "A", 1, 1, self.base)
        self.expect("RESTART -> trial", self.dev.cmd("RESTART")["state"], "trial")
        self.expect_status("trial", "B", 2, 1, v2)

    # ---- the hash really is SHA-256 over every payload size ----------------------------------

    def test_valid_images_of_every_size_are_accepted(self):
        sizes = [16, 17, 55, 56, 57, 63, 64, 65, 119, 120, 121, 127, 128, 129, 1000, 4096, 65392]
        for n in sizes:
            path, data = self.img(f"s{n}.bin", version=2, counter=2, payload_size=n)
            with self.quiet():
                r = self.dev.cmd("INSTALL " + path)
            self.assertTrue(r["ok"], f"payload {n}: {r}")
            self.assertEqual(self.flash_bytes()[SLOT_B:SLOT_B + len(data)], data)
        log(f"[ok] {len(sizes)} sizes installed (SHA-256 padding boundaries incl. 55/56/64 "
            f"and the 65392 maximum)")

    # ---- boot re-checks the stored image -------------------------------------------------------

    def test_boot_drops_a_pending_image_whose_payload_changed(self):
        path, _ = self.img("v2.bin", version=2, counter=2)
        self.dev.cmd("INSTALL " + path)
        self.kill()
        self.patch(SLOT_B + 144 + 100, b"\x5a")                 # header intact, payload damaged
        self.start()
        self.expect_status("confirmed", "A", 1, 1, self.base)
        n = self.newest()
        self.expect("pending dropped (state, candidate_version)",
                    (n["state"], n["candidate_version"]), ("confirmed", 0))

    def test_boot_refuses_a_damaged_confirmed_image(self):
        self.kill()
        snapshot = self.flash_bytes()
        cases = {"payload byte": SLOT_A + 144 + 100, "signature byte": SLOT_A + 100,
                 "header counter": SLOT_A + 28, "payload hash field": SLOT_A + 50}
        for label, off in cases.items():
            with open(self.flash, "wb") as f:
                f.write(snapshot)
            self.patch(off, bytes([snapshot[off] ^ 0x40]))
            damaged = self.flash_bytes()
            self.start(quiet=True)
            with self.quiet():
                s = self.dev.cmd("STATUS")
                r = self.dev.cmd("INSTALL x.bin")
            self.dev.close()
            self.assertEqual(s["state"], "recovery_required", label)
            self.assertEqual(r["code"], "RECOVERY_REQUIRED", label)
            self.assertEqual(self.flash_bytes(), damaged, f"{label}: the device wrote to flash")
            log(f"[ok] damaged {label:<20} -> recovery_required, flash untouched")
        self.start(quiet=True)          # leave a running device for tearDown

    # ---- the trust anchor is the build, not the image ---------------------------------------------

    def test_a_build_with_another_public_key(self):
        cc = os.environ.get("CC", "gcc")
        if shutil.which(cc) is None:
            self.skipTest(f"{cc} not available")
        out = os.path.join(self.tmp.name, "fg_device_altkey")
        cmd = [cc, "-std=c17", "-O1", '-DFG_PUBKEY_HEADER="keys/alt_pubkey.h"', "-o", out] + SOURCES
        r = subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True)
        self.assertEqual(r.returncode, 0, r.stderr)
        log("built a second binary with keys/alt_pubkey.h as the trusted key")

        self.dev.close()
        ig.make_flash(self.flash, ig.build_image(version=1, counter=1, key=ig.ALT_SEED))
        self.dev = Dev(self.flash, history=self.history, binary=out)
        self.expect_status("confirmed", "A", 1, 1)               # base image: signed with alt key

        path, _ = self.img("alt_v2.bin", version=2, counter=2, key=ig.ALT_SEED)
        self.expect("alt-signed image accepted", self.dev.cmd("INSTALL " + path)["ok"], True)
        demo = self.img("demo_v3.bin", version=3, counter=3)[0]
        r = self.dev.cmd("INSTALL " + demo)
        self.expect("demo-signed image rejected (ok, code)", (r["ok"], r["code"]),
                    (False, "BAD_SIGNATURE"))


if __name__ == "__main__":
    run_tests()
