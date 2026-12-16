#!/usr/bin/env python3
"""Step 5 tests: persistent metadata, anti-rollback, recovery from damaged metadata.

"Power loss" here = SIGKILL of the device process (the next boot only sees
flash.bin). Flash damage is simulated by editing flash.bin while no process runs.
Hook-based interruption (F1-F4) is step 6.
"""
from common import (Dev, FlashTest, META0, META1, PAGE, SLOT_A, SLOT_B, ig, log, md,
                    run_tests)

GARBAGE = bytes((i * 37 + 11) & 0xFF for i in range(PAGE))


class Step5(FlashTest):
    # ---- helpers -----------------------------------------------------------

    def install(self, name, **kw):
        path, data = self.img(name, **kw)
        r = self.dev.cmd("INSTALL " + path)
        self.expect(f"INSTALL {name} ok", r["ok"], True)
        return data

    def to_confirmed_v2(self):
        """init [1,2] -> install [3,2] -> trial [3,4] -> confirm [5,4]; v2 in slot B."""
        v2 = self.install("v2.bin", version=2, counter=2)
        self.reboot()
        self.expect("CONFIRM ok", self.dev.cmd("CONFIRM")["ok"], True)
        self.expect("metadata sequences", self.seqs(), [5, 4])
        return v2

    # ---- first boot --------------------------------------------------------

    def test_first_boot_initialises_both_pages(self):
        self.show_meta()
        m0, m1 = self.meta()
        self.expect("page0 (status, seq, state)", (m0["status"], m0["seq"], m0["state"]),
                    ("valid", 1, "confirmed"))
        self.expect("page1 (status, seq, state)", (m1["status"], m1["seq"], m1["state"]),
                    ("valid", 2, "confirmed"))
        self.expect("record names slot A (slot, version, counter)",
                    (m1["confirmed_slot"], m1["confirmed_version"], m1["confirmed_counter"]),
                    ("A", 1, 1))
        self.expect("record holds the payload hash", m1["confirmed_sha256"],
                    ig.payload_sha_hex(self.base))
        self.expect_status("confirmed", "A", 1, 1, self.base)

    def test_interrupted_first_boot_is_retried(self):
        self.dev.close()
        ig.make_flash(self.flash, self.base)
        rec = md.encode_record(1, "confirmed", 0, 1, 1, bytes.fromhex(ig.payload_sha_hex(self.base)))
        self.patch(META0, rec[:50])                       # torn write, page 1 still blank
        self.show_meta()
        self.start()
        self.show_meta()
        self.expect_status("confirmed", "A", 1, 1, self.base)
        self.expect("both pages valid again", self.seqs(), [1, 2])

    def test_no_metadata_and_no_valid_slot_a_is_recovery_required(self):
        cases = {"blank flash": None, "garbage in slot A": b"\x00" * 300}
        for name, slot_a in cases.items():
            with self.subTest(name):
                self.dev.close()
                ig.make_flash(self.flash, slot_a)
                before = self.flash_bytes()
                self.start()
                s = self.dev.cmd("STATUS")
                self.expect(f"{name}: state", s["state"], "recovery_required")
                self.expect(f"{name}: device wrote nothing", self.flash_bytes() == before, True)

    # ---- durability of the state machine -----------------------------------

    def test_pending_trial_revert_survive_kill(self):
        v2 = self.install("v2.bin", version=2, counter=2)
        self.show_meta()
        n = self.newest()
        self.expect("after INSTALL (seq, state, candidate)",
                    (n["seq"], n["state"], (n["candidate_slot"], n["candidate_version"],
                                            n["candidate_counter"])),
                    (3, "pending", ("B", 2, 2)))

        self.reboot()                                     # pending -> trial
        self.expect_status("trial", "B", 2, 1, v2)
        self.show_meta()
        self.expect("trial marker is durable (seq, state)",
                    (self.newest()["seq"], self.newest()["state"]), (4, "trial"))

        self.reboot()                                     # no CONFIRM -> back
        self.expect_status("confirmed", "A", 1, 1, self.base)
        self.show_meta()
        n = self.newest()
        self.expect("revert is durable (seq, state, candidate_version)",
                    (n["seq"], n["state"], n["candidate_version"]), (5, "confirmed", 0))

    def test_confirm_is_durable_and_clean_boot_writes_nothing(self):
        v2 = self.to_confirmed_v2()
        self.show_meta()
        n = self.newest()
        self.expect("record (state, slot, version, counter)",
                    (n["state"], n["confirmed_slot"], n["confirmed_version"],
                     n["confirmed_counter"]), ("confirmed", "B", 2, 2))
        self.expect("record hash is v2's", n["confirmed_sha256"], ig.payload_sha_hex(v2))
        snapshot = self.flash_bytes()

        self.reboot()
        self.expect_status("confirmed", "B", 2, 2, v2)
        self.reboot()
        self.expect_status("confirmed", "B", 2, 2, v2)
        self.expect("two clean boots left flash.bin untouched",
                    self.flash_bytes() == snapshot, True)

    def test_restart_command_equals_kill(self):
        self.install("v2.bin", version=2, counter=2)
        self.expect("RESTART -> trial", self.dev.cmd("RESTART")["state"], "trial")
        self.reboot()                                     # kill while in trial
        self.expect_status("confirmed", "A", 1, 1, self.base)

    # ---- anti-rollback -------------------------------------------------------

    def test_counter_must_beat_confirmed_counter(self):
        v2 = self.to_confirmed_v2()
        for name, kw in [("older version, counter 1", dict(version=1, counter=1)),
                         ("new version, same counter 2", dict(version=5, counter=2))]:
            with self.subTest(name):
                path, _ = self.img("x.bin", **kw)
                before = self.flash_bytes()
                r = self.dev.cmd("INSTALL " + path)
                self.expect(f"{name} (ok, code)", (r["ok"], r["code"]), (False, "ROLLBACK"))
                self.expect(f"{name}: flash unchanged", self.flash_bytes() == before, True)

        self.reboot()                                     # E05: must survive a restart
        path, _ = self.img("old.bin", version=1, counter=1)
        r = self.dev.cmd("INSTALL " + path)
        self.expect("after restart, old image still rejected", r.get("code"), "ROLLBACK")
        self.expect_status("confirmed", "B", 2, 2, v2)

        v3 = self.install("v3.bin", version=3, counter=3)
        self.expect_slot("v3 went to the inactive slot A", SLOT_A, v3)

    def test_pending_can_be_replaced_by_any_counter_above_confirmed(self):
        self.install("c5.bin", version=2, counter=5)
        self.install("c3.bin", version=3, counter=3)      # lower than the pending one, still > 1
        self.expect("pending replaced", self.newest()["candidate_counter"], 3)
        self.expect_status("pending", "A", 1, 1)          # confirmed counter unchanged

    # ---- metadata mechanics ----------------------------------------------------

    def test_pages_alternate_and_keep_previous_record(self):
        self.expect("after first boot", self.seqs(), [1, 2])
        self.install("v2.bin", version=2, counter=2)
        self.expect("after INSTALL (page 0 rewritten)", self.seqs(), [3, 2])
        self.reboot()
        self.expect("after trial marker (page 1 rewritten)", self.seqs(), [3, 4])
        self.dev.cmd("CONFIRM")
        self.expect("after CONFIRM (page 0 rewritten)", self.seqs(), [5, 4])
        self.show_meta()

    # ---- E10: damaged metadata ---------------------------------------------------

    def test_corrupt_older_copy_is_harmless_and_healed_by_next_commit(self):
        v2 = self.to_confirmed_v2()
        self.kill()
        self.patch(META1, GARBAGE)
        self.show_meta()
        self.start()
        self.expect_status("confirmed", "B", 2, 2, v2)
        self.expect("older copy still damaged (no write on a clean boot)",
                    self.meta()[1]["status"], "invalid")
        self.install("v3.bin", version=3, counter=3)
        self.expect("next commit restored the redundancy", self.seqs(), [5, 6])

    def test_corrupt_newest_copy_recovers_from_the_older_valid_one(self):
        self.to_confirmed_v2()                            # pages [5 confirmed, 4 trial]
        self.kill()
        self.patch(META0, GARBAGE)
        self.show_meta()
        self.start()
        # The surviving record (seq 4) says "trial of slot B": no CONFIRM -> revert.
        # Consistent, but older than the lost record: the allowed 'recover from the
        # valid copy' outcome of E10.
        self.expect_status("confirmed", "A", 1, 1, self.base)
        self.show_meta()
        self.expect("both pages valid again", self.seqs(), [5, 4])
        self.expect("newest record is the revert", self.newest()["state"], "confirmed")

    def test_corrupt_both_copies_gives_recovery_required(self):
        self.to_confirmed_v2()
        self.kill()
        self.patch(META0, GARBAGE)
        self.patch(META1, GARBAGE[::-1])
        before = self.flash_bytes()
        self.show_meta()
        self.start()
        s = self.dev.cmd("STATUS")
        self.expect("state", s["state"], "recovery_required")
        for c in ("INSTALL x.bin", "RESTART", "CONFIRM", "SAMPLE"):
            r = self.dev.cmd(c)
            self.expect(f"{c.split()[0]} refused (ok, code)", (r["ok"], r["code"]),
                        (False, "RECOVERY_REQUIRED"))
        self.dev.close()
        self.expect("device did not write anything", self.flash_bytes() == before, True)

    def test_damage_anywhere_in_a_page_invalidates_it(self):
        self.to_confirmed_v2()
        self.kill()
        self.patch(META0 + 3000, b"\x00")                 # one byte, far from the record
        self.show_meta()
        self.expect("page 0 flagged", self.meta()[0]["status"], "invalid")
        self.patch(META1 + 4095, b"\x00")                 # last byte of page 1
        self.start()
        self.expect("both damaged -> state", self.dev.cmd("STATUS")["state"],
                    "recovery_required")

    def test_single_bit_flip_in_a_record_is_caught_by_the_crc(self):
        self.to_confirmed_v2()                            # newest record: confirmed B v2 c2
        self.kill()
        raw = self.flash_bytes()
        flipped = bytes([raw[META0 + 24] ^ 0x01])         # low bit of confirmed_counter
        self.patch(META0 + 24, flipped)                   # magic, length, padding all intact
        self.show_meta()
        self.expect("only the CRC can notice: page 0", self.meta()[0]["status"], "invalid")
        self.start()
        # Without the CRC the device would run on a record claiming counter 3.
        self.expect_status("confirmed", "A", 1, 1, self.base)

    def test_torn_commit_keeps_previous_record(self):
        v2 = self.to_confirmed_v2()                       # next commit would go to page 1
        self.kill()
        torn = md.encode_record(6, "confirmed", 0, 3, 3, bytes(range(32)))
        self.erase(META1, PAGE)
        self.patch(META1, torn[:56])                      # half of a record, no CRC
        self.show_meta()
        self.start()
        self.expect_status("confirmed", "B", 2, 2, v2)    # the old record won
        self.install("v3.bin", version=3, counter=3)
        self.expect("next commit overwrote the torn page", self.seqs(), [5, 6])

    def test_commit_interrupted_after_erase(self):
        v2 = self.to_confirmed_v2()
        self.kill()
        self.erase(META1, PAGE)                           # erased, record never written
        self.show_meta()
        self.start()
        self.expect_status("confirmed", "B", 2, 2, v2)
        self.expect("page 1 still blank", self.seqs(), [5, None])

    # ---- images changed behind the device's back ------------------------------------

    def test_damaged_confirmed_image_gives_recovery_required(self):
        self.kill()
        self.patch(SLOT_A, b"XXXX")                       # magic of the only valid image
        self.start()
        self.expect("state", self.dev.cmd("STATUS")["state"], "recovery_required")
        self.expect("metadata untouched", self.seqs(), [1, 2])

    def test_damaged_pending_image_is_dropped_at_boot(self):
        self.install("v2.bin", version=2, counter=2)
        self.kill()
        self.patch(SLOT_B, b"XXXX")                       # candidate no longer valid
        self.start()
        self.expect_status("confirmed", "A", 1, 1, self.base)
        n = self.newest()
        self.expect("record back to confirmed, no candidate",
                    (n["state"], n["candidate_version"]), ("confirmed", 0))
        self.install("v3.bin", version=3, counter=3)      # and the device keeps working


if __name__ == "__main__":
    run_tests()
