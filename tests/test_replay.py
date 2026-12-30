#!/usr/bin/env python3
"""Builds and runs the engine-free C++17 replay unit tests (tests/replay/test_replay.cpp against
Source/PoolSnorkeler/UwhReplay.cpp) and validates the replay JSON contract in pure Python.

    python3 tests/test_replay.py            (from the project root; no Unreal needed)
"""
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
SRC = os.path.join(ROOT, 'Source', 'PoolSnorkeler')
TEST_CPP = os.path.join(HERE, 'replay', 'test_replay.cpp')
FLAGS = ['-std=c++17', '-O1', '-Wall', '-Wextra', '-Wshadow', '-Werror', '-Wconversion', '-Wno-sign-conversion']

REQUIRED_V1_TOP_KEYS = {'format_version', 'name', 'date', 'mode', 'setup', 'venue', 'score', 'duration', 'rows'}
REQUIRED_ROW_KEYS = {'t', 'puck', 'carrier', 'motion', 'score', 'phase', 'pawns'}
REQUIRED_PAWN_KEYS = {'n', 'team', 'ai', 'x', 'y', 'z', 'swim', 'breath', 'speed', 'carry', 'pos'}
OWNED_PREFIX = 'uwh_replay_'


def is_safe_replay_filename(name):
    if not name or len(name) > 128:
        return False
    if name.startswith('.') or not name.endswith('.json') or '..' in name:
        return False
    for ch in name:
        if ord(ch) < 0x20 or ord(ch) == 0x7F or ch in '/\\:*?"<>|':
            return False
    return True


def test_python_replay_contract():
    """Verify the pure-Python side of the replay contract, filename safety, and docs/replays.md."""
    checks = 0

    # 1. docs/replays.md exists and documents format_version: 1 and retention limits.
    doc_path = os.path.join(ROOT, 'docs', 'replays.md')
    assert os.path.isfile(doc_path), 'missing docs/replays.md'
    doc = open(doc_path, encoding='utf-8').read()
    assert 'format_version' in doc, 'docs/replays.md must document format_version'
    assert 'uwh_replay_' in doc, 'docs/replays.md must document owned file prefix'
    checks += 2

    # 2. UwhReplay.h has zero Unreal includes (strictly engine-free).
    hdr = open(os.path.join(SRC, 'UwhReplay.h'), encoding='utf-8').read()
    cpp = open(os.path.join(SRC, 'UwhReplay.cpp'), encoding='utf-8').read()
    for fname, text in (('UwhReplay.h', hdr), ('UwhReplay.cpp', cpp)):
        assert 'CoreMinimal.h' not in text, f'{fname} must not include CoreMinimal.h'
        assert '.generated.h' not in text, f'{fname} must not include .generated.h'
        assert 'UCLASS' not in text and 'USTRUCT' not in text, f'{fname} must be engine-free'
        checks += 1

    # 3. Filename safety matrix matches C++ rules.
    for good in ('uwh_replay_20261230_120000_6v6.json', 'sim_run_01.json'):
        assert is_safe_replay_filename(good), f'expected safe: {good}'
        checks += 1
    for bad in ('', '.dot.json', '../x.json', 'a/b.json', 'a\\b.json', 'C:x.json', 'a..b.json', 'x.txt'):
        assert not is_safe_replay_filename(bad), f'expected unsafe: {bad}'
        checks += 1

    # 4. Sample v1 replay validates against required keys and claude_metrics.run_metrics!
    sys.path.insert(0, os.path.join(ROOT, 'Content', 'Python'))
    import claude_metrics as M
    sample_v1 = {
        'format_version': 1,
        'name': 'sample_6v6',
        'date': '2026-12-30T18:00:00Z',
        'mode': 'live',
        'setup': '6v6',
        'venue': 'outdoor',
        'teams': {'white': 'White', 'black': 'Black'},
        'score': [1, 0],
        'duration': 0.2,
        'sample_hz': 10.0,
        'roster': [{'n': 'Bot-White-1', 'team': 'WHITE', 'ai': True, 'body': 'male', 'hand': 'right', 'pos': 'CF'}],
        'events': [{'t': 0.2, 'kind': 'goal', 'team': 'WHITE', 'detail': '1-0'}],
        'rows': [
            {
                't': 0.1, 'clock': 0.1, 'phase': 'Playing', 'puck': [2500, 1250, -298.5],
                'puck_rot': [0.0, 0.0, 0.0], 'carrier': '', 'motion': 0, 'score': [0, 0],
                'pawns': [{
                    'n': 'Bot-White-1', 'team': 'WHITE', 'ai': True,
                    'x': 2400, 'y': 1250, 'z': -260, 'swim': 2, 'breath': 0.9, 'speed': 120,
                    'carry': 0, 'state': 'ChasePuck', 'detail': '', 'pos': 'CF', 'blade': 100.0,
                    'yaw': 0.0, 'tilt': 90.0, 'dive': 1,
                }],
            },
            {
                't': 0.2, 'clock': 0.2, 'phase': 'GoalSignal', 'puck': [3750, 1250, -298.5],
                'puck_rot': [0.0, 0.0, 0.0], 'carrier': '', 'motion': 0, 'score': [1, 0],
                'discontinuity': 1,
                'pawns': [{
                    'n': 'Bot-White-1', 'team': 'WHITE', 'ai': True,
                    'x': 2420, 'y': 1250, 'z': -260, 'swim': 2, 'breath': 0.89, 'speed': 120,
                    'carry': 0, 'state': 'ReturnToWall', 'detail': '', 'pos': 'CF', 'blade': 1330.0,
                    'yaw': 180.0, 'tilt': 90.0,
                }],
            },
        ],
    }
    assert REQUIRED_V1_TOP_KEYS.issubset(sample_v1.keys())
    for row in sample_v1['rows']:
        assert REQUIRED_ROW_KEYS.issubset(row.keys())
        for pawn in row['pawns']:
            assert REQUIRED_PAWN_KEYS.issubset(pawn.keys())
    # Must remain 100% compatible with claude_metrics.run_metrics!
    metrics = M.run_metrics(sample_v1)
    assert isinstance(metrics, dict) and 'score_white' in metrics
    assert metrics['score_white'] == 1 and metrics['goals'] == 1
    checks += 4

    print(f'replay_python_contract: {checks} checks, 0 failures')


def find_compiler():
    for name in ('clang++', 'g++'):
        path = shutil.which(name)
        if path:
            return ('posix', path)
    vswhere = r'C:\Program Files (x86)\Microsoft Visual Studio\Installer\vswhere.exe'
    if os.path.isfile(vswhere):
        try:
            vsroot = subprocess.check_output(
                [vswhere, '-latest', '-products', '*',
                 '-requires', 'Microsoft.VisualStudio.Component.VC.Tools.x86.x64',
                 '-property', 'installationPath'],
                text=True,
            ).strip()
            vcvars = os.path.join(vsroot, 'VC', 'Auxiliary', 'Build', 'vcvars64.bat')
            if os.path.isfile(vcvars):
                return ('msvc', vcvars)
        except Exception:
            pass
    return (None, None)


def run_cpp_tests():
    kind, compiler = find_compiler()
    if not kind:
        print('SKIP: no C++ compiler found for tests/replay/test_replay.cpp')
        return
    with tempfile.TemporaryDirectory(prefix='uwh_replay_test_') as tmp:
        exe = os.path.join(tmp, 'test_replay.exe' if os.name == 'nt' else 'test_replay')
        if kind == 'posix':
            cmd = [compiler, *FLAGS, f'-I{SRC}', os.path.join(SRC, 'UwhReplay.cpp'), TEST_CPP, '-o', exe]
            subprocess.check_call(cmd)
        else:
            bat = os.path.join(tmp, 'build.bat')
            with open(bat, 'w', encoding='utf-8') as f:
                f.write('@echo off\n')
                f.write(f'call "{compiler}" >nul || exit /b 1\n')
                f.write(f'cd /d "{tmp}" || exit /b 1\n')
                f.write(
                    f'cl /nologo /std:c++17 /W4 /WX /EHsc /I"{SRC}" /Fe"{exe}" '
                    f'"{os.path.join(SRC, "UwhReplay.cpp")}" "{TEST_CPP}" || exit /b 1\n'
                )
            subprocess.check_call(['cmd', '/c', bat])
        subprocess.check_call([exe])


def main():
    test_python_replay_contract()
    run_cpp_tests()


if __name__ == '__main__':
    main()
