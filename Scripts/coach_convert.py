#!/usr/bin/env python3
"""Coach instruction -> playbook JSON converter (docs/coach_mode.md "Part 3: the converter", M3).

Plain CPython, run from the repo root. `anthropic` and `pydantic` are imported lazily, so
`--provider mock`, `--provider file` and `--help` work on a bare Python 3 with no packages at all;
only `--provider claude` needs the SDK (and Python 3.10+).

    # a real conversion (needs `pip install anthropic pydantic` and ANTHROPIC_API_KEY / ant auth login)
    python3 Scripts/coach_convert.py -i "RW drives the right wall; when they stack it, swing to LW"

    # the same loop with no model: an offline stand-in that picks an example play by keyword
    python3 Scripts/coach_convert.py --provider mock -i "swing it across" --no-run

    # verify a play somebody (or a Claude Code session) already wrote
    python3 Scripts/coach_convert.py --provider file --play Content/Playbook/wall-swing.json \
        -i "drive the right wall and swing it" --config Development

    # the eval catalogue: convert every coach_instruction, judge with the catalogue's own `expect`
    python3 Scripts/coach_convert.py --eval --limit 5 --provider mock

The pipeline, once per conversion:

    prompt (static prefix: frame + vocabulary + glossary + the five example plays + the rules;
            dynamic suffix: the coach's text, team, roster, formation, and on a revision the
            previous play plus the validation errors or the failure report)
      -> provider -> {"play": ..., "questions": [...], "assumptions": [...]}
      -> structural validation (claude_playbook.validate_local + the vocabulary check)
         -> errors? re-ask, at most --max-fix-rounds (2) times
      -> headless run (claude_playbook.convert_check -> claude_sim, or a warm -SimServe process)
      -> expectation verdicts + a compact failure report
         -> any failure? re-ask with the play and the report, at most --max-revisions (3) times
      -> write the play and print the verdicts, questions, assumptions, revisions and token usage.

The report builder lives in `Content/Python/claude_playbook.py` (`run_report` / `convert_check`) so
the editor-side Phase A path and this CLI score a run the same way.
"""
import argparse
import copy
import datetime
import json
import os
import re
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
for _p in (os.path.join(ROOT, 'Content', 'Python'), HERE):
    if _p not in sys.path:
        sys.path.insert(0, _p)

import claude_playbook as PB        # noqa: E402
import claude_sim as S              # noqa: E402

PROMPT_DIR = os.path.join(HERE, 'coach_prompt')
PLAYBOOK_DIR = os.path.join(ROOT, 'Content', 'Playbook')
PLAYBOOK_CPP = os.path.join(ROOT, 'Source', 'PoolSnorkeler', 'UwhPlaybook.cpp')
VOCAB_JSON = os.path.join(ROOT, 'Saved', 'Playbook', 'vocabulary.json')
OUT_DIR = os.path.join(ROOT, 'Saved', 'Playbook', 'converted')
EVAL_DIR = os.path.join(ROOT, 'Saved', 'Playbook', 'eval')
REFERENCE_DIR = os.path.join(ROOT, 'tests', 'coach_eval', 'plays')
INSERT_MARKER = '<!-- INSERT: vocabulary, glossary, examples -->'

# The five few-shot plays, in the order docs/coach_mode.md lists them.
EXAMPLE_PLAYS = ('wall-swing', 'corner-exit-45', 'strike-33-flick-right', 'two-on-one',
                 'formation-backs-deep')

MODEL = 'claude-opus-5'
MAX_TOKENS = 16000
MIN_PYTHON_FOR_SDK = (3, 10)

# Only used when neither Saved/Playbook/vocabulary.json nor UwhPlaybook.cpp can be read (a source
# checkout without the engine half); docs/coach_mode.md "Conditions" plus its eval-set additions.
FALLBACK_SENSORS = (
    'phase', 't_in_phase', 't_in_play', 'manual', 'threat', 'teammates_down', 'pass_count',
    'possession_fraction', 'teammates_count', 'formation_override.positions',
    'opponents_within', 'teammates_within', 'backs_within', 'lane_clear', 'any_teammate_between',
    'me.carrying', 'me.down', 'me.surfaced', 'me.breath', 'me.speed', 'me.u', 'me.v',
    'me.at', 'me.dist_to', 'me.stalled',
    'puck.loose', 'puck.moving', 'puck.carrier', 'puck.u', 'puck.v', 'puck.at', 'puck.dist_to',
    'puck.middle_fraction', 'puck.u_delta_abs', 'puck.v_delta_abs',
    'event.goal', 'event.goal_against', 'event.pass_sent', 'event.pass_received', 'event.steal',
    'event.turnover', 'event.puck_loose',
)


# ==== vocabulary =================================================================================
def _cpp_vocabulary(src):
    """(verbs, sensors, landmarks, positions) out of the C++ tables, the way tests/test_playbook.py
    reads them: one regex per table, none of which can match anything else in the file."""
    q = r'"((?:[^"\\]|\\.)*)"'
    verbs = [dict(name=m[0], params=m[1].replace('\\"', '"'), note=m[2].replace('\\"', '"'))
             for m in re.findall(r'EUwhPlayVerb::\w+\s*,\s*TEXT\(' + q + r'\)\s*,\s*TEXT\(' + q +
                                 r'\)\s*,\s*TEXT\(' + q + r'\)', src, re.S)]
    sensors = [dict(path=m[0], type=m[1].lower(), args=int(m[2]), scope=m[3].lower(),
                    note=m[4].replace('\\"', '"'))
               for m in re.findall(r'TEXT\("([^"]+)"\)\s*,\s*EUwhSensorType::(\w+)\s*,\s*(-?\d+)\s*,'
                                   r'\s*EUwhSensorScope::(\w+)\s*,\s*TEXT\(' + q + r'\)', src, re.S)]
    landmarks, positions = [], []
    m = re.search(r'UwhPlayLandmarks\s*\(\s*\)(.*?)\n\}', src, re.S)
    if m:
        landmarks = re.findall(r'TEXT\("([^"]+)"\)', m.group(1))
    m = re.search(r'UwhPlayPositionNames\s*\(\s*\)(.*?)\n\}', src, re.S)
    if m:
        positions = re.findall(r'TEXT\("([^"]+)"\)', m.group(1))
    return verbs, sensors, landmarks, positions


def _expand_me_sensors(sensors):
    """Mirror DumpVocabulary: every me.* sensor also exists as player(POS).* and opponent(POS).*."""
    out = list(sensors)
    for s in sensors:
        path = s.get('path', '')
        if not path.startswith('me.'):
            continue
        tail = path[3:]
        args = s.get('args', 0)
        args = -1 if args < 0 else args + 1
        for family, whose in (('player', 'OUR'), ('opponent', 'THEIR')):
            out.append(dict(path='%s.%s' % (family, tail), type=s.get('type'), args=args, scope='any',
                            note='%s(POS).%s: the same as me.%s for one of %s positions.'
                                 % (family, tail, tail, whose)))
    return out


def load_vocabulary(path=None, cpp=None):
    """The engine's own vocabulary: `Saved/Playbook/vocabulary.json` when the harness has written it
    (`FUwhPlayLoader::DumpVocabulary` at headless boot), else parsed straight out of
    `Source/PoolSnorkeler/UwhPlaybook.cpp`, else the docs list with a warning. The prompt is built
    from whatever this returns, so it can never name a verb the engine lacks."""
    path = path or VOCAB_JSON
    if os.path.exists(path):
        with open(path, 'r', encoding='utf-8') as f:
            vocab = json.load(f)
        vocab['source'] = os.path.relpath(path, ROOT)
        vocab.setdefault('formations', [dict(name=k, order=v) for k, v in sorted(PB.FORMATION_ORDER.items())])
        return vocab

    cpp = cpp or PLAYBOOK_CPP
    if os.path.exists(cpp):
        with open(cpp, 'r', encoding='utf-8') as f:
            src = f.read()
        verbs, sensors, landmarks, positions = _cpp_vocabulary(src)
        if verbs and sensors:
            return dict(verbs=verbs, sensors=_expand_me_sensors(sensors),
                        landmarks=landmarks or list(PB.LANDMARKS),
                        positions=positions or list(PB.POSITIONS),
                        formations=[dict(name=k, order=v) for k, v in sorted(PB.FORMATION_ORDER.items())],
                        source=os.path.relpath(cpp, ROOT), warning='')

    sensors = [dict(path=p, type='', args=0, scope='any', note='') for p in FALLBACK_SENSORS]
    return dict(verbs=[dict(name=v, params='', note='') for v in PB.VERBS],
                sensors=_expand_me_sensors(sensors), landmarks=list(PB.LANDMARKS),
                positions=list(PB.POSITIONS),
                formations=[dict(name=k, order=v) for k, v in sorted(PB.FORMATION_ORDER.items())],
                source='docs/coach_mode.md (fallback)',
                warning='neither %s nor %s could be read; using the documented vocabulary'
                        % (os.path.relpath(path, ROOT), os.path.relpath(cpp, ROOT)))


def verb_names(vocab):
    return [v.get('name') for v in vocab.get('verbs') or [] if v.get('name')]


def sensor_paths(vocab):
    return [s.get('path') for s in vocab.get('sensors') or [] if s.get('path')]


# ==== prompt =====================================================================================
def vocabulary_markdown(vocab):
    """The vocabulary section of the prompt, generated from the engine's tables."""
    out = ['## Vocabulary (generated from %s - this is the whole surface area)' % vocab.get('source', '?'), '']
    out.append('### Verbs (`do`)')
    out.append('')
    out.append('| verb | parameters | what it does |')
    out.append('|---|---|---|')
    for v in vocab.get('verbs') or []:
        out.append('| `%s` | %s | %s |' % (v.get('name'), v.get('params') or '-', v.get('note') or ''))
    out.append('')
    out.append('### Sensors (the `when` / `next` / `expect` expression language)')
    out.append('')
    out.append('Grammar: `or` / `and` / `not`, comparisons `< <= > >= == != is / is not`, numbers,')
    out.append('calls `name(arg, ...)`, parentheses. `puck.carrier` compares with `me`, `teammate`,')
    out.append('`opponent`, `none` or a bare position name. `me.*` needs a bot, so it is not allowed in')
    out.append('a phase `next` or in an `expect`: name the position there (`player(LW).carrying`).')
    out.append('Sensors marked `expectonly` are run aggregates and only work inside `expect`.')
    out.append('')
    out.append('| sensor | type | args | where | notes |')
    out.append('|---|---|---|---|---|')
    for s in vocab.get('sensors') or []:
        args = s.get('args', 0)
        out.append('| `%s` | %s | %s | %s | %s |'
                   % (s.get('path'), s.get('type') or '', '0 or 1' if args == -1 else args,
                      s.get('scope') or 'any', (s.get('note') or '').replace('|', '\\|')))
    out.append('')
    out.append('### Landmarks')
    out.append('')
    out.append(', '.join('`%s`' % l for l in vocab.get('landmarks') or []))
    out.append('')
    out.append('### Positions and the formations that field them')
    out.append('')
    out.append('All positions: ' + ', '.join('`%s`' % p for p in vocab.get('positions') or []))
    out.append('')
    for f in vocab.get('formations') or []:
        out.append('* **%s**: %s (in dealing order - a shorter roster takes the first N)'
                   % (f.get('name'), ', '.join('`%s`' % p for p in f.get('order') or [])))
    out.append('')
    setup = vocab.get('setup')
    if isinstance(setup, dict):
        out.append('### `setup`')
        out.append('')
        for k in ('keys', 'player_keys', 'opponents', 'breath', 'opponent_start'):
            if setup.get(k):
                out.append('* `%s`: %s' % (k, setup[k]))
        out.append('')
    return '\n'.join(out)


def examples_markdown(names=None, directory=None):
    """The five few-shot plays, each under the coach sentence it came from (its `description`)."""
    directory = directory or PLAYBOOK_DIR
    out = ['## Worked examples', '',
           'Each is a real, tested play from `Content/Playbook/`, under the coach sentence it came',
           'from. Match this level of detail, no more.', '']
    for name in (names or EXAMPLE_PLAYS):
        path = os.path.join(directory, name + '.json')
        if not os.path.exists(path):
            continue
        with open(path, 'r', encoding='utf-8') as f:
            play = json.load(f)
        out.append('### Example: %s' % name)
        out.append('')
        out.append('Coach: "%s"' % (play.get('description') or '').strip())
        out.append('')
        out.append('```json')
        out.append(json.dumps(play, indent=1, sort_keys=False))
        out.append('```')
        out.append('')
    return '\n'.join(out)


def _read(path):
    with open(path, 'r', encoding='utf-8') as f:
        return f.read()


def build_system_prompt(vocab=None, prompt_dir=None, example_names=None):
    """The static (cacheable) prefix: frame + vocabulary + glossary + examples + rules."""
    prompt_dir = prompt_dir or PROMPT_DIR
    vocab = vocab if vocab is not None else load_vocabulary()
    frame = _read(os.path.join(prompt_dir, 'system.md'))
    glossary = _read(os.path.join(prompt_dir, 'glossary.md'))
    middle = '\n\n'.join([vocabulary_markdown(vocab), glossary, examples_markdown(example_names)])
    if INSERT_MARKER in frame:
        return frame.replace(INSERT_MARKER, middle)
    return frame + '\n\n' + middle


STOPWORDS = frozenset('the a an and or to of on in at for with it is his her their they them we our us this that'
                     ' then when as by from up down out into over off go goes get gets keep keeps so'.split())


def _words(text):
    return set(w for w in re.findall(r'[a-z0-9-]+', (text or '').lower()) if len(w) > 2 and w not in STOPWORDS)


def related_conversions(instruction, limit=2, directory=None, exclude=None):
    """The verified reference conversions whose own coach instruction is closest to this one, by shared
    words - the play that already works for "drive the wall and swing it" is the most useful thing a
    converter can be shown when the coach asks for something of the same shape. Skips `exclude` (the
    scenario being converted, so an eval never sees its own answer). Empty when none are on disk."""
    directory = directory or REFERENCE_DIR
    wanted = _words(instruction)
    if not wanted:
        return []
    scored = []
    for scenario in PB.load_scenarios():
        if exclude and scenario['id'] == exclude:
            continue
        path = os.path.join(directory, scenario['id'] + '.json')
        if not os.path.exists(path):
            continue
        theirs = _words(scenario.get('coach_instruction'))
        overlap = len(wanted & theirs)
        if not overlap:
            continue
        # Jaccard, so a long instruction does not win on length alone.
        scored.append((overlap / float(len(wanted | theirs)), scenario['id'], path))
    scored.sort(reverse=True)
    out = []
    for _, sid, path in scored[:int(limit)]:
        try:
            out.append((sid, PB.load_play(path)))
        except Exception:
            continue
    return out


def build_user_message(instruction, team='White', roster=6, formation='3-3', seconds=None,
                       previous=None, errors=None, report=None, note=None, related=None):
    """The dynamic suffix: the coach's words and the context, plus a revision's evidence."""
    out = ['## This conversion', '',
           'Team running the play: **%s** (it attacks u = 1).' % PB._team(team),
           'Roster size: **%d** players.' % int(roster),
           'Formation currently in force: **%s**.' % formation]
    if seconds:
        out.append('Intended play length: about %g s.' % float(seconds))
    if note:
        out.append(note)
    out += ['', '### The coach says', '', instruction.strip(), '']
    for sid, play in (related or []):
        out += ['', '### A verified conversion of a similar instruction (%s), for shape only - do not copy it' % sid,
                '', '```json', json.dumps(play, indent=1), '```', '']
    if previous is not None:
        out += ['### The play you produced last time', '', '```json',
                json.dumps(previous, indent=1), '```', '']
    if errors:
        out += ['### It did not validate. Fix every one of these and return the whole object again.',
                '']
        out += ['* ' + e for e in errors]
        out.append('')
    if report:
        out += ['### It ran in the simulator and did not do what the coach asked', '',
                'Verdicts and trace below. Work out WHY from the trace (a wrong side, a transition',
                'that never fires, a receiver out of pass range, a phase that ends too early, a',
                'player who is never told to do the thing the expectation checks), fix the cause and',
                'return the whole object again.', '', '```', report.strip(), '```', '']
    out += ['Return the JSON object: `{"play": ..., "questions": [...], "assumptions": [...]}`.']
    return '\n'.join(out)


# ==== validation =================================================================================
TOKEN = re.compile(r'[A-Za-z_][A-Za-z_0-9]*(?:\.[A-Za-z_][A-Za-z_0-9]*)*')
# A bare, dotless, call-less name to the right of == / != / is is a LITERAL (a phase id, a position,
# a carrier class), not a sensor - the same rule tests/test_playbook.py applies.
LITERAL_RHS = re.compile(r'(==|!=|\bis\s+not\b|\bis\b)\s+([A-Za-z_][A-Za-z_0-9]*)(?![\w.(])')
CONDITION_KEYWORDS = {'and', 'or', 'not', 'is', 'me', 'teammate', 'opponent', 'none', 'true', 'false'}


def identifiers(cond):
    """Sensor paths a condition reads, `player(LW).x` / `opponent(FB).x` folded to `player.x`."""
    text = LITERAL_RHS.sub(r'\1 0', str(cond or ''))
    text = re.sub(r'\b(player|opponent)\(\s*([A-Za-z]{1,2})\s*\)\.', r'\1.', text)
    out = set()
    for tok in TOKEN.findall(text):
        if tok in CONDITION_KEYWORDS or re.match(r'^[0-9]+$', tok):
            continue
        out.add(tok)
    return out


def _conditions_of(play):
    """(where, condition) for every condition in a play."""
    out = []
    for ph in play.get('phases') or []:
        if not isinstance(ph, dict):
            continue
        pid = ph.get('id')
        for pos, rules in (ph.get('rules') or {}).items():
            flat = []
            PB._walk_rules(rules if isinstance(rules, list) else [], flat)
            for i, r in enumerate(flat):
                if isinstance(r, dict) and r.get('when'):
                    out.append(('phase %s / %s rule %d' % (pid, pos, i), r['when']))
        for t in ph.get('next') or []:
            if isinstance(t, dict) and t.get('when') and t['when'] != 'manual':
                out.append(('phase %s next -> %s' % (pid, t.get('to')), t['when']))
    for x in play.get('expect') or []:
        if not isinstance(x, dict):
            continue
        for key in ('when', 'until', 'after'):
            if x.get(key):
                out.append(('expect %s.%s' % (x.get('id'), key), x[key]))
    return out


def _point_names(play):
    """Every bare name a play uses where a point is expected (so an undefined one is reported)."""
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
        if not isinstance(ph, dict):
            continue
        flat = []
        for rules in (ph.get('rules') or {}).values():
            PB._walk_rules(rules if isinstance(rules, list) else [], flat)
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


def validate_vocabulary(play, vocab):
    """Verbs, sensors, landmarks and named points checked against the engine's own tables."""
    errs = []
    verbs = set(verb_names(vocab))
    sensors = set(sensor_paths(vocab))
    landmarks = set(vocab.get('landmarks') or [])
    positions = set(vocab.get('positions') or PB.POSITIONS)
    points = set((play.get('points') or {}).keys())
    phase_ids = {ph.get('id') for ph in (play.get('phases') or []) if isinstance(ph, dict)} | {'end'}

    for ph in play.get('phases') or []:
        if not isinstance(ph, dict):
            continue
        for pos, rules in (ph.get('rules') or {}).items():
            flat = []
            PB._walk_rules(rules if isinstance(rules, list) else [], flat)
            for i, r in enumerate(flat):
                if isinstance(r, dict) and 'do' in r:
                    verb = PB._verb_of(r['do'])
                    if verb not in verbs:
                        errs.append('phase %s / %s rule %d: unknown verb %r (verbs: %s)'
                                    % (ph.get('id'), pos, i, verb, ', '.join(sorted(verbs))))

    for where, cond in _conditions_of(play):
        for tok in identifiers(cond):
            if tok in sensors or tok in landmarks or tok in positions or tok in points or tok in phase_ids:
                continue
            errs.append('%s: unknown sensor or name %r in %r' % (where, tok, cond))

    for name in _point_names(play):
        if name in points or name in landmarks or name in positions:
            continue
        if name in ('away_from_threat', 'nearest'):
            continue
        errs.append('point %r is neither a key of "points" nor a landmark nor a position' % name)
    return errs


def validate_play(play, vocab):
    """Structural + vocabulary errors, the two checks that run before a play is worth a sim run."""
    if not isinstance(play, dict):
        return ['the provider did not return a play object']
    return list(PB.validate_local(play)) + validate_vocabulary(play, vocab)


# ==== the run step (module level so tests can replace it) =======================================
def run_play(play, team='White', seed=None, serve_dir=None, name=None, config='Development',
             timeout=300.0, seconds=None, seeds=3, clocks='30,60j'):
    """Headless verification of one play. A play only counts as working when it meets its
    expectations EVERY time, so by default it runs on `seeds` seeds (the play's setup.seed, or `seed`,
    and the next ones) at each of `clocks` (the harness's fixed 30 Hz step and a jittered 60 Hz phone
    clock, which is what coach mode in the app runs on), all on one warm headless server
    (Scripts/coach_matrix.py). The dict is claude_playbook.run_report's shape with every expectation
    judged over all runs. `seeds=1, clocks='30'` is the old single run."""
    import coach_matrix as MX
    staged = copy.deepcopy(play)
    if seconds is not None:
        staged.setdefault('setup', {})['seconds'] = float(seconds)
    if name:
        staged['name'] = name
    count = int(seeds or 1)
    seed_list = count
    if seed is not None:
        seed_list = [int(seed) + i for i in range(count)]
    try:
        results = MX.run_matrix([('converted', staged)], seed_list, clocks or '30', team=team, config=config,
                                directory=serve_dir, timeout=timeout)
    except (RuntimeError, SystemExit) as e:
        return dict(ok=False, error=str(e), verdicts=[], failed=[], passed=0, total=0,
                    text='the headless run failed: %s' % e)
    report = MX.consistency_report(results, staged)
    report['matrix'] = results.stamp
    return report


# ==== providers ==================================================================================
class Provider(object):
    """A source of `{play, questions, assumptions}`. `complete` is called for the first conversion
    and for every fix / revision, with the whole context already in `user`."""
    name = 'provider'
    can_revise = True

    def __init__(self):
        self.calls = 0
        self.usage = dict(input_tokens=0, output_tokens=0, cache_read_input_tokens=0,
                          cache_creation_input_tokens=0)

    def complete(self, system, user, ctx):
        raise NotImplementedError


class MockProvider(Provider):
    """Deterministic offline stand-in: picks one of the example plays by keyword, so the whole loop
    (validate -> run -> revise) can be exercised with no API key. A revision returns the same play,
    which is what makes the loop terminate at --max-revisions."""
    name = 'mock'

    KEYWORDS = (('two on one', 'two-on-one'), ('2-on-1', 'two-on-one'), ('2 on 1', 'two-on-one'),
                ('corner', 'corner-exit-45'), ('swing', 'wall-swing'), ('wall', 'wall-swing'),
                ('strike', 'strike-33-flick-right'), ('kick', 'strike-33-flick-right'),
                ('kick-off', 'strike-33-flick-right'))
    DEFAULT = 'formation-backs-deep'

    def __init__(self, script=None, directory=None):
        Provider.__init__(self)
        self.script = list(script or [])      # tests hand it an exact sequence of responses
        self.directory = directory or PLAYBOOK_DIR

    @classmethod
    def pick(cls, instruction):
        text = (instruction or '').lower()
        for key, play in cls.KEYWORDS:
            if key in text:
                return play
        return cls.DEFAULT

    def complete(self, system, user, ctx):
        self.calls += 1
        if self.script:
            item = self.script.pop(0) if len(self.script) > 1 else self.script[0]
            return _normalise_response(copy.deepcopy(item))
        name = self.pick(ctx.get('instruction'))
        with open(os.path.join(self.directory, name + '.json'), 'r') as f:
            play = json.load(f)
        return dict(play=play, questions=[],
                    assumptions=['mock provider: returned the example play %r for this instruction'
                                 % name],
                    usage=None)


class FileProvider(Provider):
    """No model at all: verify a play that already exists (hand-written, or written by a Claude Code
    session running .claude/skills/coach-play). The loop validates it, runs it and reports; it cannot
    revise, so the human does that and runs the command again."""
    name = 'file'
    can_revise = False

    def __init__(self, path):
        Provider.__init__(self)
        self.path = path

    def complete(self, system, user, ctx):
        self.calls += 1
        play = PB.load_play(self.path)
        return dict(play=play, questions=[],
                    assumptions=['play read from %s (no model was called)' % self.path], usage=None)


class ReferenceProvider(Provider):
    """No model: the verified reference conversion of a catalogue instruction, from
    tests/coach_eval/plays/<scenario id>.json, found by matching the instruction text. It is what
    `--eval --provider reference` scores, so the whole catalogue runs through the real pipeline
    (validate, stage, the seeds x clocks check, the catalogue's own expectations) on this machine with
    no key; and it is the bar a live model's conversions are compared against. It cannot revise."""
    name = 'reference'
    can_revise = False

    def __init__(self, directory=None):
        Provider.__init__(self)
        self.directory = directory or REFERENCE_DIR
        self.by_instruction = dict((sc.get('coach_instruction', '').strip(), sc['id'])
                                   for sc in PB.load_scenarios())

    def path_for(self, instruction):
        sid = self.by_instruction.get((instruction or '').strip())
        return os.path.join(self.directory, sid + '.json') if sid else None

    def complete(self, system, user, ctx):
        self.calls += 1
        path = self.path_for(ctx.get('instruction'))
        if not path or not os.path.exists(path):
            return dict(play=None, questions=[], assumptions=['no reference conversion for this instruction'],
                        usage=None)
        return dict(play=PB.load_play(path), questions=[],
                    assumptions=['reference conversion %s (no model was called)' % os.path.relpath(path, ROOT)],
                    usage=None)


class ClaudeProvider(Provider):
    """The real call: `client.messages.parse(..., output_format=PlayResponse)` on claude-opus-5,
    adaptive thinking (the model's default), the static prefix cached with `cache_control`."""
    name = 'claude'

    def __init__(self, model=MODEL, max_tokens=MAX_TOKENS, effort=None, timeout=600.0, retries=2):
        Provider.__init__(self)
        if sys.version_info < MIN_PYTHON_FOR_SDK:
            raise RuntimeError('--provider claude needs Python %d.%d or newer (this is %d.%d); use '
                               '--provider mock or --provider file here'
                               % (MIN_PYTHON_FOR_SDK + sys.version_info[:2]))
        try:
            import anthropic
        except ImportError:
            raise RuntimeError('--provider claude needs the SDK: pip install anthropic pydantic')
        import coach_schema
        self.anthropic = anthropic
        self.schema = coach_schema
        self.model = model
        self.max_tokens = int(max_tokens)
        self.effort = effort
        self.retries = int(retries)
        self.client = anthropic.Anthropic(timeout=float(timeout))

    def _kwargs(self, system, user):
        kw = dict(model=self.model, max_tokens=self.max_tokens,
                  system=[dict(type='text', text=system, cache_control=dict(type='ephemeral'))],
                  messages=[dict(role='user', content=user)],
                  output_format=self.schema.response_model())
        if self.effort:
            kw['output_config'] = dict(effort=self.effort)
        return kw

    def complete(self, system, user, ctx):
        self.calls += 1
        attempt = 0
        while True:
            try:
                response = self.client.messages.parse(**self._kwargs(system, user))
                break
            except self.anthropic.RateLimitError as e:
                wait = 60.0
                try:
                    wait = float(e.response.headers.get('retry-after', '60'))
                except Exception:
                    pass
                if attempt >= self.retries:
                    raise RuntimeError('rate limited by the API and out of retries; try again in '
                                       '%.0f s' % wait)
                attempt += 1
                sys.stderr.write('[coach] rate limited, retrying in %.0f s\n' % wait)
                time.sleep(min(wait, 120.0))
            except self.anthropic.APIConnectionError as e:
                if attempt >= self.retries:
                    raise RuntimeError('cannot reach the Claude API (%s); check the network' % e)
                attempt += 1
                time.sleep(2.0 * attempt)
            except self.anthropic.APIStatusError as e:
                status = getattr(e, 'status_code', 0)
                if status >= 500 and attempt < self.retries:
                    attempt += 1
                    time.sleep(2.0 * attempt)
                    continue
                if status == 401:
                    raise RuntimeError('the API rejected the credentials: set ANTHROPIC_API_KEY or '
                                       'run `ant auth login`')
                raise RuntimeError('the API returned %s: %s' % (status, getattr(e, 'message', e)))

        usage = getattr(response, 'usage', None)
        if usage is not None:
            for key in self.usage:
                self.usage[key] += int(getattr(usage, key, 0) or 0)
        parsed = getattr(response, 'parsed_output', None)
        if parsed is None:
            raise RuntimeError('the model returned no parsed output (stop reason %s); try again'
                               % getattr(response, 'stop_reason', '?'))
        data = self.schema.response_to_dict(parsed)
        data['usage'] = dict(self.usage)
        data['request_id'] = getattr(response, '_request_id', None)
        return data


def _normalise_response(data):
    """Whatever a provider returned -> `{play, questions, assumptions, usage}` of plain data."""
    if data is None:
        return dict(play=None, questions=[], assumptions=[], usage=None)
    if not isinstance(data, dict) or 'play' not in data:
        data = dict(play=data, questions=[], assumptions=[])
    return dict(play=data.get('play'), questions=list(data.get('questions') or []),
                assumptions=list(data.get('assumptions') or []), usage=data.get('usage'))


def make_provider(args):
    if args.provider == 'mock':
        return MockProvider()
    if args.provider == 'reference':
        return ReferenceProvider()
    if args.provider == 'file':
        if not args.play:
            raise SystemExit('--provider file needs --play <path to a play json>')
        return FileProvider(args.play)
    return ClaudeProvider(model=args.model, max_tokens=args.max_tokens, effort=args.effort)


# ==== the loop ===================================================================================
def convert(instruction, provider, vocab, system, team='White', roster=6, formation='3-3',
            seconds=None, max_fix_rounds=2, max_revisions=3, run=True, expect_override=None,
            setup_override=None, ignore_questions=False, run_kwargs=None, log=None,
            related_examples=2, exclude_reference=None):
    """Convert one instruction, validating and (optionally) verifying it headlessly.

    Returns `{play, questions, assumptions, errors, report, verdicts, revisions, fix_rounds,
    calls, usage, ok, blocked}`. `expect_override` / `setup_override` replace those blocks of the
    produced play before every run (the eval catalogue judging a play with its own expectations)."""
    log = log or (lambda *a: None)
    run_kwargs = dict(run_kwargs or {})
    ctx = dict(instruction=instruction, team=team, roster=roster, formation=formation)
    state = dict(revisions=0, fix_rounds=0, errors=[], report=None, verdicts=[], questions=[],
                 assumptions=[], play=None, ok=False, blocked=False, history=[])

    related = related_conversions(instruction, limit=related_examples, exclude=exclude_reference)

    def ask(**kw):
        user = build_user_message(instruction, team=team, roster=roster, formation=formation,
                                  seconds=seconds, related=related, **kw)
        data = _normalise_response(provider.complete(system, user, ctx))
        state['questions'] = data['questions']
        state['assumptions'] = data['assumptions']
        if data.get('usage'):
            state['usage'] = data['usage']
        return data['play']

    play = ask()

    def settle(play):
        """Validate, and re-ask up to max_fix_rounds times. Returns (play, errors)."""
        for _ in range(int(max_fix_rounds) + 1):
            errors = validate_play(play, vocab)
            if not errors:
                return play, []
            if state['fix_rounds'] >= int(max_fix_rounds) or not provider.can_revise:
                return play, errors
            state['fix_rounds'] += 1
            log('  validation failed (%d error(s)); fix round %d' % (len(errors), state['fix_rounds']))
            for e in errors[:6]:
                log('    - %s' % e)
            play = ask(previous=play, errors=errors)
        return play, validate_play(play, vocab)

    play, errors = settle(play)
    state.update(play=play, errors=errors)
    if errors:
        log('  still %d validation error(s) after %d fix round(s)' % (len(errors), state['fix_rounds']))
        return state
    if state['questions'] and not ignore_questions:
        state['blocked'] = True
        log('  %d question(s) for the coach; stopping before the run' % len(state['questions']))
        return state
    if not run:
        state['ok'] = True
        return state

    while True:
        staged = copy.deepcopy(play)
        if expect_override is not None:
            staged['expect'] = copy.deepcopy(expect_override)
        if setup_override is not None:
            staged['setup'] = copy.deepcopy(setup_override)
        report = run_play(staged, team=team, **run_kwargs)
        state['report'] = report
        state['verdicts'] = report.get('verdicts') or []
        state['history'].append(dict(revision=state['revisions'], passed=report.get('passed'),
                                     total=report.get('total'), error=report.get('error')))
        log('  run: %s of %s expectations met%s'
            % (report.get('passed'), report.get('total'),
               ' (%s)' % report['error'] if report.get('error') else ''))
        if report.get('ok') and not report.get('error'):
            state.update(play=play, ok=True)
            return state
        if state['revisions'] >= int(max_revisions) or not provider.can_revise:
            state.update(play=play, ok=False)
            return state
        state['revisions'] += 1
        log('  revision %d' % state['revisions'])
        last_valid = play
        play = ask(previous=play, report=report.get('text') or report.get('error') or '')
        play, errors = settle(play)
        if errors:
            # A revision that does not validate is discarded, not written: the coach gets the last
            # play that validated and ran, with the failed revision's errors in the summary.
            log('  revision %d did not validate; keeping the previous play' % state['revisions'])
            state.update(play=last_valid, errors=[], ok=False, revision_errors=errors)
            return state
        state.update(play=play, errors=errors)


# ==== output =====================================================================================
def _stamp():
    return datetime.datetime.now().strftime('%Y%m%d-%H%M%S')


def write_play(play, out=None, name=None):
    path = out or os.path.join(OUT_DIR, PB._safe_name(name or play.get('name') or 'play') + '.json')
    d = os.path.dirname(path)
    if d and not os.path.isdir(d):
        os.makedirs(d)
    with open(path, 'w') as f:
        json.dump(play, f, indent=2, sort_keys=False)
        f.write('\n')
    return path


def summarise(state, path=None, provider=None, out=print):
    play = state.get('play') or {}
    out('')
    out('play: %s (%s)' % (play.get('name', '?'), play.get('description', '')[:90]))
    if path:
        out('written to %s' % path)
    verdicts = state.get('verdicts') or []
    if verdicts:
        met = len([v for v in verdicts if v.get('ok')])
        report = state.get('report') or {}
        runs = ' on every one of %d runs' % report['runs'] if report.get('runs') else ''
        out('expectations: %d of %d met%s' % (met, len(verdicts), runs))
        for v in verdicts:
            at = '' if v.get('at') in (None, -1) else ' by %.1f s' % float(v['at'])
            rate = ' (%d/%d runs)' % (v['met'], v['runs']) if v.get('runs') else ''
            out('  %-4s %-18s%s%s %s' % ('PASS' if v.get('ok') else 'FAIL', v.get('id'), at, rate,
                                         v.get('text') or ''))
    elif state.get('report') and state['report'].get('error'):
        out('run error: %s' % state['report']['error'])
    for e in state.get('errors') or []:
        out('  validation: %s' % e)
    for q in state.get('questions') or []:
        out('  QUESTION: %s' % q)
    for a in state.get('assumptions') or []:
        out('  assumption: %s' % a)
    out('revisions used: %d of the allowance; fix rounds: %d; model calls: %d'
        % (state.get('revisions', 0), state.get('fix_rounds', 0),
           getattr(provider, 'calls', 0) if provider else 0))
    usage = state.get('usage') or (getattr(provider, 'usage', None) if provider else None)
    if usage and any(usage.values()):
        out('tokens: in %d (cache read %d, cache write %d), out %d'
            % (usage.get('input_tokens', 0), usage.get('cache_read_input_tokens', 0),
               usage.get('cache_creation_input_tokens', 0), usage.get('output_tokens', 0)))
    return state


# ==== eval mode ==================================================================================
def select_scenarios(scenarios, ids=None, limit=None, category=None):
    out = list(scenarios)
    if ids:
        wanted = [i.strip() for i in ids.split(',') if i.strip()]
        index = dict((s['id'], s) for s in out)
        out = [index[i] for i in wanted if i in index]
    if category:
        out = [s for s in out if s.get('category') == category]
    if limit:
        out = out[:int(limit)]
    return out


def eval_rows_table(rows):
    """The pass-rate table: one line per scenario / repeat plus the totals."""
    head = '%-34s %5s %5s %4s %2s %2s  %s' % ('scenario', 'met', 'total', 'rev', 'q', 'a', 'status')
    lines = [head, '-' * len(head)]
    met_total = exp_total = full = 0
    for r in rows:
        lines.append('%-34s %5s %5s %4d %2d %2d  %s'
                     % (r['id'][:34], r['met'], r['total'], r['revisions'], len(r['questions']),
                        len(r['assumptions']), r['status']))
        met_total += int(r['met'] or 0)
        exp_total += int(r['total'] or 0)
        full += 1 if r['status'] == 'pass' else 0
    lines.append('-' * len(head))
    lines.append('%d of %d runs met every expectation; %d of %d expectations met'
                 % (full, len(rows), met_total, exp_total))
    return '\n'.join(lines)


def run_eval(args, provider, vocab, system, log=print):
    scenarios = select_scenarios(PB.load_scenarios(), args.scenarios, args.limit, args.category)
    if not scenarios:
        raise SystemExit('no scenarios matched')
    rows, details = [], []
    for scenario in scenarios:
        for rep in range(int(args.repeats)):
            sid = scenario['id'] if args.repeats == 1 else '%s#%d' % (scenario['id'], rep)
            log('[%s] %s' % (sid, scenario.get('name', '')))
            setup = scenario.get('setup') or {}
            roster = len(setup.get('roster') or []) or 6
            formation = scenario.get('formation') if scenario.get('formation') in PB.FORMATIONS else '3-3'
            state = convert(scenario['coach_instruction'], provider, vocab, system,
                            team=args.team, roster=roster, formation=formation,
                            seconds=setup.get('seconds'),
                            max_fix_rounds=args.max_fix_rounds, max_revisions=args.max_revisions,
                            run=not args.no_run,
                            expect_override=scenario.get('expect'),
                            setup_override=setup if args.eval_setup else None,
                            ignore_questions=True, exclude_reference=scenario['id'],
                            run_kwargs=dict(seed=(args.seed + rep) if args.seed is not None else None,
                                            serve_dir=args.serve_dir, config=args.config, timeout=args.timeout,
                                            name='eval_' + PB._safe_name(scenario['id']),
                                            seeds=args.seeds, clocks=args.clocks),
                            log=lambda m: log('  ' + m) if args.verbose else None)
            verdicts = state.get('verdicts') or []
            met = len([v for v in verdicts if v.get('ok')])
            total = len(verdicts) or len(scenario.get('expect') or [])
            status = ('error' if (state.get('report') or {}).get('error')
                      else 'invalid' if state.get('errors')
                      else 'converted' if args.no_run
                      else 'pass' if met and met == total else 'fail')
            rows.append(dict(id=sid, met=met, total=total, revisions=state.get('revisions', 0),
                             fix_rounds=state.get('fix_rounds', 0),
                             questions=state.get('questions') or [],
                             assumptions=state.get('assumptions') or [], status=status))
            details.append(dict(rows[-1], scenario=scenario['id'],
                                errors=state.get('errors') or [],
                                verdicts=verdicts,
                                report=(state.get('report') or {}).get('text', ''),
                                play=state.get('play')))
            log('  -> %s (%s/%s, %d revision(s))' % (status, met, total, state.get('revisions', 0)))
    table = eval_rows_table(rows)
    log('')
    log(table)
    if not os.path.isdir(EVAL_DIR):
        os.makedirs(EVAL_DIR)
    path = os.path.join(EVAL_DIR, '%s.json' % _stamp())
    with open(path, 'w') as f:
        json.dump(dict(stamp=_stamp(), provider=provider.name, model=getattr(provider, 'model', ''),
                       team=args.team, repeats=args.repeats, vocabulary=vocab.get('source'),
                       rows=rows, details=details, table=table,
                       usage=getattr(provider, 'usage', None)), f, indent=1)
        f.write('\n')
    log('report: %s' % path)
    return dict(rows=rows, table=table, path=path, details=details)


# ==== CLI ========================================================================================
def build_parser():
    p = argparse.ArgumentParser(
        prog='coach_convert.py', description='Convert a coach instruction into a playbook JSON and '
                                             'verify it headlessly (docs/coach_mode.md M3).')
    p.add_argument('-i', '--instruction', help="the coach's words")
    p.add_argument('--instruction-file', help='read the instruction from a file')
    p.add_argument('--team', default='White', help='the side that runs the play (default White)')
    p.add_argument('--roster', type=int, default=6, help='players on our side (default 6)')
    p.add_argument('--formation', default='3-3', help='the formation in force (default 3-3)')
    p.add_argument('--seconds', type=float, default=None, help='intended play length')
    p.add_argument('--provider', default='claude', choices=('claude', 'mock', 'file', 'reference'),
                   help='claude = the real call; mock = an offline stand-in; file = verify --play; '
                        'reference = the verified conversion in tests/coach_eval/plays (with --eval)')
    p.add_argument('--play', help='with --provider file: the play to verify')
    p.add_argument('--model', default=MODEL)
    p.add_argument('--max-tokens', type=int, default=MAX_TOKENS)
    p.add_argument('--effort', default=None, choices=(None, 'low', 'medium', 'high', 'xhigh', 'max'),
                   help='output_config.effort; left to the model default when omitted')
    p.add_argument('--out', help='where to write the play (default Saved/Playbook/converted/<name>.json)')
    p.add_argument('--name', help='override the play name used for the output and the run')
    p.add_argument('--no-run', action='store_true', help='skip the headless verification')
    p.add_argument('--serve-dir', default=None,
                   help='submit runs to a warm -SimServe process watching this directory')
    p.add_argument('--config', default='Development', help='sim build config (Development / DebugGame)')
    p.add_argument('--seed', type=int, default=None, help='first seed (default the play\'s setup.seed)')
    p.add_argument('--seeds', type=int, default=3,
                   help='seeds each play must pass on (default 3; 1 = a single run)')
    p.add_argument('--clocks', default='30,60j',
                   help="frame clocks each seed runs at: 30 = fixed 1/30 s, 60j / 120j = jittered phone clocks "
                        "(default 30,60j)")
    p.add_argument('--timeout', type=float, default=300.0, help='seconds to wait for a run')
    p.add_argument('--max-revisions', type=int, default=3)
    p.add_argument('--max-fix-rounds', type=int, default=2)
    p.add_argument('--ignore-questions', action='store_true',
                   help='do not stop when the model has questions for the coach')
    p.add_argument('--prompt-only', action='store_true', help='print the assembled prompt and exit')
    p.add_argument('--vocabulary', default=None, help='path to a vocabulary.json')
    p.add_argument('--eval', action='store_true', help='run the tests/coach_eval catalogue')
    p.add_argument('--scenarios', default=None, help='with --eval: comma-separated scenario ids')
    p.add_argument('--category', default=None, help='with --eval: only this category')
    p.add_argument('--limit', type=int, default=None, help='with --eval: first N scenarios')
    p.add_argument('--repeats', type=int, default=1, help='with --eval: repeats per scenario')
    p.add_argument('--eval-setup', action='store_true',
                   help="with --eval: also stage the catalogue's own setup, not just its expectations")
    p.add_argument('-v', '--verbose', action='store_true')
    return p


def main(argv=None):
    args = build_parser().parse_args(argv)
    if args.provider == 'claude' and not args.prompt_only and sys.version_info < MIN_PYTHON_FOR_SDK:
        sys.stderr.write(
            'coach_convert: --provider claude needs Python %d.%d or newer and the anthropic SDK; '
            'this interpreter is %d.%d.\n'
            'Either run it under a newer Python (pip install anthropic pydantic, then set '
            'ANTHROPIC_API_KEY or run `ant auth login`), or use --provider mock / --provider file.\n'
            % (MIN_PYTHON_FOR_SDK + sys.version_info[:2]))
        return 2

    vocab = load_vocabulary(args.vocabulary)
    if vocab.get('warning'):
        sys.stderr.write('coach_convert: %s\n' % vocab['warning'])
    system = build_system_prompt(vocab)
    if args.prompt_only:
        print(system)
        return 0
    print('vocabulary: %s (%d verbs, %d sensors)'
          % (vocab.get('source'), len(vocab.get('verbs') or []), len(vocab.get('sensors') or [])))

    provider = make_provider(args)

    if args.eval:
        run_eval(args, provider, vocab, system)
        return 0

    instruction = args.instruction
    if args.instruction_file:
        instruction = _read(args.instruction_file)
    if not instruction and args.provider == 'file' and args.play:
        instruction = 'Verify the play in %s; it was written by hand.' % args.play
    if not instruction:
        raise SystemExit('give an instruction with -i / --instruction (or --instruction-file)')

    state = convert(instruction, provider, vocab, system, team=args.team, roster=args.roster,
                    formation=args.formation, seconds=args.seconds,
                    max_fix_rounds=args.max_fix_rounds, max_revisions=args.max_revisions,
                    run=not args.no_run, ignore_questions=args.ignore_questions,
                    run_kwargs=dict(seed=args.seed, serve_dir=args.serve_dir, config=args.config,
                                    timeout=args.timeout, name=args.name, seconds=args.seconds,
                                    seeds=args.seeds, clocks=args.clocks),
                    log=print)
    path = None
    if state.get('play'):
        path = write_play(state['play'], args.out, args.name)
    summarise(state, path, provider)
    if state.get('blocked'):
        return 3
    if state.get('errors'):
        return 4
    return 0 if state.get('ok') else 1


if __name__ == '__main__':
    sys.exit(main())
