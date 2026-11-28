"""Render every Ref Desk screen to PNG without an engine.

    python3 tests/test_ref_core.py               # the rules engine (always run this first)
    python3 tests/ref_desk_render/render.py [out_dir]

Copies Source/PoolSnorkeler/UwhRef*.{h,cpp} (+ the two headers they include) into a temp dir, gives
each UCLASS the `Super` typedef UHT would generate, compiles them with harness.cpp against UEStub.h,
runs the scripted match (one SVG per screen) and rasterises the SVGs with the pre-installed Chromium
through Node's playwright. Output: <out_dir>/NN_name.png (default Saved/RefDeskRender).

Needs clang++ (or g++) and, for the PNG step, node with playwright; without node the SVGs are kept.
"""
import os
import re
import shutil
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
SRC = os.path.join(ROOT, 'Source', 'PoolSnorkeler')
ENGINE_HEADERS = [
    'CoreMinimal.h', 'Logging/LogMacros.h', 'Templates/Function.h', 'HAL/FileManager.h', 'HAL/PlatformApplicationMisc.h',
    'HAL/PlatformTime.h', 'Misc/DateTime.h', 'Misc/FileHelper.h', 'Misc/Paths.h', 'GameFramework/PlayerController.h',
    'InputCoreTypes.h', 'Components/InputComponent.h', 'Engine/GameViewportClient.h', 'Engine/World.h',
    'GenericPlatform/GenericPlatformMisc.h', 'HAL/PlatformMisc.h', 'GameFramework/HUD.h', 'Engine/Canvas.h',
    'Engine/Engine.h', 'Engine/Font.h', 'GameFramework/GameModeBase.h', 'GameFramework/SpectatorPawn.h',
    'Kismet/GameplayStatics.h',
]
DESK = ['UwhRefCore', 'UwhRefDesk', 'UwhRefDeskHUD', 'UwhRefDeskPlayerController', 'UwhRefDeskGameMode']


def main():
    out_dir = os.path.abspath(sys.argv[1] if len(sys.argv) > 1 else os.path.join(ROOT, 'Saved', 'RefDeskRender'))
    cxx = next((c for c in ('clang++', 'g++') if shutil.which(c)), None)
    if not cxx:
        print('SKIP: no C++ compiler')
        return 0
    with tempfile.TemporaryDirectory() as tmp:
        src, stub, gen = (os.path.join(tmp, d) for d in ('src', 'stub', 'gen'))
        for d in (src, stub, gen, os.path.join(tmp, 'out'), os.path.join(tmp, 'shots')):
            os.makedirs(d)
        shutil.copy(os.path.join(HERE, 'UEStub.h'), stub)
        for header in ENGINE_HEADERS:
            path = os.path.join(stub, header)
            os.makedirs(os.path.dirname(path), exist_ok=True)
            with open(path, 'w') as f:
                f.write('#pragma once\n#include "UEStub.h"\n')
        names = [n + ext for n in DESK for ext in ('.h', '.cpp')] + ['PoolSnorkeler.h', 'SnorkelerPlayerController.h']
        for name in names:
            text = open(os.path.join(SRC, name)).read()
            text = re.sub(r'(class POOLSNORKELER_API (\w+) : public (\w+)\s*\{\s*)GENERATED_BODY\(\)',
                          lambda m: m.group(1) + 'public: typedef ' + m.group(3) + ' Super; static UClass* StaticClass(); private:', text)
            text = re.sub(r'(struct (\w+)\s*\{\s*)GENERATED_BODY\(\)', lambda m: m.group(1), text)
            open(os.path.join(src, name), 'w').write(text)
        for name in ('UwhRefDeskHUD', 'UwhRefDeskPlayerController', 'UwhRefDeskGameMode', 'SnorkelerPlayerController'):
            open(os.path.join(gen, name + '.generated.h'), 'w').close()
        # SnorkelerPlayerController.h includes the coach camera only for this enum and a pointer.
        with open(os.path.join(src, 'CoachCameraPawn.h'), 'w') as f:
            f.write('#pragma once\n#include "CoreMinimal.h"\nenum class ECoachCameraMode : uint8 { Overhead, Follow, Eye, Free, Off };\nclass ACoachCameraPawn;\n')
        with open(os.path.join(src, 'SnorkelerGameMode.h'), 'w') as f:
            f.write('#pragma once\n#include "CoreMinimal.h"\nclass ASnorkelerGameMode : public AGameModeBase { public: static UClass* StaticClass(); };\n')
        exe = os.path.join(tmp, 'harness')
        cmd = [cxx, '-std=c++20', '-O1', '-w', '-I', src, '-I', gen, '-I', stub, '-include', 'UEStub.h'] + \
              [os.path.join(src, n + '.cpp') for n in DESK] + [os.path.join(HERE, 'harness.cpp'), '-o', exe]
        build = subprocess.run(cmd, capture_output=True, text=True)
        if build.returncode != 0:
            print(build.stdout + build.stderr)
            return 1
        run = subprocess.run([exe], cwd=tmp, capture_output=True, text=True)
        print(run.stderr.strip())
        if run.returncode != 0:
            return 1
        os.makedirs(out_dir, exist_ok=True)
        node = shutil.which('node')
        env = dict(os.environ)
        env.setdefault('NODE_PATH', '/opt/node-tools/node_modules')
        if node and subprocess.run([node, os.path.join(HERE, 'shoot.js')], cwd=tmp, env=env).returncode == 0:
            for name in sorted(os.listdir(os.path.join(tmp, 'shots'))):
                shutil.copy(os.path.join(tmp, 'shots', name), out_dir)
        else:
            for name in sorted(os.listdir(os.path.join(tmp, 'out'))):
                shutil.copy(os.path.join(tmp, 'out', name), out_dir)
    print('screens in %s' % out_dir)
    return 0


if __name__ == '__main__':
    sys.exit(main())
