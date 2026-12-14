#!/usr/bin/env python3
"""Step 3 tests: INSTALL with structural checks, STATUS, RESTART.

Runs fg_device as a child process, talks to it over stdin/stdout and inspects
flash.bin directly. Exit code is non-zero if any test fails.
"""
import json
import os
import subprocess
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "tools"))
import imagegen as ig  # noqa: E402

BIN = os.environ.get("FG_DEVICE", "./fg_device")
SLOT_A, SLOT_B = 0, 65536


class Dev:
    def __init__(self, flash):
        self.p = subprocess.Popen([BIN, "--flash", flash], stdin=subprocess.PIPE,
                                  stdout=subprocess.PIPE, text=True, bufsize=1)

    def cmd(self, line):
        self.p.stdin.write(line + "\n")
        self.p.stdin.flush()
        out = self.p.stdout.readline()
        if not out:
            raise RuntimeError("fg_device closed its output")
        return json.loads(out)

    def close(self):
        try:
            self.cmd("QUIT")
        except Exception:
            pass
        self.p.stdin.close()
        self.p.stdout.close()
        self.p.wait(timeout=5)


class Step3(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.flash = os.path.join(self.tmp.name, "flash.bin")
        self.base = ig.build_image(version=1, counter=1)
        ig.make_flash(self.flash, self.base)
        self.dev = Dev(self.flash)

    def tearDown(self):
        self.dev.close()
        self.tmp.cleanup()

    def img(self, name, data):
        path = os.path.join(self.tmp.name, name)
        with open(path, "wb") as f:
            f.write(data)
        return path

    def flash_bytes(self):
        with open(self.flash, "rb") as f:
            return f.read()

    # ---- boot / status -----------------------------------------------------

    def test_boot_status(self):
        s = self.dev.cmd("STATUS")
        self.assertEqual(s["ok"], True)
        self.assertEqual(s["state"], "confirmed")
        self.assertEqual(s["active_slot"], "A")
        self.assertEqual(s["firmware_version"], 1)
        self.assertEqual(s["confirmed_counter"], 1)
        self.assertEqual(s["payload_sha256"], ig.payload_sha_hex(self.base))

    def test_blank_flash_is_recovery_required(self):
        self.dev.close()
        ig.make_flash(self.flash)
        self.dev = Dev(self.flash)
        self.assertEqual(self.dev.cmd("STATUS")["state"], "recovery_required")
        r = self.dev.cmd("INSTALL nothing.bin")
        self.assertEqual((r["ok"], r["code"]), (False, "RECOVERY_REQUIRED"))

    def test_unknown_command(self):
        r = self.dev.cmd("DANCE")
        self.assertEqual((r["ok"], r["code"]), (False, "UNKNOWN_COMMAND"))

    # ---- valid install / restart -------------------------------------------

    def test_install_restart_trial(self):
        before = self.flash_bytes()
        v2 = ig.build_image(version=2, counter=2)
        r = self.dev.cmd("INSTALL " + self.img("v2.bin", v2))
        self.assertEqual((r["ok"], r["slot"], r["firmware_version"]), (True, "B", 2))

        after = self.flash_bytes()
        self.assertEqual(after[SLOT_B:SLOT_B + len(v2)], v2)       # bytes landed
        self.assertEqual(after[SLOT_A:SLOT_B], before[SLOT_A:SLOT_B])  # slot A untouched
        s = self.dev.cmd("STATUS")                                  # still old version
        self.assertEqual((s["state"], s["active_slot"], s["firmware_version"]),
                         ("pending", "A", 1))

        self.assertEqual(self.dev.cmd("RESTART")["ok"], True)
        s = self.dev.cmd("STATUS")
        self.assertEqual((s["state"], s["active_slot"], s["firmware_version"],
                          s["confirmed_counter"]), ("trial", "B", 2, 1))
        self.assertEqual(s["payload_sha256"], ig.payload_sha_hex(v2))

    def test_install_conflict_during_trial(self):
        v2 = self.img("v2.bin", ig.build_image(version=2, counter=2))
        self.dev.cmd("INSTALL " + v2)
        self.dev.cmd("RESTART")
        r = self.dev.cmd("INSTALL " + v2)
        self.assertEqual((r["ok"], r["code"]), (False, "CONFLICT"))

    def test_duplicate_and_replace_pending(self):
        v2 = ig.build_image(version=2, counter=2)
        p2 = self.img("v2.bin", v2)
        self.assertEqual(self.dev.cmd("INSTALL " + p2)["ok"], True)
        snap = self.flash_bytes()
        self.assertEqual(self.dev.cmd("INSTALL " + p2)["ok"], True)   # no-op
        self.assertEqual(self.flash_bytes(), snap)

        v3 = ig.build_image(version=3, counter=3)
        self.assertEqual(self.dev.cmd("INSTALL " + self.img("v3.bin", v3))["ok"], True)
        self.assertEqual(self.flash_bytes()[SLOT_B:SLOT_B + len(v3)], v3)
        s = self.dev.cmd("STATUS")
        self.assertEqual((s["firmware_version"], s["confirmed_counter"]), (1, 1))

    def test_max_size_image_fits(self):
        big = ig.build_image(version=2, counter=2, payload_size=65392)
        self.assertEqual(len(big), 65536)
        r = self.dev.cmd("INSTALL " + self.img("big.bin", big))
        self.assertEqual(r["ok"], True)
        self.assertEqual(self.flash_bytes()[SLOT_B:SLOT_B + 65536], big)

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
        ("reserved_nonzero", dict(reserved=b"\x00\x00\x00\x00\x00\x00\x00\x01"), "BAD_RESERVED"),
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
                path = self.img(name + ".bin", ig.build_image(**kw))
                flash_before = self.flash_bytes()
                status_before = self.dev.cmd("STATUS")
                r = self.dev.cmd("INSTALL " + path)
                self.assertEqual((r["ok"], r["code"]), (False, code))
                self.assertEqual(self.flash_bytes(), flash_before)
                self.assertEqual(self.dev.cmd("STATUS"), status_before)

    def test_file_larger_than_slot(self):
        path = self.img("huge.bin", ig.build_image(version=2, counter=2) + bytes(70000))
        before = self.flash_bytes()
        r = self.dev.cmd("INSTALL " + path)
        self.assertEqual((r["ok"], r["code"]), (False, "TOO_LARGE"))
        self.assertEqual(self.flash_bytes(), before)

    def test_missing_file(self):
        r = self.dev.cmd("INSTALL /no/such/file.bin")
        self.assertEqual((r["ok"], r["code"]), (False, "IO_ERROR"))


if __name__ == "__main__":
    unittest.main()
