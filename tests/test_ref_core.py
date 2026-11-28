"""Builds and runs the Ref Desk core unit tests (tests/ref_core/test_ref_core.cpp against
Source/PoolSnorkeler/UwhRefCore.cpp) - the match clock, penalty box, time-outs, penalty shots,
overtime, undo / replay, the save format, the report and the tournament table.

    python3 tests/test_ref_core.py            (from the project root; no Unreal needed)

UwhRefCore is plain C++17 precisely so this runs without an engine. It is compiled with every C++
compiler found (clang++ is what iOS and Mac builds use, g++ catches a different set of warnings) and
with -Wall -Wextra -Wshadow -Werror, because the module itself builds with shadowing as an error.
"""
import os
import shutil
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
SRC = os.path.join(ROOT, 'Source', 'PoolSnorkeler')
TEST = os.path.join(HERE, 'ref_core', 'test_ref_core.cpp')
FLAGS = ['-std=c++17', '-O1', '-Wall', '-Wextra', '-Wshadow', '-Werror', '-Wconversion', '-Wno-sign-conversion']


def compilers():
    found = []
    for name in (os.environ.get('CXX'), 'clang++', 'g++', 'c++'):
        if name and shutil.which(name) and name not in found:
            found.append(name)
    return found


def main():
    names = compilers()
    if not names:
        print('SKIP: no C++ compiler on PATH')
        return 0
    status = 0
    with tempfile.TemporaryDirectory() as tmp:
        for cxx in names:
            exe = os.path.join(tmp, 'ref_core_' + os.path.basename(cxx).replace('+', 'p'))
            cmd = [cxx] + FLAGS + ['-I', SRC, TEST, os.path.join(SRC, 'UwhRefCore.cpp'), '-o', exe]
            print('== %s' % ' '.join(cmd[:1] + FLAGS))
            build = subprocess.run(cmd, capture_output=True, text=True)
            if build.returncode != 0:
                print(build.stdout + build.stderr)
                status = 1
                continue
            run = subprocess.run([exe], capture_output=True, text=True)
            print(run.stdout + run.stderr)
            if run.returncode != 0:
                status = 1
    print('PASS' if status == 0 else 'FAIL')
    return status


if __name__ == '__main__':
    sys.exit(main())
