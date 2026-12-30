#!/usr/bin/env python3
"""Builds and runs the engine-free C++17 scenario editor unit tests
(tests/scenario_editor/test_scenario_editor.cpp against Source/PoolSnorkeler/UwhScenarioEditor.cpp)
and validates the editor contract and saved plays against tests/test_playbook.py & claude_sim.

    python3 tests/test_scenario_editor.py            (from the project root; no Unreal needed)
"""
import json
import os
import shutil
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
SRC = os.path.join(ROOT, 'Source', 'PoolSnorkeler')
PLAYBOOK_DIR = os.path.join(ROOT, 'Content', 'Playbook')
TEST_CPP = os.path.join(HERE, 'scenario_editor', 'test_scenario_editor.cpp')
FLAGS = ['-std=c++17', '-O1', '-Wall', '-Wextra', '-Wshadow', '-Werror', '-Wconversion', '-Wno-sign-conversion']

sys.path.insert(0, os.path.join(ROOT, 'Content', 'Python'))
sys.path.insert(0, HERE)

import claude_playbook as PB  # noqa: E402
import claude_sim as S        # noqa: E402


def test_python_scenario_editor_contract():
    """Verify engine-free boundary and play/run-spec contract for editor-authored plays."""
    checks = 0

    # 1. UwhScenarioEditor.h/.cpp must have zero Unreal includes.
    for fname in ('UwhScenarioEditor.h', 'UwhScenarioEditor.cpp'):
        text = open(os.path.join(SRC, fname), encoding='utf-8').read()
        assert 'CoreMinimal.h' not in text, f'{fname} must not include CoreMinimal.h'
        assert '.generated.h' not in text, f'{fname} must not include .generated.h'
        assert 'UCLASS' not in text and 'USTRUCT' not in text, f'{fname} must be engine-free'
        checks += 1

    # 2. An editor-generated 3v2 play with phase-0 jobs passes claude_playbook.validate_local
    #    and claude_sim.validate_run_spec for both White and Black.
    editor_play = {
        'name': 'editor-3v2-test',
        'version': 1,
        'description': 'Custom scenario: editor-3v2-test',
        'team': 'White',
        'formation': '2-3-1',
        'setup': {
            'puck': {'u': 0.47, 'v': 0.75},
            'carrier': 'RW',
            'players': {
                'RW': {'at': {'u': 0.45, 'v': 0.75}, 'down': True},
                'LW': {'at': {'u': 0.45, 'v': 0.30}, 'down': True},
                'C':  {'at': {'u': 0.30, 'v': 0.50}, 'down': True},
            },
            'roster': ['RW', 'LW', 'C'],
            'opponent_players': {
                'LB': {'at': {'u': 0.65, 'v': 0.65}, 'down': True},
                'RB': {'at': {'u': 0.70, 'v': 0.35}, 'down': False},
            },
            'opponent_count': 2,
            'opponents': 'passive',
            'breath': 'generous',
            'referees': 0,
            'seed': 7,
            'seconds': 25,
        },
        'phases': [
            {
                'id': 'play',
                'caption': 'Custom scenario: editor-3v2-test',
                'rules': {
                    'RW': [
                        {'when': 'me.carrying', 'do': {'pass_to': 'LW', 'kind': 'auto'}},
                        {'do': 'default'},
                    ],
                    'LW': [
                        {'when': 'me.carrying', 'do': {'carry_to': 'their_goal', 'style': 'direct'}},
                        {'do': 'chase_puck'},
                    ],
                    'C': [
                        {'do': {'go_to': {'u': 0.55, 'v': 0.50}, 'depth': 'bottom'}},
                    ],
                    '*': [{'do': 'default'}],
                },
                'next': [{'to': 'end', 'when': 'event.goal'}],
            },
            {'id': 'end', 'caption': 'Goal', 'terminal': True},
        ],
    }
    errs = PB.validate_local(editor_play)
    assert not errs, f'editor_play failed validate_local: {errs}'
    checks += 1

    for team in ('White', 'Black'):
        spec = PB.run_spec_from_play(editor_play, team=team, seed=7, name=f'ed_{team.lower()}')
        serrs = S.validate_run_spec(spec)
        assert not serrs, f'editor_play run_spec ({team}) failed: {serrs}'
        assert len([b for b in spec['bots'] if b['team'] == team]) == 3
        other = 'Black' if team == 'White' else 'White'
        assert len([b for b in spec['bots'] if b['team'] == other]) == 2
        checks += 1

    # 3. Formation orders in UwhScenarioEditor.cpp agree with PB.FORMATION_ORDER.
    cpp_src = open(os.path.join(SRC, 'UwhScenarioEditor.cpp'), encoding='utf-8').read()
    for form, positions in PB.FORMATION_ORDER.items():
        quoted = ', '.join(f'"{p}"' for p in positions)
        assert quoted in cpp_src, f'formation {form} order {quoted} missing from UwhScenarioEditor.cpp'
        checks += 1

    print(f'scenario_editor_python_contract: {checks} checks, 0 failures')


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
    # Fallback for VS 18 / non-vswhere installs.
    for root in (r'C:\Program Files\Microsoft Visual Studio\18\Community',
                 r'C:\Program Files\Microsoft Visual Studio\2022\Community',
                 r'C:\Program Files\Microsoft Visual Studio\2022\BuildTools'):
        vcvars = os.path.join(root, 'VC', 'Auxiliary', 'Build', 'vcvars64.bat')
        if os.path.isfile(vcvars):
            return ('msvc', vcvars)
    return (None, None)


def run_cpp_tests():
    kind, compiler = find_compiler()
    if not kind:
        print('SKIP: no C++ compiler found for tests/scenario_editor/test_scenario_editor.cpp')
        return
    with tempfile.TemporaryDirectory(prefix='uwh_scenario_editor_test_') as tmp:
        exe = os.path.join(tmp, 'test_scenario_editor.exe' if os.name == 'nt' else 'test_scenario_editor')
        if kind == 'posix':
            cmd = [compiler, *FLAGS, f'-I{SRC}', os.path.join(SRC, 'UwhScenarioEditor.cpp'), TEST_CPP, '-o', exe]
            subprocess.check_call(cmd)
        else:
            bat = os.path.join(tmp, 'build.bat')
            with open(bat, 'w', encoding='utf-8') as f:
                f.write('@echo off\n')
                f.write(f'call "{compiler}" >nul || exit /b 1\n')
                f.write(f'cd /d "{tmp}" || exit /b 1\n')
                f.write(
                    f'cl /nologo /std:c++17 /W4 /WX /EHsc /I"{SRC}" /Fe"{exe}" '
                    f'"{os.path.join(SRC, "UwhScenarioEditor.cpp")}" "{TEST_CPP}" || exit /b 1\n'
                )
            subprocess.check_call(['cmd', '/c', bat])
        subprocess.check_call([exe, PLAYBOOK_DIR])


def main():
    test_python_scenario_editor_contract()
    run_cpp_tests()


if __name__ == '__main__':
    main()
