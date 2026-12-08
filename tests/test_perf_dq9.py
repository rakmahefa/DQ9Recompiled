"""Regression tests for tools/perf_dq9.py.

Covers the parts that do not need a runner, a ROM or the framework:

  * leg validity — a leg the harness terminated itself is valid; a runner that
    exited on its own during the leg is not. This is the bug that marked every
    completed measurement void;
  * the A/B gate — two legs may only be compared when they ended on the same
    guest landmarks;
  * the aggregates — invalid legs are dropped, medians are medians;
  * the quiet-host check.

    python3 -m unittest discover -s tests -p 'test_*.py'
"""
from __future__ import annotations

import importlib.util
import pathlib
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[1]


def load_harness():
    spec = importlib.util.spec_from_file_location(
        "perf_dq9", ROOT / "tools" / "perf_dq9.py")
    module = importlib.util.module_from_spec(spec)
    assert spec.loader is not None
    spec.loader.exec_module(module)
    return module


class FakeProcess:
    """A runner process: `pre_exit` is the status it had before we stopped it."""

    def __init__(self, pre_exit=None):
        self.returncode = None
        self._pre_exit = pre_exit

    def poll(self):
        return self._pre_exit

    def terminate(self):
        self.returncode = -15  # what SIGTERM leaves behind

    def wait(self, timeout=None):
        return self.returncode

    def kill(self):
        self.returncode = -9


class FakeClient:
    def __init__(self, vblank9=900, digest=("aa", "bb")):
        self._vblank9 = vblank9
        self._digest = digest

    def close(self):
        pass

    def event_counts(self):
        return {"vblank9": self._vblank9, "insn9": 10_000}


class FakeBench:
    """The slice of scenario_bench that measure_leg uses."""

    def __init__(self, digest=("aa", "bb")):
        self.digest = digest
        self.process = None

    def wait_for_client(self, process, port, timeout_seconds=0):
        return FakeClient()

    def live_stats(self, client):
        return {"frames": 10, "freq": 1_000_000, "emu_ticks": 5_000,
                "present_ticks": 1_000, "drain_ticks": 0,
                "now_ticks": 10_000, "underruns": 0}

    def advance_vblanks(self, client, frames, process=None):
        pass

    def profile_snapshot(self, client):
        return {}

    def summarize_window(self, label, before, after, pb, pa):
        return {"label": label, "fps": 60.0,
                "phase_ms_per_frame": {"emu": 5.0, "present": 1.0}}

    def framebuffer_digest(self, client):
        return {"A": self.digest[0], "B": self.digest[1]}

    def terminate_runtime(self, process):
        process.terminate()


def phase(fps, emu, present, vblank9, digest_a="aa"):
    return {
        "fps": fps,
        "phase_ms_per_frame": {"emu": emu, "present": present},
        "end_event_counts": {"vblank9": vblank9, "insn9": 1000},
        "end_framebuffer_sha256": {"A": digest_a, "B": "bb"},
    }


class LegValidityTests(unittest.TestCase):
    def setUp(self):
        self.harness = load_harness()
        self.real_launch = self.harness.launch

    def tearDown(self):
        self.harness.launch = self.real_launch

    def _run(self, bench, pre_exit, out):
        def fake_launch(executable, port, out_dir, diagnostics, extra):
            return (FakeProcess(pre_exit), open("/dev/null", "wb"),
                    open("/dev/null", "wb"))

        self.harness.launch = fake_launch
        return self.harness.measure_leg(
            bench, pathlib.Path("runner"), "title", None, 0, 60, 1,
            pathlib.Path(out), False, [])

    def test_own_termination_keeps_the_leg_valid(self):
        # The regression: terminate_runtime() sets returncode to the signal the
        # harness sent, which used to void a perfectly good measurement.
        run = self._run(FakeBench(), pre_exit=None, out="/tmp/dq9-leg-ok")
        self.assertTrue(run["valid"], run.get("error"))
        self.assertNotIn("error", run)

    def test_runner_dying_mid_leg_voids_it(self):
        run = self._run(FakeBench(), pre_exit=3, out="/tmp/dq9-leg-bad")
        self.assertFalse(run["valid"])
        self.assertIn("exited with 3", run["error"])

    def test_route_uses_guest_state(self):
        run = self._run(FakeBench(digest=("cc", "dd")), pre_exit=None,
                        out="/tmp/dq9-leg-digest")
        self.assertTrue(run["valid"])
        self.assertEqual(run["phases"][0]["end_framebuffer_sha256"]["A"], "cc")


class AbGateTests(unittest.TestCase):
    def setUp(self):
        self.harness = load_harness()

    def test_same_landmarks_are_comparable(self):
        a = self.harness.state_of({"phases": [phase(60.0, 5.0, 1.0, 900)]})
        b = self.harness.state_of({"phases": [phase(64.0, 4.6, 1.0, 900)]})
        self.assertTrue(self.harness.state_agrees(a, b))

    def test_different_pixels_are_not(self):
        a = self.harness.state_of({"phases": [phase(60.0, 5.0, 1.0, 900)]})
        b = self.harness.state_of(
            {"phases": [phase(64.0, 4.6, 1.0, 900, digest_a="zz")]})
        self.assertFalse(self.harness.state_agrees(a, b))

    def test_different_vblank_landmark_is_not(self):
        a = self.harness.state_of({"phases": [phase(60.0, 5.0, 1.0, 900)]})
        b = self.harness.state_of({"phases": [phase(60.0, 5.0, 1.0, 840)]})
        self.assertFalse(self.harness.state_agrees(a, b))

    def test_missing_state_is_never_comparable(self):
        self.assertFalse(self.harness.state_agrees({}, {}))
        self.assertFalse(self.harness.state_agrees({}, {"end_event_counts": {}}))


class AggregateTests(unittest.TestCase):
    def setUp(self):
        self.harness = load_harness()

    def test_invalid_legs_are_dropped(self):
        runs = [{"valid": True, "phases": [phase(60.0, 5.0, 1.0, 900)]},
                {"valid": True, "phases": [phase(58.0, 5.4, 1.2, 900)]},
                {"valid": False, "error": "boom"}]
        summary = self.harness.summarize(runs)
        self.assertEqual(summary["legs"], 3)
        self.assertEqual(summary["valid"], 2)
        self.assertEqual(summary["fps_min"], 58.0)
        self.assertEqual(summary["fps_median"], 59.0)

    def test_delta_is_negative_when_the_candidate_is_faster(self):
        reference = self.harness.summarize(
            [{"valid": True, "phases": [phase(60.0, 5.0, 1.0, 900)]}])
        candidate = self.harness.summarize(
            [{"valid": True, "phases": [phase(64.0, 4.6, 1.0, 900)]}])
        changes = self.harness.delta(reference, candidate)
        self.assertLess(changes["emu_ms_per_frame_median_delta_percent"], 0)
        self.assertGreater(changes["fps_median_delta_percent"], 0)

    def test_no_legs_reports_no_numbers(self):
        summary = self.harness.summarize([{"valid": False, "error": "x"}])
        self.assertEqual(summary["valid"], 0)
        self.assertNotIn("fps_median", summary)


class QuietHostTests(unittest.TestCase):
    def setUp(self):
        self.harness = load_harness()

    def test_busy_when_load_is_a_quarter_of_the_cpus(self):
        self.assertTrue(self.harness.busy_host(
            {"loadavg": [5.0, 1.0, 1.0], "cpus": 16}))
        self.assertFalse(self.harness.busy_host(
            {"loadavg": [0.5, 1.0, 1.0], "cpus": 16}))

    def test_unknown_load_is_not_treated_as_busy(self):
        self.assertFalse(self.harness.busy_host({"cpus": 8}))


if __name__ == "__main__":
    unittest.main()
