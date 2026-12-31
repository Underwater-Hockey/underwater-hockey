"""Metrics for Underwater Hockey bot-vs-bot runs (pure Python, stdlib only, no `unreal` import).

Works on the run files the headless sim harness writes (`Saved/Experiments/sim/<batch>/<run>.json`,
see docs/sim_harness.md) and on the older `claude_experiments` files (same "rows" schema).

    run_metrics(run_dict)            -> {metric: scalar}          one run
    aggregate([metrics, ...])        -> {metric: {mean, std, n, min, max}}
    load_run(path) / load_batch(dir) -> run dict / batch dict {"name", "runs", "groups", "done"}
    summary_table(batch)             -> markdown (rows = metrics, columns = scenario groups)
    summary_csv(batch)               -> long-format CSV text
    compare(batch_a, batch_b)        -> markdown A vs B per matching group
    write_reports(batch_dir)         -> writes summary.md / summary.csv / metrics.json, returns the markdown

CLI:  python claude_metrics.py <run.json | batch_dir> [--all]
      python claude_metrics.py compare <dirA> <dirB> [--all]

Ports the numbers of the old /home/claude/exp/analyze6.py + analyze_form.py scripts. Differences worth
knowing: possession seconds are integrated from the real sample spacing (the old scripts multiplied
sample counts by `t[1]-t[0]`, which is short when the first sample lands at t=0.007); everything
that is a fraction is sample-count based like before. Team names are normalised to WHITE / BLACK,
skills dicts may use editor snake_case ("name") or UPROPERTY ("Name") keys, and pawn rows without a
"pos" key (older files) are tolerated.

Referees and restarts (docs/referees.md): pawns with `"team": "REF"` are dropped from every play
metric (a referee carrying the puck back counts as a loose puck), and every play metric is computed
over the samples whose `"phase"` is "Playing" (a missing phase = "Playing", so old files are
unchanged). A dead ball (Playing -> GoalSignal) ends the running carry and resets the carrier chain,
so the pickup after the buzzer is a pickup but never a handoff / turnover. `duration_s` stays the
full run; `playing_frac` says how much of it was live. The referee / restart metrics
(REFEREE_METRICS) are None (counts 0) when there are no referees / restarts. Among them, the
`ref_player_*` family measures how far the referees stay out of the players' way: the 3D distance
between every referee and every player capsule centre over the live samples, thresholded at
REF_CONTACT_CM (110) for a collision and REF_CLOSE_CM (200) for "in the way".

Coach mode (docs/coach_mode.md): a run whose file carries `"expect"` / `"play_status"`, or whose
rows carry `"play_phase"`, also gets the PLAY_METRICS - `play_expect_pass` / `play_expect_total`
(the play's own success criterion, a pending expectation counting as a miss), `play_completed` (every
scripted side reached a terminal phase), `play_scripted_frac` (share of live bot samples the script
actually drove) - plus the non-scalar `play_phase_times`, the first time each phase id was seen per
team. State `Scripted` is counted like any other AI state. Runs without a play are untouched.
"""
import json
import math
import os
import re
import sys
import collections

# ---- arena constants (cm) -------------------------------------------------------------------
COURT_SPECS = {
    'standard': dict(
        court_x0=1250.0, court_x1=3750.0, court_y0=500.0, court_y1=2000.0,
        arena_x0=1214.0, arena_x1=3786.0, arena_y0=500.0, arena_y1=2000.0,
        goal_west_x=1250.0, goal_east_x=3750.0, mid_y=1250.0,
        centre_spot=(2500.0, 1250.0),
        restart_wall_x={'WHITE': 1364.0, 'BLACK': 3636.0},
    ),
    'club': dict(
        court_x0=1450.0, court_x1=3550.0, court_y0=650.0, court_y1=1850.0,
        arena_x0=1414.0, arena_x1=3586.0, arena_y0=650.0, arena_y1=1850.0,
        goal_west_x=1450.0, goal_east_x=3550.0, mid_y=1250.0,
        centre_spot=(2500.0, 1250.0),
        restart_wall_x={'WHITE': 1564.0, 'BLACK': 3436.0},
    ),
}
ARENA_X0, ARENA_X1 = 1214.0, 3786.0        # kerb inner faces along the pitch (standard default)
ARENA_Y0, ARENA_Y1 = 500.0, 2000.0         # kerb inner faces across the pitch (the "side walls")
ARENA_MID_Y = 1250.0
GOAL_WEST_X, GOAL_EAST_X = 1250.0, 3750.0  # White defends West and attacks East; Black the reverse
ATTACK_SIGN = {'WHITE': 1.0, 'BLACK': -1.0}  # sign of +X progress toward the goal the team attacks


POOLS = {
    '50m': {
        'name': '50m',
        'x0': 0.0, 'x1': 5000.0,
        'y0': 0.0, 'y1': 2500.0,
        'length': 5000.0, 'width': 2500.0,
        'floor_z': -300.0, 'water_z': -10.0,
        'lane_count': 10, 'lane_width': 250.0, 'lane_margin': 0.0,
    },
    '25m': {
        'name': '25m',
        'x0': 1250.0, 'x1': 3750.0,
        'y0': 590.0, 'y1': 2190.0,
        'length': 2500.0, 'width': 1600.0,
        'floor_z': -300.0, 'water_z': -10.0,
        'lane_count': 6, 'lane_width': 250.0, 'lane_margin': 50.0,
    },
}


def pool_bounds(run_or_name=None):
    """Return the pool geometry dict for a run object, spec dict, or pool name ('50m'|'25m').
    Missing or unknown pool fields default to '50m' so older run files keep working unchanged."""
    name = '50m'
    if isinstance(run_or_name, str):
        name = run_or_name.strip().lower()
    elif isinstance(run_or_name, dict):
        raw = run_or_name.get('pool')
        if not raw and isinstance(run_or_name.get('spec'), dict):
            raw = run_or_name['spec'].get('pool')
        if isinstance(raw, str) and raw.strip():
            name = raw.strip().lower()
    return POOLS.get(name, POOLS['50m'])


def court_bounds(run_or_name=None):
    """Return the court geometry dict for a run object, spec dict, or court name ('standard'|'club').
    Missing or unknown court fields default to 'standard' so older run files keep working unchanged."""
    name = 'standard'
    if isinstance(run_or_name, str):
        name = run_or_name.strip().lower()
    elif isinstance(run_or_name, dict):
        raw = run_or_name.get('court')
        if not raw and isinstance(run_or_name.get('spec'), dict):
            raw = run_or_name['spec'].get('court')
        if isinstance(raw, str) and raw.strip():
            name = raw.strip().lower()
    return COURT_SPECS.get(name, COURT_SPECS['standard'])

NEAR_PUCK_CM = 250.0
FAR_PUCK_CM = 1500.0
WALL_EPISODE_CM = 200.0
WALL_EPISODE_MIN_S = 2.0

# 'Scripted' is the coach-mode state (docs/coach_mode.md): the bot is doing what the loaded play's
# rule says instead of picking a state itself, so its share says how much of a run the play drove.
STATES = ('ChasePuck', 'Steal', 'AttackGoal', 'Position', 'BreatheUp', 'Idle', 'Recover', 'Scripted')
# sub-state substrings counted as entry events (summed over the team); key -> substring(s)
SUBS = collections.OrderedDict([
    ('wall_drive', ('wall-drive',)),
    ('swing', ('swing',)),
    ('corner', ('corner',)),
    ('contain', ('contain',)),
    ('handoff', ('handoff',)),
    ('shield180', ('shield180',)),
    ('break', ('break',)),
    ('claim', ('claim',)),
    ('double', ('double',)),
    ('press', ('press',)),
])
FORMATION_MIN_SAMPLES = 20

# Metrics shown by summary_table / compare when no explicit list is given.
DEFAULT_METRICS = [
    'duration_s', 'score_white', 'score_black', 'goals', 'first_goal_t', 'first_pickup_t',
    'possession_white_s', 'possession_black_s', 'loose_frac',
    'steals', 'handoffs', 'turnovers', 'pickups', 'carry_mean_s', 'puck_progress_cm_per_s',
    'wall150_frac', 'wall300_frac', 'corner_frac', 'wall_episodes', 'wall_episode_mean_s',
    'band_wall', 'band_mid', 'band_lane',
    'white_down_mean', 'black_down_mean', 'white_down_lt2_frac', 'black_down_lt2_frac',
    'white_near_puck_mean', 'black_near_puck_mean', 'white_stacked_ge3_frac', 'black_stacked_ge3_frac',
    'white_far15m_frac', 'black_far15m_frac', 'white_surface_events_per_min', 'black_surface_events_per_min',
]

# Referee / restart metrics (docs/referees.md); appended to the default list by summary_table / compare /
# the single-run table whenever any run in the batch has referees or restarts.
REFEREE_METRICS = [
    'ref_count', 'ref_puck_dist_mean', 'ref_triangle_min_edge_mean', 'ref_puck_inside_triangle_frac',
    'ref_bearing_spread_mean', 'ref_down_frac', 'ref_cover_state_frac',
    'ref_player_contacts_per_min', 'ref_player_contact_frac', 'ref_player_close_frac',
    'ref_player_min_dist_mean', 'ref_player_min_dist_p10',
    'playing_frac', 'restart_count', 'restart_mean_s', 'puck_return_mean_s', 'players_at_wall_at_buzzer_frac',
]

# Coach-mode metrics (docs/coach_mode.md); appended to the default list for any batch whose runs
# carry a play ("expect" / "play_status" in the run file, "play_phase" in the rows).
PLAY_METRICS = ['play_expect_pass', 'play_expect_total', 'play_completed', 'play_scripted_frac']

# Metrics that are counts (formatted without decimals when the value is integral).
INTEGRAL_METRICS = {'samples', 'score_white', 'score_black', 'goals', 'steals', 'handoffs', 'turnovers',
                    'pickups', 'wall_episodes', 'ref_count', 'restart_count',
                    'play_expect_pass', 'play_expect_total'}

# ---- referee / restart constants (docs/referees.md) ----
REF_TEAM = 'REF'
PHASE_PLAYING, PHASE_GOAL, PHASE_RETURN, PHASE_READY = 'Playing', 'GoalSignal', 'PuckReturn', 'Ready'
CENTRE_SPOT = (2500.0, 1250.0)
PUCK_AT_CENTRE_CM = 60.0                   # puck_return_mean_s: "puck placed" radius
RESTART_WALL_X = {'WHITE': 1364.0, 'BLACK': 3636.0}   # game mode restart X per team (inside the arena)
AT_WALL_CM = 200.0                         # players_at_wall_at_buzzer_frac: |x - wall X| tolerance

# Referee-vs-player proximity (3D, capsule centre to capsule centre). Two 38 cm swim capsules touch
# at 76 cm; 110 is that plus the gap a 10 Hz sample rate can hide (a referee and a player closing on
# each other at ~150 cm/s each move ~30 cm between samples), so it is a "they collided" test rather
# than an instantaneous-overlap test. REF_CLOSE_CM is the softer "in the players' way" band.
REF_CONTACT_CM = 110.0
REF_CLOSE_CM = 200.0


# ---- small helpers --------------------------------------------------------------------------
def _team_key(t):
    """'White' / 'WHITE' / 'EUwhTeam::White' -> 'WHITE'."""
    s = str(t or '').split('::')[-1].split('.')[-1].split(':')[0].strip().upper()
    return 'BLACK' if s.startswith('B') else ('WHITE' if s.startswith('W') else s)


def _skill(skills, *keys):
    """Read a skills field by either its editor snake_case or UPROPERTY name."""
    if not isinstance(skills, dict):
        return None
    for k in keys:
        if k in skills and skills[k] not in (None, ''):
            return skills[k]
    return None


def _rows(run):
    return [r for r in run.get('rows', []) if isinstance(r, dict) and 'pawns' in r and 'puck' in r]


def _mean(v):
    v = [x for x in v if x is not None]
    return (sum(v) / len(v)) if v else None


def _std(v):
    v = [x for x in v if x is not None]
    if len(v) < 2:
        return 0.0
    m = sum(v) / len(v)
    return math.sqrt(sum((x - m) ** 2 for x in v) / (len(v) - 1))


def _median(v):
    v = sorted(v)
    if not v:
        return 0.0
    n = len(v)
    return v[n // 2] if n % 2 else 0.5 * (v[n // 2 - 1] + v[n // 2])


def _percentile(v, q):
    """Linear-interpolation percentile (numpy's default method), q in 0..100; None for no samples."""
    v = sorted(x for x in v if x is not None)
    if not v:
        return None
    if len(v) == 1:
        return v[0]
    k = (len(v) - 1) * (max(0.0, min(100.0, q)) / 100.0)
    lo = int(math.floor(k))
    hi = min(lo + 1, len(v) - 1)
    return v[lo] + (v[hi] - v[lo]) * (k - lo)


def _dist3(a, b):
    """3D distance between two pawn rows (capsule centres)."""
    dx = float(a['x']) - float(b['x'])
    dy = float(a['y']) - float(b['y'])
    dz = float(a.get('z') or 0.0) - float(b.get('z') or 0.0)
    return math.sqrt(dx * dx + dy * dy + dz * dz)


def _wall_dist(r, cb=None):
    y = r['puck'][1]
    y0 = cb['arena_y0'] if cb else ARENA_Y0
    y1 = cb['arena_y1'] if cb else ARENA_Y1
    return min(y - y0, y1 - y)


def _sub_of(detail):
    """'AttackGoal(wall-drive)' -> ('AttackGoal', 'wall-drive'); 'ChasePuck' -> ('ChasePuck', '')."""
    m = re.match(r'(\w+)\((.*)\)', detail or '')
    if m:
        return m.group(1), m.group(2)
    return (detail or ''), ''


def _is_ref(p):
    return _team_key(p.get('team')) == REF_TEAM


def _phase(r):
    """Row phase; rows written before the referee work have none and were always live play."""
    return str(r.get('phase') or PHASE_PLAYING)


def _puck_xy(r):
    return float(r['puck'][0]), float(r['puck'][1])


def _point_in_triangle(pt, a, b, c):
    """XY point-in-triangle by edge signs (points on an edge count as inside; a degenerate triangle never contains)."""
    def cross(o, p, q):
        return (p[0] - o[0]) * (q[1] - o[1]) - (p[1] - o[1]) * (q[0] - o[0])
    d1, d2, d3 = cross(a, b, pt), cross(b, c, pt), cross(c, a, pt)
    if d1 == 0 and d2 == 0 and d3 == 0:
        return False
    has_neg = d1 < 0 or d2 < 0 or d3 < 0
    has_pos = d1 > 0 or d2 > 0 or d3 > 0
    return not (has_neg and has_pos)


def _min_bearing_gap_deg(px, py, pts):
    """Smallest angular gap (deg, 0..360) between the bearings of `pts` as seen from (px, py); None for < 2 points."""
    if len(pts) < 2:
        return None
    b = sorted(math.degrees(math.atan2(y - py, x - px)) % 360.0 for x, y in pts)
    gaps = [b[i + 1] - b[i] for i in range(len(b) - 1)] + [360.0 - b[-1] + b[0]]
    return min(gaps)


# ---- referees / restarts ----------------------------------------------------------------------
def _referee_metrics(m, all_rows, play_rows, refs_by_row, live_mask, playing_s, cb=None):
    """Fill m with the REFEREE_METRICS (docs/referees.md).

    all_rows: every sample; play_rows: the same rows with referees stripped (players only); refs_by_row: the
    referee pawns per row; live_mask: phase == Playing per row; playing_s: seconds of live play. Triangle /
    bearing / distance / down / Cover numbers are over live samples (the triangle is a Playing-phase
    behaviour). Restart timings key on the phase edges: a restart starts at a Playing -> GoalSignal edge and
    ends at the next Playing entry; the puck is "back" at the first PuckReturn / Ready sample inside
    PUCK_AT_CENTRE_CM of the centre spot."""
    ref_count = max([len(refs) for refs in refs_by_row] + [0])
    m['ref_count'] = ref_count
    dist = []
    edge = []
    inside = []
    spread = []
    down = []
    cover = []
    for r, refs, live in zip(all_rows, refs_by_row, live_mask):
        if not live or not refs:
            continue
        px, py = _puck_xy(r)
        pts = [(float(p['x']), float(p['y'])) for p in refs]
        for x, y in pts:
            dist.append(math.hypot(x - px, y - py))
        for p in refs:
            down.append(1 if p.get('swim') == 2 else 0)
            cover.append(1 if (p.get('state') or '') == 'Cover' else 0)
        gap = _min_bearing_gap_deg(px, py, pts)
        if gap is not None:
            spread.append(gap)
        if len(pts) == 3:
            a, b, c = pts
            edge.append(min(math.hypot(a[0] - b[0], a[1] - b[1]), math.hypot(b[0] - c[0], b[1] - c[1]),
                            math.hypot(c[0] - a[0], c[1] - a[1])))
            inside.append(1 if _point_in_triangle((px, py), a, b, c) else 0)
    m['ref_puck_dist_mean'] = _mean(dist)
    m['ref_triangle_min_edge_mean'] = _mean(edge)
    m['ref_puck_inside_triangle_frac'] = _mean(inside)
    m['ref_bearing_spread_mean'] = _mean(spread)
    m['ref_down_frac'] = _mean(down)
    m['ref_cover_state_frac'] = _mean(cover)

    # ---- referees in the players' way (docs/referees.md "Player avoidance") ----
    # Over the live samples that have both a referee and a player: the 3D centre-to-centre distance of
    # every referee-player pair. A pair closer than REF_CONTACT_CM counts as touching; the EVENT count
    # only rises when a pair enters contact, so one long scrape is one contact, not one per sample. A
    # dead ball clears the pair state (everybody swims away to restart, so the next touch is a new one).
    contact_hit = []       # per sample: 1 when any referee is in contact with any player
    close_hit = []         # per sample: 1 when the nearest referee-player pair is inside REF_CLOSE_CM
    min_dist = []          # per sample: the smallest referee-player distance
    contact_events = 0
    touching = set()       # (ref name, player name) pairs in contact on the previous counted sample
    for r, pr, refs, live in zip(all_rows, play_rows, refs_by_row, live_mask):
        players = pr['pawns']
        if not live or not refs or not players:
            touching = set()
            continue
        row_min = None
        now_touching = set()
        for rp in refs:
            for pp in players:
                d = _dist3(rp, pp)
                if row_min is None or d < row_min:
                    row_min = d
                if d < REF_CONTACT_CM:
                    pair = (rp.get('n'), pp.get('n'))
                    now_touching.add(pair)
                    if pair not in touching:
                        contact_events += 1
        touching = now_touching
        min_dist.append(row_min)
        contact_hit.append(1 if now_touching else 0)
        close_hit.append(1 if row_min < REF_CLOSE_CM else 0)
    m['ref_player_contacts_per_min'] = (contact_events / (playing_s / 60.0)) if (min_dist and playing_s > 0) else None
    m['ref_player_contact_frac'] = _mean(contact_hit)
    m['ref_player_close_frac'] = _mean(close_hit)
    m['ref_player_min_dist_mean'] = _mean(min_dist)
    m['ref_player_min_dist_p10'] = _percentile(min_dist, 10.0)

    # ---- restarts ----
    phases = [_phase(r) for r in all_rows]
    restart_s = []
    return_s = []
    at_wall = []
    restart_count = 0
    i = 0
    n = len(all_rows)
    centre_spot = cb['centre_spot'] if cb else CENTRE_SPOT
    restart_wall_x = cb['restart_wall_x'] if cb else RESTART_WALL_X
    while i < n - 1:
        if phases[i] == PHASE_PLAYING and phases[i + 1] == PHASE_GOAL:
            restart_count += 1
            t_goal = float(all_rows[i + 1]['t'])
            j = i + 1
            t_back = None
            while j < n and phases[j] != PHASE_PLAYING:
                if t_back is None and phases[j] in (PHASE_RETURN, PHASE_READY):
                    px, py = _puck_xy(all_rows[j])
                    if math.hypot(px - centre_spot[0], py - centre_spot[1]) <= PUCK_AT_CENTRE_CM:
                        t_back = float(all_rows[j]['t'])
                j += 1
            if j < n:                                 # play resumed inside the run
                restart_s.append(float(all_rows[j]['t']) - t_goal)
            if t_back is not None:                    # the puck came back even if the buzzer is past the run's end
                return_s.append(t_back - t_goal)
            i = j
            continue
        i += 1
    for i in range(1, n):
        if phases[i] == PHASE_PLAYING and phases[i - 1] == PHASE_READY:
            pawns = play_rows[i - 1]['pawns']       # the last sample before the buzzer
            if pawns:
                ok = 0
                for p in pawns:
                    wx = restart_wall_x.get(_team_key(p.get('team')))
                    if wx is not None and abs(float(p['x']) - wx) <= AT_WALL_CM:
                        ok += 1
                at_wall.append(ok / float(len(pawns)))
    m['restart_count'] = restart_count
    m['restart_mean_s'] = _mean(restart_s)
    m['puck_return_mean_s'] = _mean(return_s)
    m['players_at_wall_at_buzzer_frac'] = _mean(at_wall)


# ---- coach mode (docs/coach_mode.md) ------------------------------------------------------------
def _play_metrics(m, run, all_rows, play_rows, live_mask):
    """Fill m with the PLAY_METRICS when this run had a play loaded; do nothing otherwise.

    `expect` is the run file's scored expectation list per team ({"id", "ok", "at", "text"}; ok null
    = still pending when the run ended, which counts as a miss). `play_phase_times` is the first time
    each phase id was seen per team, which is the teaching timeline ("swing at 8.4 s"). It is a dict,
    not a scalar, so aggregate() and the tables skip it and only a single-run reader sees it."""
    expect = run.get('expect')
    status = run.get('play_status')
    phase_rows = [r for r in all_rows if isinstance(r.get('play_phase'), dict)]
    if expect is None and status is None and not phase_rows:
        return

    if isinstance(expect, dict):
        entries = [x for side in ('white', 'black') for x in (expect.get(side) or [])]
    elif isinstance(expect, list):
        entries = list(expect)
    else:
        entries = []
    m['play_expect_total'] = len(entries)
    m['play_expect_pass'] = sum(1 for x in entries if isinstance(x, dict) and x.get('ok') is True)

    if phase_rows:
        times = collections.OrderedDict()
        for side in ('white', 'black'):
            seen = collections.OrderedDict()
            for r in phase_rows:
                pid = r['play_phase'].get(side) or ''
                if pid and pid not in seen:
                    seen[pid] = float(r['t'])
            if seen:
                times[side] = dict(seen)
        if times:
            m['play_phase_times'] = dict(times)

    # A play is "completed" when every side that loaded one reached a terminal phase (or its clock
    # ran out): the run showed the whole pattern rather than being cut off by `seconds`.
    if isinstance(status, dict):
        sides = [s for s in ('white', 'black') if isinstance(status.get(s), dict) and status[s].get('loaded')]
        if sides:
            m['play_completed'] = 1.0 if all(bool(status[s].get('ended')) for s in sides) else 0.0

    # How much of live play the script actually drove (a `default` rule hands the tick back to the
    # normal tree, and so does an empty chest, so this is well under 1 for most plays).
    scripted = 0
    total = 0
    for r, live in zip(play_rows, live_mask):
        if not live:
            continue
        for p in r['pawns']:
            if not p.get('ai'):
                continue
            total += 1
            if (p.get('state') or '') == 'Scripted':
                scripted += 1
    m['play_scripted_frac'] = (scripted / float(total)) if total else None


# ---- one run --------------------------------------------------------------------------------
def run_metrics(run):
    """Flat dict of scalar metrics for one run dict (see module doc). Missing values are None."""
    all_rows = _rows(run)
    m = collections.OrderedDict()
    m['name'] = run.get('name')
    m['samples'] = len(all_rows)
    for k in ('hz', 'sample_hz', 'sim_seconds', 'wall_seconds'):
        m[k] = run.get(k)
    if run.get('sim_seconds') and run.get('wall_seconds'):
        m['sim_per_wall'] = float(run['sim_seconds']) / float(run['wall_seconds'])
    else:
        m['sim_per_wall'] = None
    if len(all_rows) < 2:
        m['duration_s'] = all_rows[0]['t'] if all_rows else 0.0
        return m

    # ---- referees out of the play rows: every play metric below sees players only, and a referee
    #      carrying the puck (PuckReturn) reads as a loose puck ----
    ref_names = set(p['n'] for r in all_rows for p in r['pawns'] if _is_ref(p) and p.get('n'))
    refs_by_row = [[p for p in r['pawns'] if _is_ref(p)] for r in all_rows]
    play_rows = []
    for r in all_rows:
        pr = dict(r)
        pr['pawns'] = [p for p in r['pawns'] if not _is_ref(p)]
        if (r.get('carrier') or '') in ref_names:
            pr['carrier'] = ''
        play_rows.append(pr)
    live_mask = [_phase(r) == PHASE_PLAYING for r in all_rows]
    live_idx = [i for i, live in enumerate(live_mask) if live]
    rows = [play_rows[i] for i in live_idx]

    ts_all = [float(r['t']) for r in all_rows]
    T = ts_all[-1]
    m['duration_s'] = T
    diffs_all = [b - a for a, b in zip(ts_all, ts_all[1:])]
    dt_med = _median(diffs_all) or (T / max(1, len(all_rows) - 1))
    dts_all = diffs_all + [dt_med]      # per-row forward time step (last one extended by the median)
    m['playing_frac'] = sum(1 for live in live_mask if live) / float(len(all_rows))
    # Seconds of live play (== T for a run with no dead ball); the per-minute rates divide by this.
    playing_s = T - sum(dt for dt, live in zip(dts_all, live_mask) if not live)

    # ---- score (over the whole run; goals happen at the Playing -> GoalSignal edge) ----
    s0 = all_rows[0].get('score') or [0, 0]
    s1 = all_rows[-1].get('score') or [0, 0]
    m['score_white'] = int(s1[0] - s0[0])
    m['score_black'] = int(s1[1] - s0[1])
    m['goals'] = m['score_white'] + m['score_black']
    m['first_goal_t'] = next((r['t'] for r in all_rows if sum(r.get('score') or [0, 0]) > sum(s0)), None)

    cb = court_bounds(run)
    _referee_metrics(m, all_rows, play_rows, refs_by_row, live_mask, playing_s, cb=cb)
    _play_metrics(m, run, all_rows, play_rows, live_mask)

    if len(rows) < 2:
        return dict(m)
    n_rows = len(rows)
    ts = [float(r['t']) for r in rows]
    T_live = ts[-1]
    dts = [dt for dt, live in zip(dts_all, live_mask) if live]
    diffs = [b - a for a, b in zip(ts, ts[1:])]

    # team of every pawn name seen anywhere in the run
    team = {}
    for r in play_rows:
        for p in r['pawns']:
            if p.get('n') and p['n'] not in team:
                team[p['n']] = _team_key(p.get('team'))
    bots = {tm: sorted(set(p['n'] for r in play_rows for p in r['pawns'] if p.get('ai') and _team_key(p.get('team')) == tm))
            for tm in ('WHITE', 'BLACK')}

    # ---- possession, carrier changes, steals / handoffs / turnovers, pickups, carries ----
    # Only live samples take part. A dead ball closes the running carry at its first sample and resets
    # the chain (an entry with prev None), so the pickup after the buzzer is not a handoff / turnover.
    poss = {'WHITE': 0.0, 'BLACK': 0.0}
    changes = []                         # (t, prev_carrier, new_carrier); first entry has prev None
    prev = None
    first_pickup_t = None
    was_live = True
    for r, live, dt in zip(play_rows, live_mask, dts_all):
        if not live:
            if was_live and prev is not None:
                if prev:
                    changes.append((r['t'], prev, ''))
                changes.append((r['t'], None, ''))
                prev = ''
            was_live = False
            continue
        was_live = True
        c = r.get('carrier') or ''
        if c and c in team:
            poss[team[c]] += dt
        if c and first_pickup_t is None:
            first_pickup_t = r['t']
        if c != prev:
            changes.append((r['t'], prev, c))
            prev = c
    m['possession_white_s'] = poss['WHITE']
    m['possession_black_s'] = poss['BLACK']
    m['loose_frac'] = sum(1 for r in rows if not r.get('carrier')) / float(n_rows)
    m['first_pickup_t'] = first_pickup_t
    steals = handoffs = turnovers = pickups = 0
    for i in range(1, len(changes)):
        t, a, b = changes[i]
        if a and b and a in team and b in team and team[a] != team[b]:
            steals += 1
        if a == '' and b:
            pickups += 1
            pa = changes[i - 1][1]      # who had it before it went loose (None right after a dead ball)
            if pa and pa != b and pa in team and b in team:
                if team[pa] == team[b]:
                    handoffs += 1
                else:
                    turnovers += 1
    m['steals'], m['handoffs'], m['turnovers'], m['pickups'] = steals, handoffs, turnovers, pickups
    carries = []
    for i in range(len(changes)):
        t, a, b = changes[i]
        if b:
            t_end = changes[i + 1][0] if i + 1 < len(changes) else T_live
            carries.append(t_end - t)
    m['carry_mean_s'] = _mean(carries)

    # ---- puck progress while carried (cm/s toward the carrier's attacking goal) ----
    prog = 0.0
    prog_t = 0.0
    for r1, r2, dt, i1, i2 in zip(rows, rows[1:], diffs, live_idx, live_idx[1:]):
        if i2 != i1 + 1:                # the interval spans a dead ball
            continue
        c = r1.get('carrier') or ''
        if c and c == (r2.get('carrier') or '') and c in team and dt > 0:
            prog += (r2['puck'][0] - r1['puck'][0]) * ATTACK_SIGN.get(team[c], 0.0)
            prog_t += dt
    m['puck_progress_cm_per_s'] = (prog / prog_t) if prog_t > 0 else None

    # ---- wall / corner / lateral bands ----
    cb = court_bounds(run)
    ax0, ax1 = cb['arena_x0'], cb['arena_x1']
    mid_y = cb['mid_y']
    wd = [_wall_dist(r, cb) for r in rows]
    m['wall150_frac'] = sum(1 for d in wd if d < 150) / float(n_rows)
    m['wall300_frac'] = sum(1 for d in wd if d < 300) / float(n_rows)
    m['corner_frac'] = sum(1 for r, d in zip(rows, wd)
                           if d < 500 and (r['puck'][0] - ax0 < 500 or ax1 - r['puck'][0] < 500)) / float(n_rows)
    episodes = []
    cur = None
    for r, d in zip(rows, wd):
        if d < WALL_EPISODE_CM:
            cur = [r['t'], r['t']] if cur is None else [cur[0], r['t']]
        else:
            if cur and cur[1] - cur[0] >= WALL_EPISODE_MIN_S:
                episodes.append(cur[1] - cur[0])
            cur = None
    if cur and cur[1] - cur[0] >= WALL_EPISODE_MIN_S:
        episodes.append(cur[1] - cur[0])
    m['wall_episodes'] = len(episodes)
    m['wall_episode_mean_s'] = _mean(episodes)
    bands = collections.Counter()
    for r, d in zip(rows, wd):
        y = r['puck'][1]
        bands['wall' if d < 300 else ('mid' if abs(y - mid_y) < 300 else 'lane')] += 1
    for b in ('wall', 'mid', 'lane'):
        m['band_' + b] = bands[b] / float(n_rows)

    # ---- per team ----
    for tm, pre in (('WHITE', 'white_'), ('BLACK', 'black_')):
        down = []
        near = []
        far_pairs = 0
        bot_samples = 0
        state_ct = collections.Counter()
        surf_events = 0
        prev_swim = {}
        prev_detail = {}
        sub_ct = collections.Counter()
        for r in rows:
            px, py = r['puck'][0], r['puck'][1]
            d_ct = 0
            n_ct = 0
            for p in r['pawns']:
                if _team_key(p.get('team')) != tm:
                    continue
                if p.get('swim') == 2:
                    d_ct += 1
                if not p.get('ai'):
                    continue
                dist = math.hypot(p['x'] - px, p['y'] - py)
                if dist < NEAR_PUCK_CM:
                    n_ct += 1
                if dist > FAR_PUCK_CM:
                    far_pairs += 1
                bot_samples += 1
                state_ct[p.get('state') or ''] += 1
                n = p.get('n')
                sw = p.get('swim')
                if prev_swim.get(n) == 2 and sw == 1:
                    surf_events += 1
                prev_swim[n] = sw
                dtl = p.get('detail') or ''
                if prev_detail.get(n) != dtl:
                    st, sub = _sub_of(dtl)
                    if sub:
                        for key, needles in SUBS.items():
                            if any(s in sub for s in needles):
                                sub_ct[key] += 1
                    prev_detail[n] = dtl
            down.append(d_ct)
            near.append(n_ct)
        m[pre + 'down_mean'] = _mean(down)
        m[pre + 'down_lt2_frac'] = sum(1 for x in down if x < 2) / float(n_rows)
        m[pre + 'down_ge4_frac'] = sum(1 for x in down if x >= 4) / float(n_rows)
        m[pre + 'near_puck_mean'] = _mean(near)
        m[pre + 'stacked_ge3_frac'] = sum(1 for x in near if x >= 3) / float(n_rows)
        m[pre + 'far15m_frac'] = (far_pairs / float(bot_samples)) if bot_samples else None
        nb = len(bots[tm])
        m[pre + 'surface_events_per_min'] = (surf_events / (nb * playing_s / 60.0)) if (nb and playing_s > 0) else None
        for st in STATES:
            m[pre + 'state_' + st] = (state_ct[st] / float(bot_samples)) if bot_samples else None
        for key in SUBS:
            m[pre + 'sub_' + key] = sub_ct[key]

    # ---- formation shape (as analyze_form.py): mean (ahead, side) per (team, pos) while in Position(...) ----
    acc = collections.defaultdict(list)
    for r in rows:
        px, py = r['puck'][0], r['puck'][1]
        side_sign = 1.0 if py > mid_y else -1.0         # strong side = the nearer side wall
        for p in r['pawns']:
            if not p.get('ai') or not p.get('pos'):
                continue
            if not (p.get('detail') or '').startswith('Position('):
                continue
            a = ATTACK_SIGN.get(_team_key(p.get('team')))
            if a is None:
                continue
            acc[(_team_key(p['team']), p['pos'])].append(((p['x'] - px) * a, (p['y'] - py) * side_sign))
    for (tm, pos) in sorted(acc):
        v = acc[(tm, pos)]
        if len(v) < FORMATION_MIN_SAMPLES:
            continue
        pre = tm.lower() + '_' + pos + '_'
        m[pre + 'ahead'] = sum(x for x, _ in v) / len(v)
        m[pre + 'side'] = sum(y for _, y in v) / len(v)
    return dict(m)


# ---- aggregation ----------------------------------------------------------------------------
def _numeric(v):
    return isinstance(v, (int, float)) and not isinstance(v, bool) and not (isinstance(v, float) and math.isnan(v))


def aggregate(metric_dicts):
    """{metric: {"mean", "std", "n", "min", "max"}} over a list of run_metrics dicts; None / non-numeric ignored."""
    cols = collections.OrderedDict()
    for md in metric_dicts:
        for k, v in md.items():
            if _numeric(v):
                cols.setdefault(k, []).append(float(v))
    out = collections.OrderedDict()
    for k, v in cols.items():
        out[k] = dict(mean=sum(v) / len(v), std=_std(v), n=len(v), min=min(v), max=max(v))
    return out


# ---- loading --------------------------------------------------------------------------------
_SKIP_FILES = {'spec.json', 'progress.json', 'done.json', 'metrics.json'}
_REPEAT_RE = re.compile(r'_r\d+$')


def group_of(run_name):
    """'kickoff_33_r2' -> 'kickoff_33'."""
    return _REPEAT_RE.sub('', run_name)


def load_run(path):
    with open(path, 'r', encoding='utf-8') as f:
        return json.load(f)


def load_batch(batch_dir):
    """Load every run file in a batch dir -> {"name", "dir", "runs": [(run_name, metrics)], "groups": {group: [metrics]}, "done"}."""
    batch_dir = os.path.abspath(batch_dir)
    runs = []
    groups = collections.OrderedDict()
    for fn in sorted(os.listdir(batch_dir)):
        if not fn.endswith('.json') or fn in _SKIP_FILES:
            continue
        stem = fn[:-5]
        try:
            run = load_run(os.path.join(batch_dir, fn))
        except Exception as e:
            sys.stderr.write('skip %s: %r\n' % (fn, e))
            continue
        if not isinstance(run, dict) or 'rows' not in run:
            continue
        md = run_metrics(run)
        md['run'] = stem
        md['group'] = group_of(stem)
        runs.append((stem, md))
        groups.setdefault(md['group'], []).append(md)
    done = None
    dp = os.path.join(batch_dir, 'done.json')
    if os.path.exists(dp):
        try:
            done = load_run(dp)
        except Exception:
            done = None
    return dict(name=os.path.basename(batch_dir), dir=batch_dir, runs=runs, groups=groups, done=done)


def has_referees(batch_or_batches):
    """True when any run in the batches has referee pawns or a restart (then REFEREE_METRICS are worth showing)."""
    for b in batch_or_batches:
        for _, md in b['runs']:
            if (md.get('ref_count') or 0) > 0 or (md.get('restart_count') or 0) > 0:
                return True
    return False


def has_plays(batch_or_batches):
    """True when any run carried a coach-mode play (then PLAY_METRICS are worth showing)."""
    for b in batch_or_batches:
        for _, md in b['runs']:
            if md.get('play_expect_total') is not None or md.get('play_scripted_frac') is not None:
                return True
    return False


def _metric_list(batch_or_batches, metrics):
    if metrics is None:
        keys = list(DEFAULT_METRICS)
        if has_referees(batch_or_batches):
            keys += [k for k in REFEREE_METRICS if k not in keys]
        if has_plays(batch_or_batches):
            keys += [k for k in PLAY_METRICS if k not in keys]
        return keys
    if metrics == 'all':
        seen = collections.OrderedDict()
        for b in batch_or_batches:
            for _, md in b['runs']:
                for k, v in md.items():
                    if _numeric(v):
                        seen[k] = 1
        return list(seen)
    return list(metrics)


# ---- formatting -----------------------------------------------------------------------------
def _fmt(v, integral=False):
    if v is None:
        return '-'
    if integral and abs(v - round(v)) < 1e-9:
        return '%d' % int(round(v))
    a = abs(v)
    if a >= 100:
        return '%.0f' % v
    if a >= 10:
        return '%.1f' % v
    return '%.2f' % v


def _cell(agg, k):
    a = agg.get(k)
    if not a:
        return '-'
    integral = k in INTEGRAL_METRICS
    s = _fmt(a['mean'], integral)
    if a['n'] > 1:
        s += ' ± ' + _fmt(a['std'], integral)
    return s


def summary_table(batch, metrics=None):
    """Markdown table: one row per metric, one column per scenario group ("mean ± std")."""
    keys = _metric_list([batch], metrics)
    groups = list(batch['groups'].keys())
    aggs = {g: aggregate(batch['groups'][g]) for g in groups}
    head = '| metric | ' + ' | '.join('%s (n=%d)' % (g, len(batch['groups'][g])) for g in groups) + ' |'
    sep = '|---|' + '|'.join('---:' for _ in groups) + '|'
    lines = ['# batch %s' % batch['name'], '', head, sep]
    for k in keys:
        if not any(k in aggs[g] for g in groups):
            continue
        lines.append('| %s | %s |' % (k, ' | '.join(_cell(aggs[g], k) for g in groups)))
    done = batch.get('done')
    if isinstance(done, dict) and done.get('wall_seconds'):
        lines += ['', 'done: %s runs, sim %.1f s in wall %.1f s (x%.1f)' % (
            done.get('total', len(batch['runs'])), float(done.get('sim_seconds') or 0), float(done['wall_seconds']),
            float(done.get('sim_seconds') or 0) / float(done['wall_seconds']))]
    return '\n'.join(lines) + '\n'


def summary_csv(batch):
    """Long-format CSV: group, metric, mean, std, n, min, max."""
    lines = ['group,metric,mean,std,n,min,max']
    for g, mds in batch['groups'].items():
        agg = aggregate(mds)
        for k, a in agg.items():
            lines.append('%s,%s,%r,%r,%d,%r,%r' % (g, k, a['mean'], a['std'], a['n'], a['min'], a['max']))
    return '\n'.join(lines) + '\n'


def _se(a, b):
    """Pooled standard error of the difference of two group means (Welch-style)."""
    va = (a['std'] ** 2) / a['n'] if a['n'] > 0 else 0.0
    vb = (b['std'] ** 2) / b['n'] if b['n'] > 0 else 0.0
    return math.sqrt(va + vb)


def compare(batch_a, batch_b, metrics=None):
    """Markdown: per matching group, A vs B per metric with delta and a significance flag.

    Flag: "**" when |delta| > 2 x pooled SE, "*" when > 1 x SE, "" otherwise (or when SE is 0, i.e. no spread to judge by)."""
    keys = _metric_list([batch_a, batch_b], metrics)
    common = [g for g in batch_a['groups'] if g in batch_b['groups']]
    lines = ['# compare A=%s vs B=%s' % (batch_a['name'], batch_b['name'])]
    if not common:
        lines.append('\n(no matching scenario groups)')
        return '\n'.join(lines) + '\n'
    for g in common:
        aa = aggregate(batch_a['groups'][g])
        ab = aggregate(batch_b['groups'][g])
        lines += ['', '## %s  (A n=%d, B n=%d)' % (g, len(batch_a['groups'][g]), len(batch_b['groups'][g])), '',
                  '| metric | A | B | delta | flag |', '|---|---:|---:|---:|:--|']
        for k in keys:
            if k not in aa or k not in ab:
                continue
            d = ab[k]['mean'] - aa[k]['mean']
            se = _se(aa[k], ab[k])
            flag = ''
            if se > 0:
                if abs(d) > 2 * se:
                    flag = '**'
                elif abs(d) > se:
                    flag = '*'
            integral = k in INTEGRAL_METRICS
            lines.append('| %s | %s | %s | %s | %s |' % (k, _fmt(aa[k]['mean'], integral), _fmt(ab[k]['mean'], integral),
                                                       ('%+.2f' % d) if abs(d) < 100 else ('%+.0f' % d), flag))
    return '\n'.join(lines) + '\n'


def write_reports(batch_dir, metrics=None):
    """Write summary.md, summary.csv and metrics.json (per run) into the batch dir; return the markdown."""
    batch = load_batch(batch_dir)
    md = summary_table(batch, metrics)
    with open(os.path.join(batch['dir'], 'summary.md'), 'w', encoding='utf-8') as f:
        f.write(md)
    with open(os.path.join(batch['dir'], 'summary.csv'), 'w', encoding='utf-8') as f:
        f.write(summary_csv(batch))
    with open(os.path.join(batch['dir'], 'metrics.json'), 'w', encoding='utf-8') as f:
        json.dump(collections.OrderedDict(batch['runs']), f, indent=1)
    return md


# ---- CLI ------------------------------------------------------------------------------------
def _single_run_table(path, metrics=None):
    run = load_run(path)
    md = run_metrics(run)
    keys = _metric_list([dict(runs=[(md.get('name'), md)])], metrics)
    lines = ['# run %s' % (md.get('name') or os.path.basename(path)), '', '| metric | value |', '|---|---:|']
    for k in keys:
        if k in md:
            lines.append('| %s | %s |' % (k, _fmt(md[k], k in INTEGRAL_METRICS)))
    return '\n'.join(lines) + '\n'


def main(argv=None):
    argv = list(sys.argv[1:] if argv is None else argv)
    metrics = 'all' if '--all' in argv else None
    argv = [a for a in argv if a != '--all']
    if not argv:
        print(__doc__)
        return 1
    if argv[0] == 'compare':
        if len(argv) < 3:
            print('usage: claude_metrics.py compare <dirA> <dirB> [--all]')
            return 1
        print(compare(load_batch(argv[1]), load_batch(argv[2]), metrics))
        return 0
    target = argv[0]
    if os.path.isdir(target):
        print(summary_table(load_batch(target), metrics))
    else:
        print(_single_run_table(target, metrics))
    return 0


if __name__ == '__main__':
    sys.exit(main())
