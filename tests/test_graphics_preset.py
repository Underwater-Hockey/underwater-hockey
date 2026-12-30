"""Builds and runs the graphics preset unit tests (tests/graphics_preset/test_graphics_preset.cpp
against Source/PoolSnorkeler/UwhGraphicsPreset.cpp) - monotonicity Low to Ultra, PostProcess >= 1,
PC vs phone columns, Ultra not offered on phones, auto resolution, custom detection, ini round trip,
and unknown/broken ini values.

    python3 tests/test_graphics_preset.py            (from the project root; no Unreal needed)
"""
import os
import shutil
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
SRC = os.path.join(ROOT, 'Source', 'PoolSnorkeler')
TEST = os.path.join(HERE, 'graphics_preset', 'test_graphics_preset.cpp')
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
            exe = os.path.join(tmp, 'graphics_preset_' + os.path.basename(cxx).replace('+', 'p'))
            cmd = [cxx] + FLAGS + ['-I', SRC, TEST, os.path.join(SRC, 'UwhGraphicsPreset.cpp'), '-o', exe]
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
