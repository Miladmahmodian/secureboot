#!/usr/bin/env python3
"""Step 3 tests (kept as regression): INSTALL with structural checks, STATUS, RESTART."""
import os
import sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from common import FlashTest, SLOT_A, SLOT_B, ig, log, run_tests


class Step3(FlashTest):
    # ---- boot / status -----------------------------------------------------

    def test_boot_status(self):
        self.expect_status("confirmed", "A", 1, 1, self.base)

    def test_blank_flash_is_recovery_required(self):
        self.dev.close()
        ig.make_flash(self.flash)                       # all 0xFF
        from common import Dev
        self.dev = Dev(self.flash)
        s = self.dev.cmd("STATUS")
        self.expect("state", s["state"], "recovery_required")
        r = self.dev.cmd("INSTALL nothing.bin")
        self.expect("INSTALL refused (ok, code)", (r["ok"], r["code"]),
                    (False, "RECOVERY_REQUIRED"))

    def test_unknown_command(self):
        r = self.dev.cmd("DANCE")
        self.expect("(ok, code)", (r["ok"], r["code"]), (False, "UNKNOWN_COMMAND"))

    # ---- valid install / restart -------------------------------------------

    def test_install_restart_trial(self):
        before = self.flash_bytes()
        path, v2 = self.img("v2.bin", version=2, counter=2)
        r = self.dev.cmd("INSTALL " + path)
        self.expect("install result (ok, slot, version)",
                    (r["ok"], r["slot"], r["firmware_version"]), (True, "B", 2))
        self.show_flash()

        after = self.flash_bytes()
        self.expect_slot("slot B holds v2", SLOT_B, v2)
        self.expect("slot A untouched", after[SLOT_A:SLOT_B] == before[SLOT_A:SLOT_B], True)
        self.expect_status("pending", "A", 1, 1)         # still running the old one

        self.expect("RESTART ok", self.dev.cmd("RESTART")["ok"], True)
        self.expect_status("trial", "B", 2, 1, v2)       # confirmed_counter still old

    def test_install_conflict_during_trial(self):
        path, _ = self.img("v2.bin", version=2, counter=2)
        self.dev.cmd("INSTALL " + path)
        self.dev.cmd("RESTART")
        r = self.dev.cmd("INSTALL " + path)
        self.expect("(ok, code)", (r["ok"], r["code"]), (False, "CONFLICT"))

    def test_duplicate_and_replace_pending(self):
        p2, v2 = self.img("v2.bin", version=2, counter=2)
        self.expect("first install ok", self.dev.cmd("INSTALL " + p2)["ok"], True)
        snap = self.flash_bytes()
        self.expect("duplicate install ok", self.dev.cmd("INSTALL " + p2)["ok"], True)
        self.expect("duplicate left flash unchanged", self.flash_bytes() == snap, True)

        p3, v3 = self.img("v3.bin", version=3, counter=3)
        self.expect("replacing install ok", self.dev.cmd("INSTALL " + p3)["ok"], True)
        self.expect_slot("slot B now holds v3", SLOT_B, v3)
        self.expect_status("pending", "A", 1, 1)

    def test_max_size_image_fits(self):
        path, big = self.img("big.bin", version=2, counter=2, payload_size=65392)
        self.expect("image length", len(big), 65536)
        self.expect("install ok", self.dev.cmd("INSTALL " + path)["ok"], True)
        self.expect_slot("slot B holds the full 64 KiB image", SLOT_B, big)

    # ---- rejected images: nothing may change -------------------------------

    CASES = [
        ("bad_magic", dict(magic=b"XXXX"), "BAD_MAGIC"),
        ("bad_format", dict(fmt=2), "BAD_FORMAT"),
        ("bad_header_len", dict(header_len=145), "BAD_HEADER_LEN"),
        ("wrong_board", dict(board=b"FG-GW-002"), "BOARD_MISMATCH"),
        ("board_dirty_padding", dict(board=b"FG-GW-001" + bytes(6) + b"X"), "BOARD_MISMATCH"),
        ("version_zero", dict(version=0), "BAD_VERSION"),
        ("counter_zero", dict(counter=0), "BAD_COUNTER"),
        ("size_below_min", dict(payload_size=15), "BAD_SIZE"),
        ("declared_above_max", dict(declared_size=65393), "BAD_SIZE"),
        ("declared_overflow", dict(declared_size=0xFFFFFFFF), "BAD_SIZE"),
        ("declared_larger_than_file", dict(declared_size=1000), "TRUNCATED"),
        ("truncated_header", dict(cut=100), "TRUNCATED"),
        ("truncated_payload", dict(cut=144 + 100), "TRUNCATED"),
        ("empty_file", dict(cut=0), "TRUNCATED"),
        ("extra_trailing_byte", dict(extra=b"\x00"), "BAD_SIZE"),
        ("reserved_nonzero", dict(reserved=b"\x00" * 7 + b"\x01"), "BAD_RESERVED"),
        ("desc_bad_magic", dict(desc_magic=b"XXXX"), "BAD_DESCRIPTOR"),
        ("desc_version_mismatch", dict(version=2, counter=2, desc_version=3), "BAD_DESCRIPTOR"),
        ("step_zero", dict(version=2, counter=2, step=0), "BAD_DESCRIPTOR"),
        ("step_101", dict(version=2, counter=2, step=101), "BAD_DESCRIPTOR"),
        ("health_2", dict(version=2, counter=2, health=2), "BAD_DESCRIPTOR"),
    ]

    def test_rejected_images(self):
        for name, kw, code in self.CASES:
            with self.subTest(name):
                kw = dict(kw)
                kw.setdefault("version", 2)
                kw.setdefault("counter", 2)
                path, _ = self.img(name + ".bin", **kw)
                flash_before = self.flash_bytes()
                with self.quiet():
                    status_before = self.dev.cmd("STATUS")
                    r = self.dev.cmd("INSTALL " + path)
                    status_after = self.dev.cmd("STATUS")
                self.assertEqual((r["ok"], r["code"]), (False, code), name)
                self.assertEqual(self.flash_bytes(), flash_before, name + ": flash changed")
                self.assertEqual(status_after, status_before, name + ": status changed")
                log(f"[ok] {name:<26} -> {r['code']:<15} flash+status unchanged")

    def test_file_larger_than_slot(self):
        path, _ = self.img("huge.bin", version=2, counter=2, extra=bytes(70000))
        before = self.flash_bytes()
        r = self.dev.cmd("INSTALL " + path)
        self.expect("(ok, code)", (r["ok"], r["code"]), (False, "TOO_LARGE"))
        self.expect("flash unchanged", self.flash_bytes() == before, True)

    def test_missing_file(self):
        r = self.dev.cmd("INSTALL /no/such/file.bin")
        self.expect("(ok, code)", (r["ok"], r["code"]), (False, "IO_ERROR"))


if __name__ == "__main__":
    run_tests()
