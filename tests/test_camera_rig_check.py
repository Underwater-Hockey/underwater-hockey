#!/usr/bin/env python3
"""Tests for Scripts/camera_rig_check.py."""
import json
import os
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, 'Scripts'))

import camera_rig_check as CRC


def _write_run(tmpdir, name, rows):
    path = os.path.join(tmpdir, name + '.json')
    with open(path, 'w', encoding='utf-8') as f:
        json.dump(dict(name=name, sim_seconds=1.0, rows=rows), f)
    return path


def _rig_row(auto=True, tracked=True, pan=0.0, tilt=-10.0, zoom=1.5, vx=20.0):
    return dict(
        t=0.5,
        phase='Playing',
        puck=[2500.0, 1250.0, -298.5],
        carrier='BotA',
        score=[0, 0],
        rig=dict(
            auto=auto,
            tracked=tracked,
            x=2500.0,
            vx=vx,
            loc=[2500.0, 90.0, -155.0],
            aim=[0.0, 1.0, -0.12],
            fov=50.0,
            pan=pan,
            tilt=tilt,
            zoom=zoom,
        ),
    )


def test_auto_off_returns_false_without_crashing():
    with tempfile.TemporaryDirectory() as tmp:
        path = _write_run(tmp, 'auto_off', [_rig_row(auto=False, tracked=False)])
        assert CRC.score(path) is False


def test_untracked_auto_returns_false_without_crashing():
    with tempfile.TemporaryDirectory() as tmp:
        path = _write_run(tmp, 'untracked', [_rig_row(auto=True, tracked=False)])
        assert CRC.score(path) is False


def test_valid_tracked_run_passes():
    with tempfile.TemporaryDirectory() as tmp:
        path = _write_run(tmp, 'valid', [_rig_row()])
        assert CRC.score(path) is True


def test_out_of_limits_fails():
    with tempfile.TemporaryDirectory() as tmp:
        path = _write_run(tmp, 'bad_pan', [_rig_row(pan=140.0)])
        assert CRC.score(path) is False


def main():
    tests = [
        test_auto_off_returns_false_without_crashing,
        test_untracked_auto_returns_false_without_crashing,
        test_valid_tracked_run_passes,
        test_out_of_limits_fails,
    ]
    for fn in tests:
        fn()
        print('ok  ', fn.__name__)
    print('%d/%d passed' % (len(tests), len(tests)))


if __name__ == '__main__':
    main()
