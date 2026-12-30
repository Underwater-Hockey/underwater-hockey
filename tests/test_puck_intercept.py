"""Builds and runs the swept puck-interception unit test (tests/puck_intercept/test_puck_intercept.cpp
against Source/PoolSnorkeler/UwhPuckIntercept.h): verifies swept blade contact (fails without sweep),
30/60/120 fps and jittered-step invariance, height ceiling, clean-take vs knockdown, and goal-first
ordering inside a single step.

    python3 tests/test_puck_intercept.py        (from the project root; no Unreal needed)
"""
import os
import shutil
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
SRC = os.path.join(ROOT, 'Source', 'PoolSnorkeler')
TEST = os.path.join(HERE, 'puck_intercept', 'test_puck_intercept.cpp')
FLAGS = ['-std=c++17', '-O1', '-Wall', '-Wextra', '-Wshadow', '-Werror']


def compilers():
    found = []
    for name in (os.environ.get('CXX'), 'clang++', 'g++', 'c++', 'cl'):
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
            base = os.path.basename(cxx).lower()
            if base in ('cl', 'cl.exe'):
                exe = os.path.join(tmp, 'puck_intercept_cl.exe')
                cmd = [cxx, '/nologo', '/std:c++17', '/EHsc', '/O2', '/W4', '/WX', f'/I{SRC}', TEST, f'/Fe:{exe}']
            else:
                exe = os.path.join(tmp, 'puck_intercept_' + base.replace('+', 'p'))
                cmd = [cxx] + FLAGS + ['-I', SRC, TEST, '-o', exe]
            build = subprocess.run(cmd, capture_output=True, text=True, cwd=tmp)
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
