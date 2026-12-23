#!/usr/bin/env python3
"""Score a headless CAMERA RIG run (docs/camera_rig.md, docs/sim_harness.md "human": "camera").

    python3 Scripts/camera_rig_check.py Saved/Experiments/sim/camera_rig/camera_kick33_r0.json [...]

For every sampled row that carries a "rig" block with the tracker on, it measures how far the carriage
sits from the puck along the belt, the angle between the lens axis and the puck, whether the puck is
inside the picture (the vertical half-FOV of a 16:9 frame, the tighter of the two), and the ranges the
rig actually used (pan, tilt, zoom, belt speed). Exit code 1 when a hard limit is broken (pan / tilt /
zoom outside the rig's limits, belt faster than its motor, no rows at all).
"""
import json
import math
import sys


def angle_between(a, b):
    la = math.sqrt(sum(x * x for x in a))
    lb = math.sqrt(sum(x * x for x in b))
    if la < 1e-9 or lb < 1e-9:
        return 0.0
    c = sum(x * y for x, y in zip(a, b)) / (la * lb)
    return math.degrees(math.acos(max(-1.0, min(1.0, c))))


def pct(values, p):
    if not values:
        return float('nan')
    s = sorted(values)
    k = min(len(s) - 1, max(0, int(round(p / 100.0 * (len(s) - 1)))))
    return s[k]


def score(path, pan_limit=120.0, tilt_min=-60.0, tilt_max=30.0, max_zoom=3.0, belt_max=100.0):
    with open(path, encoding='utf-8') as f:
        run = json.load(f)
    rows = run.get('rows', [])
    rig_rows = [r for r in rows if isinstance(r.get('rig'), dict)]
    ok = True
    print('== %s: %d rows, %d with a rig block, %.1f sim s' % (run.get('name'), len(rows), len(rig_rows), run.get('sim_seconds', 0)))
    if not rig_rows:
        print('   FAIL: no rig rows (the harness did not possess the rig)')
        return False

    auto_rows = [r for r in rig_rows if r['rig'].get('auto')]
    tracked = [r for r in auto_rows if r['rig'].get('tracked')]
    playing = [r for r in tracked if r.get('phase', 'Playing') == 'Playing']
    print('   auto on: %d / %d rows, tracked: %d, of which live play: %d' % (len(auto_rows), len(rig_rows), len(tracked), len(playing)))
    if not auto_rows:
        print('   FAIL: AUTO never on')
        return False
    if not tracked:
        print('   FAIL: no tracked rows')
        return False

    belt_err, aim_err, in_frame, in_frame_h = [], [], 0, 0
    pans, tilts, zooms, speeds = [], [], [], []
    for r in tracked:
        g = r['rig']
        px, py, pz = r['puck']
        lx, ly, lz = g['loc']
        to_puck = (px - lx, py - ly, pz - lz)
        err = angle_between(g['aim'], to_puck)
        belt_err.append(abs(g['x'] - px))
        aim_err.append(err)
        fov_h = g['fov']
        fov_v = 2.0 * math.degrees(math.atan(math.tan(math.radians(fov_h / 2.0)) * 9.0 / 16.0))
        # Horizontal error alone (the belt + pan half of the job) and the full-angle test against the
        # tighter vertical half-FOV (a conservative "in the picture").
        ah = angle_between((g['aim'][0], g['aim'][1], 0.0), (to_puck[0], to_puck[1], 0.0))
        if ah < fov_h / 2.0:
            in_frame_h += 1
        if err < fov_v / 2.0:
            in_frame += 1
        pans.append(g['pan']); tilts.append(g['tilt']); zooms.append(g['zoom']); speeds.append(abs(g['vx']))

    n = max(1, len(tracked))
    print('   belt |carriage - puck| cm: mean %.0f  p90 %.0f  max %.0f' % (sum(belt_err) / n, pct(belt_err, 90), max(belt_err)))
    print('   aim error deg:            mean %.1f  p90 %.1f  max %.1f' % (sum(aim_err) / n, pct(aim_err, 90), max(aim_err)))
    print('   puck inside the picture:  %.0f%% (full angle < vertical half-FOV), %.0f%% horizontally' % (100.0 * in_frame / n, 100.0 * in_frame_h / n))
    print('   pan %.0f..%.0f deg, tilt %.0f..%.0f deg, zoom %.2f..%.2fx, belt speed max %.0f cm/s' % (
        min(pans), max(pans), min(tilts), max(tilts), min(zooms), max(zooms), max(speeds)))
    # The match itself: the bots must actually be playing under the camera.
    phases = {}
    for r in rows:
        phases[r.get('phase', 'Playing')] = phases.get(r.get('phase', 'Playing'), 0) + 1
    carried = sum(1 for r in rows if r.get('carrier'))
    print('   phases: %s; puck carried in %d / %d rows; final score %s' % (phases, carried, len(rows), rows[-1].get('score') if rows else None))

    if max(pans) > pan_limit + 0.01 or min(pans) < -pan_limit - 0.01:
        print('   FAIL: pan outside +/-%.0f' % pan_limit); ok = False
    if max(tilts) > tilt_max + 0.01 or min(tilts) < tilt_min - 0.01:
        print('   FAIL: tilt outside %.0f..%.0f' % (tilt_min, tilt_max)); ok = False
    if max(zooms) > max_zoom + 0.01 or min(zooms) < 0.99:
        print('   FAIL: zoom outside 1..%.0f' % max_zoom); ok = False
    if max(speeds) > belt_max + 0.5:
        print('   FAIL: belt faster than %.0f cm/s' % belt_max); ok = False
    return ok


if __name__ == '__main__':
    paths = sys.argv[1:]
    if not paths:
        print(__doc__)
        sys.exit(2)
    all_ok = all([score(p) for p in paths])
    print('RESULT', 'OK' if all_ok else 'FAIL')
    sys.exit(0 if all_ok else 1)
