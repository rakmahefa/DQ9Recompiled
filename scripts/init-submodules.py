#!/usr/bin/env python3
"""Initialise the submodules on a machine without GitHub SSH keys.

This repository's own .gitmodules uses https, but the framework brings its own
submodule (ext/ndsrecomp/external/arm-recomp-core) declared with an SSH URL,
and a nested submodule's URL cannot be changed from here. Git's
url.<base>.insteadOf rewrite applies to `git submodule update` too, so running
the one command below is enough: no key, no global config change, no fork.

    python3 scripts/init-submodules.py
"""
import os
import subprocess
import sys

ROOT = os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))

# Public repositories reached over SSH in one of the .gitmodules files.
REWRITE = "url.https://github.com/.insteadOf=git@github.com:"


def main():
    cmd = ["git", "-C", ROOT, "-c", REWRITE,
           "submodule", "update", "--init", "--recursive"]
    print("+", " ".join(cmd))
    result = subprocess.run(cmd)
    if result.returncode != 0:
        print("submodules could not be initialised; check the network and that"
              " the submodule commits exist on GitHub", file=sys.stderr)
        return result.returncode
    print("submodules ready")
    return 0


if __name__ == "__main__":
    sys.exit(main())
