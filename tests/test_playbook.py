#!/usr/bin/env python3
"""Structural checks for the coach-mode plays and the pure half of claude_playbook (no `unreal`).

    python3 tests/test_playbook.py

What it checks:

* every `Content/Playbook/*.json` is a well-formed play: unique phase ids, `next` targets that
  exist (or "end"), a `next` on every non-terminal phase, rule positions that belong to the play's
  formation, verbs from the engine's own list, `expect` entries with exactly one of `by` / `never`,
  well-formed `points` and no reference to a point that is not defined;
* every identifier in every condition is a sensor the ENGINE has. The vocabulary is parsed out of
  `Source/PoolSnorkeler/UwhPlaybook.cpp` (the `UwhPlaySensors()` / `UwhPlayVerbs()` tables) so the
  plays and the C++ cannot drift apart; when that file does not exist yet the list from
  docs/coach_mode.md is used instead and a warning is printed. The tokenizer is imported from
  `tests/test_coach_eval.py`, so both catalogues are read the same way;
* the pitch frame round-trips and pins the four corners (White (0,0) -> (1250, 500) ...);
* `run_spec_from_play` produces a valid docs/sim_harness.md run spec for every example play AND for
  every scenario of `tests/coach_eval/scenarios.json` through `scenario_to_play`, as judged by
  `claude_sim.validate_run_spec`.
"""
import json
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
PY = os.path.join(ROOT, 'Content', 'Python')
sys.path.insert(0, PY)
sys.path.insert(0, HERE)

import claude_playbook as PB      # noqa: E402
import claude_sim as S            # noqa: E402
import test_coach_eval as CE      # noqa: E402  (the tokenizer, so both catalogues read alike)

PLAYBOOK_DIR = os.path.join(ROOT, 'Content', 'Playbook')
PLAYBOOK_CPP = os.path.join(ROOT, 'Source', 'PoolSnorkeler', 'UwhPlaybook.cpp')

WARNINGS = []


# ---- vocabulary: the C++ tables first, docs/coach_mode.md only as a fallback -------------------
def vocabulary():
    """(sensors, verbs, landmarks) as sets, out of UwhPlaybook.cpp when it exists.

    The tables are C++ initialiser lists, so one regex per kind is enough and none of them can match
    anything else in the file: a sensor row is TEXT("path") followed by EUwhSensorType::, a verb row
    is EUwhPlayVerb::X followed by its TEXT("name")."""
    if os.path.exists(PLAYBOOK_CPP):
        src = open(PLAYBOOK_CPP, encoding='utf-8').read()
        sensors = set(re.findall(r'TEXT\("([^"]+)"\)\s*,\s*EUwhSensorType::', src))
        verbs = set(re.findall(r'EUwhPlayVerb::\w+\s*,\s*TEXT\("([^"]+)"\)', src))
        landmarks = set()
        m = re.search(r'UwhPlayLandmarks\s*\(\s*\)(.*?)\n\}', src, re.S)
        if m:
            landmarks = set(re.findall(r'TEXT\("([^"]+)"\)', m.group(1)))
        if sensors and verbs:
            return sensors, verbs, (landmarks or set(PB.LANDMARKS)), 'Source/PoolSnorkeler/UwhPlaybook.cpp'
        WARNINGS.append('UwhPlaybook.cpp parsed but the verb / sensor tables were not found; '
                        'using the docs/coach_mode.md list instead')
    else:
        WARNINGS.append('Source/PoolSnorkeler/UwhPlaybook.cpp does not exist yet; '
                        'using the docs/coach_mode.md vocabulary instead')
    return (set(CE.PLAN_SENSORS) | set(CE.PLAN_EXTENSIONS), set(PB.VERBS), set(PB.LANDMARKS),
            'docs/coach_mode.md (fallback)')


SENSORS, VERBS, LANDMARKS, VOCAB_SOURCE = vocabulary()

# A bare, dotless, call-less name on the right of == / != / is is a LITERAL (a phase id, a position,
# a carrier class), not a sensor - docs/coach_mode.md "Conditions". Strip those before tokenizing.
LITERAL_RHS = re.compile(r'(==|!=|\bis\s+not\b|\bis\b)\s+([A-Za-z_][A-Za-z_0-9]*)(?![\w.(])')


def identifiers(cond):
    """Sensor paths a condition reads, with player(X).y / opponent(X).y folded to me.y."""
    return CE.sensors_in(LITERAL_RHS.sub(r'\1 0', str(cond or '')))


def conditions_of(play):
    """(where, condition text) for every condition in a play."""
    out = []
    for ph in play.get('phases') or []:
        pid = ph.get('id')
        for pos, rules in (ph.get('rules') or {}).items():
            flat = []
            PB._walk_rules(rules, flat)
            for i, r in enumerate(flat):
                if isinstance(r, dict) and r.get('when'):
                    out.append(('phase %s / %s rule %d' % (pid, pos, i), r['when']))
        for t in ph.get('next') or []:
            if isinstance(t, dict) and t.get('when'):
                out.append(('phase %s next -> %s' % (pid, t.get('to')), t['when']))
    for x in play.get('expect') or []:
        for key in ('when', 'until', 'after'):
            if isinstance(x, dict) and x.get(key):
                out.append(('expect %s.%s' % (x.get('id'), key), x[key]))
    return out


def point_names(play):
    """Every `points` key a play refers to anywhere (so an undefined one can be reported)."""
    used = set()

    def visit(node):
        if isinstance(node, str):
            used.add(node)
        elif isinstance(node, dict):
            for k, v in node.items():
                if k == 'from' and isinstance(v, str):
                    used.add(v)
                elif k in ('at', 'hold', 'go_to', 'carry_to', 'face', 'dump', 'target'):
                    visit(v)
                elif isinstance(v, (dict, list)):
                    visit(v)
        elif isinstance(node, list):
            for v in node:
                visit(v)

    for ph in play.get('phases') or []:
        flat = []
        for rules in (ph.get('rules') or {}).values():
            PB._walk_rules(rules, flat)
        for r in flat:
            if isinstance(r, dict) and isinstance(r.get('do'), dict):
                visit(r['do'])
    for entry in ((play.get('setup') or {}).get('players') or {}).values():
        if isinstance(entry, dict) and 'at' in entry:
            visit(entry['at'])
    puck = (play.get('setup') or {}).get('puck')
    if isinstance(puck, str):
        used.add(puck)
    return used


# ---- tests -------------------------------------------------------------------------------------
def play_files():
    return sorted(os.path.join(PLAYBOOK_DIR, f) for f in os.listdir(PLAYBOOK_DIR) if f.endswith('.json'))


def test_examples_exist():
    files = play_files()
    names = [os.path.basename(f) for f in files]
    assert len(files) >= 5, names
    for wanted in ('wall-swing.json', 'corner-exit-45.json', 'strike-33-flick-right.json',
                   'two-on-one.json', 'formation-backs-deep.json'):
        assert wanted in names, (wanted, names)


def test_plays_are_structurally_sound():
    for path in play_files():
        play = PB.load_play(path)
        errs = PB.validate_local(play)
        assert not errs, (os.path.basename(path), errs)
        # The doc asks every example to carry the coach's sentence and at least three expectations.
        assert len(play['description']) >= 40, os.path.basename(path)
        assert len(play.get('expect') or []) >= 3, os.path.basename(path)
        for x in play['expect']:
            assert ('by' in x) != bool(x.get('never')), (path, x.get('id'))
            if x.get('never'):
                assert 'until' in x, (path, x.get('id'))
        # points: well formed, defined where used, and nothing defined that nobody uses
        points = play.get('points') or {}
        for key, p in points.items():
            assert isinstance(p, dict) and (('u' in p and 'v' in p) or 'from' in p), (path, key)
            if 'u' in p:
                assert 0.0 <= p['u'] <= 1.0 and 0.0 <= p['v'] <= 1.0, (path, key)
        used = point_names(play)
        for name in used:
            assert name in points or name in LANDMARKS or name in PB.POSITIONS, (path, name)
        unused = set(points) - used
        assert not unused, ('%s defines unused points' % os.path.basename(path), sorted(unused))


def test_play_conditions_use_the_engine_vocabulary():
    unknown = {}
    for path in play_files():
        play = PB.load_play(path)
        phase_ids = {ph.get('id') for ph in (play.get('phases') or [])} | {'end'}
        for where, cond in conditions_of(play):
            for tok in identifiers(cond):
                if tok in SENSORS or tok in LANDMARKS or tok in phase_ids:
                    continue
                unknown.setdefault(tok, []).append('%s: %s' % (os.path.basename(path), where))
    assert not unknown, unknown


def test_play_verbs_exist():
    for path in play_files():
        play = PB.load_play(path)
        for ph in play.get('phases') or []:
            flat = []
            for rules in (ph.get('rules') or {}).values():
                PB._walk_rules(rules, flat)
            for r in flat:
                if 'do' in r:
                    assert PB._verb_of(r['do']) in VERBS, (os.path.basename(path), ph.get('id'), r['do'])


def test_python_and_cpp_verb_lists_agree():
    # Only meaningful once UwhPlaybook.cpp exists; the fallback compares PB.VERBS with itself.
    assert set(PB.VERBS) == VERBS, (sorted(set(PB.VERBS) ^ VERBS), VOCAB_SOURCE)


def _cpp_formation_orders(path, table):
    """{formation name: [positions]} out of a C++ `{ EUwhFormation::F_x_y, ... }` table."""
    if not os.path.exists(path):
        return None
    src = open(path, encoding='utf-8').read()
    start = src.find(table)
    if start < 0:
        return None
    out = {}
    for m in re.finditer(r'EUwhFormation::F_([0-9_]+)\s*,', src[start:]):
        name = m.group(1).replace('_', '-')
        if name not in PB.FORMATION_ORDER:
            continue
        chunk = src[start + m.end():start + m.end() + 2000]
        stop = chunk.find('EUwhFormation::F_')
        positions = re.findall(r'EUwhPosition::([A-Z]{1,2})\b', chunk if stop < 0 else chunk[:stop])
        if len(positions) >= 6 and name not in out:
            out[name] = positions[:6]
    return out or None


def test_formation_orders_agree_everywhere():
    """The three copies of the dealing order - Python, UwhPlaybook.cpp and the AI's own slot table -
    have to name the same six positions in the same order, or a play's rules land on the wrong bot."""
    for path, table in ((os.path.join(ROOT, 'Source', 'PoolSnorkeler', 'UwhPlaybook.cpp'), 'UwhPlayFormationOrders'),
                        (os.path.join(ROOT, 'Source', 'PoolSnorkeler', 'SnorkelerAIController.cpp'), 'SnorkelerAiFormationTable'),
                        (os.path.join(ROOT, 'Source', 'PoolSnorkeler', 'SnorkelerAiFormationTable.h'), 'SnorkelerAiFormationTable')):
        orders = _cpp_formation_orders(path, table)
        if orders is None:
            WARNINGS.append('no %s table in %s; formation order not cross-checked'
                            % (table, os.path.basename(path)))
            continue
        for name, positions in orders.items():
            assert positions == PB.FORMATION_ORDER[name], (os.path.basename(path), name, positions)


def test_frame_corners_and_round_trip():
    assert PB.to_world(0, 0, 'White')[:2] == (1250.0, 500.0)
    assert PB.to_world(1, 1, 'White')[:2] == (3750.0, 2000.0)
    assert PB.to_world(0, 0, 'Black')[:2] == (3750.0, 2000.0)
    assert PB.to_world(1, 1, 'Black')[:2] == (1250.0, 500.0)
    # v is the ATTACKER's left -> right, so the two frames mirror in both axes.
    assert PB.to_world(0.5, 0.5, 'White')[:2] == PB.to_world(0.5, 0.5, 'Black')[:2] == (2500.0, 1250.0)
    for team in ('White', 'Black'):
        for x in (1250.0, 1700.0, 2500.0, 3300.0, 3750.0):
            for y in (500.0, 900.0, 1250.0, 1700.0, 2000.0):
                u, v = PB.to_uv(x, y, team)
                bx, by, bz = PB.to_world(u, v, team)
                assert abs(bx - x) < 1e-9 and abs(by - y) < 1e-9, (team, x, y, bx, by)
                assert bz == PB.FLOOR_Z
                assert -1e-9 <= u <= 1 + 1e-9 and -1e-9 <= v <= 1 + 1e-9, (team, x, y, u, v)
    assert PB.to_world(0.5, 0.5, 'White', z=PB.BOTTOM_Z)[2] == -260.0


def test_run_specs_from_example_plays():
    for path in play_files():
        play = PB.load_play(path)
        spec = PB.run_spec_from_play(play, team='White', seed=1234, name='t_' + play['name'].replace('-', '_'))
        errs = S.validate_run_spec(spec)
        assert not errs, (os.path.basename(path), errs)
        json.dumps(spec)
        assert spec['human'] == 'spectator' and spec['plays']['White'] is play
        assert spec['seed'] == 1234
        names = [b['skills']['Name'] for b in spec['bots']]
        assert names[0].startswith('A-') and names[:1] != names[1:2]
        assert sorted(names) == names, names            # the name sort IS the dealing order
        # Black for the same play is the mirror of White, position for position.
        black = PB.run_spec_from_play(play, team='Black', seed=1234, name='t_black')
        assert black['formations']['Black'] == spec['formations']['White']
        for a, b in zip(spec.get('place', []), black.get('place', [])):
            assert a['bot'] == b['bot'] and a['down'] == b['down'], (a, b)
            if 'x' not in a:                      # a depth-only row (no point): no coordinates at all
                assert 'x' not in b, (a, b)
                continue
            assert abs((5000.0 - a['x']) - b['x']) < 0.2 and abs((2500.0 - a['y']) - b['y']) < 0.2, (a, b)


def test_wall_swing_spec_details():
    play = PB.load_play(os.path.join(PLAYBOOK_DIR, 'wall-swing.json'))
    spec = PB.run_spec_from_play(play, team='White', name='wall_swing')
    assert spec['formations'] == {'White': '2-3-1', 'Black': '3-3'}
    assert [b['skills']['Name'] for b in spec['bots'][:6]] == ['A-LF', 'B-RF', 'C-LW', 'D-C', 'E-RW', 'F-FB']
    assert [b['team'] for b in spec['bots']] == ['White'] * 6 + ['Black'] * 6
    # kick-off line-up by position through the team frame: White LF at v 0.3 -> Y 950; the striker on the centre line
    assert abs(spec['bots'][0]['y'] - 950.0) < 0.05 and abs(spec['bots'][0]['y'] - PB.kickoff_wall_y('LF', 'White')) < 0.05
    assert abs(PB.kickoff_wall_y('CF', 'White') - 1250.0) < 0.05 and abs(PB.kickoff_wall_y('LF', 'Black') - 1550.0) < 0.05
    assert spec['bots'][0]['skills']['FlickDistance'] == 300.0 and spec['bots'][0]['skills']['ReactionMax'] == 0.01
    # RW carries: bot index 4 of our six, staged on the bottom at (u 0.32, v 0.85) with 90% breath.
    assert spec['carrier'] == 4
    rw = [p for p in spec['place'] if p['bot'] == 4][0]
    assert rw['down'] is True and rw['z'] == PB.BOTTOM_Z and rw['breath'] == 0.9 and rw['yaw'] == 0.0
    assert abs(rw['x'] - 2050.0) < 0.05 and abs(rw['y'] - 1775.0) < 0.05   # 1250 + 0.32*2500, 1250 + (0.85-0.5)*1500
    assert spec['puck'] == [2125.0, 1775.0]
    lf = [p for p in spec['place'] if p['bot'] == 0][0]
    assert lf['down'] is False and lf['z'] == PB.SURFACE_Z
    # their two staged defenders are placed in OUR frame, facing their own attack direction
    theirs = [p for p in spec['place'] if p['bot'] >= 6]
    assert len(theirs) == 2 and all(p['yaw'] == 180.0 for p in theirs)
    assert spec['opponents'] == 'passive' and spec['breath'] == 'generous' and spec['referees'] == 0
    assert 'kickoff' not in spec


def test_opponent_placements_are_in_our_frame():
    """A coach draws ONE pitch, so `setup.opponent_players` u/v is read in OUR frame.

    The evidence is the catalogue: 'two-on-one-attack' puts their FB at u 0.78 while our carrier is
    at 0.60, i.e. between us and the goal we attack ('their last back'), and 'swing-lateral' puts
    their LB at u 0.55 v 0.94, just ahead of our RW on the same wall. Mirrored into their own frame
    both land at the wrong end of the pool and on the wrong wall. FUwhPlayLoader::BuildRunSpec
    resolves them in our frame too; this test pins the semantics the catalogue was written with."""
    play = PB.load_play(os.path.join(PLAYBOOK_DIR, 'two-on-one.json'))
    spec = PB.run_spec_from_play(play, team='White', name='t2on1')
    their_bot = len([b for b in spec['bots'] if b['team'] == 'White'])
    fb = [p for p in spec['place'] if p['bot'] == their_bot][0]
    assert spec['bots'][their_bot]['skills']['Name'] == 'N-FB'
    assert abs(fb['x'] - (1250.0 + 0.78 * 2500.0)) < 0.05, fb    # 3200: on their side of our carrier
    assert fb['x'] > spec['puck'][0] and fb['yaw'] == 180.0, (fb, spec['puck'])
    # and for a Black play the whole picture mirrors, defender included
    black = PB.run_spec_from_play(play, team='Black', name='t2on1b')
    fbb = [p for p in black['place'] if p['bot'] == their_bot][0]
    assert abs(fbb['x'] - (5000.0 - fb['x'])) < 0.05 and fbb['yaw'] == 0.0


def test_kickoff_and_formation_only_plays():
    play = PB.load_play(os.path.join(PLAYBOOK_DIR, 'strike-33-flick-right.json'))
    spec = PB.run_spec_from_play(play, name='strike')
    assert spec['kickoff'] is True and 'place' not in spec and 'puck' not in spec and 'carrier' not in spec
    assert not S.validate_run_spec(spec)
    shape = PB.load_play(os.path.join(PLAYBOOK_DIR, 'formation-backs-deep.json'))
    assert shape['phases'] == [] and shape['formation_override']['base'] == '3-3'
    assert len(shape['expect']) == 3
    assert not S.validate_run_spec(PB.run_spec_from_play(shape, name='shape'))


def test_scenario_catalogue_runs_through_the_harness():
    scenarios = PB.load_scenarios()
    assert len(scenarios) >= 40
    for s in scenarios:
        play = PB.scenario_to_play(s)
        errs = PB.validate_local(play)
        assert not errs, (s['id'], errs)
        assert play['description'] == s['coach_instruction']
        assert [p['id'] for p in play['phases']] == ['run', 'end']
        assert play['phases'][1]['terminal'] is True
        assert ('formation' in play) == (s['formation'] != 'custom')
        for team in ('White', 'Black'):
            spec = PB.run_spec_from_play(play, team=team, seed=99, name=re.sub(r'[^A-Za-z0-9_]', '_', s['id']))
            errs = S.validate_run_spec(spec)
            assert not errs, (s['id'], team, errs)
            assert spec['plays'][team]['name'] == s['id']
            # every position the scenario staged is actually on the floor
            staged = [p for p in (s['setup'].get('players') or {}) if p != '*']
            if not s['setup'].get('kickoff'):
                placed = {b['skills']['Name'].split('-', 1)[1] for b in spec['bots']
                          if any(pl['bot'] == spec['bots'].index(b) for pl in spec.get('place', []))}
                for pos in staged:
                    if pos in [b['skills']['Name'].split('-', 1)[1] for b in spec['bots']]:
                        assert pos in placed, (s['id'], pos, sorted(placed))


def test_sim_play_preset():
    spec = S.play(77, 'wall-swing', team='White')
    assert not S.validate_run_spec(spec) and spec['seed'] == 77 and 'play' in S.PRESETS
    spec2 = S.play(78, 'wall-swing', team='White', seconds=12.0, referees=3)
    assert spec2['seconds'] == 12.0 and spec2['referees'] == 3
    # the batch builder accepts the preset like any other
    batch = S.make_batch('plays', [('wall_swing', lambda seed: S.play(seed, 'wall-swing'))], repeats=2, seed=2)
    assert [r['name'] for r in batch['runs']] == ['wall_swing_r0', 'wall_swing_r1']
    assert all('plays' in r for r in batch['runs'])


def test_validate_run_spec_coach_keys():
    good = S.play(1, 'wall-swing')
    assert not S.validate_run_spec(good)
    for key, bad, needle in (('opponents', 'friendly', 'opponents'), ('breath', 'shallow', 'breath'),
                             ('opponent_start', 'sideways', 'opponent_start')):
        spec = dict(good)
        spec[key] = bad
        errs = S.validate_run_spec(spec)
        assert len(errs) == 1 and needle in errs[0], (key, errs)
    spec = dict(good, plays={'Green': {}})
    assert any('White or Black' in e for e in S.validate_run_spec(spec))
    spec = dict(good, plays={'White': 'wall-swing.json'})
    assert any('file:' in e for e in S.validate_run_spec(spec))
    spec = dict(good, plays={'White': 'file:wall-swing.json'})
    assert not S.validate_run_spec(spec)
    # a spec with no coach keys at all is still valid (every one of them is optional)
    plain = S.kickoff(1)
    assert not S.validate_run_spec(plain) and 'plays' not in plain


def test_validate_local_catches_breakage():
    play = PB.load_play(os.path.join(PLAYBOOK_DIR, 'wall-swing.json'))
    broken = json.loads(json.dumps(play))
    broken['phases'][0]['next'][0]['to'] = 'nowhere'
    assert any('nowhere' in e for e in PB.validate_local(broken))
    broken = json.loads(json.dumps(play))
    broken['phases'][1]['id'] = 'drive'
    assert any('duplicate phase ids' in e for e in PB.validate_local(broken))
    broken = json.loads(json.dumps(play))
    broken['phases'][0]['rules']['CB'] = [{'do': 'default'}]      # CB is not a 2-3-1 position
    assert any('CB is not a position' in e for e in PB.validate_local(broken))
    broken = json.loads(json.dumps(play))
    broken['phases'][0]['rules']['RW'][0]['do'] = {'teleport_to': 'their_goal'}
    assert any('unknown verb' in e for e in PB.validate_local(broken))
    broken = json.loads(json.dumps(play))
    del broken['phases'][0]['next']
    assert any('no next' in e for e in PB.validate_local(broken))
    broken = json.loads(json.dumps(play))
    broken['expect'][0]['never'] = True                            # now has both by and never
    assert any('exactly one of by / never' in e for e in PB.validate_local(broken))


def test_play_metrics_of_a_scripted_run():
    """claude_metrics reads the coach-mode half of a run file (rows with play_phase, expect, status)."""
    import claude_metrics as M

    def pawn(n, team, state, x):
        return dict(n=n, team=team, ai=True, x=x, y=1250, z=-260, swim=2, breath=0.8, speed=100,
                    carry=0, state=state, detail='%s(drive/RW#0)' % state, pos='RW', blade=50.0,
                    rule=('drive/RW#0' if state == 'Scripted' else ''))

    rows = []
    for i in range(40):
        t = round(i / 10.0, 1)
        phase = 'drive' if t < 2.0 else ('swing' if t < 3.0 else 'finish')
        state = 'Scripted' if t < 3.0 else 'AttackGoal'
        rows.append(dict(t=t, puck=[2500, 1250, -298.5], carrier='A-RW', motion=1, score=[0, 0],
                         phase='Playing', play_phase={'white': phase, 'black': ''},
                         pawns=[pawn('A-RW', 'WHITE', state, 2480), pawn('N-LB', 'BLACK', 'Steal', 2600)]))
    run = dict(name='p', bots=[], formations={'White': '2-3-1', 'Black': '3-3'}, hz=30, sample_hz=10,
               sim_seconds=3.9, wall_seconds=0.3, rows=rows,
               expect=dict(white=[dict(id='swing-by-10', ok=True, at=2.0, text=''),
                                  dict(id='goal', ok=False, at=3.9, text=''),
                                  dict(id='pending', ok=None, at=-1, text='')],
                           black=[]),
               # the shape GetStatusJson really writes: both sides present, an unloaded side flagged
               play_status=dict(started=True, paused=False,
                                white=dict(loaded=True, phase='finish', t=3.9, ended=True),
                                black=dict(loaded=False, phase='', t=0.0, ended=False)))
    m = M.run_metrics(run)
    assert m['play_expect_total'] == 3 and m['play_expect_pass'] == 1
    assert m['play_completed'] == 1.0
    assert abs(m['play_scripted_frac'] - 30 / 80.0) < 1e-9, m['play_scripted_frac']
    assert m['play_phase_times']['white'] == {'drive': 0.0, 'swing': 2.0, 'finish': 3.0}
    assert 'black' not in m['play_phase_times']
    assert abs(m['white_state_Scripted'] - 0.75) < 1e-9     # 30 of A-RW's 40 samples
    json.dumps(m)
    # the batch tables pick the play metrics up only when a run has them
    batch = dict(name='b', runs=[('p', m)], groups={'p': [m]}, done=None)
    assert M.has_plays([batch])
    table = M.summary_table(batch)
    assert '| play_expect_pass | 1 |' in table, table
    plain = dict(name='b', runs=[('q', dict(steals=1))], groups={'q': [dict(steals=1)]}, done=None)
    assert not M.has_plays([plain]) and 'play_expect_pass' not in M.summary_table(plain)


def test_club_court_frame_and_run_spec():
    """claude_playbook.py supports court='club' (21x12 m) with standard as default, and writes 'court' into specs."""
    f_std = PB.frame('White')
    f_club = PB.frame('White', court='club')
    assert f_std['length'] == 2500.0 and f_std['width'] == 1500.0
    assert f_club['length'] == 2100.0 and f_club['width'] == 1200.0
    assert f_club['own_goal'] == (1450.0, 1250.0)
    assert PB.frame('Black', court='club')['own_goal'] == (3550.0, 1250.0)

    # Round-trip to_world / to_uv on club for both teams.
    for team in ('White', 'Black'):
        x, y, z = PB.to_world(0.25, 0.75, team, court='club')
        u, v = PB.to_uv(x, y, team, court='club')
        assert abs(u - 0.25) < 1e-9 and abs(v - 0.75) < 1e-9 and z == PB.FLOOR_Z
    # White (0, 0) = (1450, 650); (1, 1) = (3550, 1850).
    assert PB.to_world(0.0, 0.0, 'White', court='club')[:2] == (1450.0, 650.0)
    assert PB.to_world(1.0, 1.0, 'White', court='club')[:2] == (3550.0, 1850.0)

    # Shipped play with relative cm distances ('wall-swing') resolves on club using club length/width
    # and writes 'court': 'club' into the run spec.
    play = PB.load_play(os.path.join(PLAYBOOK_DIR, 'wall-swing.json'))
    spec_std = PB.run_spec_from_play(play, team='White', name='ws_std')
    spec_club = PB.run_spec_from_play(play, team='White', name='ws_club', court='club')
    assert spec_std['court'] == 'standard'
    assert spec_club['court'] == 'club'
    assert spec_club['puck'] != spec_std['puck']
    # All club placed swimmers & puck must lie inside the club arena (1414..3586, 650..1850).
    px, py = spec_club['puck']
    assert 1414.0 <= px <= 3586.0 and 650.0 <= py <= 1850.0, spec_club['puck']
    for row in spec_club.get('place', []):
        if 'x' in row and 'y' in row:
            assert 1414.0 <= row['x'] <= 3586.0 and 650.0 <= row['y'] <= 1850.0, row
    # Relative cm distance check: in wall-swing, a relative point with 'behind': 200 cm must be
    # exactly 200 cm behind its anchor in world coordinates on BOTH courts.
    rel_play = {
        'version': 1, 'name': 'rel-check', 'formation': '3-3',
        'setup': {
            'puck': {'u': 0.5, 'v': 0.5},
            'players': {
                'CF': {'at': {'u': 0.5, 'v': 0.5}, 'down': True},
                'CB': {'at': {'from': 'CF', 'behind': 200, 'side': 150}, 'down': True},
            },
        },
        'phases': [{'id': 'p0', 'rules': {}}],
    }
    rs_club = PB.run_spec_from_play(rel_play, team='White', court='club')
    by_bot = {r['bot']: r for r in rs_club['place']}
    cf_idx = next(i for i, b in enumerate(rs_club['bots']) if b['position'] == 'CF' and b['team'] == 'White')
    cb_idx = next(i for i, b in enumerate(rs_club['bots']) if b['position'] == 'CB' and b['team'] == 'White')
    assert abs((by_bot[cf_idx]['x'] - by_bot[cb_idx]['x']) - 200.0) < 0.2
    assert abs((by_bot[cb_idx]['y'] - by_bot[cf_idx]['y']) - 150.0) < 0.2


def main():
    tests = [v for k, v in sorted(globals().items()) if k.startswith('test_') and callable(v)]
    print('vocabulary from %s: %d sensors, %d verbs, %d landmarks'
          % (VOCAB_SOURCE, len(SENSORS), len(VERBS), len(LANDMARKS)))
    for w in WARNINGS:
        print('WARNING: %s' % w)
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
    return 1 if failed else 0


if __name__ == '__main__':
    sys.exit(main())
