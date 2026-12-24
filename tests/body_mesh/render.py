"""Pictures of the generated swimmer without Unreal: a small ray tracer over the real mesh code.

    python3 tests/body_mesh/render.py                      (writes Saved/BodyRender/*.png)
    python3 tests/body_mesh/render.py --src OTHER_CHECKOUT/Source/PoolSnorkeler --out before

It is a preview for shaping the body: the light, the tile and the skin shading only approximate the
game's, and the poses are typed in by hand rather than taken from UpdateBodyAnimation.
"""
import argparse
import os
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))
import test_body_mesh  # noqa: E402

# name: azimuth, elevation, distance, target x, y, z, field of view; pose; options
SHOTS = {
    'front': ('25,8,430,0,0,88,26', 'stand', ['kit=0']),
    'back': ('205,12,430,0,0,88,26', 'stand', ['kit=0']),
    'swim': ('150,42,250,10,0,30,34', 'swim', ['prone=1']),
    'mask': ('14,2,75,3,-2,166,24', 'stand', ['sun=-20']),
    'face': ('18,2,75,3,0,166,21', 'stand', ['kit=0', 'sun=-35']),
    'face_female': ('18,2,75,3,0,166,21', 'stand', ['kit=0', 'sun=-35', 'female=1', 'hair=2', 'iris=1']),
    'female': ('25,8,430,0,0,88,26', 'stand', ['kit=0', 'female=1', 'tone=3']),
    'stocky': ('25,8,430,0,0,88,26', 'stand', ['kit=0', 'build=2', 'tone=4', 'stubble=1']),
    'referee': ('30,8,430,0,0,88,26', 'raise', ['kit=0', 'referee=1']),
}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--src', default=test_body_mesh.SRC, help='folder holding the mesh sources')
    parser.add_argument('--out', default=os.path.join(test_body_mesh.ROOT, 'Saved', 'BodyRender'))
    parser.add_argument('--shots', nargs='*', default=list(SHOTS), choices=list(SHOTS))
    parser.add_argument('--fine', type=int, default=1, help='1 = the close-up mesh, 0 = the ordinary tier 0')
    args = parser.parse_args()
    from PIL import Image
    os.makedirs(args.out, exist_ok=True)
    with tempfile.TemporaryDirectory() as tmp:
        exe = test_body_mesh.build(tmp, args.src)
        if not exe:
            return 1
        for name in args.shots:
            camera, pose, options = SHOTS[name]
            ppm = os.path.join(tmp, name + '.ppm')
            subprocess.run([exe, 'render', ppm, camera, pose, 'fine=%d' % args.fine] + options, check=True)
            Image.open(ppm).save(os.path.join(args.out, name + '.png'))
            print(os.path.join(args.out, name + '.png'))
    return 0


if __name__ == '__main__':
    sys.exit(main())
