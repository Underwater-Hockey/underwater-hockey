#!/usr/bin/env python3
"""Builds and runs the engine-free C++17 court geometry unit tests
(tests/court_geometry/test_court_geometry.cpp against Source/PoolSnorkeler/UwhCourtGeometry.h)
and verifies the engine-free boundary.

    python3 tests/test_court_geometry.py            (from the project root; no Unreal needed)
"""
import os
import shutil
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
SRC = os.path.join(ROOT, 'Source', 'PoolSnorkeler')
TEST_CPP = os.path.join(HERE, 'court_geometry', 'test_court_geometry.cpp')
FLAGS = ['-std=c++17', '-O1', '-Wall', '-Wextra', '-Wshadow', '-Werror', '-Wconversion', '-Wno-sign-conversion']


def test_engine_free_boundary():
    text = open(os.path.join(SRC, 'UwhCourtGeometry.h'), encoding='utf-8').read()
    assert 'CoreMinimal.h' not in text, 'UwhCourtGeometry.h must not include CoreMinimal.h'
    assert '.generated.h' not in text, 'UwhCourtGeometry.h must not include .generated.h'
    assert 'UCLASS' not in text and 'USTRUCT' not in text, 'UwhCourtGeometry.h must be engine-free'
    print('court_geometry_python_contract: 1 checks, 0 failures')


def _find_msvc_vcvars():
    pf86 = os.environ.get('ProgramFiles(x86)', r'C:\Program Files (x86)')
    pf = os.environ.get('ProgramFiles', r'C:\Program Files')
    for root in (pf, pf86):
        for year in ('18', '2022', '2019'):
            for edition in ('Community', 'Professional', 'Enterprise', 'BuildTools'):
                cand = os.path.join(root, 'Microsoft Visual Studio', year, edition, 'VC', 'Auxiliary', 'Build', 'vcvars64.bat')
                if os.path.isfile(cand):
                    return cand
    return None


def run_cpp_tests():
    with tempfile.TemporaryDirectory(prefix='uwh_court_geom_test_') as td:
        exe = os.path.join(td, 'test_court_geometry' + ('.exe' if os.name == 'nt' else ''))
        cxx = shutil.which('clang++') or shutil.which('g++')
        if cxx:
            subprocess.check_call([cxx, *FLAGS, f'-I{SRC}', TEST_CPP, '-o', exe])
            subprocess.check_call([exe])
            return
        if os.name == 'nt':
            vcvars = _find_msvc_vcvars()
            if vcvars:
                cmd = (
                    f'call "{vcvars}" >nul && '
                    f'cl /nologo /std:c++17 /EHsc /W4 /WX /I"{SRC}" '
                    f'"{TEST_CPP}" /Fe:"{exe}"'
                )
                subprocess.check_call(cmd, shell=True, cwd=td)
                subprocess.check_call([exe])
                return
        print('SKIP: no C++17 compiler (clang++/g++/MSVC) found on PATH')


def main():
    test_engine_free_boundary()
    run_cpp_tests()


if __name__ == '__main__':
    main()
