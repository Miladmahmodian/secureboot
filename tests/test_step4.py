#!/usr/bin/env python3
"""Step 4 tests: in-memory state machine (pending -> trial -> confirmed / revert),
CONFIRM, SAMPLE and the health_ok gate. Persistence across a real kill is step 5."""
import os
import sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from common import Dev, FlashTest, SLOT_A, SLOT_B, ig, run_tests


class Step4(FlashTest):
    def install_and_restart(self, name="v2.bin", **kw):
        kw.setdefault("version", 2)
        kw.setdefault("counter", 2)
        path, data = self.img(name, **kw)
        self.expect("INSTALL ok", self.dev.cmd("INSTALL " + path)["ok"], True)
        self.expect("RESTART -> trial", self.dev.cmd("RESTART")["state"], "trial")
        return data

    # ---- E01: valid update, trial, sample, confirm -------------------------

    def test_confirm_flow(self):
        v2 = self.install_and_restart(step=25)
        self.expect_status("trial", "B", 2, 1, v2)

        s = self.dev.cmd("SAMPLE")
        self.expect("SAMPLE uses v2 descriptor (step, counter)",
                    (s["sample_step"], s["sample_counter"]), (25, 25))

        c = self.dev.cmd("CONFIRM")
        self.expect("CONFIRM (ok, version, counter)",
                    (c["ok"], c["firmware_version"], c["confirmed_counter"]), (True, 2, 2))
        self.expect_status("confirmed", "B", 2, 2, v2)
        self.expect_slot("slot B still holds v2", SLOT_B, v2)
        self.expect_slot("slot A still holds v1 (kept as fallback)", SLOT_A, self.base)
        self.show_flash()

    # ---- SAMPLE ------------------------------------------------------------

    def test_sample_counts_and_resets_on_restart(self):
        a = self.dev.cmd("SAMPLE")
        b = self.dev.cmd("SAMPLE")
        self.expect("two samples with step 10", (a["sample_counter"], b["sample_counter"]),
                    (10, 20))
        self.dev.cmd("RESTART")
        c = self.dev.cmd("SAMPLE")
        self.expect("counter restarted from zero", c["sample_counter"], 10)

    def test_sample_follows_the_active_payload(self):
        self.expect("base step", self.dev.cmd("SAMPLE")["sample_step"], 10)
        self.install_and_restart(step=25)
        s = self.dev.cmd("SAMPLE")
        self.expect("trial v2 (step, counter)", (s["sample_step"], s["sample_counter"]), (25, 25))
        self.dev.cmd("RESTART")                          # no confirm -> back to v1
        s = self.dev.cmd("SAMPLE")
        self.expect("reverted v1 (step, counter)", (s["sample_step"], s["sample_counter"]),
                    (10, 10))

    # ---- E08: no confirm / unhealthy ---------------------------------------

    def test_restart_without_confirm_reverts(self):
        self.install_and_restart(step=25)
        self.expect_status("trial", "B", 2, 1)
        self.expect("second RESTART -> confirmed", self.dev.cmd("RESTART")["state"], "confirmed")
        self.expect_status("confirmed", "A", 1, 1, self.base)
        self.expect_slot("slot A unchanged", SLOT_A, self.base)

    def test_unhealthy_blocks_confirm(self):
        self.install_and_restart(health=0)
        r = self.dev.cmd("CONFIRM")
        self.expect("CONFIRM (ok, code)", (r["ok"], r["code"]), (False, "UNHEALTHY"))
        self.expect_status("trial", "B", 2, 1)            # counter NOT advanced
        self.dev.cmd("RESTART")
        self.expect_status("confirmed", "A", 1, 1, self.base)

    def test_confirm_only_valid_in_trial(self):
        r = self.dev.cmd("CONFIRM")
        self.expect("confirmed state (ok, code)", (r["ok"], r["code"]), (False, "NOT_IN_TRIAL"))
        path, _ = self.img("v2.bin", version=2, counter=2)
        self.dev.cmd("INSTALL " + path)
        r = self.dev.cmd("CONFIRM")
        self.expect("pending state (ok, code)", (r["ok"], r["code"]), (False, "NOT_IN_TRIAL"))
        self.expect_status("pending", "A", 1, 1)

    def test_double_confirm_is_rejected(self):
        self.install_and_restart()
        self.expect("first CONFIRM ok", self.dev.cmd("CONFIRM")["ok"], True)
        r = self.dev.cmd("CONFIRM")
        self.expect("second CONFIRM (ok, code)", (r["ok"], r["code"]), (False, "NOT_IN_TRIAL"))
        self.expect_status("confirmed", "B", 2, 2)

    # ---- INSTALL after the trial ends --------------------------------------

    def test_install_allowed_after_revert(self):
        self.install_and_restart()
        self.dev.cmd("RESTART")                           # revert to v1 in slot A
        path, v3 = self.img("v3.bin", version=3, counter=3)
        r = self.dev.cmd("INSTALL " + path)
        self.expect("install (ok, slot)", (r["ok"], r["slot"]), (True, "B"))
        self.expect_slot("slot B now holds v3", SLOT_B, v3)

    def test_install_after_confirm_targets_the_other_slot(self):
        v2 = self.install_and_restart()
        self.dev.cmd("CONFIRM")                           # v2 active in B
        path, v3 = self.img("v3.bin", version=3, counter=3)
        r = self.dev.cmd("INSTALL " + path)
        self.expect("install (ok, slot)", (r["ok"], r["slot"]), (True, "A"))
        self.expect_slot("slot A now holds v3", SLOT_A, v3)
        self.expect_slot("active slot B untouched", SLOT_B, v2)
        self.expect_status("pending", "B", 2, 2)

    # ---- recovery_required --------------------------------------------------

    def test_commands_refused_in_recovery_required(self):
        self.dev.close()
        ig.make_flash(self.flash)
        self.dev = Dev(self.flash)
        for c in ("RESTART", "CONFIRM", "SAMPLE"):
            r = self.dev.cmd(c)
            self.expect(f"{c} (ok, code)", (r["ok"], r["code"]), (False, "RECOVERY_REQUIRED"))


if __name__ == "__main__":
    run_tests()
