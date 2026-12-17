#!/usr/bin/env python3
"""Step 6 tests: interruption at F1..F4 and at every durable flash step.

A hook (or --crash-after N) kills the device with SIGKILL, then the test starts
it again on the same flash.bin and checks the state that survived.

Set FG_EVIDENCE=<dir> to also save raw evidence (input, interruption point,
command log, STATUS after restart, slot hashes, metadata dump) per scenario.
"""
import hashlib
import subprocess

from common import (BIN, META0, PAGE, SLOT_A, SLOT_B, DeviceDied, FlashTest, ig, log,
                    md, run_tests)

KILLED = -9          # exit code of a process that died by SIGKILL


class Step6(FlashTest):
    # ---- helpers -----------------------------------------------------------

    def install(self, name, **kw):
        path, data = self.img(name, **kw)
        self.expect(f"INSTALL {name} ok", self.dev.cmd("INSTALL " + path)["ok"], True)
        return data

    def v2(self, **kw):
        kw.setdefault("version", 2)
        kw.setdefault("counter", 2)
        kw.setdefault("step", 25)
        return self.img("v2.bin", **kw)

    def state(self):
        s = self.dev.cmd("STATUS")
        return (s["state"], s["active_slot"], s["firmware_version"],
                s["confirmed_counter"], s["payload_sha256"])

    def confirmed_v2(self):
        data = self.install("v2.bin", version=2, counter=2, step=25)
        self.reboot()
        self.expect("CONFIRM ok", self.dev.cmd("CONFIRM")["ok"], True)
        return data

    def pages_brief(self):
        return [m["status"] if m["status"] != "valid" else f"seq{m['seq']}:{m['state']}"
                for m in self.meta()]

    # ---- E01: the reference run -----------------------------------------------

    def test_E01_valid_update_flow(self):
        v2 = self.install("v2.bin", version=2, counter=2, step=25)
        self.reboot()                                          # pending -> trial
        status = self.expect_status("trial", "B", 2, 1, v2)
        s = self.dev.cmd("SAMPLE")
        self.expect("SAMPLE (step, counter)", (s["sample_step"], s["sample_counter"]), (25, 25))
        self.expect("CONFIRM ok", self.dev.cmd("CONFIRM")["ok"], True)
        self.reboot()
        status = self.expect_status("confirmed", "B", 2, 2, v2)
        payload = self.flash_bytes()[SLOT_B + 144:SLOT_B + len(v2)]
        self.expect("reported hash == SHA-256 of the payload actually in flash",
                    status["payload_sha256"], hashlib.sha256(payload).hexdigest())
        self.show_meta()
        self.save_evidence("none (reference run)", status)

    # ---- F1 / E07: interrupted write of the inactive slot ---------------------

    def test_F1_interrupted_image_write_keeps_previous_version(self):
        self.reboot(hook="F1")
        path, v2 = self.v2()
        self.expect("device killed by F1 (exit code)",
                    self.dev.cmd_dies("INSTALL " + path), KILLED)
        at_kill = self.flash_bytes()

        raw = self.flash_bytes()[SLOT_B:SLOT_B + len(v2)]
        half = len(v2) // 2
        self.expect("first half of the image is in slot B", raw[:half] == v2[:half], True)
        self.expect("second half is still erased", raw[half:] == b"\xff" * (len(v2) - half), True)
        self.expect("no metadata was committed", self.seqs(), [1, 2])

        self.reboot()
        status = self.expect_status("confirmed", "A", 1, 1, self.base)
        self.expect("clean boot wrote nothing", self.seqs(), [1, 2])
        self.save_evidence("F1 (half of the image programmed)", status, at_interruption=at_kill)

        # the half-written slot is simply reused
        self.expect("INSTALL again ok", self.dev.cmd("INSTALL " + path)["ok"], True)
        self.expect_slot("slot B now holds the full v2", SLOT_B, v2)

    def test_F1_while_replacing_a_pending_image(self):
        self.reboot(hook="F1@2")                               # 2nd INSTALL is interrupted
        self.install("v2.bin", version=2, counter=2)
        path3, v3 = self.img("v3.bin", version=3, counter=3)
        self.expect("device killed by F1 (exit code)",
                    self.dev.cmd_dies("INSTALL " + path3), KILLED)
        at_kill = self.flash_bytes()
        self.show_meta()
        n = self.newest()
        self.expect("record still says: pending v2", (n["state"], n["candidate_version"]),
                    ("pending", 2))
        self.expect("slot B holds the first half of v3 (header of v3)",
                    self.flash_bytes()[SLOT_B:SLOT_B + 144] == v3[:144], True)

        self.reboot()                                          # header does not match record
        status = self.expect_status("confirmed", "A", 1, 1, self.base)
        n = self.newest()
        self.expect("pending dropped (state, candidate_version)",
                    (n["state"], n["candidate_version"]), ("confirmed", 0))
        self.save_evidence("F1@2 (replacing a pending image)", status, at_interruption=at_kill)

    # ---- F2 / E08: trial marker durable, no CONFIRM -------------------------------

    def test_F2_trial_marker_is_durable_and_next_restart_reverts(self):
        self.reboot(hook="F2")
        path, v2 = self.v2()
        self.expect("INSTALL ok", self.dev.cmd("INSTALL " + path)["ok"], True)
        self.expect("device killed by F2 during RESTART (exit code)",
                    self.dev.cmd_dies("RESTART"), KILLED)
        at_kill = self.flash_bytes()
        self.show_meta()
        n = self.newest()
        self.expect("trial marker survived the kill (seq, state, candidate)",
                    (n["seq"], n["state"], (n["candidate_slot"], n["candidate_version"])),
                    (4, "trial", ("B", 2)))

        self.reboot()                                          # restart before CONFIRM
        status = self.expect_status("confirmed", "A", 1, 1, self.base)
        self.expect("revert recorded", self.newest()["state"], "confirmed")
        self.expect_slot("slot B still holds v2 (not confirmed, not erased)", SLOT_B, v2)
        self.save_evidence("F2 (trial record synced)", status, at_interruption=at_kill)

    def test_F2_while_booting(self):
        self.install("v2.bin", version=2, counter=2, step=25)
        self.kill()
        self.start(hook="F2", boot_wait=False)                 # boot does pending -> trial
        self.expect("device killed by F2 while booting (exit code)",
                    self.dev.wait_death(), KILLED)
        self.expect("trial marker durable", self.newest()["state"], "trial")
        self.reboot()
        self.expect_status("confirmed", "A", 1, 1, self.base)

    # ---- F3 / E09: half of the commit record ----------------------------------------

    def test_F3_half_commit_leaves_the_old_valid_state(self):
        self.reboot(hook="F3")
        self.install("v2.bin", version=2, counter=2, step=25)
        self.expect("RESTART -> trial", self.dev.cmd("RESTART")["state"], "trial")
        self.expect("SAMPLE ok", self.dev.cmd("SAMPLE")["ok"], True)
        self.expect("device killed by F3 during CONFIRM (exit code)",
                    self.dev.cmd_dies("CONFIRM"), KILLED)
        at_kill = self.flash_bytes()

        self.show_meta()
        page0 = self.flash_bytes()[META0:META0 + PAGE]
        self.expect("page 0: half a record (56 bytes), no CRC",
                    page0[:56] != b"\xff" * 56 and page0[56:] == b"\xff" * (PAGE - 56), True)
        self.expect("page 0 invalid, page 1 still holds the trial record",
                    [m["status"] for m in self.meta()], ["invalid", "valid"])

        self.reboot()
        status = self.expect_status("confirmed", "A", 1, 1, self.base)   # counter not advanced
        self.expect("torn page overwritten, both pages valid", self.seqs(), [5, 4])
        self.save_evidence("F3 (half of the commit record programmed)", status,
                           at_interruption=at_kill)

        self.expect("device still usable: INSTALL v2 again ok",
                    self.dev.cmd("INSTALL " + self.v2()[0])["ok"], True)

    # ---- F4 / E09: commit durable, reply lost -------------------------------------------

    def test_F4_commit_is_durable_even_though_the_reply_was_lost(self):
        self.reboot(hook="F4")
        self.install("v2.bin", version=2, counter=2, step=25)
        self.expect("RESTART -> trial", self.dev.cmd("RESTART")["state"], "trial")
        self.expect("device killed by F4 during CONFIRM (exit code)",
                    self.dev.cmd_dies("CONFIRM"), KILLED)
        at_kill = self.flash_bytes()
        self.show_meta()
        n = self.newest()
        self.expect("commit record durable (seq, state, slot, version, counter)",
                    (n["seq"], n["state"], n["confirmed_slot"], n["confirmed_version"],
                     n["confirmed_counter"]), (5, "confirmed", "B", 2, 2))

        self.reboot()
        v2 = self.flash_bytes()[SLOT_B:SLOT_B + 144 + 256]
        status = self.expect_status("confirmed", "B", 2, 2, v2)
        r = self.dev.cmd("CONFIRM")
        self.expect("CONFIRM again (ok, code)", (r["ok"], r["code"]), (False, "NOT_IN_TRIAL"))
        self.expect("SAMPLE runs the new payload (step)", self.dev.cmd("SAMPLE")["sample_step"], 25)
        self.reboot()
        self.expect_status("confirmed", "B", 2, 2, v2)          # CONFIRM preserved
        self.save_evidence("F4 (commit synced, reply not sent)", status, at_interruption=at_kill)

    def test_acknowledged_confirm_survives_a_later_interruption(self):
        v2 = self.confirmed_v2()                                # reply received: ok
        self.reboot(hook="F1")
        path3, _ = self.img("v3.bin", version=3, counter=3)
        self.dev.cmd_dies("INSTALL " + path3)                   # next update dies half way
        at_kill = self.flash_bytes()
        self.reboot()
        status = self.expect_status("confirmed", "B", 2, 2, v2)
        self.expect_slot("confirmed image in slot B intact", SLOT_B, v2)
        r = self.dev.cmd("INSTALL " + self.img("old.bin", version=1, counter=1)[0])
        self.expect("old counter still rejected", r.get("code"), "ROLLBACK")
        self.save_evidence("F1 after an acknowledged CONFIRM", status, at_interruption=at_kill)

    # ---- crash at every durable flash step ------------------------------------------------

    def sweep(self, snapshot, new_kw, old, trial_new, new_conf, steps):
        """Run INSTALL, RESTART, CONFIRM with the device killed after durable flash
        step n, for n = 1, 2, ... until a run completes. After every kill: restart
        and check the outcome is one of the allowed consistent states."""
        path, _ = self.img("new.bin", **new_kw)
        script = ["INSTALL " + path, "RESTART", "CONFIRM"]
        allowed = {0: {old, trial_new},         # died in INSTALL
                   1: {old, trial_new},         # died in RESTART
                   2: {old, new_conf}}          # died in CONFIRM
        seen = {0: set(), 1: set(), 2: set()}

        for n in range(1, 80):
            self.kill()
            with open(self.flash, "wb") as f:
                f.write(snapshot)
            self.start(crash_after=n, quiet=True)
            acked = 0
            try:
                for line in script:
                    self.dev.cmd(line)
                    acked += 1
            except DeviceDied as e:
                self.assertEqual(e.returncode, KILLED, f"step {n}: unexpected exit code")
                pages = self.pages_brief()
                self.kill()
                self.start(quiet=True)                           # power back on
                st = self.state()
                self.assertIn(st, allowed[acked],
                              f"crash after step {n} in {script[acked].split()[0]}: {st}")
                sample = self.dev.cmd("SAMPLE")
                self.assertEqual(sample["sample_step"], steps[st[4]],
                                 f"step {n}: SAMPLE does not use the reported image")
                seen[acked].add(st)
                log(f"[ok] crash after step {n:>2} in {script[acked].split()[0]:<8} "
                    f"pages={pages} -> {st[0]} {st[1]} v{st[2]} c{st[3]}")
                continue

            # nothing was interrupted: all three replies were received
            self.reboot(quiet=True)
            self.assertEqual(self.state(), new_conf)
            log(f"[ok] no crash at step {n} (the run has {n - 1} durable flash steps): "
                f"acknowledged CONFIRM survives power loss -> {new_conf[0]} {new_conf[1]} "
                f"v{new_conf[2]} c{new_conf[3]}")
            for phase, name in enumerate(("INSTALL", "RESTART", "CONFIRM")):
                self.assertEqual(seen[phase], allowed[phase],
                                 f"killed during {name}: not every allowed outcome occurred")
                log(f"[ok] killed during {name}: both allowed outcomes occurred "
                    f"({len(seen[phase])} distinct states)")
            return
        self.fail("sweep did not terminate")

    def test_crash_at_every_step_base_to_v2(self):
        snapshot = self.flash_bytes()
        v2_sha = ig.payload_sha_hex(ig.build_image(version=2, counter=2, step=25))
        base_sha = ig.payload_sha_hex(self.base)
        self.sweep(snapshot, dict(version=2, counter=2, step=25),
                   old=("confirmed", "A", 1, 1, base_sha),
                   trial_new=("trial", "B", 2, 1, v2_sha),
                   new_conf=("confirmed", "B", 2, 2, v2_sha),
                   steps={base_sha: 10, v2_sha: 25})

    def test_crash_at_every_step_v2_to_v3(self):
        v2 = self.confirmed_v2()
        self.kill()
        snapshot = self.flash_bytes()
        v2_sha = ig.payload_sha_hex(v2)
        v3_sha = ig.payload_sha_hex(ig.build_image(version=3, counter=3, step=40))
        self.start()
        self.sweep(snapshot, dict(version=3, counter=3, step=40),
                   old=("confirmed", "B", 2, 2, v2_sha),
                   trial_new=("trial", "A", 3, 2, v3_sha),
                   new_conf=("confirmed", "A", 3, 3, v3_sha),
                   steps={v2_sha: 25, v3_sha: 40})

    def test_crash_during_first_boot_initialisation(self):
        base_sha = ig.payload_sha_hex(self.base)
        for n in range(1, 40):
            self.kill()
            ig.make_flash(self.flash, self.base)                 # metadata pages blank
            self.start(crash_after=n, boot_wait=False, quiet=True)
            try:
                self.dev.cmd("STATUS", show=False)
            except DeviceDied as e:
                self.assertEqual(e.returncode, KILLED)
                pages = self.pages_brief()
                self.kill()
                self.start(quiet=True)
                st = self.state()
                self.assertEqual(st, ("confirmed", "A", 1, 1, base_sha),
                                 f"crash after step {n} during first boot: {st}")
                log(f"[ok] crash after step {n:>2} of first boot pages={pages} -> {st[0]} "
                    f"{st[1]} v{st[2]} c{st[3]}")
                continue
            self.expect(f"first boot completes without a crash at step {n}",
                        self.state()[0], "confirmed")
            return
        self.fail("sweep did not terminate")

    # ---- hook arguments -------------------------------------------------------------------

    def test_bad_hook_arguments_are_rejected(self):
        for args in (["--hook", "F9"], ["--hook", "F1@0"], ["--hook", "F1@x"],
                     ["--hook", "G1"], ["--crash-after", "0"], ["--crash-after", "abc"]):
            r = subprocess.run([BIN, "--flash", self.flash] + args,
                               stdin=subprocess.DEVNULL, capture_output=True, timeout=5)
            self.expect(f"{' '.join(args)} -> exit code", r.returncode, 2)


if __name__ == "__main__":
    run_tests()
