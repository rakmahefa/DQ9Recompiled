#!/usr/bin/env python3
"""Repeatable performance baseline for DQ9Recompiled (M0).

Drives the interactive runner through its debug TCP surface and reports the
same shape as the framework's own scenario harness
(`ext/ndsrecomp/tools/scenario_bench.py`), so its comparison tooling applies
unchanged.

    # one leg of the title screen, 900 guest VBlanks to settle, 600 measured
    python3 tools/perf_dq9.py --route title --out perf/title

    # a recorded input route
    python3 tools/perf_dq9.py --route actions --actions scenarios/field.json --out perf/field

    # A/B the same route on two builds, 5 interleaved legs each
    python3 tools/perf_dq9.py --route title --out perf/ab-pgo --legs 5 --executable ./DQ9Recompiled --ab ./DQ9Recompiled.pgo

Everything is anchored on **guest** progress (VBlanks), never on host time, so
a faster build measures the same workload instead of a shorter one. The two
sides of an A/B must also end on the same guest state: the end event counters
and both screens' framebuffer digests are compared and a difference makes the
run fail (exit 2) rather than report a gain.

No trace is armed: every counter read is a query against always-on
accumulators. Diagnostics (the `performance-*.jsonl` timeline) are optional and
off unless --diagnostics is given, because they cost host time.

See docs/speed-optimization.md (milestone M0) for the measurement protocol this
implements.
"""
from __future__ import annotations

import argparse
import datetime
import importlib.util
import json
import os
import pathlib
import platform
import statistics
import subprocess
import sys
import time
from typing import Any

ROOT = pathlib.Path(__file__).resolve().parents[1]
FRAMEWORK = ROOT / "ext" / "ndsrecomp"

# Title routes: guest VBlanks to let the scene settle before measuring. The
# title route needs no input and no save, so it works on any machine with a
# ROM: it is the minimum viable baseline.
ROUTES = {
    "title": {"settle": 900, "phase": 600},
    "none": {"settle": 120, "phase": 600},
}


def load_bench() -> Any:
    """Import the framework's generic benchmark helpers by path.

    They are not a package (the framework's tools/ is not importable), and this
    repo keeps the framework in a submodule, so a spec load is the stable way
    to reach them without copying code.
    """
    path = FRAMEWORK / "tools" / "scenario_bench.py"
    if not path.exists():
        raise SystemExit(f"missing {path}: run git submodule update --init")
    spec = importlib.util.spec_from_file_location("ndsrecomp_scenario_bench", path)
    if spec is None or spec.loader is None:
        raise SystemExit(f"cannot load {path}")
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def quiet_note() -> dict[str, Any]:
    """Record host load; a busy host invalidates an A/B comparison."""
    note: dict[str, Any] = {"platform": platform.platform(),
                            "processor": platform.processor(),
                            "python": platform.python_version()}
    try:
        note["loadavg"] = list(os.getloadavg())
        note["cpus"] = os.cpu_count()
    except (OSError, AttributeError):  # Windows has no getloadavg
        note["cpus"] = os.cpu_count()
    return note


def busy_host(load: dict[str, Any]) -> bool:
    """True when another heavy job is running (compile, game, benchmark)."""
    values = load.get("loadavg")
    cpus = load.get("cpus") or 1
    if not values:
        return False
    return values[0] > max(1.0, cpus / 4.0)


def launch(executable: pathlib.Path, port: int, out: pathlib.Path,
           diagnostics: bool, extra: list[str]) -> tuple[subprocess.Popen[bytes],
                                                          Any, Any]:
    """Start one interactive runner; returns the process and its log handles.

    DQ9 boots on FreeBIOS with a generated firmware, so no BIOS or ROM path is
    needed: the unpacked cartridge lives in assets/<id> next to the directory
    the runner is started from.
    """
    environment = os.environ.copy()
    environment["NDS_FRONTEND_STATS"] = "1"
    environment["NDS_PROFILE_GPU"] = "1"
    environment["NDS_PROFILE_SCHED"] = "1"
    environment.pop("NDS_DEEP_TRACE", None)
    command = [
        str(executable), "--interactive", "--port", str(port),
        "--config", str(ROOT / "game.toml"), "--no-save", "--no-update-check",
        "--log-file", str(out / "runner.log"),
    ]
    if diagnostics:
        command += ["--diagnostics", "on",
                    "--diagnostics-dir", str(out),
                    "--diagnostics-interval-ms", "500"]
    command += extra
    stdout = (out / "stdout.log").open("wb")
    stderr = (out / "stderr.log").open("wb")
    process = subprocess.Popen(command, cwd=str(ROOT), env=environment,
                               stdout=stdout, stderr=stderr)
    return process, stdout, stderr


def measure_leg(bench: Any, executable: pathlib.Path, route: str, actions: Any,
                settle: int, phase_frames: int, port: int, out: pathlib.Path,
                diagnostics: bool, extra: list[str]) -> dict[str, Any]:
    """One fresh process: settle, measure `phase_frames` guest VBlanks."""
    out.mkdir(parents=True, exist_ok=True)
    process, stdout, stderr = launch(executable, port, out, diagnostics, extra)
    client = None
    result: dict[str, Any] = {"label": route, "valid": False,
                              "executable": str(executable)}
    try:
        client = bench.wait_for_client(process, port, timeout_seconds=180.0)
        bench.live_stats(client)  # fails fast if no interactive frontend
        if settle:
            bench.advance_vblanks(client, settle, process)
        if actions:
            bench.replay_actions(client, actions, process=process)
        if phase_frames <= 0:
            raise SystemExit("--phase-frames must be positive")
        before_front = bench.live_stats(client)
        try:
            before_profile = bench.profile_snapshot(client)
        except RuntimeError:
            before_profile = {}
        bench.advance_vblanks(client, phase_frames, process)
        after_front = bench.live_stats(client)
        try:
            after_profile = bench.profile_snapshot(client)
        except RuntimeError:
            after_profile = {}
        window = bench.summarize_window(route, before_front, after_front,
                                        before_profile, after_profile)
        window["end_event_counts"] = client.event_counts()
        window["end_framebuffer_sha256"] = bench.framebuffer_digest(client)
        # Guest work actually executed, so an A/B cannot compare different
        # workloads and call the difference a speedup.
        result["guest_insn9"] = int(window["end_event_counts"].get("insn9", 0))
        result["phases"] = [window]
        result["valid"] = True
    except (TimeoutError, ConnectionError, OSError, RuntimeError) as error:
        result["error"] = f"{type(error).__name__}: {error}"
    finally:
        if client is not None:
            try:
                client.close()
            except OSError:
                pass
        # Sample the exit status BEFORE terminating: terminate_runtime() kills
        # the process we own, so its returncode afterwards is the signal we
        # sent (SIGTERM / TerminateProcess), never a failure. Only a process
        # that had already exited on its own is an error, and only if the leg
        # has no more specific error yet.
        exited = process.poll()
        bench.terminate_runtime(process)
        stdout.close()
        stderr.close()
        if exited is not None and exited != 0 and "error" not in result:
            result["valid"] = False
            result["error"] = f"runner exited with {exited} during the leg"
    return result


def state_of(run: dict[str, Any]) -> dict[str, Any]:
    if not run.get("phases"):
        return {}
    phase = run["phases"][0]
    return {"end_event_counts": phase.get("end_event_counts", {}),
            "end_framebuffer_sha256": phase.get("end_framebuffer_sha256", {})}


def state_agrees(a: dict[str, Any], b: dict[str, Any]) -> bool:
    """Guest state must match: counters, and both screens' pixels.

    Instruction counters will not match between two valid runs (the same route
    can retire slightly different guest code), so only the hardware landmarks
    that a route can actually pin are compared: the frame counters and the
    rendered output. Anything else would reject every honest measurement.
    """
    if not a or not b:
        return False
    keys = ("vblank9", "vblank7", "frame")
    for key in keys:
        if key in a.get("end_event_counts", {}) and a["end_event_counts"][key] != \
                b.get("end_event_counts", {}).get(key):
            return False
    return a.get("end_framebuffer_sha256") == b.get("end_framebuffer_sha256")


def summarize(runs: list[dict[str, Any]]) -> dict[str, Any]:
    valid = [run for run in runs if run.get("valid")]
    fps = [run["phases"][0]["fps"] for run in valid if run.get("phases")]
    emu = [run["phases"][0]["phase_ms_per_frame"]["emu"]
           for run in valid if run.get("phases")]
    present = [run["phases"][0]["phase_ms_per_frame"]["present"]
               for run in valid if run.get("phases")]
    summary: dict[str, Any] = {"legs": len(runs), "valid": len(valid)}
    if fps:
        summary.update({
            "fps_values": fps,
            "fps_median": statistics.median(fps),
            "fps_min": min(fps),
            "fps_max": max(fps),
            "emu_ms_per_frame_median": statistics.median(emu),
            "emu_ms_per_frame_min": min(emu),
            "present_ms_per_frame_median": statistics.median(present),
        })
    return summary


def delta(reference: dict[str, Any], candidate: dict[str, Any]) -> dict[str, Any]:
    """Candidate vs reference, in percent; negative is faster for the ms rows."""
    out: dict[str, Any] = {}
    for key in ("fps_median", "emu_ms_per_frame_median",
                "present_ms_per_frame_median"):
        a, b = reference.get(key), candidate.get(key)
        if isinstance(a, (int, float)) and isinstance(b, (int, float)) and a:
            out[key + "_delta_percent"] = (b - a) / a * 100.0
    return out


def print_report(report: dict[str, Any]) -> None:
    for side, summary in report["sides"].items():
        if not summary.get("fps_values"):
            print(f"{side}: no valid leg ({summary['valid']}/{summary['legs']})")
            continue
        print(f"{side}: {summary['valid']}/{summary['legs']} legs, "
              f"fps median {summary['fps_median']:.2f} "
              f"[{summary['fps_min']:.2f}..{summary['fps_max']:.2f}], "
              f"emu {summary['emu_ms_per_frame_median']:.3f} ms/frame, "
              f"present {summary['present_ms_per_frame_median']:.3f} ms/frame")
    comparison = report.get("comparison")
    if comparison:
        print("B vs A: " + ", ".join(f"{k} {v:+.2f}%"
                                     for k, v in comparison.items()))


def parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description=__doc__,
        formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--executable", type=pathlib.Path,
                        default=ROOT / ("DQ9Recompiled.exe" if os.name == "nt"
                                        else "DQ9Recompiled"),
                        help="runner to measure (default: ./DQ9Recompiled)")
    parser.add_argument("--ab", type=pathlib.Path,
                        help="a second runner; legs interleave A/B/B/A... and "
                             "B is compared against A")
    parser.add_argument("--route", choices=sorted(ROUTES) + ["actions"],
                        default="title", help="what to run before measuring")
    parser.add_argument("--actions", type=pathlib.Path,
                        help="recorded action list for --route actions")
    parser.add_argument("--settle", type=int,
                        help="guest VBlanks to let the scene settle")
    parser.add_argument("--phase-frames", type=int,
                        help="guest VBlanks to measure (default: per route)")
    parser.add_argument("--legs", type=int, default=3,
                        help="repetitions per side (default 3)")
    parser.add_argument("--out", type=pathlib.Path, required=True,
                        help="directory for the report and the runner logs")
    parser.add_argument("--port", type=int, default=19842,
                        help="first debug port; each leg takes the next one")
    parser.add_argument("--diagnostics", action="store_true",
                        help="also write the framework's performance-*.jsonl "
                             "timeline (costs host time)")
    parser.add_argument("--extra-arg", action="append", default=[],
                        help="extra runner argument, repeatable")
    parser.add_argument("--allow-busy-host", action="store_true",
                        help="measure anyway when another job is running")
    args = parser.parse_args()
    if args.route == "actions" and not args.actions:
        parser.error("--route actions needs --actions <json>")
    if args.route == "actions" and not args.actions.exists():
        parser.error(f"no such action list: {args.actions}")
    return args


def main() -> int:
    args = parse_args()
    if not args.executable.exists():
        print(f"no runner at {args.executable}: build it first "
              "(python3 scripts/build.py)", file=sys.stderr)
        return 1
    if args.ab and not args.ab.exists():
        print(f"no runner at {args.ab}", file=sys.stderr)
        return 1

    bench = load_bench()
    route = ROUTES.get(args.route if args.route in ROUTES else "none",
                       ROUTES["none"])
    settle = args.settle if args.settle is not None else route["settle"]
    phase_frames = (args.phase_frames if args.phase_frames is not None
                    else route["phase"])
    actions = bench.load_actions(args.actions) if args.actions else None

    out: pathlib.Path = args.out
    out.mkdir(parents=True, exist_ok=True)
    host = quiet_note()
    if busy_host(host) and not args.allow_busy_host:
        print("host is busy (load {:.2f} on {} cpus); a measurement now is "
              "not comparable. Free the machine or pass --allow-busy-host."
              .format(host.get("loadavg", [0])[0], host.get("cpus", "?")),
              file=sys.stderr)
        return 1

    sides: dict[str, pathlib.Path] = {"A": args.executable}
    if args.ab:
        sides["B"] = args.ab
    order = ["A"] if not args.ab else ["A", "B", "B", "A"]

    runs: dict[str, list[dict[str, Any]]] = {side: [] for side in sides}
    for leg in range(args.legs):
        for index, side in enumerate(order):
            port = args.port + leg * len(order) + index
            leg_dir = out / f"leg-{leg + 1:02d}-{side}"
            print(f"[perf] leg {leg + 1}/{args.legs} side {side} on port {port}")
            run = measure_leg(bench, sides[side], args.route, actions, settle,
                              phase_frames, port, leg_dir, args.diagnostics,
                              list(args.extra_arg))
            run["side"] = side
            runs[side].append(run)
            if not run.get("valid"):
                print(f"[perf]   void: {run.get('error')}", file=sys.stderr)

    report: dict[str, Any] = {
        "generated": datetime.datetime.now(datetime.timezone.utc).isoformat(),
        "host": host,
        "route": args.route,
        "actions": str(args.actions) if args.actions else None,
        "settle_vblanks": settle,
        "phase_vblanks": phase_frames,
        "legs": args.legs,
        "executables": {side: str(path) for side, path in sides.items()},
        "sides": {side: summarize(side_runs) for side, side_runs in runs.items()},
        "raw": {side: side_runs for side, side_runs in runs.items()},
    }

    status = 0
    if args.ab:
        report["comparison"] = delta(report["sides"]["A"],
                                     report["sides"]["B"])
        mismatches = 0
        for leg in range(min(len(runs["A"]), len(runs["B"]))):
            if not state_agrees(state_of(runs["A"][leg]), state_of(runs["B"][leg])):
                mismatches += 1
        report["guest_state_mismatches"] = mismatches
        if mismatches:
            print(f"[perf] {mismatches} leg(s) ended on a different guest "
                  "state: the A/B is not comparable", file=sys.stderr)
            status = 2

    bench.write_json(out / "report.json", report)
    print_report(report)
    print(f"[perf] report: {out / 'report.json'}")
    return status


if __name__ == "__main__":
    sys.exit(main())
