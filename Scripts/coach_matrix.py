#!/usr/bin/env python3
"""Robustness matrix for coach-mode plays: every play x several seeds x several frame clocks.

A play that meets its expectations once, at the harness's fixed 30 Hz step and one seed, can still
miss them in the app, where the play runs on the phone's own frame clock (60 or 120 Hz, never quite
even). This runs each play across seeds and step rates in ONE warm headless process and prints how
often every expectation was met, so "the play works" means "the play works every time".

    # the five example plays, 4 seeds, the harness step and two phone clocks
    python3 Scripts/coach_matrix.py --examples --seeds 4 --clocks 30,60j,120j

    # one play, with the failure report of every run that missed something
    python3 Scripts/coach_matrix.py Content/Playbook/wall-swing.json --seeds 6 -v

    # the catalogue's reference conversions (tests/coach_eval/plays)
    python3 Scripts/coach_matrix.py --catalogue --seeds 3

    # is the simulator reproducing itself, or is the process carrying state between runs?
    python3 Scripts/coach_matrix.py --catalogue --seeds 1 --clocks 30 --repeat 4

Clocks: `30` is a fixed 1/30 s step; a `j` suffix adds +/-35 % per-tick jitter (`step_jitter`), which
is what an app frame clock looks like to the game. Seeds: a count N runs each play at its own
`setup.seed` + 0..N-1 (the app uses `setup.seed`); a comma list runs exactly those.

The server: `-SimServe=<dir>` (docs/sim_harness.md). One is started if none is watching the directory
(about 60-90 s to boot on the Mac; later calls reuse it). `--stop` ends it. Build the editor module
first when the C++ changed (`--build`). Exit 0 when every run met every expectation.
"""
import argparse
import datetime
import glob
import json
import os
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
for _p in (os.path.join(ROOT, 'Content', 'Python'), HERE):
    if _p not in sys.path:
        sys.path.insert(0, _p)
os.environ.setdefault('POOLSNORKELER_PROJECT_DIR', ROOT)

import claude_playbook as PB        # noqa: E402
import claude_sim as S              # noqa: E402

EXAMPLES_DIR = os.path.join(ROOT, 'Content', 'Playbook')
CATALOGUE_DIR = os.path.join(ROOT, 'tests', 'coach_eval', 'plays')
MATRIX_DIR = os.path.join(ROOT, 'Saved', 'Playbook', 'matrix')
JITTER = 0.35
_COUNTER = [0]


# ---- plays and clocks ----------------------------------------------------------------------------
def resolve_plays(items, examples=False, catalogue=False):
    paths = []
    if examples:
        paths += sorted(glob.glob(os.path.join(EXAMPLES_DIR, '*.json')))
    if catalogue:
        paths += sorted(glob.glob(os.path.join(CATALOGUE_DIR, '*.json')))
    for item in items or []:
        if os.path.isdir(item):
            paths += sorted(glob.glob(os.path.join(item, '*.json')))
        elif os.path.exists(item):
            paths.append(item)
        elif os.path.exists(os.path.join(EXAMPLES_DIR, item + '.json')):
            paths.append(os.path.join(EXAMPLES_DIR, item + '.json'))
        elif os.path.exists(os.path.join(CATALOGUE_DIR, item + '.json')):
            paths.append(os.path.join(CATALOGUE_DIR, item + '.json'))
        else:
            raise SystemExit('no play %r (a path, a directory, or a name under Content/Playbook or '
                             'tests/coach_eval/plays)' % item)
    seen, out = set(), []
    for p in paths:
        key = os.path.abspath(p)
        if key not in seen:
            seen.add(key)
            out.append(p)
    return out


def parse_clocks(text):
    """'30,60j,120j' -> [(label, hz, jitter)]."""
    out = []
    for tok in (text or '30').split(','):
        tok = tok.strip().lower()
        if not tok:
            continue
        jitter = JITTER if tok.endswith('j') else 0.0
        hz = float(tok.rstrip('j'))
        out.append(('%g%s' % (hz, 'j' if jitter else ''), hz, jitter))
    return out


def seeds_for(play, spec):
    if isinstance(spec, list):
        return list(spec)
    base = int((play.get('setup') or {}).get('seed', PB.DEFAULT_SEED))
    return [base + i for i in range(int(spec))]


def parse_seeds(text):
    text = str(text).strip()
    if ',' in text:
        return [int(s) for s in text.split(',') if s.strip()]
    return int(text)


# ---- the warm server -----------------------------------------------------------------------------
def serve_dir(args):
    return S._fwd(args.serve_dir or os.path.join(ROOT, 'Saved', 'Experiments', 'sim', 'serve'))


def serve_log_path():
    """Where UE puts `-log=Sim_serve.log`: the project's Saved/Logs on Windows and Linux, and the
    user's ~/Library/Logs/<Project> on a Mac."""
    if S.host_platform() == 'Mac':
        return os.path.expanduser('~/Library/Logs/PoolSnorkeler/Sim_serve.log')
    return S._fwd(os.path.join(S.project_dir(), 'Saved', 'Logs', 'Sim_serve.log'))


def _scan_pids(directory):
    """Every live headless process serving `directory`, by asking the OS for command lines. `ps` is
    POSIX-only, so Windows goes through CIM instead."""
    needle = '-SimServe=' + directory
    if os.name == 'nt':
        ps = ("Get-CimInstance Win32_Process -Filter \"Name LIKE 'UnrealEditor%'\" | "
              "ForEach-Object { \"$($_.ProcessId) $($_.CommandLine)\" }")
        cmd = ['powershell', '-NoProfile', '-NonInteractive', '-Command', ps]
    else:
        cmd = ['ps', '-axo', 'pid=,command=']
    try:
        text = subprocess.check_output(cmd, text=True, stderr=subprocess.DEVNULL)
    except Exception:
        return []
    out = []
    for line in text.splitlines():
        line = line.strip()
        if needle not in line or 'UnrealEditor' not in line:
            continue
        head = line.split(None, 1)[0]
        if head.isdigit():
            out.append(int(head))
    return out


_PID_CACHE = {}
_PID_CACHE_SECONDS = 5.0


def server_pids(directory, max_age=_PID_CACHE_SECONDS):
    """`_scan_pids`, cached for a few seconds. `wait_done` asks once a second for the whole length of
    a batch, and a CIM query costs about half a second on Windows."""
    now = time.time()
    hit = _PID_CACHE.get(directory)
    if hit and now - hit[0] <= max_age:
        return hit[1]
    pids = _scan_pids(directory)
    _PID_CACHE[directory] = (now, pids)
    return pids


def ensure_server(directory, config, log):
    pids = server_pids(directory)
    if pids:
        return pids[0], False
    os.makedirs(directory, exist_ok=True)
    try:
        os.remove(os.path.join(directory, 'stop'))
    except OSError:
        pass
    exe = S.sim_exe(config)
    if not os.path.exists(exe):
        raise SystemExit('no headless executable at %s' % exe)
    cmd = [exe, S.uproject_path(), S.LEVEL] + S.SIM_ARGS + ['-log=Sim_serve.log', '-SimServe=' + directory]
    kw = dict(stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    if os.name == 'nt':
        kw['creationflags'] = getattr(subprocess, 'CREATE_NO_WINDOW', 0)
    else:
        kw['start_new_session'] = True
    proc = subprocess.Popen(cmd, **kw)
    _PID_CACHE.pop(directory, None)
    log('started a headless server (pid %d) on %s; the first batch waits for it to boot' % (proc.pid, directory))
    return proc.pid, True


def stop_server(directory):
    with open(os.path.join(directory, 'stop'), 'w') as f:
        f.write('stop\n')


def build(config, log):
    log('building PoolSnorkelerEditor %s ...' % config)
    env = dict(os.environ)
    if S.host_platform() == 'Mac' and os.path.isdir('/Applications/Xcode.app/Contents/Developer'):
        env.setdefault('DEVELOPER_DIR', '/Applications/Xcode.app/Contents/Developer')
    cmd = [S.build_script(), 'PoolSnorkelerEditor', S.host_platform(), config,
           '-Project=' + S.uproject_path(), '-WaitMutex', '-NoHotReload']
    t0 = time.time()
    res = subprocess.run(cmd, env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    if res.returncode != 0:
        errors = [l for l in res.stdout.splitlines() if 'error' in l.lower()][:20]
        raise SystemExit('build failed (exit %d):\n%s' % (res.returncode, '\n'.join(errors)))
    log('build OK in %.0f s' % (time.time() - t0))


# ---- one batch per clock -------------------------------------------------------------------------
def make_batch(name, out, plays, seeds, hz, jitter, team, repeat=1):
    runs, index = [], []
    repeat = max(1, int(repeat))
    for path, play in plays:
        group = PB._safe_name(play.get('name') or os.path.basename(path))
        for seed in seeds_for(play, seeds):
            for rep in range(repeat):
                spec = PB.run_spec_from_play(play, team=team, seed=seed, name=group)
                # A repeat is the SAME spec again, so it only differs in the name the run is written
                # under: any difference in its verdicts is the process, not the play.
                spec['name'] = '%s_s%d' % (group, seed) + ('_r%d' % rep if repeat > 1 else '')
                errs = S.validate_run_spec(spec)
                if errs:
                    raise SystemExit('%s: %s' % (path, '; '.join(errs)))
                runs.append(spec)
                index.append(dict(path=path, play=play, group=group, seed=seed, rep=rep, run=spec['name'],
                                  seconds=float(spec['seconds'])))
    batch = dict(batch=name, out=out, hz=int(round(hz)), sample_hz=10, warmup=1.0, runs=runs)
    if jitter:
        batch['step_jitter'] = float(jitter)
    return batch, index


def wait_done(out, timeout, directory, log, verbose=False, name=None):
    deadline = time.time() + timeout
    last = None
    rejected_since = None
    while time.time() < deadline:
        if os.path.exists(os.path.join(out, 'done.json')):
            return True
        # The server renames a spec it could not read to .spec.done without writing done.json.
        if name and os.path.exists(os.path.join(directory, name + '.spec.done')):
            rejected_since = rejected_since or time.time()
            if time.time() - rejected_since > 5.0:
                log('the server rejected %s.spec.json (see %s)' % (name, serve_log_path()))
                return False
        if not server_pids(directory):
            log('the headless server exited (see %s)' % serve_log_path())
            return False
        prog = S._read_json(os.path.join(out, 'progress.json'))
        if verbose and prog and prog != last:
            log('  %s/%s runs, %s' % (prog.get('done'), prog.get('total'), prog.get('current')))
            last = prog
        time.sleep(1.0)
    return False


def score(out, index, team):
    done = S._read_json(os.path.join(out, 'done.json')) or {}
    errors = dict((r.get('name'), r.get('error')) for r in (done.get('runs') or []) if r.get('error'))
    results = []
    for item in index:
        path = os.path.join(out, item['run'] + '.json')
        run = S._read_json(path)
        if run is None:
            why = errors.get(item['run']) or 'no run file'
            results.append(dict(item, ok=False, error=why, verdicts=[], text='the run did not happen: %s' % why))
            continue
        rep = PB.run_report(run, team=team, play=item['play'])
        results.append(dict(item, ok=bool(rep['ok']) and rep['total'] > 0, verdicts=rep['verdicts'],
                            text=rep['text'], passed=rep['passed'], total=rep['total']))
    return results


# ---- output --------------------------------------------------------------------------------------
def table(results, clocks):
    groups = []
    for r in results:
        if r['group'] not in groups:
            groups.append(r['group'])
    width = max([len(g) for g in groups] + [10])
    head = '%-*s' % (width, 'play') + ''.join(' %9s' % c[0] for c in clocks) + '   all'
    lines = [head, '-' * len(head)]
    total_ok = total = 0
    for g in groups:
        cells, g_ok, g_n = [], 0, 0
        for label, _, _ in clocks:
            rs = [r for r in results if r['group'] == g and r['clock'] == label]
            ok = len([r for r in rs if r['ok']])
            cells.append(' %9s' % ('%d/%d' % (ok, len(rs))))
            g_ok += ok
            g_n += len(rs)
        total_ok += g_ok
        total += g_n
        lines.append('%-*s%s  %s' % (width, g, ''.join(cells), 'OK' if g_ok == g_n else '%d/%d' % (g_ok, g_n)))
    lines.append('-' * len(head))
    lines.append('%d of %d runs met every expectation' % (total_ok, total))
    return '\n'.join(lines), total_ok, total


def expectation_rates(results):
    """{group: {expect id: (met, runs, [times])}} for the expectations that were missed at least once."""
    out = {}
    for r in results:
        for v in r.get('verdicts') or []:
            d = out.setdefault(r['group'], {}).setdefault(v['id'], [0, 0, []])
            d[1] += 1
            if v.get('ok'):
                d[0] += 1
                if v.get('at') not in (None, -1):
                    d[2].append(float(v['at']))
    return out


def repeat_drift(results):
    """[(group, seed, clock, passes, runs)] for every identical spec that was run more than once and
    did NOT give the same verdict every time. The simulator is meant to be deterministic in demo
    mode, so anything in this list is the process carrying state between runs
    (`tests/coach_eval/plays/_findings/_reproducibility.md`)."""
    buckets = {}
    for r in results:
        if r.get('rep') is None:
            continue
        buckets.setdefault((r['group'], r['seed'], r['clock']), []).append(bool(r['ok']))
    out = []
    for key, oks in sorted(buckets.items()):
        if len(oks) > 1 and len(set(oks)) > 1:
            out.append(key + (sum(oks), len(oks)))
    return out


class MatrixResults(list):
    """The per-run results, plus the batch stamp and the wall time the matrix took."""
    stamp = ''
    wall_seconds = 0.0


def run_matrix(plays, seeds, clocks, team='White', config='Development', directory=None, timeout=1800.0,
               log=None, verbose=False, repeat=1):
    """Run [(path, play)] x seeds x clocks on the warm server (started if needed) and score every run.
    `seeds`: a count or a list; `clocks`: parse_clocks output or its text. Returns MatrixResults of
    dicts {group, path, seed, clock, ok, verdicts, text, passed, total}."""
    log = log or (lambda m: None)
    directory = S._fwd(directory or os.path.join(ROOT, 'Saved', 'Experiments', 'sim', 'serve'))
    if isinstance(clocks, str):
        clocks = parse_clocks(clocks)
    if isinstance(seeds, str):
        seeds = parse_seeds(seeds)
    _, booting = ensure_server(directory, config, log)
    # The pid keeps two callers starting in the same second (parallel conversions) from sharing a batch.
    _COUNTER[0] += 1
    stamp = datetime.datetime.now().strftime('%Y%m%d-%H%M%S') + '-%d-%d' % (os.getpid(), _COUNTER[0])
    results = MatrixResults()
    results.stamp = stamp
    t_all = time.time()
    for label, hz, jitter in clocks:
        name = 'matrix-%s-%s' % (stamp, label)
        out = S._fwd(os.path.join(S.sim_root(), 'matrix', stamp, label))
        batch, index = make_batch(name, out, plays, seeds, hz, jitter, team, repeat=repeat)
        S.serve_submit(batch, directory)
        sim_seconds = sum(i['seconds'] for i in index)
        log('clock %s: %d run(s), %.0f simulated s' % (label, len(index), sim_seconds))
        t0 = time.time()
        if not wait_done(out, timeout + (240.0 if booting else 0.0), directory, log, verbose, name):
            raise RuntimeError('batch %s did not finish (log: %s)' % (name, serve_log_path()))
        booting = False
        done = S._read_json(os.path.join(out, 'done.json')) or {}
        if done.get('error'):
            log('  batch error: %s' % done['error'])
        log('  done in %.0f s' % (time.time() - t0))
        for r in score(out, index, team):
            r['clock'] = label
            results.append(r)
    results.wall_seconds = time.time() - t_all
    return results


def consistency_report(results, play=None):
    """One verdict list for a play checked over many runs, in the shape claude_playbook.run_report
    returns (so coach_convert treats it like a single run): an expectation passes only if it was met
    in EVERY run, `at` is the latest time it was met, and `text` gives the per-expectation rates plus
    the full report of the first failing run of each distinct failure, for the revision prompt."""
    runs = list(results)
    ids = []
    for r in runs:
        for v in r.get('verdicts') or []:
            if v['id'] not in ids:
                ids.append(v['id'])
    texts = dict((v.get('id'), v.get('text') or '') for r in runs for v in (r.get('verdicts') or []))
    verdicts = []
    for i in ids:
        vs = [v for r in runs for v in (r.get('verdicts') or []) if v['id'] == i]
        met = [v for v in vs if v.get('ok')]
        times = [float(v['at']) for v in met if v.get('at') not in (None, -1)]
        verdicts.append(dict(id=i, ok=len(met) == len(runs) and len(runs) > 0, at=max(times) if times else None,
                             text=texts.get(i, ''), met=len(met), runs=len(runs)))
    failed = [v for v in verdicts if not v['ok']]
    full = len([r for r in runs if r.get('ok')])
    seeds = sorted(set(r['seed'] for r in runs))
    clocks = []
    for r in runs:
        if r['clock'] not in clocks:
            clocks.append(r['clock'])
    lines = ['Checked on %d run(s): seeds %s x clocks %s (30 = fixed 1/30 s step, 60j / 120j = a jittered '
             'phone frame clock). %d of %d met every expectation. A play has to pass every one of them.'
             % (len(runs), ','.join(str(x) for x in seeds), ','.join(clocks), full, len(runs))]
    for v in verdicts:
        lines.append('  %s %s: met in %d of %d runs%s' % ('PASS' if v['ok'] else 'FAIL', v['id'], v['met'], v['runs'],
                                                      ' - ' + v['text'] if v['text'] else ''))
    seen = set()
    for r in runs:
        if r.get('ok'):
            continue
        key = tuple(sorted(v['id'] for v in (r.get('verdicts') or []) if not v.get('ok')))
        if key in seen:
            continue
        seen.add(key)
        lines.append('')
        lines.append('--- a failing run: seed %s, clock %s ---' % (r['seed'], r['clock']))
        lines.append(r.get('text') or r.get('error') or '(no report)')
        if len(seen) >= 2:
            break
    return dict(ok=bool(runs) and not failed and full == len(runs), passed=len(verdicts) - len(failed),
                total=len(verdicts), verdicts=verdicts, failed=failed, runs=len(runs), full_runs=full,
                text='\n'.join(lines))


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    ap.add_argument('plays', nargs='*', help='play files, directories, or names')
    ap.add_argument('--examples', action='store_true', help='every play in Content/Playbook')
    ap.add_argument('--catalogue', action='store_true', help='every play in tests/coach_eval/plays')
    ap.add_argument('--baseline', action='store_true',
                    help='every tests/coach_eval scenario as a default-rule play (its own setup and expectations, '
                         'no script): what the normal AI achieves on its own')
    ap.add_argument('--seeds', default='3', help='a count (setup.seed + 0..N-1) or a comma list')
    ap.add_argument('--repeat', type=int, default=1,
                    help='run every (play, seed, clock) N times with the SAME spec and report how far the '
                         'verdicts drift: the simulator is deterministic in demo mode, so any drift is state '
                         'the process carried over from the runs before it')
    ap.add_argument('--clocks', default='30,60j', help="step rates; a 'j' suffix jitters the step (default 30,60j)")
    ap.add_argument('--team', default='White')
    ap.add_argument('--config', default='Development')
    ap.add_argument('--serve-dir', default=None)
    ap.add_argument('--build', action='store_true', help='build the editor module first (stops a running server)')
    ap.add_argument('--stop', action='store_true', help='stop the headless server and exit')
    ap.add_argument('--timeout', type=float, default=1800.0)
    ap.add_argument('--json', default=None, help='where to write the summary (default Saved/Playbook/matrix/<stamp>.json)')
    ap.add_argument('-v', '--verbose', action='store_true', help='print the report of every failed run')
    args = ap.parse_args(argv)
    log = lambda m: print(m, flush=True)

    directory = serve_dir(args)
    if args.stop:
        if server_pids(directory):
            stop_server(directory)
            log('stop written to %s' % directory)
        else:
            log('no server on %s' % directory)
        return 0

    paths = resolve_plays(args.plays, args.examples, args.catalogue)
    plays = [(p, PB.load_play(p)) for p in paths]
    if args.baseline:
        plays += [('scenario:' + sc['id'], PB.scenario_to_play(sc)) for sc in PB.load_scenarios()]
    if not plays:
        raise SystemExit('no plays: name some, or pass --examples / --catalogue / --baseline')
    seeds = parse_seeds(args.seeds)
    clocks = parse_clocks(args.clocks)

    if args.build:
        pids = server_pids(directory)
        if pids:
            stop_server(directory)
            for _ in range(60):
                if not server_pids(directory, max_age=0.0):
                    break
                time.sleep(1.0)
        build(args.config, log)

    results = run_matrix(plays, seeds, clocks, team=args.team, config=args.config, directory=directory,
                         timeout=args.timeout, log=log, verbose=args.verbose, repeat=args.repeat)
    stamp = results.stamp
    text, ok, total = table(results, clocks)
    log('')
    log(text)
    rates = expectation_rates(results)
    missed = [(g, e, d) for g, es in rates.items() for e, d in es.items() if d[0] < d[1]]
    if missed:
        log('')
        log('expectations missed at least once:')
        for g, e, d in missed:
            times = sorted(d[2])
            span = ' (met at %.1f-%.1f s)' % (times[0], times[-1]) if times else ''
            log('  %-28s %-22s %d/%d%s' % (g, e, d[0], d[1], span))
    if args.repeat > 1:
        drift = repeat_drift(results)
        log('')
        if drift:
            log('the SAME spec gave different verdicts (process state carried between runs):')
            for g, seed, clock, ok, n in drift:
                log('  %-28s seed %-5s clock %-5s %d/%d' % (g, seed, clock, ok, n))
        else:
            log('every repeated spec gave the same verdict on all %d repeats' % args.repeat)
    if args.verbose:
        for r in results:
            if not r['ok']:
                log('')
                log('==== %s seed %d clock %s ====' % (r['group'], r['seed'], r['clock']))
                log(r.get('text') or r.get('error') or '')
    path = args.json or os.path.join(MATRIX_DIR, (stamp or 'matrix') + '.json')
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, 'w') as f:
        json.dump(dict(stamp=stamp, clocks=[c[0] for c in clocks], seeds=seeds, table=text,
                       wall_seconds=round(results.wall_seconds, 1),
                       runs=[dict((k, v) for k, v in r.items() if k != 'play') for r in results]), f, indent=1)
    log('summary: %s (%.0f s)' % (os.path.relpath(path, ROOT), results.wall_seconds))
    return 0 if ok == total else 1


if __name__ == '__main__':
    sys.exit(main())
