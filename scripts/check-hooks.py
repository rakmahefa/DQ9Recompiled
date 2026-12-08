#!/usr/bin/env python3
"""Compile every title hook without a ROM.

A full runner build needs the generated banks, and those are recompiled from
the ROM, so a fork, a contributor without the game or a plain CI runner cannot
build the project at all. The hooks are the part that changes most often, and
they need only headers generated from checked-in data (res/lang/*.toml; the
map-name table is simply empty when the ROM is absent), so they can be
syntax-checked anywhere:

    python3 scripts/check-hooks.py            # CXX=clang++ by default
    CXX=g++-14 python3 scripts/check-hooks.py

Every hook is compiled on its own with the include path the runner target
gives them, in parallel. Exits non-zero if any of them does not compile.
"""
import importlib.util
import os
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor

ROOT = os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
FRAMEWORK = os.path.join(ROOT, "ext", "ndsrecomp")
HOOK_DIR = os.path.join(ROOT, "src", "hooks")

# Mirrors what the nds_runner target puts on a hook's include path; the hooks
# are added straight to nds_runner (NDS_TITLE_HOOK_SOURCES), so they see all
# of it.
INCLUDES = [
    HOOK_DIR,
    os.path.join(FRAMEWORK, "runner", "src"),
    os.path.join(FRAMEWORK, "runner", "vendor", "miniz"),
    os.path.join(FRAMEWORK, "recompiler"),
    os.path.join(FRAMEWORK, "recompiler", "armv4t"),
    os.path.join(FRAMEWORK, "recompiler", "support"),
    os.path.join(FRAMEWORK, "external", "arm-recomp-core", "common"),
]

GENERATORS = ["gen-lang.py", "gen-map-names.py"]


def die(message):
    print(message, file=sys.stderr)
    return 2


def run_generators():
    """Produce every header the hooks include.

    lang.generated.h and map_names.generated.h come from checked-in data;
    ja_plan.generated.inc comes from build.py, which writes an empty (but
    valid) plan when the ROM is absent, exactly like --banks-only does.
    """
    for name in GENERATORS:
        script = os.path.join(ROOT, "scripts", name)
        if not os.path.exists(script):
            return die(f"missing {script}")
        result = subprocess.run([sys.executable, script], capture_output=True, text=True)
        if result.returncode != 0:
            sys.stderr.write(result.stdout + result.stderr)
            return die(f"{name} failed")

    spec = importlib.util.spec_from_file_location(
        "dq9_build", os.path.join(ROOT, "scripts", "build.py"))
    if spec is None or spec.loader is None:
        return die("cannot load scripts/build.py for the Japanese plan header")
    build = importlib.util.module_from_spec(spec)
    # build.py's generated paths are relative to the repository root.
    previous = os.getcwd()
    os.chdir(ROOT)
    try:
        spec.loader.exec_module(build)
        build.write_ja_plan_inc()
    except SystemExit:
        raise
    except Exception as error:  # noqa: BLE001 - report, do not traceback in CI
        return die(f"writing ja_plan.generated.inc failed: {error}")
    finally:
        os.chdir(previous)
    return 0


def check_one(cxx, source):
    cmd = [cxx, "-std=c++20", "-fsyntax-only", "-Wall", "-Wextra"]
    cmd += [f"-I{path}" for path in INCLUDES]
    cmd.append(source)
    result = subprocess.run(cmd, capture_output=True, text=True)
    return source, result.returncode, (result.stdout + result.stderr).strip()


def main():
    if not os.path.isdir(os.path.join(FRAMEWORK, "runner", "src")):
        return die("the ndsrecomp submodule is missing: run "
                   "`python3 scripts/init-submodules.py`")
    status = run_generators()
    if status != 0:
        return status

    cxx = os.environ.get("CXX") or "clang++"
    sources = sorted(os.path.join(HOOK_DIR, name)
                     for name in os.listdir(HOOK_DIR) if name.endswith(".cpp"))
    if not sources:
        return die(f"no hooks in {HOOK_DIR}")

    jobs = min(len(sources), os.cpu_count() or 1, 8)
    with ThreadPoolExecutor(max_workers=jobs) as pool:
        results = list(pool.map(lambda src: check_one(cxx, src), sources))

    failed = [(src, output) for src, code, output in results if code != 0]
    for source, output in failed:
        print(f"=== {os.path.relpath(source, ROOT)} ===\n{output}\n", file=sys.stderr)
    if failed:
        return die(f"{len(failed)} of {len(results)} hooks do not compile with {cxx}")
    print(f"ok: {len(results)} hooks compile with {cxx} (no ROM, no banks)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
