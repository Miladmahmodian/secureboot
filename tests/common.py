"""Shared helpers for the fg_device tests.

Output style: one header per test, one line per command/response, one line per
check ([ok] / [FAIL]). Set FG_QUIET=1 for the unittest summary only.
"""
import contextlib
import hashlib
import json
import os
import select
import signal
import subprocess
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "tools"))
import imagegen as ig  # noqa: E402
import metadump as md  # noqa: E402

BIN = os.environ.get("FG_DEVICE", "./Debug/secureboot")
VERBOSE = not os.environ.get("FG_QUIET")
TIMEOUT = 5.0
SLOT_A, SLOT_B, SLOT_SIZE = 0, 65536, 65536
META0, META1, PAGE = 131072, 135168, 4096


def log(msg):
    if VERBOSE:
        print("    " + msg, flush=True)


def fmt(resp):
    """Compact one-line view of a JSON response (hash shortened)."""
    parts = []
    for k, v in resp.items():
        if k == "payload_sha256" and v:
            v = v[:8] + ".."
        parts.append(f"{k}={v}")
    return " ".join(parts)


def digest(data):
    return "erased" if data == b"\xff" * len(data) else hashlib.sha256(data).hexdigest()[:8]


class Dev:
    """fg_device child process driven over stdin/stdout.

    The child's stderr (boot diagnostics) goes to a temp file and is echoed to
    the log as "[dev] ..." lines, just before the response that follows it.
    """

    def __init__(self, flash):
        self.quiet = False
        fd, self.err_path = tempfile.mkstemp(suffix=".err")
        os.close(fd)
        self.err_pos = 0
        with open(self.err_path, "ab") as errf:
            self.p = subprocess.Popen([BIN, "--flash", flash], stdin=subprocess.PIPE,
                                      stdout=subprocess.PIPE, stderr=errf,
                                      text=True, bufsize=1)
        # The device boots (and may write metadata) before it reads the first
        # command, so wait for it here: after construction flash.bin is settled.
        self.cmd("STATUS", show=False)

    def _drain(self):
        try:
            with open(self.err_path, "r", errors="replace") as f:
                f.seek(self.err_pos)
                data = f.read()
                self.err_pos = f.tell()
        except FileNotFoundError:
            return
        if not self.quiet:
            for line in data.splitlines():
                log("[dev] " + line)

    def cmd(self, line, show=True):
        self.p.stdin.write(line + "\n")
        self.p.stdin.flush()
        ready, _, _ = select.select([self.p.stdout], [], [], TIMEOUT)
        out = self.p.stdout.readline() if ready else ""
        self._drain()
        if not out:
            raise RuntimeError(f"no response to {line!r} within {TIMEOUT}s "
                               f"(exit code: {self.p.poll()})")
        resp = json.loads(out)
        if not self.quiet and show:
            shown = line
            if line.startswith("INSTALL "):
                shown = "INSTALL " + os.path.basename(line[8:])
            log(f"{shown:<22} -> {fmt(resp)}")
        return resp

    def _cleanup(self):
        for f in (self.p.stdin, self.p.stdout):
            try:
                f.close()
            except Exception:
                pass
        self.p.wait(timeout=5)
        self._drain()
        try:
            os.remove(self.err_path)
        except FileNotFoundError:
            pass

    def kill(self):
        """SIGKILL: no QUIT, no cleanup - like pulling the plug."""
        if self.p.poll() is None:
            self.p.send_signal(signal.SIGKILL)
        self._cleanup()

    def close(self):
        self.quiet = True          # keep the log free of teardown noise
        if self.p.poll() is None:
            try:
                self.cmd("QUIT")
            except Exception:
                self.p.kill()
        self._cleanup()


class FlashTest(unittest.TestCase):
    """Fresh flash with a base image (v1, counter 1, step 10) in slot A."""

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.flash = os.path.join(self.tmp.name, "flash.bin")
        self.base = ig.build_image(version=1, counter=1, step=10)
        ig.make_flash(self.flash, self.base)
        self.dev = Dev(self.flash)

    def tearDown(self):
        self.dev.close()
        self.tmp.cleanup()

    # -- files / flash --------------------------------------------------------
    def img(self, name, **kw):
        """Build an image, save it, return (path, bytes)."""
        data = ig.build_image(**kw)
        path = os.path.join(self.tmp.name, name)
        with open(path, "wb") as f:
            f.write(data)
        return path, data

    def flash_bytes(self):
        with open(self.flash, "rb") as f:
            return f.read()

    def show_flash(self):
        d = self.flash_bytes()
        log("flash: slotA=%s slotB=%s meta0=%s meta1=%s" % (
            digest(d[SLOT_A:SLOT_A + SLOT_SIZE]), digest(d[SLOT_B:SLOT_B + SLOT_SIZE]),
            digest(d[META0:META0 + PAGE]), digest(d[META1:META1 + PAGE])))

    # -- process control / direct flash access -----------------------------------
    def kill(self):
        log("-- kill -9 --")
        self.dev.kill()

    def start(self):
        log("-- start --")
        self.dev = Dev(self.flash)

    def reboot(self):
        """Power loss + power on: the next boot sees only what is in flash.bin."""
        self.kill()
        self.start()

    def patch(self, off, data):
        """Edit flash.bin directly (only while the device process is not running)."""
        with open(self.flash, "r+b") as f:
            f.seek(off)
            f.write(data)

    def erase(self, off, length):
        self.patch(off, b"\xff" * length)

    # -- metadata evidence ---------------------------------------------------------
    def meta(self):
        return md.read_pages(self.flash_bytes())

    def show_meta(self):
        for i, m in enumerate(self.meta()):
            log(f"meta{i}: {md.describe(m)}")

    def newest(self):
        valid = [m for m in self.meta() if m["status"] == "valid"]
        return max(valid, key=lambda m: m["seq"]) if valid else None

    def seqs(self):
        return [m.get("seq") for m in self.meta()]

    @contextlib.contextmanager
    def quiet(self):
        self.dev.quiet = True
        try:
            yield
        finally:
            self.dev.quiet = False

    # -- checks ---------------------------------------------------------------
    def expect(self, label, actual, expected):
        ok = actual == expected
        log(f"[{'ok' if ok else 'FAIL'}] {label}: {actual!r}"
            + ("" if ok else f"   (expected {expected!r})"))
        self.assertEqual(actual, expected, label)

    def expect_slot(self, label, slot_off, image):
        got = self.flash_bytes()[slot_off:slot_off + len(image)]
        self.expect(f"{label} (flash bytes {digest(got)} vs image {digest(image)})",
                    got == image, True)

    def expect_status(self, state, slot, version, counter, image=None):
        s = self.dev.cmd("STATUS")
        got = (s["state"], s["active_slot"], s["firmware_version"], s["confirmed_counter"])
        self.expect("status (state, slot, version, confirmed_counter)",
                    got, (state, slot, version, counter))
        if image is not None:
            self.expect("payload_sha256 matches image", s["payload_sha256"],
                        ig.payload_sha_hex(image))
        return s


class VerboseResult(unittest.TextTestResult):
    def startTest(self, test):
        super().startTest(test)
        print(f"\n[TEST] {test._testMethodName}", flush=True)

    def addSuccess(self, test):
        super().addSuccess(test)
        print("[PASS]", flush=True)

    def addFailure(self, test, err):
        super().addFailure(test, err)
        print("[FAIL]", flush=True)

    def addError(self, test, err):
        super().addError(test, err)
        print("[ERROR]", flush=True)

    def addSubTest(self, test, subtest, err):
        super().addSubTest(test, subtest, err)
        if err is not None:
            print(f"[FAIL] {subtest._subDescription()}", flush=True)


def run_tests():
    """Entry point for each test file: exit code 0 only if everything passed."""
    if not os.path.exists(BIN):
        print(f"binary not found: {BIN}  (run from the project root or set FG_DEVICE)",
              file=sys.stderr)
        sys.exit(2)
    print(f"binary under test: {BIN}", flush=True)
    suite = unittest.defaultTestLoader.loadTestsFromModule(sys.modules["__main__"])
    runner = unittest.TextTestRunner(stream=sys.stdout, verbosity=0, resultclass=VerboseResult)
    result = runner.run(suite)
    sys.exit(0 if result.wasSuccessful() else 1)
