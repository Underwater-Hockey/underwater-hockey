"""Per-game summary for 'game to N' batches run by the sim harness (pure Python, stdlib only).

games_report(dirs) -> markdown: one row per game (winner, score, duration, goal times) plus the
aggregates over all games (durations, margins, goal timing, per-team possession / steals / handoffs,
formation, throughput). Reuses claude_metrics.run_metrics for the tactical numbers.

    python3 claude_games.py <batch_dir> [<batch_dir> ...]
"""
import json, math, os, sys

HERE = os.path.dirname(os.path.abspath(__file__))
if HERE not in sys.path:
    sys.path.insert(0, HERE)
import claude_metrics as M


def _team_of(s):
    s = str(s).upper()
    return 'WHITE' if 'WHITE' in s else ('BLACK' if 'BLACK' in s else s)


def game_summary(run):
    """One game -> dict: name, seed, winner, score, duration, goals [(t, team)], wall_seconds, metrics."""
    rows = [r for r in run['rows'] if 'pawns' in r]
    if not rows:
        return None
    goals = []
    prev = (0, 0)
    for r in rows:
        sc = tuple(r.get('score') or (0, 0))
        if sc[0] > prev[0]:
            goals.append((r['t'], 'WHITE'))
        if sc[1] > prev[1]:
            goals.append((r['t'], 'BLACK'))
        prev = sc
    final = tuple(rows[-1].get('score') or (0, 0))
    winner = 'WHITE' if final[0] > final[1] else ('BLACK' if final[1] > final[0] else 'DRAW')
    # scoring bots: carrier at the sample before the goal
    scorers = []
    for gt, team in goals:
        before = [r for r in rows if r['t'] < gt]
        scorers.append((before[-1].get('carrier') if before else '') or '?')
    m = M.run_metrics(run)
    return dict(name=run.get('name'), seed=(run.get('spec') or {}).get('seed'), stop_score=(run.get('spec') or {}).get('stop_score'),
                winner=winner, score=final,
                duration=float(run.get('sim_seconds') or rows[-1]['t']), wall=float(run.get('wall_seconds') or 0.0),
                goals=goals, scorers=scorers, capped=(len(goals) == 0 or max(final) < int((run.get('spec') or {}).get('stop_score') or 0)),
                formations=run.get('formations'), metrics=m,
                # referee restarts (docs/referees.md); None for files without a "phase" field
                restart_count=m.get('restart_count') or 0, restart_mean_s=m.get('restart_mean_s'),
                puck_return_mean_s=m.get('puck_return_mean_s'), playing_frac=m.get('playing_frac'))


def _stats(xs):
    xs = [float(x) for x in xs if x is not None and not (isinstance(x, float) and math.isnan(x))]
    if not xs:
        return dict(n=0, mean=float('nan'), std=float('nan'), min=float('nan'), max=float('nan'), median=float('nan'))
    n = len(xs)
    mean = sum(xs) / n
    std = math.sqrt(sum((x - mean) ** 2 for x in xs) / (n - 1)) if n > 1 else 0.0
    s = sorted(xs)
    med = s[n // 2] if n % 2 else 0.5 * (s[n // 2 - 1] + s[n // 2])
    return dict(n=n, mean=mean, std=std, min=s[0], max=s[-1], median=med)


def _fmt(v, d=1):
    if v is None or (isinstance(v, float) and math.isnan(v)):
        return '-'
    return ('%.' + str(d) + 'f') % v


def _mmss(s):
    return '%d:%02d' % (int(s // 60), int(round(s % 60)))


def load_games(dirs):
    games = []
    for d in dirs:
        for f in sorted(os.listdir(d)):
            if not f.endswith('.json') or f in ('spec.json', 'progress.json', 'done.json', 'metrics.json'):
                continue
            try:
                g = game_summary(M.load_run(os.path.join(d, f)))
            except Exception as e:  # a half-written file, say
                print('skip %s: %r' % (f, e), file=sys.stderr)
                continue
            if g:
                g['batch'] = os.path.basename(d.rstrip('/\\'))
                games.append(g)
    return games


def games_report(dirs, per_game=True):
    games = load_games(dirs)
    if not games:
        return 'no games found in %s' % (dirs,)
    n = len(games)
    out = ['# games to %s: %d games from %s' % (games[0].get('stop_score'), n, ', '.join(dirs)), '']
    dur = _stats([g['duration'] for g in games])
    wall = sum(g['wall'] for g in games)
    sim = sum(g['duration'] for g in games)
    ww = sum(1 for g in games if g['winner'] == 'WHITE')
    bw = sum(1 for g in games if g['winner'] == 'BLACK')
    capped = sum(1 for g in games if g['capped'])
    margins = _stats([abs(g['score'][0] - g['score'][1]) for g in games])
    total_goals = _stats([g['score'][0] + g['score'][1] for g in games])
    all_goal_gaps = []
    first_goal = []
    for g in games:
        ts = [t for t, _ in g['goals']]
        if ts:
            first_goal.append(ts[0])
            all_goal_gaps += [b - a for a, b in zip([0.0] + ts[:-1], ts)]
    gaps = _stats(all_goal_gaps)
    fg = _stats(first_goal)
    out += ['## Totals', '',
            '| | value |', '|---|---:|',
            '| games | %d (%d decided to %s, %d hit the time cap) |' % (n, n - capped, max(max(g['score']) for g in games), capped),
            '| wins | WHITE %d (%.0f%%), BLACK %d (%.0f%%)%s |' % (ww, 100.0 * ww / n, bw, 100.0 * bw / n, (', draws %d' % (n - ww - bw)) if n - ww - bw else ''),
            '| simulated play | %s (%.0f s) |' % (_mmss(sim), sim),
            '| wall time (sum of runs) | %s (%.0f s), x%.1f real time |' % (_mmss(wall), wall, sim / wall if wall else float('nan')),
            '| game length | mean %s, median %s, min %s, max %s (sd %.0f s) |' % (_mmss(dur['mean']), _mmss(dur['median']), _mmss(dur['min']), _mmss(dur['max']), dur['std']),
            '| goals per game | mean %.2f (min %d, max %d) |' % (total_goals['mean'], total_goals['min'], total_goals['max']),
            '| winning margin | mean %.2f, %d shut-outs (5-0), %d one-goal games |' % (margins['mean'], sum(1 for g in games if min(g['score']) == 0), sum(1 for g in games if abs(g['score'][0] - g['score'][1]) == 1)),
            '| time to first goal | mean %s, median %s |' % (_mmss(fg['mean']), _mmss(fg['median'])),
            '| time between goals | mean %s, median %s, max %s |' % (_mmss(gaps['mean']), _mmss(gaps['median']), _mmss(gaps['max']))]
    # referee restarts: per-game means weighted by each game's restart count (= the mean over all restarts)
    with_restarts = [g for g in games if g.get('restart_mean_s') is not None and g.get('restart_count')]
    if with_restarts:
        n_restarts = sum(g['restart_count'] for g in with_restarts)
        rs = sum(g['restart_mean_s'] * g['restart_count'] for g in with_restarts) / n_restarts
        with_return = [g for g in with_restarts if g.get('puck_return_mean_s') is not None]
        ret = (' (puck back on the spot after %.1f s)' % (sum(g['puck_return_mean_s'] * g['restart_count'] for g in with_return)
                                                          / sum(g['restart_count'] for g in with_return))) if with_return else ''
        pf = _stats([g['playing_frac'] for g in games if g.get('playing_frac') is not None])
        out.append('| restart (goal → buzzer) mean | %.1f s over %d restarts%s; play live %.0f%% of the run |' % (rs, n_restarts, ret, 100.0 * pf['mean']))
    out.append('')
    # score distribution
    from collections import Counter
    dist = Counter('%d-%d' % (g['score'][0], g['score'][1]) for g in games)
    out += ['## Final scores (WHITE-BLACK)', '', ', '.join('%s x%d' % (k, v) for k, v in sorted(dist.items(), key=lambda kv: -kv[1])), '']
    # aggregate tactical metrics (mean +- sd over games)
    keys = ['possession_white_s', 'possession_black_s', 'loose_frac', 'steals', 'handoffs', 'turnovers', 'pickups', 'carry_mean_s',
            'puck_progress_cm_per_s', 'wall150_frac', 'wall300_frac', 'corner_frac', 'wall_episodes', 'wall_episode_mean_s',
            'white_down_mean', 'black_down_mean', 'white_down_lt2_frac', 'black_down_lt2_frac', 'white_near_puck_mean', 'black_near_puck_mean',
            'white_stacked_ge3_frac', 'black_stacked_ge3_frac', 'white_surface_events_per_min', 'black_surface_events_per_min']
    out += ['## Play metrics over all games (mean ± sd; per game unless a rate)', '', '| metric | mean ± sd | min | max |', '|---|---:|---:|---:|']
    for k in keys:
        st = _stats([g['metrics'].get(k) for g in games])
        if st['n'] == 0:
            continue
        d = 0 if k in ('steals', 'handoffs', 'turnovers', 'pickups', 'wall_episodes') else 2
        out.append('| %s | %s ± %s | %s | %s |' % (k, _fmt(st['mean'], d), _fmt(st['std'], d), _fmt(st['min'], d), _fmt(st['max'], d)))
    # per-minute rates so games of different lengths compare
    out += ['', '## Per-minute rates', '', '| rate | mean |', '|---|---:|']
    for k in ('steals', 'handoffs', 'turnovers', 'pickups'):
        st = _stats([60.0 * g['metrics'].get(k, 0) / g['duration'] for g in games if g['duration'] > 0])
        out.append('| %s / min | %.2f |' % (k, st['mean']))
    st = _stats([60.0 * (g['score'][0] + g['score'][1]) / g['duration'] for g in games if g['duration'] > 0])
    out.append('| goals / min | %.2f |' % st['mean'])
    # top scorers by position slot name (bot names are per game, positions are comparable)
    out.append('')
    if per_game:
        show_restart = any(g.get('restart_mean_s') is not None for g in games)
        out += ['## Games', '', '| # | batch | seed | score W-B | winner | length | goals (t, team) |' + (' restart mean s |' if show_restart else ''),
                '|---:|---|---:|---:|---|---:|---|' + ('---:|' if show_restart else '')]
        for i, g in enumerate(games, 1):
            line = '| %d | %s | %s | %d-%d | %s | %s | %s |' % (i, g['batch'], g['seed'], g['score'][0], g['score'][1], g['winner'], _mmss(g['duration']),
                                                          ' '.join('%s %s' % (_mmss(t), tm[0]) for t, tm in g['goals']))
            if show_restart:
                line += ' %s |' % _fmt(g.get('restart_mean_s'), 1)
            out.append(line)
    return '\n'.join(out)


if __name__ == '__main__':
    args = [a for a in sys.argv[1:] if not a.startswith('--')]
    print(games_report(args, per_game='--no-games' not in sys.argv))
