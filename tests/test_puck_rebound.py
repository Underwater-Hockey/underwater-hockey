#!/usr/bin/env python3
"""Compile and run tests/puck_rebound/test_puck_rebound.cpp against Source/PoolSnorkeler/UwhPuckRebound.h."""
import os
import shutil
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC = os.path.join(ROOT, "tests", "puck_rebound", "test_puck_rebound.cpp")


def find_compiler():
    for cc in ("cl", "g++", "clang++", "c++"):
        path = shutil.which(cc)
        if path:
            return cc, path
    return None, None


def main():
    cc, path = find_compiler()
    if not cc:
        print("SKIP: no C++ compiler on PATH")
        return 0
    with tempfile.TemporaryDirectory() as tmp:
        exe = os.path.join(tmp, "test_puck_rebound" + (".exe" if os.name == "nt" else ""))
        if cc == "cl":
            cmd = [path, "/nologo", "/EHsc", "/std:c++17", "/O2", f"/Fe:{exe}", SRC]
        else:
            cmd = [path, "-std=c++17", "-O2", "-Wall", "-Wextra", "-o", exe, SRC]
        r = subprocess.run(cmd, cwd=tmp, capture_output=True, text=True)
        if r.returncode != 0:
            print(r.stdout)
            print(r.stderr, file=sys.stderr)
            return r.returncode
        run = subprocess.run([exe], capture_output=True, text=True)
        print(f"== {cc}: {run.stdout.strip()}")
        if run.stderr.strip():
            print(run.stderr.strip(), file=sys.stderr)
        if run.returncode == 0:
            print("PASS")
        return run.returncode


if __name__ == "__main__":
    sys.exit(main())
