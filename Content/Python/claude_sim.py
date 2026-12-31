"""Headless simulation harness driver for Underwater Hockey (editor-side Python, driven over MCP).

Design contract: docs/sim_harness.md. The C++ half (`USimScenarioLibrary`, `USimHarnessSubsystem`)
runs the scenarios; this module writes batch specs, builds the DebugGame editor DLL with UBT, launches
the headless process, polls it, and turns the run files into metric tables via `claude_metrics`.

`unreal` is imported lazily inside the functions that need it, so the pure parts (presets, spec
validation, make_batch, path helpers with fallbacks) import and run in a plain CPython too.

Typical use from exec_python:
    import sys; sys.path.insert(0, '<proj>/Content/Python'); import claude_sim as S
    S.batch('kickoff_ab', runs=[('kickoff_33', S.kickoff), ('corner_w', lambda seed: S.corner(seed, 'White'))],
            repeats=3, build=True)
    S.status()            # poll until done.json shows up
    print(S.report('kickoff_ab'))
    print(S.compare('kickoff_ab', 'kickoff_ab_v2'))
    S.visual(S.corner(7, 'White'), seconds=20)   # PIE must be running: same setup, recorded overhead

See help().
"""
import json
import math
import os
import re
import subprocess
import sys
import time

P = {}   # module-level process / path registry: build Popen, sim Popen, spec paths, timestamps

FORMATIONS = ('3-3', '2-3-1', '3-2-1', '3-1-2', '2-2-2')
POOL_SIZES = ('50m', '25m')
COURT_SIZES = ('standard', 'club')
COURT_ARENAS = {
    'standard': (1214.0, 3786.0, 500.0, 2000.0),
    'club':     (1414.0, 3586.0, 650.0, 1850.0),
}
COURT_WALL_Y = {
    'standard': (550.0, 1950.0),   # historic standard range (preserved for 0-diff determinism)
    'club':     (800.0, 1700.0),   # club arena Y 650..1850 inset by ArenaWallInset (150 cm)
}
ARENA_X0, ARENA_X1, ARENA_Y0, ARENA_Y1 = 1214.0, 3786.0, 500.0, 2000.0
WALL_Y_MIN, WALL_Y_MAX = 550.0, 1950.0     # game mode BotWallY clamp range along a team's wall
BOTTOM_Z = -260.0                          # floor -300 + swim capsule half height 40
REFEREES = 3                               # water referees per scenario (docs/referees.md); 0..3
LEVEL = '/Game/Pool/Maps/PoolLevel'
SIM_ARGS = ['-game', '-nullrhi', '-nosound', '-unattended', '-nosplash', '-NoVerifyGC']


# ---- paths ----------------------------------------------------------------------------------
def _fwd(p):
    return os.path.normpath(p).replace('\\', '/')


def host_platform():
    """UE's name for the host: Win64 / Linux / Mac. `UE_TARGET_PLATFORM` overrides (cross-compiles)."""
    env = os.environ.get('UE_TARGET_PLATFORM')
    if env:
        return env.strip()
    if sys.platform.startswith('win'):
        return 'Win64'
    if sys.platform == 'darwin':
        return 'Mac'
    return 'Linux'


def _default_engine_dir():
    """Stock install location per host, used only when neither `unreal` nor `UE_ENGINE_DIR` answers."""
    plat = host_platform()
    if plat == 'Win64':
        return 'C:/Program Files/Epic Games/UE_5.8/Engine'
    if plat == 'Mac':
        return '/Users/Shared/Epic Games/UE_5.8/Engine'
    # Linux has no stock installer path; a source build is wherever it was cloned. Try the two
    # conventional spots, else leave a path that fails loudly rather than silently pointing at C:.
    for p in ('/opt/UnrealEngine/Engine', os.path.expanduser('~/UnrealEngine/Engine')):
        if os.path.isdir(p):
            return p
    return '/opt/UnrealEngine/Engine'


def project_dir():
    """<proj>/ (forward slashes, no trailing slash). Falls back to this file's grandparent outside the editor."""
    try:
        import unreal
        return _fwd(unreal.Paths.convert_relative_path_to_full(unreal.Paths.project_dir())).rstrip('/')
    except Exception:
        env = os.environ.get('POOLSNORKELER_PROJECT_DIR')
        if env:
            return _fwd(env).rstrip('/')
        return _fwd(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))


def engine_dir():
    try:
        import unreal
        return _fwd(unreal.Paths.convert_relative_path_to_full(unreal.Paths.engine_dir())).rstrip('/')
    except Exception:
        return _fwd(os.environ.get('UE_ENGINE_DIR') or _default_engine_dir()).rstrip('/')


def uproject_path():
    return project_dir() + '/PoolSnorkeler.uproject'


def sim_root():
    return project_dir() + '/Saved/Experiments/sim'


def out_dir(name):
    return sim_root() + '/' + name


def sim_exe(config='DebugGame'):
    """Headless editor executable for a config; DebugGame falls back to the Development one if missing."""
    plat = host_platform()
    ext = '.exe' if plat == 'Win64' else ''
    eng = engine_dir() + '/Binaries/' + plat + '/'
    if config and config != 'Development':
        p = eng + 'UnrealEditor-%s-%s-Cmd%s' % (plat, config, ext)
        if os.path.exists(p) or config != 'DebugGame':
            return p
    return eng + 'UnrealEditor-Cmd' + ext


def build_script():
    """UBT's launcher for the host. Windows keeps BatchFiles/Build.bat; the others have their own subdir."""
    plat = host_platform()
    base = engine_dir() + '/Build/BatchFiles/'
    if plat == 'Win64':
        return base + 'Build.bat'
    return base + ('Mac' if plat == 'Mac' else 'Linux') + '/Build.sh'


# ---- presets (pure) ------------------------------------------------------------------------
def wall_ys(n, court='standard'):
    """n evenly spaced wall Ys strictly inside the court's BotWallY clamp range ((i+1)/(n+1) spacing)."""
    c = str(court or 'standard').strip().lower()
    y_min, y_max = COURT_WALL_Y.get(c, (WALL_Y_MIN, WALL_Y_MAX))
    return [round(y_min + (y_max - y_min) * (i + 1) / float(n + 1), 1) for i in range(n)]


def _bots(n_white, n_black, white_skills=None, black_skills=None, court='standard'):
    ws = wall_ys(n_white, court=court)
    bs = wall_ys(n_black, court=court)
    bots = [dict(team='White', y=y, skills=(white_skills[i] if white_skills else None)) for i, y in enumerate(ws)]
    bots += [dict(team='Black', y=y, skills=(black_skills[i] if black_skills else None)) for i, y in enumerate(bs)]
    return bots


def _team_indices(bots, team):
    return [i for i, b in enumerate(bots) if b['team'] == team]


def _yaw_to(x, y, tx, ty):
    return round(math.degrees(math.atan2(ty - y, tx - x)), 1)


def _place(bot, x, y, yaw, down=True, breath=None, z=None):
    d = dict(bot=int(bot), x=round(float(x), 1), y=round(float(y), 1), z=(BOTTOM_Z if down else -65.0) if z is None else z,
             yaw=round(float(yaw) % 360.0, 1), down=bool(down))
    if breath is not None:
        d['breath'] = float(breath)
    return d


def _spec(name, seed, seconds, formations, bots, referees=REFEREES, **extra):
    """Run spec skeleton. `referees` (0..3, default 3) = water referees SetupScenario spawns before the players."""
    s = dict(name=name, seed=int(seed), seconds=float(seconds), formations=formations, bots=bots, human='spectator',
             referees=int(referees))
    s.update({k: v for k, v in extra.items() if v is not None})
    return s


def kickoff(seed, white='3-3', black='3-3', n=6, seconds=90, stop_score=0, referees=REFEREES, **overrides):
    """n v n kickoff from the walls, random skills, puck on the centre spot (ResetMatch).
    stop_score > 0 = a game to that many goals (`seconds` becomes the safety cap)."""
    court = overrides.get('court', 'standard')
    s = _spec('kickoff', seed, seconds, {'White': white, 'Black': black}, _bots(n, n, court=court), referees=referees,
              stop_score=(int(stop_score) or None))
    s.update(overrides)
    return s


def corner(seed, defending='White', seconds=45, white='3-3', black='3-3', referees=REFEREES, **overrides):
    """6 v 6, puck in the defending team's corner; their back bot carries it, two defenders and three
    attackers already down around it, everyone else at their wall."""
    defending = 'Black' if str(defending).lower().startswith('b') else 'White'
    attacking = 'Black' if defending == 'White' else 'White'
    court = overrides.get('court', 'standard')
    bots = _bots(6, 6, court=court)
    ax0, ax1, ay0, ay1 = COURT_ARENAS.get(str(court or 'standard').strip().lower(), COURT_ARENAS['standard'])
    if defending == 'White':
        px, py, ax, ay = ax0 + 116.0, ay0 + 100.0, 1.0, 1.0    # West corner (Std 1330, 600); inward is +X, +Y
    else:
        px, py, ax, ay = ax1 - 116.0, ay1 - 100.0, -1.0, -1.0  # East corner (Std 3670, 1900); inward is -X, -Y
    d_idx = _team_indices(bots, defending)
    a_idx = _team_indices(bots, attacking)
    carrier = d_idx[-1]                                 # the back bot = last spawned on that side
    yaw_out = 0.0 if defending == 'White' else 180.0    # the defenders face their attack direction
    place = [_place(carrier, px + 70 * ax, py + 40 * ay, yaw_out)]
    for i, (dx, dy) in zip(d_idx[-3:-1], ((180, 150), (100, 220))):        # two more defenders < 250 cm
        place.append(_place(i, px + dx * ax, py + dy * ay, yaw_out))
    for i, (dx, dy) in zip(a_idx[:3], ((420, 180), (380, 350), (520, 250))):  # three attackers 400..600 cm
        x, y = px + dx * ax, py + dy * ay
        place.append(_place(i, x, y, _yaw_to(x, y, px, py)))
    s = _spec('corner_%s' % defending.lower(), seed, seconds, {'White': white, 'Black': black}, bots, referees=referees,
              puck=[px, py], carrier=carrier, place=place)
    s.update(overrides)
    return s


def wall(seed, seconds=45, white='3-3', black='3-3', referees=REFEREES, **overrides):
    """6 v 6, puck on the side wall at X 2500; a White carrier on it facing +X, Black's nearest bot 300 cm ahead."""
    court = 'club' if str(overrides.get('pool', '50m')).strip().lower() == '25m' else overrides.get('court', 'standard')
    bots = _bots(6, 6, court=court)
    ax0, ax1, ay0, ay1 = COURT_ARENAS.get(str(court or 'standard').strip().lower(), COURT_ARENAS['standard'])
    px, py = 2500.0, ay0 + 60.0
    w = min(_team_indices(bots, 'White'), key=lambda i: abs(bots[i]['y'] - py))
    b = min(_team_indices(bots, 'Black'), key=lambda i: abs(bots[i]['y'] - py))
    place = [_place(w, px - 40, py, 0.0), _place(b, px + 300, py, 180.0)]
    s = _spec('wall', seed, seconds, {'White': white, 'Black': black}, bots, referees=referees, puck=[px, py], carrier=w, place=place)
    s.update(overrides)
    return s


def goal_restart(seed, seconds=60, white='3-3', black='3-3', referees=REFEREES, **overrides):
    """6 v 6 with three referees; the puck 150 cm short of the East goal line, on the stick of a White
    carrier facing +X, everybody else at their wall. A White goal follows within seconds, so the run measures the
    whole restart sequence (Playing -> GoalSignal -> PuckReturn -> Ready -> Playing): restart_mean_s,
    puck_return_mean_s, players_at_wall_at_buzzer_frac."""
    court = 'club' if str(overrides.get('pool', '50m')).strip().lower() == '25m' else overrides.get('court', 'standard')
    bots = _bots(6, 6, court=court)
    ax0, ax1, ay0, ay1 = COURT_ARENAS.get(str(court or 'standard').strip().lower(), COURT_ARENAS['standard'])
    east_goal_x = ax1 - 36.0
    px, py = east_goal_x - 150.0, 0.5 * (ay0 + ay1)
    w = min(_team_indices(bots, 'White'), key=lambda i: abs(bots[i]['y'] - py))
    place = [_place(w, px - 40, py, 0.0)]
    s = _spec('goal_restart', seed, seconds, {'White': white, 'Black': black}, bots, referees=referees,
              puck=[px, py], carrier=w, place=place)
    s.update(overrides)
    return s


def press(seed, seconds=30, referees=REFEREES, **overrides):
    """1 Black carrier at (2000,1250) facing -X (toward the West goal it attacks) vs 2 White pressers
    down 350 cm ahead of it, +-200 Y."""
    bots = [dict(team='Black', y=1250.0, skills=None), dict(team='White', y=1050.0, skills=None), dict(team='White', y=1450.0, skills=None)]
    px, py = 2000.0, 1250.0
    place = [_place(0, px, py, 180.0), _place(1, px - 350, py - 200, 0.0), _place(2, px - 350, py + 200, 0.0)]
    s = _spec('press', seed, seconds, {'White': '3-3', 'Black': '3-3'}, bots, referees=referees, puck=[px, py], carrier=0, place=place)
    s.update(overrides)
    return s


def handoff(seed, seconds=30, referees=REFEREES, **overrides):
    """2 White (carrier with breath 0.40 at (2200,1250) facing +X, teammate down 150 cm ahead-right,
    inside the handoff pass range of FlickDistance x 1.6 ~ 195 cm) vs 1 Black down 600 cm ahead facing the carrier."""
    bots = [dict(team='White', y=1250.0, skills=None), dict(team='White', y=1450.0, skills=None), dict(team='Black', y=1250.0, skills=None)]
    px, py = 2200.0, 1250.0
    d = 150.0 / math.sqrt(2.0)   # ahead-right at 45 deg (facing +X, right is +Y); 250 was outside pass range
    place = [_place(0, px, py, 0.0, breath=0.40), _place(1, px + d, py + d, 0.0), _place(2, px + 600, py, 180.0)]
    s = _spec('handoff', seed, seconds, {'White': '3-3', 'Black': '3-3'}, bots, referees=referees, puck=[px, py], carrier=0, place=place)
    s.update(overrides)
    return s


def play(seed, path_or_dict, team='White', **overrides):
    """Coach-mode play (docs/coach_mode.md): stage a play's own `setup` and load it for `team`.
    `path_or_dict` is a name under Content/Playbook, a path or a play dict; overrides go on top of
    the run spec claude_playbook.run_spec_from_play builds."""
    here = os.path.dirname(os.path.abspath(__file__))
    if here not in sys.path:
        sys.path.insert(0, here)
    import claude_playbook
    s = claude_playbook.run_spec_from_play(path_or_dict, team=team, seed=seed,
                                           name=overrides.pop('name', None),
                                           opponent_play=overrides.pop('opponent_play', None))
    s.update(overrides)
    return s


def custom(**kw):
    """Passthrough: any run-spec keys; missing name/seed/seconds/formations/bots/human/referees get defaults."""
    s = _spec(kw.pop('name', 'custom'), kw.pop('seed', 1), kw.pop('seconds', 60),
              kw.pop('formations', {'White': '3-3', 'Black': '3-3'}), kw.pop('bots', None) or _bots(6, 6),
              referees=kw.pop('referees', REFEREES))
    s.update(kw)
    return s


PRESETS = dict(kickoff=kickoff, corner=corner, wall=wall, goal_restart=goal_restart, press=press, handoff=handoff,
               play=play, custom=custom)


# ---- validation (pure) ----------------------------------------------------------------------
def _num(v):
    return isinstance(v, (int, float)) and not isinstance(v, bool)


def validate_run_spec(spec):
    """Return a list of problems (empty = valid run spec per docs/sim_harness.md)."""
    e = []
    if not isinstance(spec, dict):
        return ['spec is not a dict']
    if not isinstance(spec.get('name'), str) or not spec['name']:
        e.append('name missing')
    elif not re.match(r'^[A-Za-z0-9_\-.]+$', spec['name']):
        e.append('name %r has characters unsafe for a file name' % spec['name'])
    if not isinstance(spec.get('seed'), int) or isinstance(spec.get('seed'), bool):
        e.append('seed must be an int')
    if not _num(spec.get('seconds')) or spec['seconds'] <= 0:
        e.append('seconds must be > 0')
    f = spec.get('formations')
    if not isinstance(f, dict):
        e.append('formations must be a dict')
    else:
        for team in ('White', 'Black'):
            if f.get(team) not in FORMATIONS:
                e.append('formations[%s]=%r not in %s' % (team, f.get(team), FORMATIONS))
    bots = spec.get('bots')
    if not isinstance(bots, list) or not bots:
        e.append('bots must be a non-empty list')
        bots = []
    for i, b in enumerate(bots):
        if not isinstance(b, dict):
            e.append('bots[%d] not a dict' % i)
            continue
        if b.get('team') not in ('White', 'Black'):
            e.append('bots[%d].team %r' % (i, b.get('team')))
        if not _num(b.get('y')) or not (0 <= b['y'] <= 2500):
            e.append('bots[%d].y %r outside 0..2500' % (i, b.get('y')))
        if b.get('skills') is not None and not isinstance(b['skills'], dict):
            e.append('bots[%d].skills must be a dict or null' % i)
    pool = spec.get('pool', '50m')
    if not isinstance(pool, str) or pool.strip().lower() not in POOL_SIZES:
        e.append('pool %r not in %s' % (pool, POOL_SIZES))
    court = spec.get('court', 'standard')
    if not isinstance(court, str) or court.strip().lower() not in COURT_SIZES:
        e.append('court %r not in %s' % (court, COURT_SIZES))
        ax0, ax1, ay0, ay1 = COURT_ARENAS['standard']
    else:
        ax0, ax1, ay0, ay1 = COURT_ARENAS[court.strip().lower()]
    puck = spec.get('puck')
    if puck is not None:
        if not (isinstance(puck, (list, tuple)) and len(puck) == 2 and all(_num(v) for v in puck)):
            e.append('puck must be [x, y]')
        elif not (ax0 <= puck[0] <= ax1 and ay0 <= puck[1] <= ay1):
            e.append('puck %r outside the arena' % (puck,))
    c = spec.get('carrier')
    if c is not None and (not isinstance(c, int) or isinstance(c, bool) or not (0 <= c < len(bots))):
        e.append('carrier %r is not a bot index' % (c,))
    place = spec.get('place')
    if place is not None:
        if not isinstance(place, list):
            e.append('place must be a list')
        else:
            for i, p in enumerate(place):
                if not isinstance(p, dict):
                    e.append('place[%d] not a dict' % i)
                    continue
                if not isinstance(p.get('bot'), int) or not (0 <= p['bot'] < len(bots)):
                    e.append('place[%d].bot %r is not a bot index' % (i, p.get('bot')))
                # x / y are optional per docs/sim_harness.md (a missing one keeps the bot's current
                # value, i.e. its wall spot), so only a present-but-wrong one is an error.
                for k in ('x', 'y'):
                    if k in p and not _num(p[k]):
                        e.append('place[%d].%s is not a number' % (i, k))
                if _num(p.get('x')) and _num(p.get('y')) and not (ARENA_X0 <= p['x'] <= ARENA_X1 and ARENA_Y0 <= p['y'] <= ARENA_Y1):
                    e.append('place[%d] (%s, %s) outside the arena' % (i, p.get('x'), p.get('y')))
                if 'z' in p and not _num(p['z']):
                    e.append('place[%d].z not a number' % i)
                if 'yaw' in p and not _num(p['yaw']):
                    e.append('place[%d].yaw not a number' % i)
                if 'breath' in p and (not _num(p['breath']) or not (0.0 <= p['breath'] <= 1.0)):
                    e.append('place[%d].breath %r outside 0..1' % (i, p.get('breath')))
                if 'down' in p and not isinstance(p['down'], bool):
                    e.append('place[%d].down not a bool' % i)
    if 'stop_score' in spec and (not isinstance(spec['stop_score'], int) or isinstance(spec['stop_score'], bool) or spec['stop_score'] < 0):
        e.append('stop_score must be a non-negative int')
    if 'referees' in spec and (not isinstance(spec['referees'], int) or isinstance(spec['referees'], bool) or not (0 <= spec['referees'] <= 3)):
        e.append('referees must be an int 0..3')
    if spec.get('human', 'spectator') not in ('spectator', 'keep'):
        e.append('human %r not spectator|keep' % (spec.get('human'),))
    # ---- coach mode (docs/coach_mode.md); every key optional ----
    plays = spec.get('plays')
    if plays is not None:
        if not isinstance(plays, dict) or not plays:
            e.append('plays must be a non-empty {team: play} dict')
        else:
            for team, p in plays.items():
                if team not in ('White', 'Black'):
                    e.append('plays[%r]: team must be White or Black' % team)
                if isinstance(p, str):
                    if not p.startswith('file:'):
                        e.append('plays[%s]: a string must be "file:<path>"' % team)
                elif not isinstance(p, dict):
                    e.append('plays[%s] must be a play object or a "file:<path>" string' % team)
    if 'opponents' in spec and spec['opponents'] not in ('default', 'static', 'passive', 'scripted'):
        e.append('opponents %r not default|static|passive|scripted' % (spec.get('opponents'),))
    if 'breath' in spec and spec['breath'] not in ('real', 'generous', 'off'):
        e.append('breath %r not real|generous|off' % (spec.get('breath'),))
    if 'opponent_start' in spec and spec['opponent_start'] not in ('', 'mirror_surface', 'advantage_line', 'advantage_taker'):
        e.append('opponent_start %r not mirror_surface|advantage_line|advantage_taker' % (spec.get('opponent_start'),))
    if 'kickoff' in spec and not isinstance(spec['kickoff'], bool):
        e.append('kickoff must be a bool')
    return e


# ---- batch spec (pure) ----------------------------------------------------------------------
def make_batch(name, runs, repeats=3, seed=1, hz=30, sample_hz=10, warmup=1.0):
    """Batch spec dict. `runs`: list of (group, preset_callable(seed) | spec dict) or plain spec dicts.
    Repeat r of run index i gets seed = seed*1000 + i*10 + r and name '<group>_r<r>'."""
    out = []
    for i, item in enumerate(runs):
        if isinstance(item, dict):
            group, factory = item['name'], item
        else:
            group, factory = item
        for r in range(int(repeats)):
            s = seed * 1000 + i * 10 + r
            spec = factory(s) if callable(factory) else json.loads(json.dumps(factory))
            spec = dict(spec)
            spec['seed'] = s
            spec['name'] = '%s_r%d' % (group, r)
            errs = validate_run_spec(spec)
            if errs:
                raise ValueError('run %s: %s' % (spec['name'], '; '.join(errs)))
            out.append(spec)
    return dict(batch=name, out=out_dir(name), hz=int(hz), sample_hz=int(sample_hz), warmup=float(warmup), runs=out)


# ---- build ----------------------------------------------------------------------------------
def build(config='DebugGame', wait=False):
    """UBT: PoolSnorkelerEditor <host platform> <config> (the editor module the headless process loads)."""
    if P.get('build') is not None and P['build'].poll() is None:
        return 'build already running (pid %d)' % P['build'].pid
    os.makedirs(sim_root(), exist_ok=True)
    log = sim_root() + '/build_%s.log' % config
    bat = build_script()
    cmd = [bat, 'PoolSnorkelerEditor', host_platform(), config, '-Project=' + uproject_path(),
           '-WaitMutex', '-NoHotReload']
    f = open(log, 'w')
    kw = {}
    if os.name == 'nt':
        kw['creationflags'] = getattr(subprocess, 'CREATE_NO_WINDOW', 0)
    P['build'] = subprocess.Popen(cmd, stdout=f, stderr=subprocess.STDOUT, **kw)
    P['build_log'] = log
    P['build_t0'] = time.time()
    P['build_config'] = config
    if wait:
        P['build'].wait()
        return build_status()
    return 'build started pid %d -> %s' % (P['build'].pid, log)


def _tail(path, n=15, contains=None, chunk=262144):
    """Last n lines of a text file (optionally only lines containing one of `contains`); tolerant of locks."""
    try:
        size = os.path.getsize(path)
        with open(path, 'rb') as f:
            f.seek(max(0, size - chunk))
            text = f.read().decode('utf-8', 'replace')
    except Exception as e:
        return ['<unreadable %s: %r>' % (path, e)]
    lines = text.splitlines()
    if contains:
        lines = [l for l in lines if any(c in l for c in contains)]
    return lines[-n:]


def build_status():
    p = P.get('build')
    if p is None:
        return dict(state='none')
    rc = p.poll()
    log = P.get('build_log')
    d = dict(state='running' if rc is None else 'done', exit=rc, config=P.get('build_config'),
             elapsed=round(time.time() - P.get('build_t0', time.time()), 1), log=log,
             tail=_tail(log, 15) if log else [], errors=_tail(log, 10, ('error', 'Error', 'ERROR')) if log else [])
    return d


# ---- launch / batch -------------------------------------------------------------------------
def launch(name, spec_path, config='DebugGame'):
    """Start the headless process for a batch whose spec.json is already on disk."""
    if P.get('sim') is not None and P['sim'].poll() is None:
        return 'sim already running (pid %d)' % P['sim'].pid
    exe = sim_exe(config)
    cmd = [exe, uproject_path(), LEVEL] + SIM_ARGS + ['-log=Sim_%s.log' % name, '-SimSpec=' + spec_path]
    kw = {}
    if os.name == 'nt':
        kw['creationflags'] = getattr(subprocess, 'CREATE_NO_WINDOW', 0)
    P['sim'] = subprocess.Popen(cmd, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, **kw)
    P['sim_cmd'] = cmd
    P['sim_t0'] = time.time()
    P['name'] = name
    P['out'] = out_dir(name)
    P['log'] = project_dir() + '/Saved/Logs/Sim_%s.log' % name
    P.pop('pending_launch', None)
    return 'launched pid %d: %s' % (P['sim'].pid, ' '.join(cmd))


def _maybe_launch():
    """If a launch is waiting on a build, and the build has finished OK, launch now."""
    pend = P.get('pending_launch')
    if not pend:
        return None
    b = P.get('build')
    rc = b.poll() if b is not None else 0
    if rc is None:
        return 'waiting for build'
    if rc != 0:
        P.pop('pending_launch', None)
        P['launch_error'] = 'build failed with exit %s, not launching' % rc
        return P['launch_error']
    return launch(pend['name'], pend['spec'], pend['config'])


def _chain_launch_after_build():
    """Register a Slate post-tick poll (editor only) that launches once the build exits 0."""
    try:
        import unreal
    except Exception:
        return
    def _poll(dt):
        r = _maybe_launch()
        if r != 'waiting for build':
            h = P.pop('chain_handle', None)
            if h is not None:
                try:
                    unreal.unregister_slate_post_tick_callback(h)
                except Exception:
                    pass
            if r:
                unreal.log('[Sim] %s' % r)
    P['chain_handle'] = unreal.register_slate_post_tick_callback(_poll)


def batch(name, runs=None, repeats=3, seed=1, hz=30, sample_hz=10, build=False, launch=True, config='DebugGame', warmup=1.0, spec=None):
    """Write <out>/spec.json for a batch and (optionally) build then launch the headless process.
    `spec`: a ready-made batch dict (from make_batch, possibly edited) used instead of runs/repeats/seed."""
    if spec is None:
        if runs is None:
            runs = [('kickoff_33', kickoff)]
        spec = make_batch(name, runs, repeats=repeats, seed=seed, hz=hz, sample_hz=sample_hz, warmup=warmup)
    else:
        spec = dict(spec, batch=name, out=out_dir(name))
        for r in spec['runs']:
            errs = validate_run_spec(r)
            if errs:
                raise ValueError('run %s: %s' % (r.get('name'), '; '.join(errs)))
    od = spec['out']
    os.makedirs(od, exist_ok=True)
    for stale in ('progress.json', 'done.json'):
        try:
            os.remove(od + '/' + stale)
        except OSError:
            pass
    spec_path = od + '/spec.json'
    with open(spec_path, 'w', encoding='utf-8') as f:
        json.dump(spec, f, indent=1)
    P['name'] = name
    P['out'] = od
    P['spec_path'] = spec_path
    P['log'] = project_dir() + '/Saved/Logs/Sim_%s.log' % name
    P.pop('launch_error', None)
    msg = 'spec %s: %d runs' % (spec_path, len(spec['runs']))
    if build:
        msg += '; ' + _do_build(config)
        if launch:
            P['pending_launch'] = dict(name=name, spec=spec_path, config=config)
            _chain_launch_after_build()
            msg += '; launch chained after build (status() also polls)'
        return msg
    if launch:
        msg += '; ' + _do_launch(name, spec_path, config)
    return msg


_do_build = build      # `batch()` has parameters named build/launch; these aliases reach the functions
_do_launch = launch


# ---- serve mode (a warm process; docs/coach_mode.md "The sim harness") ------------------------
def serve_dir():
    return sim_root() + '/serve'


def serve(directory=None, config='DebugGame'):
    """Start ONE headless process that stays up and runs any `<name>.spec.json` dropped into
    `directory` (default Saved/Experiments/sim/serve), writing each batch to its own `out`. The
    ~55 s process boot is then paid once instead of per check, which is what makes the converter's
    convert -> run -> score loop usable. `serve_submit` drops the specs; `serve_stop` ends it."""
    directory = _fwd(directory or serve_dir())
    os.makedirs(directory, exist_ok=True)
    if P.get('sim') is not None and P['sim'].poll() is None:
        return 'sim already running (pid %d)' % P['sim'].pid
    exe = sim_exe(config)
    cmd = [exe, uproject_path(), LEVEL] + SIM_ARGS + ['-log=Sim_serve.log', '-SimServe=' + directory]
    kw = {}
    if os.name == 'nt':
        kw['creationflags'] = getattr(subprocess, 'CREATE_NO_WINDOW', 0)
    P['sim'] = subprocess.Popen(cmd, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, **kw)
    P['sim_cmd'] = cmd
    P['sim_t0'] = time.time()
    P['serve'] = directory
    P['log'] = project_dir() + '/Saved/Logs/Sim_serve.log'
    return 'serving pid %d from %s' % (P['sim'].pid, directory)


def serve_submit(spec, directory=None):
    """Write a batch spec (from make_batch, or claude_playbook.play_batch's) into the serve directory
    as `<batch>.spec.json`. The warm process picks it up within 0.5 s and renames it `.spec.done`."""
    directory = _fwd(directory or P.get('serve') or serve_dir())
    os.makedirs(directory, exist_ok=True)
    for r in spec.get('runs', []):
        errs = validate_run_spec(r)
        if errs:
            raise ValueError('run %s: %s' % (r.get('name'), '; '.join(errs)))
    name = spec.get('batch') or 'batch'
    spec = dict(spec, out=spec.get('out') or out_dir(name))
    os.makedirs(spec['out'], exist_ok=True)
    for stale in ('progress.json', 'done.json'):
        try:
            os.remove(spec['out'] + '/' + stale)
        except OSError:
            pass
    path = directory + '/' + name + '.spec.json'
    # Write aside and rename: the server polls every 0.5 s and would otherwise read a half-written
    # file, reject it as invalid JSON and mark it done, leaving the caller waiting for ever.
    tmp = directory + '/' + name + '.spec.tmp'
    with open(tmp, 'w', encoding='utf-8') as f:
        json.dump(spec, f, indent=1)
    os.replace(tmp, path)
    P['name'] = name
    P['out'] = spec['out']
    P['spec_path'] = path
    return 'submitted %s -> %s' % (path, spec['out'])


def serve_stop(directory=None):
    """Drop the `stop` file the served process polls for (a clean exit, unlike stop())."""
    directory = _fwd(directory or P.get('serve') or serve_dir())
    os.makedirs(directory, exist_ok=True)
    with open(directory + '/stop', 'w', encoding='utf-8') as f:
        f.write('stop\n')
    return 'stop written to ' + directory


def _read_json(path):
    try:
        with open(path, 'r', encoding='utf-8') as f:
            return json.load(f)
    except Exception:
        return None


def status(name=None):
    """Build state, sim process state, progress.json, done.json presence, elapsed, throughput, log tail."""
    name = name or P.get('name')
    d = dict(name=name, build=build_status())
    chained = _maybe_launch()
    if chained:
        d['chain'] = chained
    if P.get('launch_error'):
        d['launch_error'] = P['launch_error']
    sim = P.get('sim')
    if sim is not None:
        rc = sim.poll()
        d['sim'] = dict(alive=rc is None, exit=rc, pid=sim.pid, elapsed=round(time.time() - P.get('sim_t0', time.time()), 1))
    else:
        d['sim'] = None
    if name:
        od = out_dir(name)
        prog = _read_json(od + '/progress.json')
        d['progress'] = prog
        d['done'] = os.path.exists(od + '/done.json')
        if prog and prog.get('wall_seconds'):
            d['throughput'] = round(float(prog.get('sim_seconds') or 0) / float(prog['wall_seconds']), 2)
        d['runs_written'] = len([f for f in os.listdir(od) if f.endswith('.json') and f not in ('spec.json', 'progress.json', 'done.json', 'metrics.json')]) if os.path.isdir(od) else 0
        log = project_dir() + '/Saved/Logs/Sim_%s.log' % name
        d['log'] = _tail(log, 10, ('[Sim]', 'Error')) if os.path.exists(log) else ['<no log yet: %s>' % log]
    return d


def stop():
    """Kill the headless sim process (and forget a pending chained launch)."""
    P.pop('pending_launch', None)
    sim = P.get('sim')
    if sim is None:
        return 'no sim process'
    if sim.poll() is not None:
        return 'sim already exited with %s' % sim.poll()
    try:
        sim.kill()
    except Exception as e:
        return 'kill failed: %r' % e
    return 'killed pid %d' % sim.pid


# ---- reports ---------------------------------------------------------------------------------
def _metrics_mod():
    here = os.path.dirname(os.path.abspath(__file__))
    if here not in sys.path:
        sys.path.insert(0, here)
    import claude_metrics
    return claude_metrics


def report(name, metrics=None):
    """summary.md / summary.csv / metrics.json into the batch dir; returns the markdown."""
    return _metrics_mod().write_reports(out_dir(name), metrics)


def compare(a, b, metrics=None):
    M = _metrics_mod()
    return M.compare(M.load_batch(out_dir(a)), M.load_batch(out_dir(b)), metrics)


# ---- visual (PIE) ------------------------------------------------------------------------------
def _overhead_setup(human):
    """One-time coach-cam setup on the (spectator) human pawn: long straight-down boom, water and body hidden."""
    import unreal
    # hide the water plane so the floor markings and the puck are readable from above
    for a in unreal.ObjectIterator(unreal.Actor):
        try:
            if a.get_world() == human.get_world() and a.get_actor_label() == 'PoolWater':
                a.set_actor_hidden_in_game(True)
        except Exception:
            pass
    human.set_actor_hidden_in_game(True)
    try:
        if human.is_first_person():
            human.set_first_person(False)
    except Exception:
        pass
    for k in ('walk_arm_length', 'surface_arm_length', 'underwater_arm_length'):
        human.set_editor_property(k, 900.0)
    for k in ('walk_camera_offset', 'surface_camera_offset', 'underwater_camera_offset'):
        human.set_editor_property(k, unreal.Vector(0.0, 0.0, 0.0))
    boom = human.get_editor_property('camera_boom')
    boom.set_editor_property('do_collision_test', False)
    boom.set_editor_property('target_arm_length', 900.0)
    boom.set_editor_property('socket_offset', unreal.Vector(0.0, 0.0, 0.0))
    cam = human.get_editor_property('follow_camera')
    cam.set_editor_property('field_of_view', 95.0)
    pc = unreal.GameplayStatics.get_player_controller(human, 0)
    pc.set_view_target_with_blend(human, 0.0)
    return pc


def _overhead_follow(human, pc, puck):
    """Per-frame: park the hidden human right over the puck at the surface, looking straight down."""
    import unreal
    def follow(t):
        try:
            pl = puck.get_actor_location()
            human.set_actor_location(unreal.Vector(pl.x, pl.y, -62.0), False, True)
            pc.set_control_rotation(unreal.Rotator(0.0, -89.0, 0.0))   # (roll, pitch, yaw)
        except Exception as e:
            unreal.log_warning('overhead follow: %r' % e)
        return {}   # no input for the human
    return follow


def visual(run_spec, seconds=None, dilation=0.1, fps=30, record=True, cam='overhead', prefix=None):
    """Run one scenario in PIE through claude_experiments.run(scenario=...) and, if `record`, record it with
    claude_recorder (cam='overhead' = coach cam above the puck; 'ai' = the first bot's chase cam; 'player' = as is).
    Requires PIE to be running. Frames land in Saved/Screenshots/WindowsEditor/, samples in Saved/Experiments/<prefix>.json."""
    import unreal
    here = os.path.dirname(os.path.abspath(__file__))
    if here not in sys.path:
        sys.path.insert(0, here)
    import claude_experiments as X
    import claude_recorder as R
    errs = validate_run_spec(run_spec)
    if errs:
        return 'invalid run spec: ' + '; '.join(errs)
    human = X._human()
    if human is None:
        return 'PIE is not running (no human pawn)'
    name = prefix or run_spec['name']
    seconds = float(seconds if seconds is not None else run_spec.get('seconds', 30))
    r = X.run(name, bots=[], seconds=seconds, dilation=dilation, scenario=run_spec)
    if not record:
        return r
    puck = X._puck()
    if cam == 'overhead':
        pc = _overhead_setup(human)
        # the recorder calls script(t) every frame while armed; we use it as the per-frame follow hook
        rr = R.start(name, seconds=seconds, fps=fps, mode='player', dilation=dilation, script=_overhead_follow(human, pc, puck))
    elif cam == 'ai':
        rr = R.start(name, seconds=seconds, fps=fps, mode='ai', dilation=dilation, cam_pawn=(X.E.get('pawns') or [None])[0])
    else:
        rr = R.start(name, seconds=seconds, fps=fps, mode='player', dilation=dilation)
    return '%s | %s' % (r, rr)


def visual_stop():
    here = os.path.dirname(os.path.abspath(__file__))
    if here not in sys.path:
        sys.path.insert(0, here)
    import claude_experiments as X
    import claude_recorder as R
    return '%s | %s' % (R.stop(), X.stop())


def help():
    return (
        'claude_sim: headless bot-vs-bot batches (docs/sim_harness.md)\n'
        '  presets: kickoff(seed, white, black, n, seconds) corner(seed, defending) wall(seed) goal_restart(seed, seconds)\n'
        '           press(seed) handoff(seed) play(seed, <play>, team) custom(**kw); every preset takes referees=0..3 (default 3)\n'
        '  coach mode: play(...) stages a Content/Playbook play (see claude_playbook); serve(dir) / serve_submit(spec) /\n'
        '           serve_stop() keep ONE warm headless process that runs specs dropped into a directory\n'
        '  make_batch(name, [(group, preset|spec)...], repeats, seed, hz, sample_hz) -> spec dict; validate_run_spec(spec) -> [errors]\n'
        '  batch(name, runs, repeats=3, seed=1, hz=30, sample_hz=10, build=False, launch=True, config=DebugGame)\n'
        '      writes Saved/Experiments/sim/<name>/spec.json, optional UBT build (DebugGame editor DLL), launches the -nullrhi process\n'
        '  build(config) / build_status()   status() / stop()   report(name) -> markdown   compare(a, b) -> markdown\n'
        '  visual(run_spec, seconds, dilation=0.1, fps=30, record=True, cam=overhead|ai|player)  (PIE)   visual_stop()\n'
        '  paths: project_dir() engine_dir() out_dir(name) sim_exe(config)\n')
