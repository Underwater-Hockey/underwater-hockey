"""Builds and runs the graphics preset unit tests (tests/graphics_preset/test_graphics_preset.cpp
against Source/PoolSnorkeler/UwhGraphicsPreset.cpp) and checks that Config/IOS/IOSDeviceProfiles.ini
and Config/Android/AndroidDeviceProfiles.ini startup r.MobileContentScaleFactor lines agree with the
preset table.

    python3 tests/test_graphics_preset.py            (from the project root; no Unreal needed)
"""
import os
import re
import shutil
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
SRC = os.path.join(ROOT, 'Source', 'PoolSnorkeler')
TEST = os.path.join(HERE, 'graphics_preset', 'test_graphics_preset.cpp')
FLAGS = ['-std=c++17', '-O1', '-Wall', '-Wextra', '-Wshadow', '-Werror', '-Wconversion', '-Wno-sign-conversion']


def parse_table_mobile_scales():
    """Extract phone MobileContentScaleFactor values from PresetSettings() in UwhGraphicsPreset.cpp."""
    cpp = open(os.path.join(SRC, 'UwhGraphicsPreset.cpp'), encoding='utf-8').read()
    m = re.search(r'Settings\s+PresetSettings\s*\([^)]*\)\s*\{(.*?)\n\t\}', cpp, re.S)
    assert m, 'missing PresetSettings in UwhGraphicsPreset.cpp'
    body = m.group(1)
    phone_pos = body.find('switch (ConcretePreset)', body.find('return S;'))
    assert phone_pos != -1, 'missing phone switch in PresetSettings'
    phone_body = body[phone_pos:]
    out = {'ios': {}, 'android': {}}
    for idx, name in ((0, 'Low'), (1, 'Medium'), (2, 'High')):
        cm = re.search(
            rf'case\s+Preset::{name}:(.*?)(?:break;|\Z)',
            phone_body,
            re.S,
        )
        assert cm, f'missing phone Preset::{name} in PresetSettings'
        block = cm.group(1)
        tm = re.search(
            r'S\.MobileContentScaleFactor\s*=\s*\(Plat\s*==\s*Platform::IOS\)\s*\?\s*([0-9.]+)f?\s*:\s*([0-9.]+)f?\s*;',
            block,
        )
        if tm:
            out['ios'][idx] = float(tm.group(1))
            out['android'][idx] = float(tm.group(2))
        else:
            sm = re.search(r'S\.MobileContentScaleFactor\s*=\s*([0-9]+(?:\.[0-9]+)?)f?\s*;', block)
            assert sm, f'missing MobileContentScaleFactor for phone {name}'
            out['ios'][idx] = float(sm.group(1))
            out['android'][idx] = float(sm.group(1))
    return out


def parse_device_profiles(path):
    """Parse active sections and +CVars=Name=Val lines from a UE DeviceProfiles.ini."""
    sections = {}
    cur = None
    for raw in open(path, encoding='utf-8'):
        line = raw.strip()
        if not line or line.startswith(';') or line.startswith('#'):
            continue
        if line.startswith('[') and line.endswith(']'):
            cur = line[1:-1].strip()
            sections.setdefault(cur, {})
            continue
        if cur is not None and line.startswith('+CVars='):
            kv = line[len('+CVars='):]
            if '=' in kv:
                k, v = kv.split('=', 1)
                sections[cur][k.strip()] = v.strip()
    return sections


def check_device_profiles():
    """Verify IOS/Android device profiles agree with UwhGraphicsPreset.cpp and keep safety rules."""
    table = parse_table_mobile_scales()
    checks = 0
    for plat, rel in (
        ('ios', os.path.join('Config', 'IOS', 'IOSDeviceProfiles.ini')),
        ('android', os.path.join('Config', 'Android', 'AndroidDeviceProfiles.ini')),
    ):
        path = os.path.join(ROOT, rel)
        sections = parse_device_profiles(path)
        found_default = False
        for sec, cvars in sections.items():
            assert 'r.RHIThread.Enable' not in cvars, f'{rel} [{sec}] must never set r.RHIThread.Enable'
            checks += 1
            if 'snorkeler.DefaultQuality' in cvars:
                found_default = True
                dq = int(cvars['snorkeler.DefaultQuality'])
                assert dq in table[plat], f'{rel} [{sec}] invalid snorkeler.DefaultQuality={dq}'
                assert 'r.MobileContentScaleFactor' in cvars, (
                    f'{rel} [{sec}] sets snorkeler.DefaultQuality={dq} without matching startup '
                    f'r.MobileContentScaleFactor={table[plat][dq]}'
                )
                prof_scale = float(cvars['r.MobileContentScaleFactor'])
                expected = table[plat][dq]
                assert abs(prof_scale - expected) < 1e-4, (
                    f'{rel} [{sec}] r.MobileContentScaleFactor={prof_scale} disagrees with '
                    f'UwhGraphicsPreset table {plat}[{dq}]={expected}'
                )
                checks += 1
        assert found_default, f'{rel} has no active snorkeler.DefaultQuality line'
        if plat == 'android':
            emu = sections.get('Android_Emulator DeviceProfile', {})
            assert emu.get('r.Vulkan.UseChunkedPSOCache') == '0', 'Android_Emulator missing ChunkedPSOCache workaround'
            assert emu.get('r.SkyLight.RealTimeReflectionCapture') == '0', 'Android_Emulator missing SkyLight workaround'
            checks += 2
    print(f'device_profiles_vs_table: {checks} checks, 0 failures')


def compilers():
    found = []
    for name in (os.environ.get('CXX'), 'clang++', 'g++', 'c++'):
        if name and shutil.which(name) and name not in found:
            found.append(name)
    return found


def main():
    check_device_profiles()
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
