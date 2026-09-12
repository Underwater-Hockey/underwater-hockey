"""Plain-assert tests for Content/Python/claude_metrics.py and the pure parts of claude_sim.py.

    python3 tests/test_metrics.py            (from the project root; no unreal needed)

Fixture runs in the old claude_experiments format are looked up in $POOL_FIXTURES (default /home/claude/exp);
those tests are skipped when the directory is absent. A synthetic run with hand-checkable numbers is always run.
"""
import json
import math
import os
import shutil
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
PY = os.path.join(os.path.dirname(HERE), 'Content', 'Python')
sys.path.insert(0, PY)

import claude_metrics as M   # noqa: E402
import claude_sim as S       # noqa: E402

FIX = os.environ.get('POOL_FIXTURES', '/home/claude/exp')


def close(a, b, tol=1e-6):
    return a is not None and b is not None and abs(a - b) <= tol


# ---- synthetic run -------------------------------------------------------------------------------
def _pawn(n, team, x, y, swim=2, carry=0, state='Position', detail='Position(LF)', pos='LF', ai=True):
    return dict(n=n, team=team, ai=ai, x=x, y=y, z=-260, swim=swim, breath=0.8, speed=100, carry=carry,
                state=state, detail=detail, pos=pos, blade=100.0)


def synthetic_run():
    """10 Hz, 6 s. W1 carries 0.0-1.9 (+X 100 cm/s), B1 steals at 2.0 and carries to 2.9, loose 3.0-3.9,
    W2 picks up at 4.0 (turnover), loose at 5.0, W1 picks up at 5.5 (handoff W2->W1). Puck hugs the Y 500
    wall from 3.0 to 5.9 (2.9 s -> one wall episode)."""
    rows = []
    for i in range(60):
        t = round(i / 10.0, 1)
        if t < 2.0:
            carrier, px, py = 'W1', 2000 + 100 * t, 1250
        elif t < 3.0:
            carrier, px, py = 'B1', 2200 - 50 * (t - 2.0), 1250
        elif t < 4.0:
            carrier, px, py = '', 2150, 600
        elif t < 5.0:
            carrier, px, py = 'W2', 2150, 600
        elif t < 5.5:
            carrier, px, py = '', 2150, 600
        else:
            carrier, px, py = 'W1', 2150, 600
        w1_state = ('AttackGoal', 'AttackGoal(wall-drive)') if 1.0 <= t < 2.0 else ('ChasePuck', 'ChasePuck(claim)')
        pawns = [
            _pawn('W1', 'WHITE', px - 20, py, carry=int(carrier == 'W1'), state=w1_state[0], detail=w1_state[1], pos='LF'),
            _pawn('W2', 'WHITE', px + 300, py + 100, swim=(1 if t >= 3.0 else 2), carry=int(carrier == 'W2'), pos='CF',
                  detail='Position(CF)'),
            _pawn('B1', 'BLACK', px + 100, py, carry=int(carrier == 'B1'), state='Steal', detail='Steal(press)', pos='LB'),
            _pawn('B2', 'BLACK', px + 1800, py, swim=1, state='BreatheUp', detail='BreatheUp(recovering)', pos='CB'),
            _pawn('Human', 'WHITE', 600, 1250, swim=1, ai=False, state='', detail='', pos=''),
        ]
        score = [1, 0] if t >= 5.0 else [0, 0]
        rows.append(dict(t=t, puck=[px, py, -298.5], carrier=carrier, motion=1 if carrier else 0, score=score, pawns=pawns))
    bots = [dict(team='White', y=700, skills={'Name': 'W1'}), dict(team='White', y=900, skills={'name': 'W2'}),
            dict(team='Black', y=700, skills=None), dict(team='Black', y=900, skills=None)]
    return dict(name='synthetic', bots=bots, formations={'White': '3-3', 'Black': '3-3'}, hz=30, sample_hz=10,
                sim_seconds=6.0, wall_seconds=0.5, rows=rows)


def test_synthetic():
    m = M.run_metrics(synthetic_run())
    assert m['samples'] == 60 and close(m['duration_s'], 5.9)
    assert close(m['possession_white_s'], 2.0 + 1.0 + 0.5, 1e-6), m['possession_white_s']
    assert close(m['possession_black_s'], 1.0)
    assert close(m['loose_frac'], 15 / 60.0)
    assert m['steals'] == 1 and m['turnovers'] == 1 and m['handoffs'] == 1 and m['pickups'] == 2
    assert close(m['first_pickup_t'], 0.0) and close(m['first_goal_t'], 5.0)
    assert m['score_white'] == 1 and m['score_black'] == 0 and m['goals'] == 1
    # carries: W1 2.0 s, B1 1.0 s, W2 1.0 s, W1 0.4 s (5.5 -> 5.9) -> mean 1.1
    assert close(m['carry_mean_s'], (2.0 + 1.0 + 1.0 + 0.4) / 4.0), m['carry_mean_s']
    # progress: W1 +100 cm/s for 1.9 s of intervals, B1 -50 cm/s toward +X = +50 toward -X for 0.9 s, rest 0
    exp = (100 * 1.9 + 50 * 0.9 + 0 * 0.9 + 0 * 0.4) / (1.9 + 0.9 + 0.9 + 0.4)
    assert close(m['puck_progress_cm_per_s'], exp, 1e-6), (m['puck_progress_cm_per_s'], exp)
    assert close(m['wall150_frac'], 30 / 60.0) and close(m['wall300_frac'], 30 / 60.0)
    assert m['wall_episodes'] == 1 and close(m['wall_episode_mean_s'], 2.9)
    assert close(m['band_wall'], 0.5) and close(m['band_mid'], 0.5) and close(m['band_lane'], 0.0)
    assert close(m['corner_frac'], 0.0)
    # White down: W1 always, W2 until t 3.0 -> 2 for 30 rows, 1 for 30 -> mean 1.5; human is surface and counts
    assert close(m['white_down_mean'], 1.5) and close(m['white_down_lt2_frac'], 0.5) and close(m['white_down_ge4_frac'], 0.0)
    assert close(m['black_down_mean'], 1.0)
    # near puck (< 250): W1 always (20), W2 at 316 no, B1 100 yes, B2 no
    assert close(m['white_near_puck_mean'], 1.0) and close(m['black_near_puck_mean'], 1.0)
    assert close(m['black_far15m_frac'], 0.5)     # B2 is 1800 away in every sample, 2 black bots
    assert close(m['white_surface_events_per_min'], 1 / (2 * 5.9 / 60.0))   # one W2 down->surface, 2 white bots
    assert close(m['white_state_AttackGoal'], 10 / 120.0) and close(m['white_state_Position'], 60 / 120.0)
    assert close(m['black_state_Steal'], 0.5) and close(m['black_state_BreatheUp'], 0.5)
    assert m['white_sub_wall_drive'] == 1 and m['white_sub_claim'] == 2 and m['black_sub_press'] == 1
    # formation: W2 in Position(CF) 60 samples, ahead = (x - px)*+1 = 300, side = 100*sign(py>1250 ? 1 : -1) -> -100
    assert close(m['white_CF_ahead'], 300.0) and close(m['white_CF_side'], -100.0)
    assert 'white_LF_ahead' not in m           # W1 never in Position(...)
    assert close(m['sim_per_wall'], 12.0)
    json.dumps(m)                                # everything is JSON-serialisable


def test_aggregate_and_tables():
    a = [dict(x=1.0, y=None, n=2), dict(x=3.0, y=4.0, n=2), dict(x=5.0, y=None, n=2)]
    ag = M.aggregate(a)
    assert ag['x'] == dict(mean=3.0, std=2.0, n=3, min=1.0, max=5.0)
    assert ag['y']['n'] == 1 and ag['y']['std'] == 0.0
    assert ag['n']['std'] == 0.0
    assert M.group_of('kickoff_33_r12') == 'kickoff_33' and M.group_of('corner_r0') == 'corner' and M.group_of('plain') == 'plain'
    d = tempfile.mkdtemp()
    try:
        run = synthetic_run()
        for g, r in (('syn', 0), ('syn', 1), ('other', 0)):
            with open(os.path.join(d, '%s_r%d.json' % (g, r)), 'w') as f:
                json.dump(run, f)
        with open(os.path.join(d, 'done.json'), 'w') as f:
            json.dump(dict(ok=True, total=3, sim_seconds=18.0, wall_seconds=1.5), f)
        with open(os.path.join(d, 'spec.json'), 'w') as f:
            json.dump(dict(batch='x'), f)
        b = M.load_batch(d)
        assert [n for n, _ in b['runs']] == ['other_r0', 'syn_r0', 'syn_r1']
        assert sorted(b['groups']) == ['other', 'syn'] and len(b['groups']['syn']) == 2
        assert b['done']['ok'] is True
        md = M.summary_table(b)
        assert '| steals | 1 | 1 ± 0 |' in md, md
        assert 'x12.0' in md
        md_all = M.summary_table(b, 'all')
        assert 'white_CF_ahead' in md_all and 'white_CF_ahead' not in md
        csv = M.summary_csv(b)
        assert csv.splitlines()[0] == 'group,metric,mean,std,n,min,max' and 'syn,steals,1.0,0.0,2,1.0,1.0' in csv
        out = M.write_reports(d)
        assert out == md
        for fn in ('summary.md', 'summary.csv', 'metrics.json'):
            assert os.path.exists(os.path.join(d, fn))
        mj = json.load(open(os.path.join(d, 'metrics.json')))
        assert set(mj) == {'other_r0', 'syn_r0', 'syn_r1'}
        # compare: identical batches -> zero deltas, no flags
        cmp = M.compare(b, b, ['steals', 'possession_white_s'])
        assert '| steals | 1 | 1 | +0.00 |  |' in cmp, cmp
    finally:
        shutil.rmtree(d)


def test_compare_flags():
    a = dict(name='A', runs=[], groups={'g': [dict(x=1.0), dict(x=1.2), dict(x=0.8)]})
    b = dict(name='B', runs=[], groups={'g': [dict(x=2.0), dict(x=2.2), dict(x=1.8)], 'only_b': [dict(x=1)]})
    out = M.compare(a, b, ['x'])
    # std 0.2 each, SE = sqrt(0.04/3*2) = 0.163; delta 1.0 > 2*SE -> **
    assert '| x | 1.00 | 2.00 | +1.00 | ** |' in out, out
    b2 = dict(name='B', runs=[], groups={'g': [dict(x=1.2), dict(x=1.4), dict(x=1.0)]})
    out2 = M.compare(a, b2, ['x'])
    assert '| +0.20 | * |' in out2, out2          # delta 0.2 is between 1 and 2 SE
    assert 'only_b' not in out


# ---- fixtures ------------------------------------------------------------------------------------
def test_fixture_arena_33():
    p = os.path.join(FIX, 'arena_33.json')
    if not os.path.exists(p):
        print('  (skipped: no fixture %s)' % p)
        return
    run = M.load_run(p)
    m = M.run_metrics(run)
    # reference values printed by /home/claude/exp/analyze_form.py arena_33.json
    assert m['steals'] == 8 and m['handoffs'] == 5 and m['turnovers'] == 13
    assert m['score_white'] == 2 and m['score_black'] == 0
    assert round(100 * m['wall150_frac']) == 1 and round(100 * m['wall300_frac']) == 12 and round(100 * m['corner_frac']) == 7
    assert m['wall_episodes'] == 0
    assert round(100 * m['band_mid']) == 61 and round(100 * m['band_lane']) == 28 and round(100 * m['band_wall']) == 12
    assert round(m['white_down_mean'], 2) == 3.26 and round(m['black_down_mean'], 2) == 4.09
    assert round(100 * m['white_down_lt2_frac']) == 8 and round(100 * m['black_down_lt2_frac']) == 8
    assert round(m['white_near_puck_mean'], 2) == 1.66 and round(m['black_near_puck_mean'], 2) == 1.89
    assert round(100 * m['white_stacked_ge3_frac']) == 17 and round(100 * m['black_stacked_ge3_frac']) == 28
    assert round(m['white_down_ge4_frac'], 2) == 0.42 and round(m['black_down_ge4_frac'], 2) == 0.76
    assert round(m['white_LB_ahead']) == -521 and round(m['white_LB_side']) == -157
    assert round(m['black_RF_ahead']) == 328 and round(m['black_RF_side']) == 40
    assert m['white_sub_wall_drive'] + m['black_sub_wall_drive'] == 17
    assert m['white_sub_break'] + m['black_sub_break'] == 12 + 5 + 16 + 5
    assert m['white_sub_claim'] + m['black_sub_claim'] == 54 and m['white_sub_double'] + m['black_sub_double'] == 29
    assert m['white_sub_press'] + m['black_sub_press'] == 34 + 14
    assert m['white_sub_swing'] + m['black_sub_swing'] == 7 + 1
    assert m['white_sub_corner'] + m['black_sub_corner'] == 3 and m['white_sub_contain'] + m['black_sub_contain'] == 3
    # possession: analyze_form multiplies the sample count by t[1]-t[0] (0.093 s); we integrate real sample spacing.
    rows = [r for r in run['rows'] if 'pawns' in r]
    dt_legacy = rows[1]['t'] - rows[0]['t']
    n_white = sum(1 for r in rows if r['carrier'] and r['carrier'] in ('SnorkelerCharacter_2', 'SnorkelerCharacter_3',
                                                                          'SnorkelerCharacter_4', 'SnorkelerCharacter_5',
                                                                          'SnorkelerCharacter_6', 'SnorkelerCharacter_0'))
    assert round(n_white * dt_legacy, 1) == 32.8           # the legacy number
    assert abs(m['possession_white_s'] - n_white * 0.1) < 0.2  # ours ~ count x true 0.1 s spacing


def test_all_fixtures_run():
    if not os.path.isdir(FIX):
        print('  (skipped: no fixture dir %s)' % FIX)
        return
    n = 0
    for fn in sorted(os.listdir(FIX)):
        if fn.endswith('.json'):
            m = M.run_metrics(M.load_run(os.path.join(FIX, fn)))
            assert m['samples'] > 0 and 'possession_white_s' in m, fn
            json.dumps(m)
            n += 1
    assert n >= 5


# ---- claude_sim (pure parts) ---------------------------------------------------------------------
def test_presets_valid():
    assert 'unreal' not in sys.modules or True
    specs = [S.kickoff(1), S.kickoff(2, white='2-3-1', black='3-2-1', n=4), S.corner(3, 'White'), S.corner(4, 'Black'),
             S.wall(5), S.press(6), S.handoff(7), S.custom(name='c', puck=[2500, 1250])]
    for sp in specs:
        errs = S.validate_run_spec(sp)
        assert not errs, (sp['name'], errs)
        json.dumps(sp)
        assert sp['human'] == 'spectator'
    k = S.kickoff(1)
    assert len(k['bots']) == 12 and all(b['skills'] is None for b in k['bots'])
    ys = [b['y'] for b in k['bots'][:6]]
    assert ys == sorted(ys) and 550 < ys[0] and ys[-1] < 1950 and abs((ys[1] - ys[0]) - (ys[5] - ys[4])) < 1e-6
    assert [b['team'] for b in k['bots']] == ['White'] * 6 + ['Black'] * 6
    c = S.corner(3, 'White')
    assert c['puck'] == [1330.0, 600.0] and c['carrier'] == 5 and c['bots'][5]['team'] == 'White'
    assert len(c['place']) == 6 and all(p['down'] for p in c['place'])
    for p in c['place'][1:3]:
        assert math.hypot(p['x'] - 1330, p['y'] - 600) < 250
    for p in c['place'][3:]:
        assert 400 <= math.hypot(p['x'] - 1330, p['y'] - 600) <= 600 and c['bots'][p['bot']]['team'] == 'Black'
    cb = S.corner(4, 'Black')
    assert cb['puck'] == [3670.0, 1900.0] and cb['bots'][cb['carrier']]['team'] == 'Black' and cb['carrier'] == 11
    w = S.wall(5)
    assert w['puck'] == [2500.0, 560.0] and w['bots'][w['carrier']]['team'] == 'White'
    blk = [p for p in w['place'] if w['bots'][p['bot']]['team'] == 'Black'][0]
    assert blk['x'] == 2800.0 and blk['y'] == 560.0 and blk['yaw'] == 180.0
    pr = S.press(6)
    assert pr['bots'][0]['team'] == 'Black' and pr['carrier'] == 0 and pr['place'][0]['yaw'] == 180.0
    assert sorted(p['y'] for p in pr['place'][1:]) == [1050.0, 1450.0] and all(p['x'] == 1650.0 for p in pr['place'][1:])
    h = S.handoff(7)
    assert h['place'][0]['breath'] == 0.4 and abs(math.hypot(h['place'][1]['x'] - 2200, h['place'][1]['y'] - 1250) - 150) < 0.5
    assert h['place'][2]['x'] == 2800.0 and h['bots'][2]['team'] == 'Black'
    # validator catches problems
    bad = S.kickoff(1)
    bad['formations']['White'] = '4-2'
    bad['carrier'] = 99
    bad['puck'] = [100, 100]
    errs = S.validate_run_spec(bad)
    assert len(errs) == 3, errs


def test_make_batch_and_batch_file():
    spec = S.make_batch('ab', [('kickoff_33', S.kickoff), ('corner_w', lambda seed: S.corner(seed, 'White')), S.press(0)],
                        repeats=2, seed=1, hz=30, sample_hz=10)
    names = [r['name'] for r in spec['runs']]
    assert names == ['kickoff_33_r0', 'kickoff_33_r1', 'corner_w_r0', 'corner_w_r1', 'press_r0', 'press_r1'], names
    assert [r['seed'] for r in spec['runs']] == [1000, 1001, 1010, 1011, 1020, 1021]
    assert spec['batch'] == 'ab' and spec['hz'] == 30 and spec['sample_hz'] == 10 and spec['warmup'] == 1.0
    assert spec['out'].endswith('/Saved/Experiments/sim/ab') and '\\' not in spec['out']
    assert all(M.group_of(n) in ('kickoff_33', 'corner_w', 'press') for n in names)
    # batch() without launch/build writes spec.json under the project dir
    d = tempfile.mkdtemp()
    old = os.environ.get('POOLSNORKELER_PROJECT_DIR')
    os.environ['POOLSNORKELER_PROJECT_DIR'] = d
    try:
        msg = S.batch('t1', repeats=1, launch=False)
        p = os.path.join(d, 'Saved', 'Experiments', 'sim', 't1', 'spec.json')
        assert os.path.exists(p), msg
        js = json.load(open(p))
        assert js['runs'][0]['name'] == 'kickoff_33_r0' and js['runs'][0]['seed'] == 1000
        st = S.status('t1')
        assert st['done'] is False and st['progress'] is None and st['runs_written'] == 0 and st['sim'] is None
        assert S.stop() == 'no sim process'
        ext = '.exe' if S.host_platform() == 'Win64' else ''
        assert S.sim_exe('DebugGame').endswith('UnrealEditor-Cmd' + ext)   # falls back: not on this box
        assert S.sim_exe('Development').endswith('UnrealEditor-Cmd' + ext)
        assert S.sim_exe('Debug').endswith('UnrealEditor-%s-Debug-Cmd%s' % (S.host_platform(), ext))
        # Per-platform naming contract, pinned regardless of which host runs the tests.
        old_plat = os.environ.get('UE_TARGET_PLATFORM')
        try:
            for plat, e, build in (('Win64', '.exe', '/Build/BatchFiles/Build.bat'),
                                   ('Linux', '', '/Build/BatchFiles/Linux/Build.sh'),
                                   ('Mac', '', '/Build/BatchFiles/Mac/Build.sh')):
                os.environ['UE_TARGET_PLATFORM'] = plat
                assert S.host_platform() == plat
                assert S.sim_exe('Debug').endswith('/Binaries/%s/UnrealEditor-%s-Debug-Cmd%s' % (plat, plat, e))
                assert S.sim_exe('Development').endswith('/Binaries/%s/UnrealEditor-Cmd%s' % (plat, e))
                assert S.build_script().endswith(build)
        finally:
            if old_plat is None:
                os.environ.pop('UE_TARGET_PLATFORM', None)
            else:
                os.environ['UE_TARGET_PLATFORM'] = old_plat
        assert isinstance(S.help(), str) and 'batch(' in S.help()
    finally:
        shutil.rmtree(d)
        if old is None:
            os.environ.pop('POOLSNORKELER_PROJECT_DIR', None)
        else:
            os.environ['POOLSNORKELER_PROJECT_DIR'] = old


if __name__ == '__main__':
    tests = [v for k, v in sorted(globals().items()) if k.startswith('test_') and callable(v)]
    failed = 0
    for t in tests:
        try:
            t()
            print('ok   %s' % t.__name__)
        except Exception as e:
            failed += 1
            import traceback
            traceback.print_exc()
            print('FAIL %s: %r' % (t.__name__, e))
    print('%d/%d passed' % (len(tests) - failed, len(tests)))
    sys.exit(1 if failed else 0)
