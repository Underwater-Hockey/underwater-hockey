#!/usr/bin/env python3
"""Checks for the coach-instruction converter (docs/coach_mode.md M3, `Scripts/coach_convert.py`).

    python3 tests/test_coach_convert.py

Pure Python, no engine and no API key: the model is the offline `MockProvider` and the headless run
step is replaced by a fake runner that builds a run file out of `Content/Playbook` plays and
hand-made rows (`play_phase`, `carrier`, `score`), which is then scored by the REAL report builder in
`claude_playbook.run_report`. What it covers:

* the assembled prompt names every verb and every sensor of the vocabulary source, and carries all
  five example plays with their coach sentences;
* the mock provider returns a play that passes both validators;
* a play that fails validation triggers a fix round and the loop recovers;
* a failed expectation triggers revisions and the loop stops at `--max-revisions`;
* `--eval` over three scenarios produces the pass-rate table and the JSON report, judged with the
  catalogue's own expectations rather than the model's;
* the `file` provider verifies an existing play and never revises;
* `python3 Scripts/coach_schema.py --dump` produces a schema that validates every example play
  (skipped, with a message, when pydantic is not importable in this interpreter).
"""
import copy
import json
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
sys.path.insert(0, os.path.join(ROOT, 'Content', 'Python'))
sys.path.insert(0, os.path.join(ROOT, 'Scripts'))

import claude_playbook as PB       # noqa: E402
import coach_convert as CC         # noqa: E402
import coach_schema as CS          # noqa: E402

VOCAB = CC.load_vocabulary()
SYSTEM = CC.build_system_prompt(VOCAB)
NOTES = []


# ---- fakes ---------------------------------------------------------------------------------
def _pawn(name, team, pos, x, y, carry=0, rule=''):
    return dict(n=name, team=team, ai=True, x=x, y=y, z=-260, swim=2, breath=0.9, speed=100,
                carry=carry, state='Scripted', detail='Scripted(%s)' % (rule or 'drive'), pos=pos,
                rule=rule, blade=40.0)


def fake_run_file(play, team='White', ok=True, seconds=6.0, hz=10.0):
    """A run file in the shape docs/sim_harness.md describes, for a play we already know."""
    positions = PB._positions_of(play)[:6]
    names = ['%s-%s' % (PB.OUR_LETTERS[i], p) for i, p in enumerate(positions)]
    phases = [ph.get('id') for ph in (play.get('phases') or []) if isinstance(ph, dict)] or ['run']
    rows = []
    n = int(seconds * hz)
    for i in range(n):
        t = round(i / hz, 2)
        phase = phases[min(int(t), len(phases) - 1)]
        carrier = names[0] if t < 2.0 else (names[-1] if ok else '')
        pawns = [_pawn(nm, 'WHITE' if team == 'White' else 'BLACK', positions[j],
                       2000 + 20 * j + 5 * i, 1000 + 30 * j, carry=1 if nm == carrier else 0,
                       rule='%s/%s#0' % (phase, positions[j]))
                 for j, nm in enumerate(names)]
        pawns.append(_pawn('N-CB', 'BLACK' if team == 'White' else 'WHITE', 'CB', 3000, 1300))
        rows.append(dict(t=t, puck=[2200 + 5 * i, 1250, -298.5], carrier=carrier, motion=1,
                         score=[1, 0] if (ok and t > seconds - 1.0) else [0, 0], phase='Playing',
                         play_phase={team.lower(): phase, PB.other_team(team).lower(): ''},
                         pawns=pawns))
    verdicts = []
    for i, x in enumerate(play.get('expect') or []):
        passed = ok or i == 0        # a failing run still meets the first expectation
        verdicts.append(dict(id=x.get('id'), ok=passed, at=(1.0 + i) if passed else -1,
                             text=x.get('text', '')))
    return dict(name=(play.get('name') or 'play') + '_r0', bots=[], hz=30, sample_hz=int(hz),
                sim_seconds=seconds, wall_seconds=0.4, rows=rows,
                expect={team.lower(): verdicts, PB.other_team(team).lower(): []},
                play_status={team.lower(): dict(loaded=True, phase=phases[-1], t=seconds, ended=True)})


class FakeRunner(object):
    """Stands in for the headless run: records every call and returns a canned, scored report."""

    def __init__(self, ok=False):
        self.ok = ok
        self.calls = []

    def __call__(self, play, team='White', **kw):
        self.calls.append(copy.deepcopy(play))
        run = fake_run_file(play, team=team, ok=self.ok)
        report = PB.run_report(run, team=team, play=play)
        report['run_path'] = '<fake>'
        return report


class _Patch(object):
    """`with _Patch(runner):` swaps coach_convert.run_play for the fake and puts it back."""

    def __init__(self, runner):
        self.runner = runner

    def __enter__(self):
        self.saved = CC.run_play
        CC.run_play = self.runner
        return self.runner

    def __exit__(self, *exc):
        CC.run_play = self.saved
        return False


def _mock(script=None):
    return CC.MockProvider(script=script)


def _convert(instruction, provider, **kw):
    kw.setdefault('run', False)
    return CC.convert(instruction, provider, VOCAB, SYSTEM, **kw)


# ---- tests ---------------------------------------------------------------------------------
def test_vocabulary_source_is_the_engine():
    assert VOCAB.get('source'), VOCAB
    assert not VOCAB.get('warning'), VOCAB['warning']
    assert len(CC.verb_names(VOCAB)) >= 16, CC.verb_names(VOCAB)
    assert set(PB.VERBS) <= set(CC.verb_names(VOCAB))
    # the me.* family is mirrored as player(POS).* / opponent(POS).*, as DumpVocabulary does
    paths = set(CC.sensor_paths(VOCAB))
    assert 'me.carrying' in paths and 'player.carrying' in paths and 'opponent.carrying' in paths


def test_vocabulary_json_is_preferred_over_the_cpp_when_it_exists():
    """The engine writes Saved/Playbook/vocabulary.json at every headless boot (SimHarness); the
    prompt must use it in preference to parsing the C++."""
    import tempfile
    handle, path = tempfile.mkstemp(suffix='.json')
    os.close(handle)
    try:
        with open(path, 'w') as f:
            json.dump(dict(verbs=[dict(name='go_to', params='point', note='swim there')],
                           sensors=[dict(path='me.carrying', type='bool', args=0, scope='botonly',
                                         note='I have it')],
                           landmarks=['their_goal'], positions=['LF'],
                           point_forms=[], frame={}), f)
        vocab = CC.load_vocabulary(path)
        assert vocab['source'].endswith(os.path.basename(path)), vocab['source']
        assert CC.verb_names(vocab) == ['go_to'] and CC.sensor_paths(vocab) == ['me.carrying']
        assert vocab['formations'], 'the formation orders are filled in when the dump has none'
        prompt = CC.build_system_prompt(vocab)
        assert '`go_to`' in prompt and '`carry_to`' not in prompt.split('## Vocabulary')[1].split('##')[0]
        # and a play using a verb that dump does not list is rejected
        assert CC.validate_play(PB.load_play('wall-swing'), vocab), 'the narrowed vocabulary let it through'
    finally:
        os.remove(path)


def test_prompt_contains_the_whole_vocabulary_and_every_example():
    for verb in CC.verb_names(VOCAB):
        assert '`%s`' % verb in SYSTEM, verb
    for sensor in CC.sensor_paths(VOCAB):
        assert '`%s`' % sensor in SYSTEM, sensor
    for landmark in VOCAB['landmarks']:
        assert '`%s`' % landmark in SYSTEM, landmark
    for name in CC.EXAMPLE_PLAYS:
        play = PB.load_play(name)
        assert 'Example: %s' % name in SYSTEM, name
        assert play['description'][:60] in SYSTEM, name       # the coach sentence precedes the JSON
        assert '"%s"' % play['name'] in SYSTEM, name
    # the frame, the output contract and the rules survived the insertion
    assert CC.INSERT_MARKER not in SYSTEM
    assert '"questions"' in SYSTEM and 'u` runs' in SYSTEM and 'Rules you follow' in SYSTEM
    for word in ('swing', 'curl', 'back-pick', 'pinch', 'advantage puck', 'penalty shot'):
        assert word in SYSTEM.lower(), word


def test_examples_and_catalogue_pass_the_converter_validation():
    for name in CC.EXAMPLE_PLAYS:
        assert CC.validate_play(PB.load_play(name), VOCAB) == [], name
    for scenario in PB.load_scenarios():
        play = PB.scenario_to_play(scenario)
        assert CC.validate_play(play, VOCAB) == [], (scenario['id'], CC.validate_play(play, VOCAB))


def test_validation_catches_a_bad_verb_and_a_bad_sensor():
    play = copy.deepcopy(PB.load_play('wall-swing'))
    play['phases'][0]['rules']['RW'][0]['do'] = {'teleport_to': 'wallLane'}
    play['phases'][0]['rules']['RW'][0]['when'] = 'me.breth < 0.2'
    errs = CC.validate_play(play, VOCAB)
    assert any('teleport_to' in e for e in errs), errs
    assert any('me.breth' in e for e in errs), errs


def test_mock_provider_picks_by_keyword_and_returns_a_valid_play():
    assert CC.MockProvider.pick('swing it across to the far wing') == 'wall-swing'
    assert CC.MockProvider.pick('work the corner') == 'corner-exit-45'
    assert CC.MockProvider.pick('a 2-on-1 in the offensive third') == 'two-on-one'
    assert CC.MockProvider.pick('off the strike, flick it right') == 'strike-33-flick-right'
    assert CC.MockProvider.pick('sit deeper at the back') == 'formation-backs-deep'
    state = _convert('swing it across to the far wing', _mock())
    assert state['ok'] and not state['errors'], state['errors']
    assert state['play']['name'] == 'wall-swing'
    assert state['assumptions'] and state['questions'] == []


def test_validation_errors_trigger_a_fix_round():
    bad = copy.deepcopy(PB.load_play('wall-swing'))
    bad['phases'][0]['rules']['RW'][0]['do'] = 'teleport'          # not a verb
    del bad['phases'][1]['next']                                   # and not terminal either
    good = PB.load_play('wall-swing')
    provider = _mock(script=[dict(play=bad, questions=[], assumptions=[]),
                             dict(play=good, questions=[], assumptions=['fixed'])])
    state = _convert('swing it', provider)
    assert state['fix_rounds'] == 1, state
    assert state['errors'] == [] and state['ok'], state['errors']
    assert provider.calls == 2

    # and a provider that never fixes it stops after --max-fix-rounds and reports the errors
    stubborn = _mock(script=[dict(play=bad, questions=[], assumptions=[])])
    state = _convert('swing it', stubborn, max_fix_rounds=2)
    assert state['fix_rounds'] == 2 and state['errors'] and not state['ok']
    assert stubborn.calls == 3


def test_questions_block_before_the_run():
    play = PB.load_play('wall-swing')
    provider = _mock(script=[dict(play=play, questions=['which wall?'], assumptions=[])])
    runner = FakeRunner(ok=True)
    with _Patch(runner):
        state = CC.convert('drive the wall', provider, VOCAB, SYSTEM, run=True)
        assert state['blocked'] and not runner.calls, state
        again = CC.convert('drive the wall', _mock(script=[dict(play=play, questions=['which wall?'],
                                                                assumptions=[])]),
                           VOCAB, SYSTEM, run=True, ignore_questions=True)
        assert not again['blocked'] and runner.calls, again


def test_a_passing_run_ends_the_loop_with_no_revision():
    runner = FakeRunner(ok=True)
    with _Patch(runner):
        state = CC.convert('swing it across', _mock(), VOCAB, SYSTEM, run=True)
    assert state['ok'] and state['revisions'] == 0, state
    assert len(runner.calls) == 1
    assert state['verdicts'] and all(v['ok'] for v in state['verdicts'])


def test_a_failed_expectation_revises_and_stops_at_three():
    runner = FakeRunner(ok=False)
    provider = _mock()
    with _Patch(runner):
        state = CC.convert('swing it across', provider, VOCAB, SYSTEM, run=True, max_revisions=3)
    assert not state['ok'], state
    assert state['revisions'] == 3, state['revisions']
    assert len(runner.calls) == 4, len(runner.calls)         # first run + one per revision
    assert provider.calls == 4                               # first conversion + three revisions
    assert len(state['history']) == 4
    failed = [v for v in state['verdicts'] if not v['ok']]
    assert failed, state['verdicts']
    # the report the model is re-asked with names the failure, the phase timeline and the players
    text = state['report']['text']
    assert 'Expectations met' in text and 'Phase timeline' in text
    assert failed[0]['id'] in text and 'u ' in text


def test_revision_carries_the_previous_play_and_the_report_into_the_prompt():
    seen = []

    class Recorder(CC.MockProvider):
        def complete(self, system, user, ctx):
            seen.append(user)
            return CC.MockProvider.complete(self, system, user, ctx)

    with _Patch(FakeRunner(ok=False)):
        CC.convert('swing it across', Recorder(), VOCAB, SYSTEM, run=True, max_revisions=1)
    assert len(seen) == 2, len(seen)
    assert 'The coach says' in seen[0] and 'did not do what the coach asked' not in seen[0]
    assert 'The play you produced last time' in seen[1]
    assert 'did not do what the coach asked' in seen[1]
    assert 'Phase timeline' in seen[1]


def test_file_provider_verifies_an_existing_play_and_never_revises():
    path = os.path.join(ROOT, 'Content', 'Playbook', 'two-on-one.json')
    provider = CC.FileProvider(path)
    assert provider.can_revise is False
    runner = FakeRunner(ok=False)
    with _Patch(runner):
        state = CC.convert('verify this', provider, VOCAB, SYSTEM, run=True, max_revisions=3)
    assert state['play']['name'] == 'two-on-one'
    assert state['revisions'] == 0 and len(runner.calls) == 1 and provider.calls == 1
    assert not state['ok'] and state['verdicts']


def test_expect_override_is_what_the_run_is_judged_by():
    """--eval hands the catalogue's own expectations to the run, not the model's."""
    scenario = [s for s in PB.load_scenarios() if s['id'] == 'two-on-one-attack'][0]
    runner = FakeRunner(ok=True)
    with _Patch(runner):
        state = CC.convert(scenario['coach_instruction'], _mock(), VOCAB, SYSTEM, run=True,
                           expect_override=scenario['expect'])
    assert runner.calls, 'the run never happened'
    ran = runner.calls[0]
    assert [x['id'] for x in ran['expect']] == [x['id'] for x in scenario['expect']]
    assert [v['id'] for v in state['verdicts']] == [x['id'] for x in scenario['expect']]
    # the play we keep is still the model's own (only the staged copy carries the catalogue's list)
    assert [x['id'] for x in state['play']['expect']] != [x['id'] for x in scenario['expect']]


def test_eval_mode_produces_a_table_and_a_json_report():
    args = CC.build_parser().parse_args(['--eval', '--provider', 'mock', '--scenarios',
                                         'wall-drive-right-33,swing-lateral,corner-exit-45',
                                         '--max-revisions', '1'])
    provider = CC.MockProvider()
    lines = []
    with _Patch(FakeRunner(ok=False)):
        result = CC.run_eval(args, provider, VOCAB, SYSTEM, log=lines.append)
    assert len(result['rows']) == 3, result['rows']
    assert [r['id'] for r in result['rows']] == ['wall-drive-right-33', 'swing-lateral', 'corner-exit-45']
    table = result['table']
    assert 'scenario' in table and 'met' in table and 'status' in table
    assert 'expectations met' in table
    for r in result['rows']:
        assert r['status'] in ('pass', 'fail', 'invalid', 'error'), r
        assert r['revisions'] == 1, r                 # --max-revisions 1, and the fake always fails
    assert os.path.exists(result['path'])
    with open(result['path']) as f:
        saved = json.load(f)
    assert saved['provider'] == 'mock' and len(saved['details']) == 3
    assert saved['rows'] == result['rows'] and saved['table'] == table
    assert saved['details'][0]['play'] and saved['details'][0]['report']
    # every scenario was judged by ITS OWN expectations
    for row, scenario_id in zip(saved['details'], [r['id'] for r in result['rows']]):
        wanted = [s for s in PB.load_scenarios() if s['id'] == scenario_id][0]['expect']
        assert [v['id'] for v in row['verdicts']] == [x['id'] for x in wanted], row['scenario']
    assert any('wall-drive-right-33' in ln for ln in lines)


def test_consistency_report_needs_every_run():
    """A play checked over seeds x clocks passes an expectation only when every run met it."""
    import coach_matrix as MX
    def run(seed, clock, goal_ok):
        verdicts = [dict(id='pass', ok=True, at=2.0, text='RF takes it'),
                    dict(id='goal', ok=goal_ok, at=9.0 if goal_ok else 12.0, text='we score')]
        return dict(group='p', seed=seed, clock=clock, ok=goal_ok, verdicts=verdicts, text='report %d %s' % (seed, clock))
    rep = MX.consistency_report([run(7, '30', True), run(8, '30', True), run(7, '60j', False)])
    assert not rep['ok'] and rep['passed'] == 1 and rep['total'] == 2, rep
    by = dict((v['id'], v) for v in rep['verdicts'])
    assert by['pass']['ok'] and by['pass']['met'] == 3 and by['pass']['runs'] == 3
    assert not by['goal']['ok'] and by['goal']['met'] == 2
    assert 'met in 2 of 3 runs' in rep['text'] and 'seed 7, clock 60j' in rep['text'], rep['text']
    assert MX.consistency_report([run(7, '30', True), run(8, '60j', True)])['ok']
    assert not MX.consistency_report([])['ok']
    assert MX.parse_clocks('30,60j,120j') == [('30', 30.0, 0.0), ('60j', 60.0, MX.JITTER), ('120j', 120.0, MX.JITTER)]
    assert MX.seeds_for({'setup': {'seed': 5}}, 3) == [5, 6, 7] and MX.seeds_for({}, [1, 9]) == [1, 9]


def test_related_conversions_are_offered_to_the_model_and_never_its_own_answer():
    scenario = [s for s in PB.load_scenarios() if s['id'] == 'wall-switch-left-33'][0]
    related = CC.related_conversions(scenario['coach_instruction'], limit=2)
    assert related, 'no reference conversions on disk to retrieve'
    assert all(sid != 'x' for sid, _ in related)
    mine = CC.related_conversions(scenario['coach_instruction'], limit=2, exclude=scenario['id'])
    assert all(sid != scenario['id'] for sid, _ in mine), mine
    user = CC.build_user_message('drive the wall', related=related[:1])
    assert 'A verified conversion of a similar instruction' in user
    assert related[0][1]['name'] in user
    assert 'do not copy it' in user
    # an instruction with nothing in common retrieves nothing
    assert CC.related_conversions('') == []


def test_reference_provider_finds_the_conversion_by_instruction():
    provider = CC.ReferenceProvider()
    scenario = PB.load_scenarios()[0]
    path = provider.path_for(scenario['coach_instruction'])
    assert path and path.endswith(scenario['id'] + '.json'), path
    assert provider.path_for('something no coach said') is None
    if os.path.exists(path):
        got = provider.complete(SYSTEM, '', dict(instruction=scenario['coach_instruction']))
        assert got['play']['name'] == scenario['id']
        assert CC.validate_play(got['play'], VOCAB) == []
    else:
        NOTES.append('no reference conversion on disk for %s yet' % scenario['id'])


def test_reference_conversions_carry_the_catalogue_expectations_verbatim():
    """tests/coach_eval/plays/<id>.json is judged by the catalogue, so it may add expectations but
    must keep every one of the catalogue's unchanged, and it must validate."""
    found = 0
    for scenario in PB.load_scenarios():
        path = os.path.join(CC.REFERENCE_DIR, scenario['id'] + '.json')
        if not os.path.exists(path):
            continue
        found += 1
        play = PB.load_play(path)
        assert play.get('name') == scenario['id'], path
        mine = dict((x.get('id'), x) for x in play.get('expect') or [])
        for x in scenario['expect']:
            assert mine.get(x['id']) == x, '%s: expectation %s differs from the catalogue' % (path, x['id'])
        assert CC.validate_play(play, VOCAB) == [], (path, CC.validate_play(play, VOCAB))
    NOTES.append('%d reference conversion(s) checked against the catalogue' % found)


def test_selection_helpers():
    scenarios = PB.load_scenarios()
    assert len(CC.select_scenarios(scenarios, limit=4)) == 4
    assert [s['id'] for s in CC.select_scenarios(scenarios, ids='swing-deep,equal-puck')] == \
        ['swing-deep', 'equal-puck']
    assert all(s['category'] == 'strike' for s in CC.select_scenarios(scenarios, category='strike'))


def test_run_report_reads_a_real_run_file_when_one_is_around():
    """The report builder against the run the M1 batch actually wrote, if it is still on disk."""
    path = os.path.join(ROOT, 'Saved', 'Experiments', 'sim', 'm1_plays', 'wall_swing_r0.json')
    if not os.path.exists(path):
        NOTES.append('no Saved/Experiments/sim/m1_plays run on disk; report builder checked on fakes only')
        return
    with open(path) as f:
        run = json.load(f)
    report = PB.run_report(run, 'White', PB.load_play('wall-swing'))
    assert report['ok'] and report['passed'] == report['total'] == 4, report['verdicts']
    assert report['timeline'][0]['phase'] == 'drive'
    assert any(e['kind'] == 'pass' for e in report['events']), report['events']
    assert any(e['kind'] == 'goal' for e in report['events']), report['events']
    assert report['score'] == [1, 0]


def test_cli_end_to_end_with_the_mock_and_no_run():
    out = os.path.join(ROOT, 'Saved', 'Playbook', 'converted', 'test_cli.json')
    if os.path.exists(out):
        os.remove(out)
    rc = CC.main(['--provider', 'mock', '-i', 'Take it round the corner and out at 45 degrees',
                  '--no-run', '--out', out])
    assert rc == 0, rc
    with open(out) as f:
        play = json.load(f)
    assert play['name'] == 'corner-exit-45'
    assert CC.validate_play(play, VOCAB) == []


def test_python39_gate_for_the_live_provider():
    """On this machine (Python 3.9) --provider claude must say so and exit 2, not traceback."""
    if sys.version_info >= CC.MIN_PYTHON_FOR_SDK:
        NOTES.append('interpreter is >= %d.%d, so the --provider claude gate was not exercised'
                     % CC.MIN_PYTHON_FOR_SDK)
        return
    stderr, sys.stderr = sys.stderr, open(os.devnull, 'w')       # the message is the point, not the noise
    try:
        rc = CC.main(['--provider', 'claude', '-i', 'anything', '--no-run'])
    finally:
        sys.stderr.close()
        sys.stderr = stderr
    assert rc == 2, rc


def test_schema_dump_validates_every_example_play():
    if not CS.available():
        NOTES.append('pydantic is not importable here, so the schema was not re-dumped; '
                     'the checked-in docs/coach_play.schema.json was only structurally checked')
        path = os.path.join(ROOT, 'docs', 'coach_play.schema.json')
        assert os.path.exists(path), 'docs/coach_play.schema.json is missing'
        with open(path) as f:
            schema = json.load(f)
        assert schema.get('$defs', {}).get('Play'), sorted(schema)
        assert 'play' in schema.get('properties', {}) and 'questions' in schema['properties']
        return
    script = os.path.join(ROOT, 'Scripts', 'coach_schema.py')
    subprocess.check_call([sys.executable, script, '--dump'])
    for name in os.listdir(os.path.join(ROOT, 'Content', 'Playbook')):
        if not name.endswith('.json'):
            continue
        play = PB.load_play(os.path.join(ROOT, 'Content', 'Playbook', name))
        assert CS.validate_play_dict(play) == [], (name, CS.validate_play_dict(play))


def test_schema_helpers_work_without_pydantic():
    play = PB.load_play('wall-swing')
    assert CS.play_to_dict(play) == play
    assert CS.play_to_dict(json.dumps(play)) == play
    got = CS.response_to_dict(dict(play=play, questions=['q'], assumptions=[]))
    assert got['play'] == play and got['questions'] == ['q'] and got['assumptions'] == []
    assert CS.response_to_dict(play)['play'] == play        # a bare play is accepted too


def main():
    tests = [v for k, v in sorted(globals().items()) if k.startswith('test_') and callable(v)]
    print('vocabulary from %s: %d verbs, %d sensors; prompt %d chars'
          % (VOCAB.get('source'), len(VOCAB.get('verbs') or []), len(VOCAB.get('sensors') or []),
             len(SYSTEM)))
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
    for note in NOTES:
        print('note: %s' % note)
    print('%d/%d passed' % (len(tests) - failed, len(tests)))
    return 1 if failed else 0


if __name__ == '__main__':
    sys.exit(main())
