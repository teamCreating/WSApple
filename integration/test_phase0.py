"""Offline regression checks for the Phase 0 verdicts, without the guest binaries."""

import subprocess
import unittest

import darwin
import phase0


class PhaseZero(unittest.TestCase):
    def test_shared_requires_exact_output_and_guest_exit(self):
        def matches(code, output, error=b""):
            return darwin.matches("ios", False, code, output, error)

        self.assertTrue(matches(37, b"Darwin ARM64\n"))
        self.assertFalse(matches(0, darwin.MESSAGE))
        self.assertFalse(matches(37, b"Darwin ARM64"))
        self.assertFalse(matches(37, darwin.MESSAGE, b"unexpected error"))

    def test_rejection_is_specific_to_each_loader(self):
        ios = b"iuwp: expected a thin ARM64 MH_EXECUTE\n"
        mac = b"wsm run error: expected ARM64 Mach-O, got CPU type 0x1000007\n"
        for name, code, error in (("ios", 125, ios), ("macos", 1, mac)):
            with self.subTest(name):
                self.assertTrue(darwin.matches(name, True, code, b"", error))
                self.assertFalse(darwin.matches(name, True, code, b"", b"ARM64 host missing"))
                self.assertFalse(darwin.matches(name, True, code, b"ran", error))
                other_code = 1 if code == 125 else 125
                self.assertFalse(darwin.matches(name, True, other_code, b"", error))

    def test_interpreter_only_demo_is_not_three_way(self):
        result = subprocess.CompletedProcess([], 0, b"Hello from WSM arm64!\n", b"")
        self.assertFalse(phase0.demo_result(result)["passed"])

    def test_demo_checks_guest_results(self):
        output = (b"Windows x64 Baseline JIT & x86sim/dynarmic match interpreter. "
                  b"task_self=0x103, write=22, exit=0\nHello from WSM arm64!\n")

        def passed(stdout):
            return phase0.demo_result(subprocess.CompletedProcess([], 0, stdout, b""))["passed"]

        self.assertTrue(passed(output))
        for old, new in ((b"0x103", b"0x0"), (b"0x103", b"0xffffffff"),
                         (b"write=22", b"write=0"), (b"exit=0", b"exit=1")):
            self.assertFalse(passed(output.replace(old, new)))

    def test_rust_requires_the_baseline_cases(self):
        rows = [f"test {name} ... ok" for name in sorted(phase0.REQUIRED["execution"])]
        summary = "test result: ok. 7 passed; 0 failed; 0 ignored; 0 measured; 0 filtered out;"
        log = "\n".join([*rows, summary])
        self.assertEqual(phase0.classify("execution", 0, log, "")["status"], "passed")
        self.assertEqual(phase0.classify("execution", 0, log.replace(rows[0], "test other ... ok"),
                                         "")["status"], "failed")
        self.assertEqual(phase0.classify("execution", 0, "running 0 tests", "")["status"], "failed")

    def test_known_failure_requires_exact_fixture_and_fault(self):
        text = (f"test {phase0.XPACI_TEST} ... FAILED\n"
                "  left: UndefinedInsn { pc: 4295229448, code: 0 }\n"
                " right: Svc(128)\n"
                "test result: FAILED. 0 passed; 1 failed; 0 ignored; 0 measured; 8 filtered out;")

        def status(log, code=101, blob=phase0.XPACI_FIXTURE):
            return phase0.classify("xpaci", code, log, blob)["status"]

        self.assertEqual(status(text), "known_failure")
        self.assertEqual(status(text, code=1), "failed")
        self.assertEqual(status(text, blob="changed"), "failed")
        self.assertEqual(status(text.replace("4295229448", "4295229452")), "failed")
        self.assertEqual(status(text.replace("Svc(128)", "Svc(0)")), "failed")
        self.assertEqual(status(text + "\ntest another ... FAILED"), "failed")
        self.assertEqual(status("error: could not compile wsm"), "failed")

    def test_known_failure_cannot_mask_another_failure(self):
        ok = {"passed": True}
        bad = {"passed": False}
        rows = [ok] * 8
        tests = {key: {"status": "passed"} for key in phase0.REQUIRED}
        self.assertEqual(phase0.verdict(rows, ok, tests), ("passed", 0))
        tests["xpaci"]["status"] = "failed"
        self.assertEqual(phase0.verdict(rows, ok, tests), ("failed", 1))
        tests["xpaci"]["status"] = "known_failure"
        self.assertEqual(phase0.verdict(rows, ok, tests), ("known_failure", 2))
        self.assertEqual(phase0.verdict(rows[:-1], ok, tests), ("failed", 1))
        self.assertEqual(phase0.verdict(rows[:-1] + [bad], ok, tests), ("failed", 1))
        self.assertEqual(phase0.verdict(rows, bad, tests), ("failed", 1))
        tests["execution"]["status"] = "failed"
        self.assertEqual(phase0.verdict(rows, ok, tests), ("failed", 1))
        del tests["execution"]
        self.assertEqual(phase0.verdict(rows, ok, tests), ("failed", 1))


if __name__ == "__main__":
    unittest.main()
