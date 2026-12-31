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
def _pawn(n, team, x, y, swim=2, carry=0, state='Position', detail='Position(LF)', pos='LF', ai=True, z=-260):
    return dict(n=n, team=team, ai=ai, x=x, y=y, z=z, swim=swim, breath=0.8, speed=100, carry=carry,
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


# ---- synthetic run with three referees and one full restart --------------------------------------
REF_SPOTS = {'Ref-1': (1750.0, 700.0), 'Ref-2': (3250.0, 700.0), 'Ref-3': (2500.0, 1940.0)}
REF_POS = {'Ref-1': 'West', 'Ref-2': 'East', 'Ref-3': 'Side'}
REF_R = 450.0


def _ref(n, x, y, swim=2, state='Cover', detail=None, z=-260):
    return dict(n=n, team='REF', ai=True, x=x, y=y, z=z, swim=swim, breath=0.9, speed=80, carry=0,
                state=state, detail=detail or ('%s(hold)' % state), pos=REF_POS[n], blade=0.0)


def _refs_around(px, py, bearings, **kw):
    out = []
    for n, b in zip(('Ref-1', 'Ref-2', 'Ref-3'), bearings):
        a = math.radians(b)
        out.append(_ref(n, px + REF_R * math.cos(a), py + REF_R * math.sin(a), **kw))
    return out


def referee_run():
    """10 Hz, 45 rows, 4.4 s.  Ready 0.0-0.4 (kickoff, everybody on the walls) | Playing 0.5-1.4 (W1 carries from
    X 3600 at +100 cm/s) | GoalSignal 1.5-1.9 (score 1-0, puck in the East trough) | PuckReturn 2.0-2.9 (Ref-2 carries
    it, puck within 60 cm of the centre spot from t 2.5) | Ready 3.0-3.4 (4 of 6 players inside 200 cm of their wall
    at 3.4) | Playing 3.5-4.4 (loose - one row even says the carrier is Ref-2 - then W2 picks up at 4.0).
    Referees: perfect 120-degree triangle at 450 cm in the first Playing block (Ref-3 breathing at the surface),
    a 30/60/270 triangle that does not contain the puck in the second (Ref-3 still 'ToSpot' in its first row).
    During the dead ball every pawn sits ON the puck, is at the surface and is in ReturnToWall, so any leak of a dead
    sample into a play metric shows up."""
    rows = []

    def players_live_a(px, py, t):
        return [
            _pawn('W1', 'WHITE', px - 20, py, carry=1, state='AttackGoal', detail='AttackGoal(pressing)', pos='CF'),
            _pawn('W2', 'WHITE', px + 300, py, pos='CF', detail='Position(CF)'),
            _pawn('W3', 'WHITE', px - 400, py, swim=(1 if t >= 1.0 else 2), pos='LB', detail='Position(LB)'),
            _pawn('B1', 'BLACK', px + 100, py, state='Steal', detail='Steal(press)', pos='LB'),
            _pawn('B2', 'BLACK', px - 1800, py, swim=1, state='BreatheUp', detail='BreatheUp(recovering)', pos='CB'),
            _pawn('B3', 'BLACK', px - 1500, py, swim=1, state='BreatheUp', detail='BreatheUp(recovering)', pos='RB'),
        ]

    def players_live_b(px, py, t):
        return [
            _pawn('W1', 'WHITE', 1400, 1250, state='ChasePuck', detail='ChasePuck(claim)', pos='CF'),
            _pawn('W2', 'WHITE', px - 20, py, carry=int(t >= 4.0), pos='CF', detail='Position(CF)'),
            _pawn('W3', 'WHITE', 1600, 1250, pos='LB', detail='Position(LB)'),
            _pawn('B1', 'BLACK', 3636, 1250, state='Steal', detail='Steal(press)', pos='LB'),
            _pawn('B2', 'BLACK', 3500, 1250, swim=1, state='BreatheUp', detail='BreatheUp(recovering)', pos='CB'),
            _pawn('B3', 'BLACK', 3300, 1250, swim=1, state='BreatheUp', detail='BreatheUp(recovering)', pos='RB'),
        ]

    def players_dead(px, py, xs=None):
        xs = xs or [px] * 6
        names = (('W1', 'WHITE', 'CF'), ('W2', 'WHITE', 'CF'), ('W3', 'WHITE', 'LB'), ('B1', 'BLACK', 'LB'), ('B2', 'BLACK', 'CB'), ('B3', 'BLACK', 'RB'))
        return [_pawn(n, tm, x, py, swim=1, state='ReturnToWall', detail='ReturnToWall(swim)', pos=pos)
                for (n, tm, pos), x in zip(names, xs)]

    def refs_dead(px, py, state):
        return [_ref(n, px, py, swim=1, state=state) for n in ('Ref-1', 'Ref-2', 'Ref-3')]

    def row(t, phase, px, py, carrier, score, pawns):
        return dict(t=round(t, 1), phase=phase, puck=[px, py, -298.5], carrier=carrier, motion=1 if carrier else 0,
                    score=list(score), pawns=pawns)

    walls = [1364, 1364, 1364, 3636, 3636, 3636]
    for i in range(5):                                        # kickoff Ready 0.0-0.4
        t = i / 10.0
        rows.append(row(t, 'Ready', 2500, 1250, '', (0, 0), players_dead(2500, 1250, walls) + refs_dead(2500, 1250, 'SignalReady')))
    for i in range(10):                                       # Playing A 0.5-1.4
        t = 0.5 + i / 10.0
        px, py = 3600 + 100 * (t - 0.5), 1250
        refs = _refs_around(px, py, (30, 150, 270))
        refs[2]['swim'] = 1
        refs[2]['detail'] = 'Cover(breathe)'
        rows.append(row(t, 'Playing', px, py, 'W1', (0, 0), players_live_a(px, py, t) + refs))
    for i in range(5):                                        # GoalSignal 1.5-1.9
        t = 1.5 + i / 10.0
        rows.append(row(t, 'GoalSignal', 3767, 1250, '', (1, 0), players_dead(3767, 1250) + refs_dead(3767, 1250, 'SignalGoal')))
    for i in range(10):                                       # PuckReturn 2.0-2.9
        t = 2.0 + i / 10.0
        if t < 2.45:
            px, py, carrier = 3000, 600, 'Ref-2'
        elif t < 2.55:
            px, py, carrier = 2530, 1250, 'Ref-2'
        else:
            px, py, carrier = 2500, 1250, ''
        rows.append(row(t, 'PuckReturn', px, py, carrier, (1, 0), players_dead(px, py) + refs_dead(px, py, 'FetchPuck')))
    for i in range(5):                                        # Ready 3.0-3.4
        t = 3.0 + i / 10.0
        xs = [1400, 1364, 1600, 3636, 3500, 3300] if i == 4 else [2500] * 6
        rows.append(row(t, 'Ready', 2500, 1250, '', (1, 0), players_dead(2500, 1250, xs) + refs_dead(2500, 1250, 'SignalReady')))
    for i in range(10):                                       # Playing B 3.5-4.4
        t = 3.5 + i / 10.0
        px, py = 2500, 1250
        refs = _refs_around(px, py, (30, 60, 270))
        if i == 0:
            refs[2]['state'] = 'ToSpot'
            refs[2]['detail'] = 'ToSpot(hold)'
        carrier = 'W2' if t >= 3.95 else ('Ref-2' if i == 0 else '')
        rows.append(row(t, 'Playing', px, py, carrier, (1, 0), players_live_b(px, py, t) + refs))
    bots = [dict(team='White', y=y, skills={'Name': n}) for n, y in (('W1', 700), ('W2', 900), ('W3', 1100))]
    bots += [dict(team='Black', y=y, skills={'Name': n}) for n, y in (('B1', 700), ('B2', 900), ('B3', 1100))]
    return dict(name='referee_restart', spec=dict(seed=5, referees=3, stop_score=0), bots=bots,
                formations={'White': '3-3', 'Black': '3-3'}, hz=30, sample_hz=10, sim_seconds=4.4, wall_seconds=0.4, rows=rows)


def test_referee_synthetic():
    m = M.run_metrics(referee_run())
    assert m['samples'] == 45 and close(m['duration_s'], 4.4)
    # ---- referees ----
    assert m['ref_count'] == 3
    assert close(m['ref_puck_dist_mean'], 450.0, 1e-6), m['ref_puck_dist_mean']
    edge_a = REF_R * math.sqrt(3.0)                       # 120-degree triangle: side = R sqrt(3)
    edge_b = 2 * REF_R * math.sin(math.radians(15))       # 30/60/270: the 30-degree chord is the shortest
    assert close(m['ref_triangle_min_edge_mean'], 0.5 * (edge_a + edge_b), 1e-6), m['ref_triangle_min_edge_mean']
    assert close(m['ref_puck_inside_triangle_frac'], 0.5)
    assert close(m['ref_bearing_spread_mean'], 0.5 * (120.0 + 30.0), 1e-6), m['ref_bearing_spread_mean']
    assert close(m['ref_down_frac'], (20 + 30) / 60.0)    # Ref-3 at the surface for the 10 rows of block A
    assert close(m['ref_cover_state_frac'], 59 / 60.0)
    # ---- restart ----
    assert close(m['playing_frac'], 20 / 45.0)
    assert m['restart_count'] == 1
    assert close(m['restart_mean_s'], 3.5 - 1.5), m['restart_mean_s']
    assert close(m['puck_return_mean_s'], 2.5 - 1.5), m['puck_return_mean_s']
    assert close(m['players_at_wall_at_buzzer_frac'], 0.5 * (1.0 + 4 / 6.0)), m['players_at_wall_at_buzzer_frac']
    # ---- play metrics see players only and live samples only ----
    assert m['score_white'] == 1 and m['score_black'] == 0 and m['goals'] == 1 and close(m['first_goal_t'], 1.5)
    assert close(m['possession_white_s'], 1.0 + 0.5) and close(m['possession_black_s'], 0.0)
    assert close(m['loose_frac'], 5 / 20.0)               # the row claiming Ref-2 carries reads as loose
    assert close(m['first_pickup_t'], 0.5)
    assert m['pickups'] == 1 and m['handoffs'] == 0 and m['turnovers'] == 0 and m['steals'] == 0, (m['pickups'], m['handoffs'], m['turnovers'])
    assert close(m['carry_mean_s'], 0.5 * (1.0 + 0.4)), m['carry_mean_s']   # W1 0.5 -> goal at 1.5; W2 4.0 -> 4.4
    assert close(m['puck_progress_cm_per_s'], 90.0 / 1.3, 1e-6), m['puck_progress_cm_per_s']
    assert close(m['wall150_frac'], 0.0) and close(m['wall300_frac'], 0.0) and close(m['corner_frac'], 0.0)
    assert close(m['band_mid'], 1.0) and m['wall_episodes'] == 0
    assert close(m['white_near_puck_mean'], 1.0) and close(m['black_near_puck_mean'], 0.5)
    assert close(m['white_down_mean'], 2.75) and close(m['black_down_mean'], 1.0)
    assert close(m['white_stacked_ge3_frac'], 0.0) and close(m['white_far15m_frac'], 0.0) and close(m['black_far15m_frac'], 10 / 60.0)
    playing_s = 4.4 - 25 * 0.1
    assert close(m['white_surface_events_per_min'], 1 / (3 * playing_s / 60.0), 1e-6), m['white_surface_events_per_min']
    assert close(sum(m['white_state_' + s] for s in M.STATES), 1.0)     # no ReturnToWall share leaked in
    assert close(m['white_state_AttackGoal'], 10 / 60.0) and close(m['white_state_Position'], 40 / 60.0)
    assert close(m['white_CF_ahead'], 0.5 * (300 - 20)) and close(m['white_CF_side'], 0.0)
    assert close(m['white_LB_ahead'], 0.5 * (-400 - 900))
    assert not any(k.startswith('ref_') and k.endswith(('_ahead', '_side')) for k in m)
    json.dumps(m)
    # a run cut off inside the restart: the restart is counted but has no length yet; the puck return was seen
    cut = referee_run()
    cut['rows'] = [r for r in cut['rows'] if r['t'] < 3.05]
    mc = M.run_metrics(cut)
    assert mc['restart_count'] == 1 and mc['restart_mean_s'] is None and close(mc['puck_return_mean_s'], 1.0)
    assert close(mc['players_at_wall_at_buzzer_frac'], 1.0)          # only the kickoff buzzer
    # no referees, no phase field: every referee / restart metric degrades
    m0 = M.run_metrics(synthetic_run())
    assert m0['ref_count'] == 0 and m0['restart_count'] == 0 and close(m0['playing_frac'], 1.0)
    for k in M.REFEREE_METRICS:
        if k not in ('ref_count', 'restart_count', 'playing_frac'):
            assert m0[k] is None, k
    # a 2-referee row still gives distances / bearings but no triangle
    two = referee_run()
    for r in two['rows']:
        r['pawns'] = [p for p in r['pawns'] if p['n'] != 'Ref-1']
    m2 = M.run_metrics(two)
    assert m2['ref_count'] == 2 and m2['ref_triangle_min_edge_mean'] is None and m2['ref_puck_inside_triangle_frac'] is None
    assert close(m2['ref_bearing_spread_mean'], 0.5 * (120.0 + 150.0), 1e-6)  # 150/270 -> gap 120; 60/270 -> gap 150
    assert close(m2['ref_puck_dist_mean'], 450.0, 1e-6)


# ---- hand-computed referee-vs-player distances: two refs, two players, four samples ---------------
def ref_player_run():
    """10 Hz, 4 samples, all Playing.  Players stand still: P1 (White) at X 2000, P2 (Black) at X 3000,
    both at Y 1250, Z -260.  Ref-1 walks in on P1, Ref-2 brushes P2 once.  Every referee-player distance
    is a whole number by construction:

        t     Ref-1                    d(R1,P1)  d(R1,P2)   Ref-2                 d(R2,P1)  d(R2,P2)   min
        0.0   (2300, 1250, -260)        300       700       (3500, 1250, -260)     1500      500       300
        0.1   (2100, 1250, -260)        100 *     900       (3500, 1250, -260)     1500      500       100
        0.2   (2090, 1250, -140)        150       917.9     (3105, 1250, -260)     1105      105 *     105
        0.3   (2180, 1250, -260)        180       820       (3500, 1250, -260)     1500      500       180

    (* = inside REF_CONTACT_CM 110.)  The t 0.2 Ref-1 row is the 3D case: 90 cm away horizontally but
    120 cm above P1, so 150 cm centre to centre and NOT a contact.  Two contact events (Ref-1/P1 at 0.1,
    Ref-2/P2 at 0.2), contact in 2 of 4 samples, min distance inside REF_CLOSE_CM 200 in 3 of 4."""
    refs = [[(2300, -260), (3500, -260)],
            [(2100, -260), (3500, -260)],
            [(2090, -140), (3105, -260)],
            [(2180, -260), (3500, -260)]]
    rows = []
    for i, ((r1x, r1z), (r2x, r2z)) in enumerate(refs):
        pawns = [
            _pawn('P1', 'WHITE', 2000, 1250, pos='CF', detail='Position(CF)'),
            _pawn('P2', 'BLACK', 3000, 1250, pos='CB', detail='Position(CB)'),
            _ref('Ref-1', r1x, 1250, z=r1z),
            _ref('Ref-2', r2x, 1250, z=r2z),
        ]
        rows.append(dict(t=round(i / 10.0, 1), phase='Playing', puck=[2500, 1250, -298.5], carrier='',
                         motion=0, score=[0, 0], pawns=pawns))
    bots = [dict(team='White', y=700, skills={'Name': 'P1'}), dict(team='Black', y=700, skills={'Name': 'P2'})]
    return dict(name='ref_player', spec=dict(seed=1, referees=2), bots=bots,
                formations={'White': '3-3', 'Black': '3-3'}, hz=30, sample_hz=10,
                sim_seconds=0.4, wall_seconds=0.1, rows=rows)


def _pawn_of(row, name):
    return next(p for p in row['pawns'] if p['n'] == name)


def test_ref_player_distance_synthetic():
    m = M.run_metrics(ref_player_run())
    assert m['ref_count'] == 2 and close(m['playing_frac'], 1.0)
    # 2 events over 0.3 s of live play (duration_s is the last t, as everywhere else) -> 400 / min
    assert close(m['ref_player_contacts_per_min'], 2 / (0.3 / 60.0), 1e-9), m['ref_player_contacts_per_min']
    assert close(m['ref_player_contact_frac'], 0.5), m['ref_player_contact_frac']
    assert close(m['ref_player_close_frac'], 0.75), m['ref_player_close_frac']
    assert close(m['ref_player_min_dist_mean'], (300 + 100 + 105 + 180) / 4.0, 1e-9), m['ref_player_min_dist_mean']
    # p10 of [100, 105, 180, 300] with linear interpolation: k = 0.3 between 100 and 105
    assert close(m['ref_player_min_dist_p10'], 101.5, 1e-9), m['ref_player_min_dist_p10']

    # one long scrape is ONE event: hold Ref-1 on P1 for two samples in a row (naive per-sample counting
    # would say 3 contacts, the pair-entry rule says 2)
    held = ref_player_run()
    r1 = _pawn_of(held['rows'][2], 'Ref-1')
    r1['x'], r1['z'] = 2100, -260
    mh = M.run_metrics(held)
    assert close(mh['ref_player_contacts_per_min'], 2 / (0.3 / 60.0), 1e-9), mh['ref_player_contacts_per_min']
    assert close(mh['ref_player_contact_frac'], 0.5)

    # a dead ball clears the pair state and is not sampled at all: contact at 0.1, dead at 0.2, contact
    # again at 0.3 -> two events over 0.2 s of live play
    dead = ref_player_run()
    dead['rows'][2]['phase'] = 'GoalSignal'
    r1 = _pawn_of(dead['rows'][3], 'Ref-1')
    r1['x'], r1['z'] = 2100, -260
    md = M.run_metrics(dead)
    assert close(md['playing_frac'], 0.75)
    assert close(md['ref_player_contacts_per_min'], 2 / (0.2 / 60.0), 1e-9), md['ref_player_contacts_per_min']
    assert close(md['ref_player_contact_frac'], 2 / 3.0), md['ref_player_contact_frac']
    assert close(md['ref_player_close_frac'], 2 / 3.0)
    assert close(md['ref_player_min_dist_mean'], (300 + 100 + 100) / 3.0, 1e-9)

    # no referees at all -> the whole family is None (already asserted generically in the referee test)
    m0 = M.run_metrics(synthetic_run())
    for k in ('ref_player_contacts_per_min', 'ref_player_contact_frac', 'ref_player_close_frac',
              'ref_player_min_dist_mean', 'ref_player_min_dist_p10'):
        assert m0[k] is None, k
    # ...and so is a run whose referee rows list no players
    empty = ref_player_run()
    for r in empty['rows']:
        r['pawns'] = [p for p in r['pawns'] if p['n'].startswith('Ref-')]
    me = M.run_metrics(empty)
    assert me['ref_count'] == 2 and me['ref_player_min_dist_mean'] is None and me['ref_player_contacts_per_min'] is None
    json.dumps(m)


def test_percentile():
    assert M._percentile([], 10) is None
    assert close(M._percentile([7.0], 10), 7.0)
    assert close(M._percentile([100.0, 105.0, 180.0, 300.0], 10), 101.5, 1e-9)
    assert close(M._percentile([1.0, 2.0, 3.0], 0), 1.0) and close(M._percentile([1.0, 2.0, 3.0], 100), 3.0)
    assert close(M._percentile([1.0, 2.0, 3.0], 50), 2.0)
    assert close(M._percentile([3.0, 1.0, 2.0, None], 50), 2.0)     # sorts, drops None


def test_point_in_triangle_and_bearings():
    a, b, c = (0.0, 0.0), (10.0, 0.0), (0.0, 10.0)
    assert M._point_in_triangle((2.0, 2.0), a, b, c) and M._point_in_triangle((2.0, 2.0), c, b, a)
    assert M._point_in_triangle((5.0, 0.0), a, b, c)          # on an edge counts
    assert not M._point_in_triangle((6.0, 6.0), a, b, c) and not M._point_in_triangle((-1.0, 0.0), a, b, c)
    assert not M._point_in_triangle((1.0, 1.0), a, a, a)      # degenerate
    assert close(M._min_bearing_gap_deg(0, 0, [(1, 0), (0, 1), (-1, 0)]), 90.0)
    assert close(M._min_bearing_gap_deg(0, 0, [(1, 0), (1, 0.0001)]), 0.0, 0.01)
    assert close(M._min_bearing_gap_deg(0, 0, [(1, 0.1), (1, -0.1)]), 2 * math.degrees(math.atan2(0.1, 1)), 1e-9)   # wrap at 0
    assert M._min_bearing_gap_deg(0, 0, [(1, 0)]) is None


def test_referee_tables_and_games():
    import claude_games as G
    d = tempfile.mkdtemp()
    try:
        with open(os.path.join(d, 'ref_r0.json'), 'w') as f:
            json.dump(referee_run(), f)
        with open(os.path.join(d, 'old_r0.json'), 'w') as f:
            json.dump(synthetic_run(), f)
        b = M.load_batch(d)
        assert M.has_referees([b])
        md = M.summary_table(b)
        assert '| restart_mean_s | - | 2.00 |' in md, md
        assert '| ref_count | 0 | 3 |' in md and '| ref_bearing_spread_mean | - | 75.0 |' in md, md
        single = M._single_run_table(os.path.join(d, 'ref_r0.json'))
        assert '| players_at_wall_at_buzzer_frac | 0.83 |' in single, single
        single_old = M._single_run_table(os.path.join(d, 'old_r0.json'))
        assert 'ref_count' not in single_old
        rep = G.games_report([d])
        assert '| restart (goal → buzzer) mean | 2.0 s over 1 restarts (puck back on the spot after 1.0 s); play live 72% of the run |' in rep, rep
        assert '| restart mean s |' in rep and '| 2.0 |' in rep and '| - |' in rep, rep
        # a batch without referees shows neither the column nor the totals line
        os.remove(os.path.join(d, 'ref_r0.json'))
        b_old = M.load_batch(d)
        assert not M.has_referees([b_old]) and 'ref_count' not in M.summary_table(b_old)
        rep_old = G.games_report([d])
        assert 'restart' not in rep_old
    finally:
        shutil.rmtree(d)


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
             S.wall(5), S.press(6), S.handoff(7), S.custom(name='c', puck=[2500, 1250]), S.goal_restart(8)]
    for sp in specs:
        errs = S.validate_run_spec(sp)
        assert not errs, (sp['name'], errs)
        json.dumps(sp)
        assert sp['human'] == 'spectator'
        assert sp['referees'] == 3, sp['name']                      # docs/referees.md: three water referees by default
    # referees: every preset takes it, the validator bounds it
    assert S.kickoff(1, referees=0)['referees'] == 0 and S.corner(1, 'Black', referees=2)['referees'] == 2
    assert S.wall(1, referees=1)['referees'] == 1 and S.press(1, referees=0)['referees'] == 0 and S.handoff(1, referees=0)['referees'] == 0
    assert S.custom(name='c', referees=0)['referees'] == 0 and S.goal_restart(1, referees=0)['referees'] == 0
    for bad_ref in (4, -1, 1.5, True, '3'):
        sp = S.kickoff(1, referees=3)
        sp['referees'] = bad_ref
        assert S.validate_run_spec(sp) == ['referees must be an int 0..3'], bad_ref
    legacy = S.kickoff(1)
    del legacy['referees']                                          # a spec without the key is still valid (C++ default)
    assert not S.validate_run_spec(legacy)
    # goal_restart: 6 v 6, a White carrier on the puck 150 cm short of the East goal line, facing +X
    gr = S.goal_restart(8)
    assert gr['name'] == 'goal_restart' and gr['seconds'] == 60.0 and len(gr['bots']) == 12
    assert gr['puck'] == [3600.0, 1250.0] and gr['bots'][gr['carrier']]['team'] == 'White'
    assert len(gr['place']) == 1 and gr['place'][0]['bot'] == gr['carrier'] and gr['place'][0]['yaw'] == 0.0
    assert gr['place'][0]['x'] == 3560.0 and gr['place'][0]['y'] == 1250.0 and gr['place'][0]['down'] is True
    assert S.goal_restart(9, seconds=30)['seconds'] == 30.0 and 'goal_restart' in S.PRESETS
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
        # Point the engine at a path that cannot exist, so the DebugGame fallback is exercised on a
        # box that HAS an engine installed too (it is the missing binary that makes it fall back).
        old_eng = os.environ.get('UE_ENGINE_DIR')
        os.environ['UE_ENGINE_DIR'] = os.path.join(d, 'no-such-engine', 'Engine')
        try:
            assert S.sim_exe('DebugGame').endswith('UnrealEditor-Cmd' + ext)   # falls back: no such binary
            assert S.sim_exe('Development').endswith('UnrealEditor-Cmd' + ext)
        finally:
            if old_eng is None:
                os.environ.pop('UE_ENGINE_DIR', None)
            else:
                os.environ['UE_ENGINE_DIR'] = old_eng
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


def test_club_court_metrics():
    """claude_metrics reads 'court' from the run file (defaulting to 'standard' for old files)
    and claude_sim.validate_run_spec checks 'court' and puck bounds against the chosen arena."""
    # Puck at (1600, 720): on Club (arena X 1414..3586, Y 650..1850), wall_dist = 70 (< 150) and
    # corner dist X = 186 (< 500) -> wall150 = 1.0, corner = 1.0.
    # On Standard (arena X 1214..3786, Y 500..2000), wall_dist = 220 (> 150), wall300 = 1.0, corner = 1.0.
    rows = [
        dict(t=0.0, phase='Playing', puck=[1600.0, 720.0, -298.5], carrier='', motion=0, score=[0, 0],
             pawns=[_pawn('W1', 'WHITE', 1650, 720), _pawn('B1', 'BLACK', 2500, 1250)]),
        dict(t=0.1, phase='Playing', puck=[1600.0, 720.0, -298.5], carrier='', motion=0, score=[0, 0],
             pawns=[_pawn('W1', 'WHITE', 1650, 720), _pawn('B1', 'BLACK', 2500, 1250)]),
    ]
    old_run = dict(name='legacy', spec=dict(seed=1, seconds=1), rows=rows)
    club_run = dict(name='club_run', court='club', spec=dict(seed=1, seconds=1, court='club'), rows=rows)

    m_old = M.run_metrics(old_run)
    m_club = M.run_metrics(club_run)
    assert m_old['wall150_frac'] == 0.0 and m_old['wall300_frac'] == 1.0, m_old
    assert m_club['wall150_frac'] == 1.0 and m_club['corner_frac'] == 1.0, m_club

    # validate_run_spec: club accepts puck inside club arena, rejects puck outside club arena or bad court name
    ok_club = S.kickoff(seed=1, seconds=10, court='club')
    assert S.validate_run_spec(ok_club) == [], S.validate_run_spec(ok_club)
    bad_puck = S.custom(name='bad_puck', court='club', puck=[2500.0, 560.0])
    assert any('outside the arena' in e for e in S.validate_run_spec(bad_puck))
    bad_court = S.kickoff(seed=1, seconds=10, court='olympic')
    assert any('court' in e for e in S.validate_run_spec(bad_court))

    # Club wall_ys must stay strictly inside club's clamped Y range (800..1700) with distinct values
    ys_club = S.wall_ys(6, court='club')
    assert len(set(ys_club)) == 6 and min(ys_club) > 800.0 and max(ys_club) < 1700.0, ys_club
    assert all(800.0 < b['y'] < 1700.0 for b in ok_club['bots']), ok_club['bots']

    # Club corner preset must place puck and all placed bots inside the club arena (X 1414..3586, Y 650..1850)
    for side in ('White', 'Black'):
        c_club = S.corner(1, defending=side, court='club')
        px, py = c_club['puck']
        assert 1414.0 < px < 3586.0 and 650.0 < py < 1850.0, (side, c_club['puck'])
        for pl in c_club['place']:
            assert 1414.0 < pl['x'] < 3586.0 and 650.0 < pl['y'] < 1850.0, (side, pl)
    assert S.corner(1, defending='White')['puck'] == [1330.0, 600.0]
    assert S.corner(1, defending='Black')['puck'] == [3670.0, 1900.0]

    # players_at_wall_at_buzzer_frac must use the active court's restart wall X (1564/3436 on club)
    buzzer_rows = [
        dict(t=0.0, phase='Ready', puck=[2500.0, 1250.0, -298.5], carrier='', motion=0, score=[0, 0],
             pawns=[_pawn('W1', 'WHITE', 1564, 1000), _pawn('B1', 'BLACK', 3436, 1000)]),
        dict(t=0.1, phase='Playing', puck=[2500.0, 1250.0, -298.5], carrier='', motion=0, score=[0, 0],
             pawns=[_pawn('W1', 'WHITE', 1580, 1000), _pawn('B1', 'BLACK', 3420, 1000)]),
        dict(t=0.2, phase='Playing', puck=[2500.0, 1250.0, -298.5], carrier='', motion=0, score=[0, 0],
             pawns=[_pawn('W1', 'WHITE', 1600, 1000), _pawn('B1', 'BLACK', 3400, 1000)]),
    ]
    m_buz_club = M.run_metrics(dict(name='buz_club', court='club', rows=buzzer_rows))
    assert m_buz_club['players_at_wall_at_buzzer_frac'] == 1.0, m_buz_club
    # Same swimmers positioned at 1564/3436 would be 200 cm off standard wall (1364/3636); test 1650/3350
    buzzer_rows_club_in = [
        dict(t=0.0, phase='Ready', puck=[2500.0, 1250.0, -298.5], carrier='', motion=0, score=[0, 0],
             pawns=[_pawn('W1', 'WHITE', 1650, 1000), _pawn('B1', 'BLACK', 3350, 1000)]),
        dict(t=0.1, phase='Playing', puck=[2500.0, 1250.0, -298.5], carrier='', motion=0, score=[0, 0],
             pawns=[_pawn('W1', 'WHITE', 1660, 1000), _pawn('B1', 'BLACK', 3340, 1000)]),
        dict(t=0.2, phase='Playing', puck=[2500.0, 1250.0, -298.5], carrier='', motion=0, score=[0, 0],
             pawns=[_pawn('W1', 'WHITE', 1670, 1000), _pawn('B1', 'BLACK', 3330, 1000)]),
    ]
    assert M.run_metrics(dict(name='c', court='club', rows=buzzer_rows_club_in))['players_at_wall_at_buzzer_frac'] == 1.0
    assert M.run_metrics(dict(name='s', court='standard', rows=buzzer_rows_club_in))['players_at_wall_at_buzzer_frac'] == 0.0



def test_pool_bounds_metrics():
    p50 = M.pool_bounds({})
    assert p50['name'] == '50m' and p50['x0'] == 0.0 and p50['x1'] == 5000.0 and p50['y0'] == 0.0 and p50['y1'] == 2500.0
    assert p50['lane_count'] == 10 and p50['lane_margin'] == 0.0
    p25 = M.pool_bounds({'pool': '25m'})
    assert p25['name'] == '25m' and p25['x0'] == 1250.0 and p25['x1'] == 3750.0 and p25['y0'] == 590.0 and p25['y1'] == 2190.0
    assert p25['lane_count'] == 6 and p25['lane_width'] == 250.0 and p25['lane_margin'] == 50.0
    p25_spec = M.pool_bounds({'spec': {'pool': '25m'}})
    assert p25_spec['name'] == '25m'
    assert M.pool_bounds(None)['name'] == '50m'
    s_ok = S.kickoff(1, n=3, seconds=10, pool='25m', court='club')
    assert S.validate_run_spec(s_ok) == []
    s_bad = dict(s_ok, pool='33m')
    assert any('pool' in e for e in S.validate_run_spec(s_bad))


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
