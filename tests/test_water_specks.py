"""Builds and runs the water-specks unit test (tests/water_specks/test_water_specks.cpp against
Source/PoolSnorkeler/SnorkelerWaterSpecksMath.h): the suspended specks stay put in the world while the
camera moves, are only ever drawn near the camera and inside the water, never pop in or out, never
come close enough to the lens to fill the view, and only creep.

    python3 tests/test_water_specks.py            (from the project root; no Unreal needed)
"""
import os
import shutil
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
SRC = os.path.join(ROOT, 'Source', 'PoolSnorkeler')
TEST = os.path.join(HERE, 'water_specks', 'test_water_specks.cpp')
FLAGS = ['-std=c++17', '-O2', '-Wall', '-Wextra', '-Wshadow', '-Werror']
VSWHERE = r'C:\Program Files (x86)\Microsoft Visual Studio\Installer\vswhere.exe'


def compilers():
    found = []
    for name in (os.environ.get('CXX'), 'clang++', 'g++', 'c++'):
        if name and shutil.which(name) and name not in found:
            found.append(name)
    return found


def msvc_build(tmp):
    """Windows with Visual Studio's C++ tools and no clang++ / g++ (the usual Unreal install): build
    with cl.exe inside one cmd that has run vcvars64.bat. Returns the exe path, '' when the build
    failed, or None when there is no such install."""
    if os.name != 'nt' or not os.path.isfile(VSWHERE):
        return None
    root = subprocess.run([VSWHERE, '-latest', '-products', '*', '-requires',
                           'Microsoft.VisualStudio.Component.VC.Tools.x86.x64', '-property', 'installationPath'],
                          capture_output=True, text=True).stdout.strip()
    vcvars = os.path.join(root, 'VC', 'Auxiliary', 'Build', 'vcvars64.bat')
    if not root or not os.path.isfile(vcvars):
        return None
    bat = os.path.join(tmp, 'build.bat')
    with open(bat, 'w') as f:
        f.write('@echo off\ncall "%s" >nul || exit /b 1\ncd /d "%s" || exit /b 1\n' % (vcvars, tmp))
        f.write('cl /nologo /std:c++17 /O2 /W4 /WX /EHsc /D_CRT_SECURE_NO_WARNINGS /I"%s" /Fe"water_specks.exe" "%s" || exit /b 1\n'
                % (SRC, TEST))
    build = subprocess.run(['cmd.exe', '/c', bat], capture_output=True, text=True, stdin=subprocess.DEVNULL)
    if build.returncode != 0:
        print(build.stdout + build.stderr)
        return ''
    return os.path.join(tmp, 'water_specks.exe')


def main():
    status = 0
    with tempfile.TemporaryDirectory() as tmp:
        built = []
        for cxx in compilers():
            exe = os.path.join(tmp, 'water_specks_' + os.path.basename(cxx).replace('+', 'p'))
            build = subprocess.run([cxx] + FLAGS + ['-I', SRC, TEST, '-o', exe], capture_output=True, text=True)
            if build.returncode != 0:
                print(build.stdout + build.stderr)
                status = 1
                continue
            built.append((cxx, exe))
        if not built and status == 0:
            exe = msvc_build(tmp)
            if exe is None:
                print('SKIP: no C++ compiler on PATH')
                return 0
            if exe == '':
                status = 1
            else:
                built.append(('cl', exe))
        for cxx, exe in built:
            run = subprocess.run([exe], capture_output=True, text=True)
            print('== %s:\n%s' % (cxx, (run.stdout + run.stderr).strip()))
            if run.returncode != 0:
                status = 1
    print('PASS' if status == 0 else 'FAIL')
    return status


if __name__ == '__main__':
    sys.exit(main())
