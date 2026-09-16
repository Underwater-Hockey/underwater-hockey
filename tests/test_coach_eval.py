#!/usr/bin/env python3
"""Structural checks for tests/coach_eval/scenarios.json (pure Python, no unreal).

    python3 tests/test_coach_eval.py

Fails on malformed entries; prints the sensors the catalogue uses that are not in the
docs/coach_mode.md vocabulary so the plan and the catalogue cannot drift apart silently.
"""
import json, os, re, sys

HERE = os.path.dirname(os.path.abspath(__file__))
CAT = os.path.join(HERE, 'coach_eval', 'scenarios.json')
SRC = os.path.join(HERE, 'coach_eval', 'sources.json')

POSITIONS = {'LF', 'CF', 'RF', 'LW', 'C', 'RW', 'LB', 'CB', 'RB', 'FB'}
FORMATIONS = {'3-3', '2-3-1', '3-2-1', '3-1-2', '2-2-2', 'custom'}
FORMATION_POSITIONS = {
    '3-3': {'LF', 'CF', 'RF', 'LB', 'CB', 'RB'},
    '2-3-1': {'LF', 'RF', 'LW', 'C', 'RW', 'FB'},
    '3-2-1': {'LF', 'CF', 'RF', 'LW', 'RW', 'FB'},
    '3-1-2': {'LF', 'CF', 'RF', 'C', 'LB', 'RB'},
    '2-2-2': {'LF', 'RF', 'LW', 'RW', 'LB', 'RB'},
}
OPPONENT_MODES = {'default', 'static', 'passive', 'scripted'}
TIERS = {'scripted', 'formation'}
BREATH = {'real', 'generous', 'off'}
LANDMARKS = {'own_goal', 'their_goal', 'centre', 'left_wall', 'right_wall', 'strong_wall', 'weak_wall',
             'own_corner_left', 'own_corner_right', 'their_corner_left', 'their_corner_right', 'puck', 'puck_rest', 'carrier'}

# The vocabulary from docs/coach_mode.md "Conditions" (sensor names after `player(POS).` / `opponent(POS).` are
# normalised to `me.` below).
PLAN_SENSORS = {
    'phase', 't_in_phase', 't_in_play', 'manual',
    'me.carrying', 'me.down', 'me.surfaced', 'me.breath', 'me.speed', 'me.at', 'me.dist_to', 'me.stalled', 'me.u', 'me.v',
    'puck.loose', 'puck.moving', 'puck.carrier', 'puck.at', 'puck.dist_to', 'puck.u', 'puck.v',
    'threat', 'opponents_within', 'teammates_within', 'teammates_down', 'lane_clear',
    'event.goal', 'event.pass_sent', 'event.pass_received', 'event.steal', 'event.turnover', 'event.puck_loose',
}
# Additions the catalogue needs; docs/coach_mode.md lists these under "Vocabulary additions from the eval set".
PLAN_EXTENSIONS = {
    'event.goal_against', 'pass_count', 'possession_fraction', 'puck.middle_fraction', 'teammates_count',
    'formation_override.positions', 'any_teammate_between', 'backs_within', 'puck.u_delta_abs', 'puck.v_delta_abs',
}
KEYWORDS = {'and', 'or', 'not', 'is', 'me', 'teammate', 'opponent', 'none', 'true', 'false', 'end', 'swing', 'finish', 'drive'}

TOKEN = re.compile(r"[A-Za-z_][A-Za-z_0-9]*(?:\.[A-Za-z_][A-Za-z_0-9]*)*")


def sensors_in(cond):
    """Identifiers in a condition string, with player(X).y / opponent(X).y folded to me.y."""
    out = set()
    c = re.sub(r"\b(player|opponent)\([A-Z]{1,2}\)\.", "me.", cond)
    for tok in TOKEN.findall(c):
        if tok in KEYWORDS or tok in POSITIONS or tok in LANDMARKS or re.fullmatch(r"[0-9]+", tok):
            continue
        out.add(tok)
    return out


def check(cat, sources):
    errors, used, unknown = [], set(), {}
    ids = [s['id'] for s in cat['scenarios']]
    if len(ids) != len(set(ids)):
        errors.append('duplicate ids: %s' % sorted({i for i in ids if ids.count(i) > 1}))
    for s in cat['scenarios']:
        sid = s.get('id', '?')
        for k in ('id', 'name', 'category', 'sources', 'formation', 'tier', 'coach_instruction', 'setup', 'expect'):
            if k not in s:
                errors.append('%s: missing %s' % (sid, k))
        if s.get('tier') not in TIERS:
            errors.append('%s: bad tier %r' % (sid, s.get('tier')))
        if s.get('formation') not in FORMATIONS:
            errors.append('%s: bad formation %r' % (sid, s.get('formation')))
        for src in s.get('sources', []):
            if src not in sources:
                errors.append('%s: unknown source %r' % (sid, src))
            used.add(src)
        if len(s.get('coach_instruction', '')) < 40:
            errors.append('%s: coach_instruction too short' % sid)
        st = s.get('setup', {})
        if st.get('opponents', 'default') not in OPPONENT_MODES:
            errors.append('%s: bad opponents %r' % (sid, st.get('opponents')))
        if st.get('breath', 'generous') not in BREATH:
            errors.append('%s: bad breath %r' % (sid, st.get('breath')))
        allowed = FORMATION_POSITIONS.get(s.get('formation'), POSITIONS)
        for key in ('players', 'opponent_players'):
            for pos, p in (st.get(key) or {}).items():
                if pos != '*' and pos not in POSITIONS:
                    errors.append('%s: bad position %r in %s' % (sid, pos, key))
                if key == 'players' and pos != '*' and pos not in allowed:
                    errors.append('%s: %s is not a %s position' % (sid, pos, s.get('formation')))
                for axis in ('u', 'v'):
                    if axis in p and not (0.0 <= float(p[axis]) <= 1.0):
                        errors.append('%s: %s.%s out of range' % (sid, pos, axis))
        if 'puck' in st:
            for axis in ('u', 'v'):
                if not (0.0 <= float(st['puck'][axis]) <= 1.0):
                    errors.append('%s: puck.%s out of range' % (sid, axis))
        for c in ('carrier', 'opponent_carrier'):
            if c in st and st[c] not in POSITIONS:
                errors.append('%s: bad %s %r' % (sid, c, st[c]))
        for r in st.get('roster', []):
            if r not in POSITIONS:
                errors.append('%s: bad roster entry %r' % (sid, r))
        if not s.get('expect'):
            errors.append('%s: no expectations' % sid)
        eids = [e.get('id') for e in s.get('expect', [])]
        if len(eids) != len(set(eids)):
            errors.append('%s: duplicate expect ids' % sid)
        seconds = float(st.get('seconds', 40))
        for e in s.get('expect', []):
            if 'by' in e and float(e['by']) > seconds:
                errors.append('%s/%s: by %s is past the play length %s (setup.seconds)' % (sid, e.get('id'), e['by'], seconds))
            if 'when' not in e:
                errors.append('%s/%s: expect without when' % (sid, e.get('id')))
                continue
            if ('by' in e) == bool(e.get('never')):
                errors.append('%s/%s: expect needs exactly one of by / never' % (sid, e.get('id')))
            if e.get('never') and 'until' not in e:
                errors.append('%s/%s: never-expect needs until' % (sid, e.get('id')))
            for cond in (e['when'], e.get('until', ''), e.get('after', '')):
                for tok in sensors_in(cond):
                    if tok not in PLAN_SENSORS:
                        unknown.setdefault(tok, set()).add(sid)
    unused = set(sources) - used
    return errors, unknown, unused


def main():
    cat = json.load(open(CAT))
    sources = json.load(open(SRC))
    errors, unknown, unused = check(cat, sources)
    n = len(cat['scenarios'])
    print('%d scenarios, %d sources (%d unused: %s)' % (n, len(sources), len(unused), ', '.join(sorted(unused)) or '-'))
    undocumented = {k: v for k, v in unknown.items() if k not in PLAN_EXTENSIONS}
    if unknown:
        print('sensors beyond the base vocabulary:')
        for k in sorted(unknown):
            tag = '' if k in PLAN_EXTENSIONS else '  <-- NOT LISTED in docs/coach_mode.md'
            print('  %-32s %d scenario(s)%s' % (k, len(unknown[k]), tag))
    if undocumented:
        errors.append('undocumented sensors: %s' % ', '.join(sorted(undocumented)))
    if errors:
        print('\n'.join('ERROR ' + e for e in errors))
        sys.exit(1)
    print('ok')


if __name__ == '__main__':
    main()
