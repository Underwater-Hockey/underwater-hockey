"""Builds and runs the puck landing-skid unit test (tests/puck_skid/test_puck_skid.cpp against
Source/PoolSnorkeler/UwhPuckSkid.h): after a flick touches down the puck carries on at its touchdown
speed and stops within LandingSlideDistance and LandingSlideSeconds, at any frame rate.

    python3 tests/test_puck_skid.py            (from the project root; no Unreal needed)
"""
import os
import shutil
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
SRC = os.path.join(ROOT, 'Source', 'PoolSnorkeler')
TEST = os.path.join(HERE, 'puck_skid', 'test_puck_skid.cpp')
FLAGS = ['-std=c++17', '-O1', '-Wall', '-Wextra', '-Wshadow', '-Werror']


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
            exe = os.path.join(tmp, 'puck_skid_' + os.path.basename(cxx).replace('+', 'p'))
            build = subprocess.run([cxx] + FLAGS + ['-I', SRC, TEST, '-o', exe], capture_output=True, text=True)
            if build.returncode != 0:
                print(build.stdout + build.stderr)
                status = 1
                continue
            run = subprocess.run([exe], capture_output=True, text=True)
            print('== %s: %s' % (cxx, (run.stdout + run.stderr).strip()))
            if run.returncode != 0:
                status = 1
    print('PASS' if status == 0 else 'FAIL')
    return status


if __name__ == '__main__':
    sys.exit(main())
