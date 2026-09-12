"""Metrics for PoolSnorkeler bot-vs-bot runs (pure Python, stdlib only, no `unreal` import).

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
"""
import json
import math
import os
import re
import sys
import collections

# ---- arena constants (cm) -------------------------------------------------------------------
ARENA_X0, ARENA_X1 = 1214.0, 3786.0        # kerb inner faces along the pitch
ARENA_Y0, ARENA_Y1 = 500.0, 2000.0         # kerb inner faces across the pitch (the "side walls")
ARENA_MID_Y = 1250.0
GOAL_WEST_X, GOAL_EAST_X = 1250.0, 3750.0  # White defends West and attacks East; Black the reverse
ATTACK_SIGN = {'WHITE': 1.0, 'BLACK': -1.0}  # sign of +X progress toward the goal the team attacks

NEAR_PUCK_CM = 250.0
FAR_PUCK_CM = 1500.0
WALL_EPISODE_CM = 200.0
WALL_EPISODE_MIN_S = 2.0

STATES = ('ChasePuck', 'Steal', 'AttackGoal', 'Position', 'BreatheUp', 'Idle', 'Recover')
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

# Metrics that are counts (formatted without decimals when the value is integral).
INTEGRAL_METRICS = {'samples', 'score_white', 'score_black', 'goals', 'steals', 'handoffs', 'turnovers',
                    'pickups', 'wall_episodes'}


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


def _wall_dist(r):
    y = r['puck'][1]
    return min(y - ARENA_Y0, ARENA_Y1 - y)


def _sub_of(detail):
    """'AttackGoal(wall-drive)' -> ('AttackGoal', 'wall-drive'); 'ChasePuck' -> ('ChasePuck', '')."""
    m = re.match(r'(\w+)\((.*)\)', detail or '')
    if m:
        return m.group(1), m.group(2)
    return (detail or ''), ''


# ---- one run --------------------------------------------------------------------------------
def run_metrics(run):
    """Flat dict of scalar metrics for one run dict (see module doc). Missing values are None."""
    rows = _rows(run)
    m = collections.OrderedDict()
    m['name'] = run.get('name')
    m['samples'] = len(rows)
    for k in ('hz', 'sample_hz', 'sim_seconds', 'wall_seconds'):
        m[k] = run.get(k)
    if run.get('sim_seconds') and run.get('wall_seconds'):
        m['sim_per_wall'] = float(run['sim_seconds']) / float(run['wall_seconds'])
    else:
        m['sim_per_wall'] = None
    if len(rows) < 2:
        m['duration_s'] = rows[0]['t'] if rows else 0.0
        return m

    ts = [float(r['t']) for r in rows]
    T = ts[-1]
    m['duration_s'] = T
    diffs = [b - a for a, b in zip(ts, ts[1:])]
    dt_med = _median(diffs) or (T / max(1, len(rows) - 1))
    dts = diffs + [dt_med]              # per-row forward time step (last one extended by the median)
    n_rows = len(rows)

    # team of every pawn name seen anywhere in the run
    team = {}
    for r in rows:
        for p in r['pawns']:
            if p.get('n') and p['n'] not in team:
                team[p['n']] = _team_key(p.get('team'))
    bots = {tm: sorted(set(p['n'] for r in rows for p in r['pawns'] if p.get('ai') and _team_key(p.get('team')) == tm))
            for tm in ('WHITE', 'BLACK')}

    # ---- possession, carrier changes, steals / handoffs / turnovers, pickups, carries ----
    poss = {'WHITE': 0.0, 'BLACK': 0.0}
    changes = []                         # (t, prev_carrier, new_carrier); first entry has prev None
    prev = None
    first_pickup_t = None
    for r, dt in zip(rows, dts):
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
            pa = changes[i - 1][1]      # who had it before it went loose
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
            t_end = changes[i + 1][0] if i + 1 < len(changes) else T
            carries.append(t_end - t)
    m['carry_mean_s'] = _mean(carries)

    # ---- score ----
    s0 = rows[0].get('score') or [0, 0]
    s1 = rows[-1].get('score') or [0, 0]
    m['score_white'] = int(s1[0] - s0[0])
    m['score_black'] = int(s1[1] - s0[1])
    m['goals'] = m['score_white'] + m['score_black']
    m['first_goal_t'] = next((r['t'] for r in rows if sum(r.get('score') or [0, 0]) > sum(s0)), None)

    # ---- puck progress while carried (cm/s toward the carrier's attacking goal) ----
    prog = 0.0
    prog_t = 0.0
    for r1, r2, dt in zip(rows, rows[1:], diffs):
        c = r1.get('carrier') or ''
        if c and c == (r2.get('carrier') or '') and c in team and dt > 0:
            prog += (r2['puck'][0] - r1['puck'][0]) * ATTACK_SIGN.get(team[c], 0.0)
            prog_t += dt
    m['puck_progress_cm_per_s'] = (prog / prog_t) if prog_t > 0 else None

    # ---- wall / corner / lateral bands ----
    wd = [_wall_dist(r) for r in rows]
    m['wall150_frac'] = sum(1 for d in wd if d < 150) / float(n_rows)
    m['wall300_frac'] = sum(1 for d in wd if d < 300) / float(n_rows)
    m['corner_frac'] = sum(1 for r, d in zip(rows, wd)
                           if d < 500 and (r['puck'][0] - ARENA_X0 < 500 or ARENA_X1 - r['puck'][0] < 500)) / float(n_rows)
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
        bands['wall' if d < 300 else ('mid' if abs(y - ARENA_MID_Y) < 300 else 'lane')] += 1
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
        m[pre + 'surface_events_per_min'] = (surf_events / (nb * T / 60.0)) if (nb and T > 0) else None
        for st in STATES:
            m[pre + 'state_' + st] = (state_ct[st] / float(bot_samples)) if bot_samples else None
        for key in SUBS:
            m[pre + 'sub_' + key] = sub_ct[key]

    # ---- formation shape (as analyze_form.py): mean (ahead, side) per (team, pos) while in Position(...) ----
    acc = collections.defaultdict(list)
    for r in rows:
        px, py = r['puck'][0], r['puck'][1]
        side_sign = 1.0 if py > ARENA_MID_Y else -1.0   # strong side = the nearer side wall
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


def _metric_list(batch_or_batches, metrics):
    if metrics is None:
        return list(DEFAULT_METRICS)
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
