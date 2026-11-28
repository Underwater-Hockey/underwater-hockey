"""Scenario runner for Underwater Hockey bot experiments (editor-side Python, driven over MCP).

run(name, bots, seconds, script=None, on_setup=None, dilation=1.0, scenario=None)
  bots: list of dicts {team:'Black'|'White', y:float, skills:{...} or None}
  Removes all bots, spawns the requested ones, ResetMatch, then samples every frame:
  per pawn: pos, swim state, breath, carry, AI state/detail; puck pos/carrier/motion; score; events.
  Writes Saved/Experiments/<name>.json when done. status() reports progress.

  scenario=<run spec dict> (docs/sim_harness.md): the C++ `SimScenarioLibrary.setup_scenario` builds the
  scenario instead of spawn/formations/ResetMatch, and `_row` samples through `sample_row_json` when that
  class exists, so PIE runs and headless batches use the same setup and sampler.
"""
import unreal, json, os, sys, time, math

E = {}


def _pie_world():
    return unreal.UnrealEditorSubsystem().get_game_world()


def _actors(cls):
    w = _pie_world()
    return [a for a in unreal.ObjectIterator(cls) if a.get_world() == w and 'Default__' not in a.get_name() and unreal.SystemLibrary.is_valid(a) and not a.is_actor_being_destroyed()]


def _human():
    for a in _actors(unreal.SnorkelerCharacter):
        if not a.get_editor_property('ai_pawn'):
            return a
    return None


def _gm():
    h = _human()
    return unreal.GameplayStatics.get_game_mode(h) if h else None


def _puck():
    p = _actors(unreal.PuckActor)
    return p[0] if p else None


def make_skills(**kw):
    s = unreal.SnorkelerSkills()
    for k, v in kw.items():
        s.set_editor_property(k, v)
    return s


def _team(name):
    return unreal.UwhTeam.BLACK if name.lower().startswith('b') else unreal.UwhTeam.WHITE


def spawn(bots):
    gm = _gm()
    gm.remove_all_bots()
    out = []
    for i, b in enumerate(bots):
        sk = make_skills(**(b.get('skills') or {}))
        if not b.get('skills') or 'name' not in b['skills']:
            sk.set_editor_property('name', 'Bot-%s-%d' % (b['team'], i + 1))
        pawn = gm.spawn_bot(_team(b['team']), float(b['y']), sk)
        out.append(pawn)
    return out


def _ctrl_of(pawn):
    c = pawn.get_controller()
    return c if c and isinstance(c, unreal.SnorkelerAIController) else None


def _has_sim_lib():
    return hasattr(unreal, 'SimScenarioLibrary')


def setup_scenario(human, scenario):
    """Build a run spec in the current PIE world through the C++ library. Returns (ok, err)."""
    if not _has_sim_lib():
        return False, 'unreal.SimScenarioLibrary is not available (DebugGame/Development DLL without SimHarness?)'
    try:
        res = unreal.SimScenarioLibrary.setup_scenario(human, json.dumps(scenario))
    except Exception as e:
        return False, 'setup_scenario raised %r' % e
    # UE's Python glue treats a `bool` return + out params as a success flag: on true it returns the
    # out params (here the single OutError string, '' on success), on false it returns None. Older /
    # other bindings may hand back (bool, str); handle all three shapes.
    if res is None:
        return False, 'setup_scenario failed (see the editor log for the [Sim] / SetupScenario error)'
    if isinstance(res, (tuple, list)):
        ok = bool(res[0]) if res else False
        err = str(res[1]) if len(res) > 1 and res[1] is not None else ''
        return ok, err
    if isinstance(res, str):
        return True, res
    return bool(res), ''


def _row(t):
    if _has_sim_lib():
        human = E.get('human') or _human()
        if human is not None:
            return json.loads(unreal.SimScenarioLibrary.sample_row_json(human, float(t)))
    return _row_py(t)


def _row_py(t):
    puck = _puck()
    gm = _gm()
    pl = puck.get_actor_location() if puck else unreal.Vector(0, 0, 0)
    carrier = puck.get_carrier() if puck else None
    pawns = []
    for a in _actors(unreal.SnorkelerCharacter):
        loc = a.get_actor_location()
        b = a.get_breath()
        if b is None:
            continue
        c = _ctrl_of(a)
        pawns.append(dict(n=a.get_name(), team=str(a.get_editor_property('team')).split('.')[-1].split(':')[0],
                          ai=bool(a.get_editor_property('ai_pawn')),
                          x=round(loc.x), y=round(loc.y), z=round(loc.z),
                          swim=a.get_swim_state().value, breath=round(b.get_breath_fraction(), 3),
                          speed=round(a.get_velocity().length()),
                          carry=int(a.get_editor_property('carried_puck') is not None),
                          state=c.get_ai_state_name() if c else '', detail=c.get_ai_detail() if c else '',
                          pos=(c.get_position_name() if (c and hasattr(c, 'get_position_name')) else ''),
                          blade=round((a.get_stick_point() - pl).length(), 1)))
    return dict(t=round(t, 3), puck=[round(pl.x), round(pl.y), round(pl.z, 1)],
                carrier=carrier.get_name() if carrier else '', motion=puck.get_motion_state().value if puck else -1,
                score=[gm.get_editor_property('score_white'), gm.get_editor_property('score_black')] if gm else [0, 0],
                pawns=pawns)


def run(name, bots, seconds=40.0, script=None, on_setup=None, dilation=1.0, sample_hz=20.0, stop_when=None, formations=None,
        scenario=None):
    stop()
    human = _human()
    gm = _gm()
    if human is None:
        return 'no human pawn (is PIE running?)'
    if scenario is not None:
        # The C++ side does everything: remove bots, formations, seed, spawn, ResetMatch, breath refill,
        # spectator human, puck spot, placements, carrier hand-over, AI state reset.
        ok, err = setup_scenario(human, scenario)
        if not ok:
            return 'setup_scenario failed: %s' % err
        pawns = [a for a in _actors(unreal.SnorkelerCharacter) if a.get_editor_property('ai_pawn')]
        bots = scenario.get('bots', [])
        formations = scenario.get('formations')
    else:
        pawns = spawn(bots)
        if formations:
            for team, f in formations.items():
                unreal.SystemLibrary.execute_console_command(human, 'SetFormation %s %s' % (team, f))
        unreal.SystemLibrary.execute_console_command(human, 'ResetMatch')
        for a in _actors(unreal.SnorkelerCharacter):
            b = a.get_breath()
            if b is not None:
                b.set_editor_property('breath', 1.0)
    if on_setup:
        on_setup(human, pawns)
    unreal.GameplayStatics.set_global_time_dilation(human, dilation)
    t0 = unreal.GameplayStatics.get_time_seconds(human)
    E.update(dict(name=name, seconds=seconds, script=script, human=human, pawns=pawns, t0=t0, rows=[], next_t=0.0,
                  dt=1.0 / sample_hz, done=False, stop_when=stop_when, bots=bots, formations=formations, scenario=scenario,
                  sample_hz=sample_hz))
    E['handle'] = unreal.register_slate_post_tick_callback(_tick)
    return 'running %s with %d bots' % (name, len(pawns))


def _tick(dt):
    if not E or E.get('done'):
        return
    human = E['human']
    try:
        t = unreal.GameplayStatics.get_time_seconds(human) - E['t0']
    except Exception:
        stop(); return
    sc = E['script']
    if sc is not None:
        try:
            cmd = sc(t) or {}
            import claude_recorder as R
            if not E.get('inp'):
                E['inp'] = R._find_input(human)
            sub, acts = E['inp']
            mv = cmd.get('move', (0.0, 0.0))
            if mv != (0.0, 0.0):
                R._inject(sub, acts, 'IA_Move', (mv[0], mv[1], 0.0))
            for k, ia in (('descend', 'IA_Descend'), ('ascend', 'IA_Ascend'), ('sprint', 'IA_Sprint'), ('stick', 'IA_Stick')):
                if cmd.get(k):
                    R._inject(sub, acts, ia, (1.0, 0.0, 0.0))
        except Exception as e:
            unreal.log_warning('experiment script error: %r' % e)
    if t >= E['next_t']:
        E['next_t'] += E['dt']
        try:
            row = _row(t)
            E['rows'].append(row)
            if E['stop_when'] is not None and E['stop_when'](row):
                E['seconds'] = 0
        except Exception as e:
            E['rows'].append(dict(t=t, err=repr(e)))
    if t >= E['seconds']:
        stop()


def stop():
    if not E:
        return 'idle'
    E['done'] = True
    h = E.pop('handle', None)
    if h is not None:
        try:
            unreal.unregister_slate_post_tick_callback(h)
        except Exception:
            pass
    try:
        unreal.GameplayStatics.set_global_time_dilation(E['human'], 1.0)
    except Exception:
        pass
    outdir = os.path.join(unreal.Paths.project_saved_dir(), 'Experiments')
    os.makedirs(outdir, exist_ok=True)
    path = os.path.join(outdir, E['name'] + '.json')
    run_dict = dict(name=E['name'], spec=E.get('scenario'), bots=E['bots'], formations=E.get('formations'),
                    sample_hz=E.get('sample_hz'), rows=E['rows'])
    try:
        with open(path, 'w') as f:
            json.dump(run_dict, f)
    except Exception as e:
        unreal.log_warning('experiment save failed: %r' % e)
    n = len(E['rows'])
    E.clear()
    metrics_note = ''
    try:
        here = os.path.dirname(os.path.abspath(__file__))
        if here not in sys.path:
            sys.path.insert(0, here)
        import claude_metrics
        m = claude_metrics.run_metrics(run_dict)
        keys = [k for k in claude_metrics.DEFAULT_METRICS if k in m]
        line = ' '.join('%s=%s' % (k, claude_metrics._fmt(m[k], k in claude_metrics.INTEGRAL_METRICS)) for k in keys)
        unreal.log('[Experiment] %s metrics: %s' % (run_dict['name'], line))
        metrics_note = '; ' + line
    except Exception as e:
        unreal.log_warning('experiment metrics failed: %r' % e)
    return 'stopped, %d rows -> %s%s' % (n, path, metrics_note)


def status():
    if not E:
        return 'idle'
    last = E['rows'][-1] if E['rows'] else None
    return dict(name=E['name'], rows=len(E['rows']), done=E.get('done'), last=last)


def summarize(name):
    """Quick in-editor summary: time to first pickup by a bot, time to goal, path efficiency per bot."""
    path = os.path.join(unreal.Paths.project_saved_dir(), 'Experiments', name + '.json')
    d = json.load(open(path))
    rows = d['rows']
    out = {}
    for pi, p0 in enumerate(rows[0]['pawns']):
        n = p0['n']
        pts = [(r['t'], next(p for p in r['pawns'] if p['n'] == n)) for r in rows if 'pawns' in r and any(p['n'] == n for p in r['pawns'])]
        first_carry = next((t for t, p in pts if p['carry']), None)
        path_len = 0.0
        for (t1, a), (t2, b) in zip(pts, pts[1:]):
            if first_carry is not None and t2 > first_carry:
                break
            path_len += math.hypot(b['x'] - a['x'], b['y'] - a['y'])
        start = pts[0][1]
        straight = math.hypot(2500 - start['x'], 1250 - start['y'])
        out[n] = dict(start=(start['x'], start['y']), first_carry_t=first_carry, path_to_puck=round(path_len), straight=round(straight),
                      efficiency=round(straight / path_len, 3) if path_len > 0 else None)
    goal_t = next((r['t'] for r in rows if r.get('score') and (r['score'][0] + r['score'][1]) > 0), None)
    out['goal_t'] = goal_t
    return out
