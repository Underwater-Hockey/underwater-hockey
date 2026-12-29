"""Builds and runs the swimmer body checks (tests/body_mesh/checks.inl) against the real mesh code in
Source/PoolSnorkeler/Snorkeler{Body,Head,Gear,Stick}Mesh.cpp, compiled over a small stand-in for the engine
types it uses (tests/body_mesh/UEStub.h).

    python3 tests/test_body_mesh.py           (from the project root; no Unreal needed)

What it holds the generated body to: a closed surface with outward normals in every variant, a seated
deltoid at full reach, the
triangle budget per detail tier, the skull inside the cap, the face behind the lens and the foot inside
the fin pocket. It proves nothing about Unreal itself: only a real build compiles the engine API use.
To look at the body, see tests/body_mesh/render.py.
"""
import os
import shutil
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
SRC = os.path.join(ROOT, 'Source', 'PoolSnorkeler')
BODY = os.path.join(HERE, 'body_mesh')
ENGINE_HEADERS = ['CoreMinimal.h', 'Engine/StaticMesh.h', 'MeshDescription.h', 'MeshDescriptionBuilder.h',
                  'StaticMeshAttributes.h', 'Misc/App.h', 'UObject/Package.h']


def compiler():
    for name in (os.environ.get('CXX'), 'clang++', 'g++', 'c++', 'cl' if os.name == 'nt' else None):
        if name and shutil.which(name):
            return name
    return None


def build(out_dir, source_dir=SRC):
    """Compiles the harness into out_dir and returns its path, or None with the errors printed."""
    cxx = compiler()
    out_dir = os.path.abspath(out_dir)
    stub = os.path.join(out_dir, 'stub')
    for header in ENGINE_HEADERS:
        path = os.path.join(stub, header)
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, 'w') as f:
            f.write('#pragma once\n#include "UEStub.h"\n')
    exe = os.path.join(out_dir, 'body_mesh.exe' if os.name == 'nt' else 'body_mesh')
    sources = [os.path.join(source_dir, 'Snorkeler%sMesh.cpp' % part) for part in ('Body', 'Head', 'Gear', 'Stick')]
    sources += [os.path.join(BODY, 'harness.cpp')]
    if os.path.basename(cxx).lower() in ('cl', 'cl.exe'):
        cmd = [cxx, '/nologo', '/EHsc', '/std:c++20', '/O2', '/I' + source_dir, '/I' + stub, '/I' + BODY]
        cmd += sources + ['/Fe' + exe]
    else:
        cmd = [cxx, '-std=c++20', '-O2', '-w', '-I', source_dir, '-I', stub, '-I', BODY]
        cmd += sources + ['-o', exe, '-lpthread']
    result = subprocess.run(cmd, cwd=out_dir, capture_output=True, text=True)
    if result.returncode != 0:
        print(result.stdout + result.stderr)
        return None
    return exe


def main():
    if not compiler():
        print('SKIP: no C++ compiler on PATH')
        return 0
    with tempfile.TemporaryDirectory() as tmp:
        exe = build(tmp)
        if not exe:
            print('FAIL')
            return 1
        run = subprocess.run([exe, 'test'], capture_output=True, text=True)
        print(run.stdout + run.stderr)
        return 0 if run.returncode == 0 else 1


if __name__ == '__main__':
    sys.exit(main())
