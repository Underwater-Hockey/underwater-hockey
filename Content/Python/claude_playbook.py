"""Coach-mode playbook helper for Underwater Hockey (docs/coach_mode.md).

Two halves, like `claude_sim`:

* **Pure** (no `unreal`, runs in a plain CPython and in the tests): the whiteboard frame
  (`to_world` / `to_uv`, a mirror of `FUwhPlayFrame`), `load_play`, `validate_local`,
  `run_spec_from_play` (a play's `setup` -> a docs/sim_harness.md run spec, mirroring
  `FUwhPlayLoader::BuildRunSpec`) and `scenario_to_play` (a `tests/coach_eval/scenarios.json` entry
  -> a play skeleton, so the eval catalogue can be run through the harness before the converter
  exists).
* **Editor** (`unreal` imported inside the function): `load` / `start` / `pause` / `step` /
  `restart` / `status` / `validate` / `dump_vocabulary` over `unreal.UwhPlaybookLibrary`, plus
  `play_batch` and `eval_batch`, which build run specs and hand them to `claude_sim.batch`.

    import sys; sys.path.insert(0, '<proj>/Content/Python')
    import claude_playbook as PB
    PB.play_batch('wallswing', ['wall-swing'], repeats=5, seed=11, build=True)   # headless A/B
    PB.load('White', 'wall-swing'); PB.start(); PB.status()                      # in PIE

The frame (docs/coach_mode.md "The frame"): `u` 0 at our own goal line, 1 at the goal we attack;
`v` 0 at the attacker's LEFT wall, 1 at their RIGHT wall. White attacks +X with right = +Y and owns
the X 1250 goal line; Black is the mirror (attack -X, right -Y, own goal line X 3750). The court is
X 1250..3750, Y 500..2000.
"""
import json
import os
import re
import sys

# ---- the pitch frame (mirror of FUwhPlayFrame) -----------------------------------------------
COURTS = {
    'standard': (1250.0, 3750.0, 500.0, 2000.0),
    'club':     (1450.0, 3550.0, 650.0, 1850.0),
}
COURT_X0, COURT_X1 = 1250.0, 3750.0     # West (White's own) and East (Black's own) goal lines
COURT_Y0, COURT_Y1 = 500.0, 2000.0      # side walls (the arena kerb)
COURT_MID_Y = 0.5 * (COURT_Y0 + COURT_Y1)
LENGTH = COURT_X1 - COURT_X0            # 2500 cm along the attack axis
WIDTH = COURT_Y1 - COURT_Y0             # 1500 cm across
FLOOR_Z = -300.0                        # the tile; a play's points resolve on this plane
BOTTOM_Z = -260.0                       # capsule centre of a swimmer resting on the bottom
SURFACE_Z = -65.0                       # capsule centre of a swimmer floating at the surface


def _court_name(court='standard'):
    c = str(court or 'standard').strip().lower()
    return c if c in COURTS else 'standard'


def _court_box(court='standard'):
    return COURTS[_court_name(court)]

FORMATIONS = ('3-3', '2-3-1', '3-2-1', '3-1-2', '2-2-2')
# Dealing order per formation (offensive line first), i.e. the order EUwhPosition slots are handed
# out in SnorkelerAIController's table. A bot's NAME decides its place in the roster, so
# run_spec_from_play prefixes the names with letters in this order.
FORMATION_ORDER = {
    '3-3':   ['LF', 'CF', 'RF', 'LB', 'CB', 'RB'],
    '2-3-1': ['LF', 'RF', 'LW', 'C', 'RW', 'FB'],
    '3-2-1': ['LF', 'CF', 'RF', 'LW', 'RW', 'FB'],
    '3-1-2': ['LF', 'CF', 'RF', 'C', 'LB', 'RB'],
    '2-2-2': ['LF', 'RF', 'LW', 'RW', 'LB', 'RB'],
}
POSITIONS = ('LF', 'CF', 'RF', 'LW', 'C', 'RW', 'LB', 'CB', 'RB', 'FB')
OUR_LETTERS = 'ABCDEF'          # name prefixes so the name-sorted roster deals the intended slots
THEIR_LETTERS = 'NOPQRS'

OPPONENT_MODES = ('default', 'static', 'passive', 'scripted')
BREATH_MODES = ('real', 'generous', 'off')
OPPONENT_STARTS = ('', 'mirror_surface', 'advantage_line', 'advantage_taker')

# The verbs and the landmark words, for validate_local. The authoritative list is the C++
# UwhPlayVerbs() / UwhPlayLandmarks() table; tests/test_playbook.py parses that and would catch a
# drift between the two.
VERBS = ('default', 'go_to', 'hold', 'chase_puck', 'press', 'steal', 'carry_to', 'pass_to', 'shoot',
         'dump', 'surface', 'dive', 'stay_down', 'screen', 'face', 'wait')
LANDMARKS = ('own_goal', 'their_goal', 'centre', 'left_wall', 'right_wall', 'strong_wall', 'weak_wall',
             'own_corner_left', 'own_corner_right', 'their_corner_left', 'their_corner_right',
             'puck', 'puck_rest', 'carrier')
# Landmarks that are fixed geometry, so a `setup` may place a swimmer on one. The puck-relative and
# carrier-relative ones are not: there is no puck yet when the picture is staged.
STATIC_LANDMARK_UV = {
    'own_goal': (0.0, 0.5), 'their_goal': (1.0, 0.5), 'centre': (0.5, 0.5),
    'left_wall': (0.5, 0.03), 'right_wall': (0.5, 0.97),
    'own_corner_left': (0.03, 0.03), 'own_corner_right': (0.03, 0.97),
    'their_corner_left': (0.97, 0.03), 'their_corner_right': (0.97, 0.97),
}

DEFAULT_SECONDS = 40.0
DEFAULT_SEED = 7


def _team(name):
    """'w' / 'White' / 'WHITE' -> 'White'; anything starting with b -> 'Black'."""
    return 'Black' if str(name or '').strip().lower().startswith('b') else 'White'


def other_team(name):
    return 'Black' if _team(name) == 'White' else 'White'


def frame(team='White', court='standard'):
    """The team's pitch frame: attack axis A, right axis R, own goal-line point, and the extents."""
    x0, x1, y0, y1 = _court_box(court)
    mid_y = 0.5 * (y0 + y1)
    length = x1 - x0
    width = y1 - y0
    if _team(team) == 'White':
        return dict(team='White', court=_court_name(court), a=(1.0, 0.0), r=(0.0, 1.0), own_goal=(x0, mid_y),
                    length=length, width=width, floor_z=FLOOR_Z)
    return dict(team='Black', court=_court_name(court), a=(-1.0, 0.0), r=(0.0, -1.0), own_goal=(x1, mid_y),
                length=length, width=width, floor_z=FLOOR_Z)


def to_world(u, v, team='White', z=None, court='standard'):
    """(u, v) -> (x, y, z). World = OwnGoalLine + A * u * Length + R * (v - 0.5) * Width."""
    f = frame(team, court=court)
    ox, oy = f['own_goal']
    ax, ay = f['a']
    rx, ry = f['r']
    x = ox + ax * u * f['length'] + rx * (v - 0.5) * f['width']
    y = oy + ay * u * f['length'] + ry * (v - 0.5) * f['width']
    return (x, y, FLOOR_Z if z is None else float(z))


def to_uv(x, y, team='White', court='standard'):
    """(x, y) -> (u, v), the inverse of to_world (unclamped)."""
    f = frame(team, court=court)
    ox, oy = f['own_goal']
    ax, ay = f['a']
    rx, ry = f['r']
    dx, dy = x - ox, y - oy
    u = (dx * ax + dy * ay) / f['length']
    v = (dx * rx + dy * ry) / f['width'] + 0.5
    return (u, v)


# ---- loading ---------------------------------------------------------------------------------
def project_dir():
    """<proj>/ with forward slashes. Uses claude_sim's resolver so both agree inside and outside the editor."""
    here = os.path.dirname(os.path.abspath(__file__))
    if here not in sys.path:
        sys.path.insert(0, here)
    import claude_sim
    return claude_sim.project_dir()


def playbook_dir():
    return project_dir() + '/Content/Playbook'


def play_path(name):
    """'wall-swing' / 'wall-swing.json' / an absolute path -> a path under Content/Playbook."""
    p = str(name)
    if os.path.isabs(p) or os.path.exists(p):
        return p
    if not p.lower().endswith('.json'):
        p += '.json'
    return playbook_dir() + '/' + p


def load_play(path_or_dict):
    """A play dict from a dict (returned as is), a JSON text, or a file name under Content/Playbook."""
    if isinstance(path_or_dict, dict):
        return path_or_dict
    text = str(path_or_dict)
    if text.lstrip().startswith('{'):
        return json.loads(text)
    with open(play_path(text), 'r', encoding='utf-8') as f:
        return json.load(f)


def list_plays():
    d = playbook_dir()
    return sorted(f[:-5] for f in os.listdir(d) if f.lower().endswith('.json')) if os.path.isdir(d) else []


# ---- structural validation (pure; the C++ Validate is the authority) --------------------------
def _formation_of(play):
    """The play's formation name, or '3-3' when it has none / is a custom override."""
    f = play.get('formation')
    return f if f in FORMATIONS else '3-3'


def _positions_of(play):
    """The positions the play's roster holds, in dealing order."""
    roster = (play.get('setup') or {}).get('roster')
    if roster:
        return [p for p in roster]
    ov = play.get('formation_override') or {}
    if ov.get('base') == 'custom' and isinstance(ov.get('positions'), dict):
        order = ov.get('order')
        return list(order) if order else list(ov['positions'].keys())
    return list(FORMATION_ORDER[_formation_of(play)])


def _verb_of(do):
    """The verb name of a rule's `do`: a bare string, or the single key of an object."""
    if isinstance(do, str):
        return do
    if isinstance(do, dict) and len(do) >= 1:
        for k in do:
            if k in VERBS:
                return k
        return sorted(do)[0]
    return None


def _walk_rules(rules, out):
    """Flatten a rule list (the nested sub-tree form included) into `out`."""
    for r in rules or []:
        out.append(r)
        if isinstance(r, dict) and isinstance(r.get('rules'), list):
            _walk_rules(r['rules'], out)


def validate_local(play):
    """Structural problems with a play, as a list of strings (empty = structurally sound).

    Deliberately NOT a condition checker: the expression language lives in C++ (UwhPlayExpr) and
    `validate()` below runs the real validator in the editor. This one is for the tests and for
    catching an obviously broken file before spending a sim run on it."""
    e = []
    if not isinstance(play, dict):
        return ['play is not an object']
    for k in ('name', 'description'):
        if not isinstance(play.get(k), str) or not play[k].strip():
            e.append('%s missing' % k)
    if play.get('team') not in (None, 'any', 'White', 'Black'):
        e.append('team %r is not any / White / Black' % (play.get('team'),))
    if play.get('formation') is not None and play['formation'] not in FORMATIONS:
        e.append('formation %r not in %s' % (play.get('formation'), FORMATIONS))
    positions = set(_positions_of(play))

    points = play.get('points') or {}
    if not isinstance(points, dict):
        e.append('points must be an object')
        points = {}
    for key, p in points.items():
        if not isinstance(p, dict) or not ('u' in p and 'v' in p) and 'from' not in p:
            e.append('points.%s must be {u, v} or a relative offset' % key)

    phases = play.get('phases') or []
    if not isinstance(phases, list):
        e.append('phases must be a list')
        phases = []
    ids = [ph.get('id') for ph in phases if isinstance(ph, dict)]
    if len(ids) != len(set(ids)):
        e.append('duplicate phase ids: %s' % sorted({i for i in ids if ids.count(i) > 1}))
    known = set(ids) | {'end'}
    for ph in phases:
        if not isinstance(ph, dict):
            e.append('a phase is not an object')
            continue
        pid = ph.get('id')
        if not pid:
            e.append('a phase has no id')
            continue
        for pos, rules in (ph.get('rules') or {}).items():
            if pos != '*' and pos not in positions:
                e.append('phase %s: %s is not a position of this play' % (pid, pos))
            flat = []
            _walk_rules(rules if isinstance(rules, list) else [], flat)
            if not isinstance(rules, list) or not rules:
                e.append('phase %s / %s: empty rule list' % (pid, pos))
            for i, r in enumerate(flat):
                if not isinstance(r, dict):
                    e.append('phase %s / %s rule %d is not an object' % (pid, pos, i))
                    continue
                if 'do' not in r and 'rules' not in r:
                    e.append('phase %s / %s rule %d has neither do nor rules' % (pid, pos, i))
                    continue
                if 'do' in r:
                    verb = _verb_of(r['do'])
                    if verb not in VERBS:
                        e.append('phase %s / %s rule %d: unknown verb %r' % (pid, pos, i, verb))
        nxt = ph.get('next') or []
        if not ph.get('terminal') and not nxt:
            e.append('phase %s is not terminal and has no next' % pid)
        for t in nxt:
            if not isinstance(t, dict) or not t.get('to'):
                e.append('phase %s: a next entry has no "to"' % pid)
                continue
            if t['to'] not in known:
                e.append('phase %s: next -> %r is not a phase' % (pid, t['to']))
            if 'when' not in t:
                e.append('phase %s: next -> %s has no when' % (pid, t['to']))
    if phases and not any(ph.get('terminal') for ph in phases if isinstance(ph, dict)):
        e.append('no terminal phase (the play would only end on the clock)')

    setup = play.get('setup') or {}
    if not isinstance(setup, dict):
        e.append('setup must be an object')
        setup = {}
    if setup.get('opponents', 'default') not in OPPONENT_MODES:
        e.append('setup.opponents %r not in %s' % (setup.get('opponents'), OPPONENT_MODES))
    if setup.get('breath', 'generous') not in BREATH_MODES:
        e.append('setup.breath %r not in %s' % (setup.get('breath'), BREATH_MODES))
    if setup.get('opponent_start', '') not in OPPONENT_STARTS:
        e.append('setup.opponent_start %r not in %s' % (setup.get('opponent_start'), OPPONENT_STARTS))
    if setup.get('carrier') is not None and setup['carrier'] not in positions:
        e.append('setup.carrier %r is not one of this play\'s positions' % (setup.get('carrier'),))
    for pos in (setup.get('players') or {}):
        if pos != '*' and pos not in positions:
            e.append('setup.players: %s is not a position of this play' % pos)
    for pos in (setup.get('opponent_players') or {}):
        if pos != '*' and pos not in POSITIONS:
            e.append('setup.opponent_players: %s is not a position' % pos)

    expects = play.get('expect') or []
    eids = [x.get('id') for x in expects if isinstance(x, dict)]
    if len(eids) != len(set(eids)):
        e.append('duplicate expect ids')
    for x in expects:
        if not isinstance(x, dict) or 'when' not in x:
            e.append('an expect entry has no when')
            continue
        if ('by' in x) == bool(x.get('never')):
            e.append('expect %s needs exactly one of by / never' % x.get('id'))
    return e


# ---- setup -> run spec (mirror of FUwhPlayLoader::BuildRunSpec) --------------------------------
def _safe_name(name):
    return re.sub(r'[^A-Za-z0-9_\-.]', '_', str(name or 'play')) or 'play'


def wall_y(index, count):
    """Wall Y of bot `index` of `count`, the way ASnorkelerGameMode::BotWallY spreads a side (and
    UwhPlayWallY mirrors it): a lone bot keeps the classic restart spot, lane 5 at Y 1375. Kept for
    reference; a play's line-up uses kickoff_wall_y."""
    if count <= 1:
        return 1375.0
    return round(2500.0 * (index + 1) / float(count + 1), 1)


# Where a position lines up on its own wall for a kick-off, as v across the pool (0 = the attacker's
# left wall). The striker (CF, else C) sits on the centre line, forwards either side, backs outside
# them (SECONN guide, wiki strike diagrams). Mirrors UwhPlayKickoffV in UwhPlaybook.cpp.
KICKOFF_V = {'CF': 0.5, 'C': 0.433, 'FB': 0.367, 'CB': 0.567, 'LF': 0.3, 'RF': 0.7,
             'LW': 0.2, 'RW': 0.8, 'LB': 0.1, 'RB': 0.9}

# The coach-mode skill profile every bot in a play gets (mirrors UwhPlayApplyDemoSkills): a 3 m
# flick and a 1.5 m bump so the passes coaches draw are possible, no reaction delay so the picture
# is deterministic; everything else the FSnorkelerSkills default, equal for both sides.
DEMO_SKILLS = {'SwimSpeed': 150.0, 'SprintMultiplier': 1.6, 'FlickDistance': 300.0, 'BumpDistance': 150.0, 'ReactionMin': 0.01, 'ReactionMax': 0.01}   # 0 would mean "unset" to the AI


def kickoff_wall_y(position, team, court='standard'):
    """Wall Y for a position at a kick-off, through that TEAM's frame (their LF on their left)."""
    v = KICKOFF_V.get(position, 0.5)
    return round(to_world(0.0, v, team, court=court)[1], 1)


def _resolve_uv(at, play, placed=None, court='standard'):
    """A setup point -> (u, v): a dict with u/v, a named point of the play, a STATIC landmark, or a
    relative point {"from": X, "ahead"/"behind"/"side" cm} where X is a static landmark, a named pitch
    point, "puck" (the setup's puck) or a position already placed (`placed`: name -> (u, v), ours
    before theirs, filled by the two-pass loop in run_spec_from_play)."""
    placed = placed or {}
    x0, x1, y0, y1 = _court_box(court)
    length = x1 - x0
    width = y1 - y0
    if isinstance(at, dict):
        if 'u' in at and 'v' in at:
            return float(at['u']), float(at['v'])
        if 'from' in at:
            base = str(at['from'])
            if base == 'puck':
                if (play.get('setup') or {}).get('puck') is None:
                    raise ValueError('relative point %r: the setup has no puck' % (at,))
                bu, bv = _resolve_uv(play['setup']['puck'], play, placed, court=court)
            elif base in placed:
                bu, bv = placed[base]
            else:
                bu, bv = _resolve_uv(base, play, placed, court=court)
            ahead = float(at.get('ahead', 0.0)) - float(at.get('behind', 0.0))
            side = float(at.get('side', 0.0))
            return bu + ahead / length, bv + side / width
        raise ValueError('setup point %r needs u and v, or from' % (at,))
    key = str(at)
    named = (play.get('points') or {}).get(key)
    if isinstance(named, dict):
        return _resolve_uv(named, play, placed, court=court)
    if key in STATIC_LANDMARK_UV:
        return STATIC_LANDMARK_UV[key]
    raise ValueError('setup point %r is not a named point or a static landmark' % key)


def _player_entry(setup, key, pos):
    """One position's setup: its own entry when it has one, else the "*" default (the C++ loader
    does the same - an entry REPLACES the default rather than merging into it)."""
    table = setup.get(key) or {}
    if pos in table:
        return dict(table.get(pos) or {})
    return dict(table.get('*') or {})


def _placement(entry, play, team, bot_index, yaw, placed=None, court='standard'):
    """(`place[]` row, (u, v) or None) for one staged swimmer, or (None, None) with no entry at all.

    An entry with no point (`"*": {"down": true}`) still produces a row: docs/sim_harness.md lets a
    `place` row leave x / y out, which keeps the bot where ResetMatch left it - on its own wall - and
    only applies the depth and the breath. That is what UwhPlayMakePlaceEntry does too. A relative
    point whose base is a position not yet in `placed` raises ValueError, which the two-pass loop in
    run_spec_from_play uses to defer it."""
    if not entry:
        return None, None
    down = bool(entry.get('down', True))
    row = dict(bot=int(bot_index), down=down)
    at = entry.get('at')
    if at is None and 'u' in entry and 'v' in entry:
        at = {'u': entry['u'], 'v': entry['v']}
    uv = None
    if at is not None:
        u, v = _resolve_uv(at, play, placed, court=court)
        x, y, _ = to_world(u, v, team, court=court)
        row.update(x=round(x, 1), y=round(y, 1), z=(BOTTOM_Z if down else SURFACE_Z), yaw=yaw)
        uv = (u, v)
    if entry.get('breath') is not None:
        row['breath'] = float(entry['breath'])
    return row, uv


def run_spec_from_play(play, team='White', seed=None, name=None, opponent_play=None, court='standard', pool='50m'):
    """A play's `setup` -> a docs/sim_harness.md run spec that stages it and loads the play.

    Mirrors `FUwhPlayLoader::BuildRunSpec`: our bots first then theirs, named with a letter prefix in
    formation order so the NAME-sorted roster deals each bot the position the play writes rules for
    ("A-LF", "B-CF", ... for us, "N-LF", ... for them); wall Y spread as the game mode does; `place`
    rows with u/v run through the frame; `carrier` as a bot index; the puck in world coordinates;
    and `plays` carrying the play object itself, so the harness loads it after the bots exist."""
    play = load_play(play)
    team = _team(team)
    theirs_team = other_team(team)
    setup = play.get('setup') or {}

    our_positions = _positions_of(play)[:6]
    if opponent_play is not None:
        opponent_play = load_play(opponent_play)
        their_positions = _positions_of(opponent_play)[:6]
        their_formation = _formation_of(opponent_play)
    else:
        their_formation = '3-3'
        their_positions = list(FORMATION_ORDER[their_formation])
    # A setup that names an opposing position must end up with that position on the floor, even when
    # their formation has no such slot (a play written against "their FB" against a 3-3). Named ones
    # come first, so `opponent_count` never truncates the picture away.
    named = [p for p in (setup.get('opponent_players') or {}) if p != '*']
    count = setup.get('opponent_count')
    truncating = isinstance(count, int) and 0 <= count < len(their_positions)
    extra = [p for p in named if p not in their_positions]
    if named and (truncating or extra):
        # Only a short side, or a position their formation has no slot for, changes the order (the
        # same rule as BuildRunSpec); a full side keeps its formation order.
        ordered = [p for p in their_positions if p in named] + extra
        their_positions = ordered + [p for p in their_positions if p not in ordered]
    if truncating:
        their_positions = their_positions[:count]
    their_positions = their_positions[:6]

    pool_name = '25m' if str(pool or '50m').strip().lower() in ('25m', '25', 'club', 'pool25m') else '50m'
    court_name = 'club' if pool_name == '25m' else _court_name(court)
    bots = []
    for i, pos in enumerate(our_positions):
        # "position" pins the bot to it in SetupScenario (dealing by roster index only matches this
        # list when the roster is a prefix of the formation order); the name is a stable sort key.
        bots.append(dict(team=team, y=kickoff_wall_y(pos, team, court=court_name), position=pos,
                         skills=dict(DEMO_SKILLS, Name='%s-%s' % (OUR_LETTERS[i], pos))))
    our_count = len(bots)
    # setup.opponent_skills {POS: {SwimSpeed: .., ...}} (and "*" for all of theirs) goes on top of the
    # demo profile: "their striker is faster" (tests/coach_eval strike-lost-block-middle).
    their_skills = setup.get('opponent_skills') or {}
    for i, pos in enumerate(their_positions):
        extra = dict(their_skills.get('*') or {}, **(their_skills.get(pos) or {}))
        bots.append(dict(team=theirs_team, y=kickoff_wall_y(pos, theirs_team, court=court_name), position=pos,
                         skills=dict(DEMO_SKILLS, Name='%s-%s' % (THEIR_LETTERS[i], pos), **extra)))

    # Facing: everybody looks the way their team attacks (White +X = yaw 0, Black -X = yaw 180).
    our_yaw = 0.0 if team == 'White' else 180.0
    their_yaw = 180.0 - our_yaw

    spec = dict(name=_safe_name(name or play.get('name')),
                court=court_name,
                seed=int(seed if seed is not None else setup.get('seed', DEFAULT_SEED)),
                seconds=float(setup.get('seconds', DEFAULT_SECONDS)),
                formations={team: _formation_of(play), theirs_team: their_formation},
                bots=bots, human='spectator',
                referees=int(setup.get('referees', 0)))

    if setup.get('kickoff'):
        # A restart from the walls: no staging at all, the game mode's own Ready -> buzzer runs.
        spec['kickoff'] = True
    else:
        # THEIR placements are written in OUR frame too - a coach draws one pitch, and the
        # catalogue's "their last back at u 0.78" means 0.78 of the way toward the goal WE attack.
        # Only the facing is theirs. Two passes, as BuildRunSpec does: absolute points first, then
        # the relative ones that anchor on a placed position ("2 m behind RW").
        todo = [(i, pos, _player_entry(setup, 'players', pos), our_yaw) for i, pos in enumerate(our_positions)]
        todo += [(our_count + i, pos, _player_entry(setup, 'opponent_players', pos), their_yaw)
                 for i, pos in enumerate(their_positions)]
        placed = {}
        rows = {}
        for final in (False, True):
            remaining = []
            for item in todo:
                bot_index, pos, entry, yaw = item
                try:
                    row, uv = _placement(entry, play, team, bot_index, yaw, placed, court=court_name)
                except ValueError:
                    if final:
                        raise
                    remaining.append(item)
                    continue
                if row is not None:
                    rows[bot_index] = row
                if uv is not None:
                    placed.setdefault(pos, uv)   # ours first, so a name means our side when both field it
            todo = remaining
        place = [rows[k] for k in sorted(rows)]
        if place:
            spec['place'] = place
        if setup.get('puck') is not None:
            u, v = _resolve_uv(setup['puck'], play, court=court_name)
            x, y, _ = to_world(u, v, team, court=court_name)
            spec['puck'] = [round(x, 1), round(y, 1)]
        if setup.get('carrier') and setup['carrier'] in our_positions:
            spec['carrier'] = our_positions.index(setup['carrier'])
        elif setup.get('opponent_carrier') and setup['opponent_carrier'] in their_positions:
            spec['carrier'] = our_count + their_positions.index(setup['opponent_carrier'])

    spec['pool'] = pool_name
    spec['plays'] = {team: play}
    if opponent_play is not None:
        spec['plays'][theirs_team] = opponent_play
    # Informational when a play is loaded (the subsystem reads the play's own setup), load-bearing
    # for a spec without one - the harness applies them itself then.
    spec['opponents'] = setup.get('opponents', 'default')
    spec['breath'] = setup.get('breath', 'generous')
    if setup.get('opponent_start'):
        spec['opponent_start'] = setup['opponent_start']
    return spec


# ---- eval catalogue -> play skeleton ----------------------------------------------------------
def scenarios_path():
    return project_dir() + '/tests/coach_eval/scenarios.json'


def load_scenarios(path=None):
    with open(path or scenarios_path(), 'r', encoding='utf-8') as f:
        return json.load(f)['scenarios']


def scenario_to_play(scenario):
    """A tests/coach_eval/scenarios.json entry -> a runnable play skeleton.

    The rules are a single `default` phase, i.e. every bot plays the normal tree: the point is to
    stage the catalogue's starting pictures and score its expectations through the harness BEFORE
    the converter exists, which gives the converter a baseline to beat."""
    setup = json.loads(json.dumps(scenario.get('setup') or {}))
    seconds = float(setup.get('seconds', DEFAULT_SECONDS))
    play = dict(name=scenario['id'], version=1,
                description=scenario.get('coach_instruction', ''),
                team='any',
                setup=setup,
                phases=[dict(id='run', caption=scenario.get('name', scenario['id']),
                             rules={'*': [dict(do='default')]},
                             next=[dict(to='end', when='t_in_play > %g' % seconds)]),
                        dict(id='end', terminal=True)],
                expect=json.loads(json.dumps(scenario.get('expect') or [])),
                notes=scenario.get('notes', ''))
    if scenario.get('formation') in FORMATIONS:
        play['formation'] = scenario['formation']
    return play


# ---- editor side (unreal) ----------------------------------------------------------------------
def _lib():
    import unreal
    return unreal.UwhPlaybookLibrary


def _world_context():
    """Any actor of the PIE world, which the library's WorldContext meta needs."""
    here = os.path.dirname(os.path.abspath(__file__))
    if here not in sys.path:
        sys.path.insert(0, here)
    import claude_experiments as X
    return X._human()


def load(team, path_or_dict):
    """Load a play for a team in the running PIE world. '' on success, else the validator's errors."""
    play = load_play(path_or_dict)
    ctx = _world_context()
    if ctx is None:
        return 'PIE is not running (no human pawn)'
    return _lib().load_play(ctx, _team(team), json.dumps(play))


def load_file(team, path):
    """Load a play by path through the C++ loader (relative paths resolve under Content/Playbook)."""
    ctx = _world_context()
    if ctx is None:
        return 'PIE is not running (no human pawn)'
    return _lib().load_play_file(ctx, _team(team), str(path))


def unload():
    ctx = _world_context()
    return _lib().unload_plays(ctx) if ctx is not None else 'PIE is not running'


def start():
    ctx = _world_context()
    if ctx is None:
        return 'PIE is not running'
    _lib().start_plays(ctx)
    return status()


def pause(on=True):
    ctx = _world_context()
    if ctx is None:
        return 'PIE is not running'
    _lib().pause_plays(ctx, bool(on))
    return status()


def step():
    ctx = _world_context()
    if ctx is None:
        return 'PIE is not running'
    _lib().step_plays(ctx)
    return status()


def restart():
    ctx = _world_context()
    if ctx is None:
        return 'PIE is not running'
    return _lib().restart_plays(ctx) or status()


def status():
    """The subsystem's status dict (phases, clocks, expectation ticks) or a message."""
    ctx = _world_context()
    if ctx is None:
        return 'PIE is not running'
    try:
        return json.loads(_lib().get_playbook_status_json(ctx))
    except Exception as e:
        return 'status unreadable: %r' % e


def validate(json_text_or_play):
    """The C++ validator's verdict: '' when the play is valid, else the errors joined with '; '."""
    play = load_play(json_text_or_play)
    return _lib().validate_play(json.dumps(play))


def run_spec_cpp(play, team='White', name='', court='standard'):
    """The run spec the ENGINE's FUwhPlayLoader::BuildRunSpec builds for the same play, as a dict.

    Worth a look whenever a staged picture surprises you: `run_spec_from_play` is a mirror of that
    function, and any disagreement between the two is a bug in one of them."""
    text = _lib().play_to_run_spec(json.dumps(load_play(play)), _team(team), str(name), _court_name(court))
    try:
        return json.loads(text)
    except Exception:
        return text


def dump_vocabulary(path=None):
    """Write the engine's verb / sensor vocabulary to Saved/Playbook/vocabulary.json (the converter's
    prompt is built from it, so it can never name a verb the engine lacks). Returns the path."""
    text = _lib().dump_vocabulary()
    path = path or (project_dir() + '/Saved/Playbook/vocabulary.json')
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, 'w', encoding='utf-8') as f:
        f.write(text)
    return path


# ---- presentation, M2 (docs/coach_mode.md "Part 2") ---------------------------------------------
# Thin wrappers only: the camera, the demo profile and the ghost preview all live in C++ so they work
# in a packaged build and on the phone, where there is no Python at all.
def cam(mode, position=None):
    """Coach camera: cam('overhead'|'follow'|'eye'|'free'|'off'), cam('eye', 'RW').

    Parks the human as a spectator and possesses ACoachCameraPawn; 'off' hands the swimmer back.
    Returns '' on success, else the error."""
    ctx = _world_context()
    if ctx is None:
        return 'PIE is not running (no human pawn)'
    return _lib().set_coach_camera(ctx, str(mode), str(position or ''))


def speed(x):
    """Play speed as global time dilation, clamped to 0.05 .. 2 (Coach.Speed)."""
    ctx = _world_context()
    if ctx is None:
        return 'PIE is not running'
    _lib().set_play_speed(ctx, float(x))
    return status()


def demo(on=True):
    """The deterministic demo profile: fixed 1/60 engine step, no steering noise, the play's seed
    applied. Coach.Run turns it on by itself; demo(False) gives the match tuning back."""
    ctx = _world_context()
    if ctx is None:
        return 'PIE is not running'
    _lib().set_demo_mode(ctx, bool(on))
    return status()


def ghost(team='White'):
    """The whiteboard picture: the first phase's intent per position, resolved against the world as
    it is right now. Returns {'team', 'loaded', 'lines': [{'position', 'verb', 'label', 'from', 'to'}]}."""
    ctx = _world_context()
    if ctx is None:
        return 'PIE is not running'
    try:
        return json.loads(_lib().get_ghost_preview_json(ctx, _team(team)))
    except Exception as e:
        return 'ghost preview unreadable: %r' % e


# ---- batches ------------------------------------------------------------------------------------
def _sim():
    here = os.path.dirname(os.path.abspath(__file__))
    if here not in sys.path:
        sys.path.insert(0, here)
    import claude_sim
    return claude_sim


def play_specs(plays, team='White', opponent_play=None, court='standard'):
    """[(group name, run spec factory)] for claude_sim.make_batch, one entry per play."""
    runs = []
    for p in plays:
        play = load_play(p)
        group = _safe_name(play.get('name'))

        def factory(seed, _play=play, _group=group):
            return run_spec_from_play(_play, team=team, seed=seed, name=_group,
                                      opponent_play=opponent_play, court=court)

        runs.append((group, factory))
    return runs


def play_batch(name, plays, repeats=3, seed=1, team='White', opponent_play=None, court='standard', **kw):
    """Run one headless batch per play (docs/sim_harness.md). `plays`: names under Content/Playbook,
    paths or play dicts. Extra keywords go to claude_sim.batch (build=True, hz, launch, config...)."""
    S = _sim()
    spec = S.make_batch(name, play_specs(plays, team=team, opponent_play=opponent_play, court=court),
                        repeats=repeats, seed=seed, hz=kw.pop('hz', 30), sample_hz=kw.pop('sample_hz', 10),
                        warmup=kw.pop('warmup', 1.0))
    return S.batch(name, spec=spec, **kw)


def eval_batch(name, scenario_ids=None, repeats=1, seed=1, team='White', court='standard', **kw):
    """Run tests/coach_eval/scenarios.json through the harness as `default`-rule plays: the baseline
    the converter has to beat, and a check that every staged picture is stageable at all."""
    wanted = set(scenario_ids) if scenario_ids else None
    plays = [scenario_to_play(s) for s in load_scenarios()
             if wanted is None or s['id'] in wanted]
    if not plays:
        return 'no scenarios matched %r' % (scenario_ids,)
    return play_batch(name, plays, repeats=repeats, seed=seed, team=team, court=court, **kw)


def report(name):
    return _sim().report(name)


# ---- convert check: run one play and build the converter's failure report -----------------------
# `Scripts/coach_convert.py` and the editor both call convert_check, so the report the model is
# re-asked with is built in exactly one place (docs/coach_mode.md "Part 3: the converter").
def _pawn_directory(rows):
    """pawn name -> {'team', 'pos'}, off the first row that lists pawns."""
    out = {}
    for row in rows or []:
        for p in row.get('pawns') or []:
            name = p.get('n')
            if name and name not in out:
                out[name] = dict(team=str(p.get('team') or '').title(), pos=p.get('pos') or '')
        if out:
            break
    return out


def _who(directory, name):
    """'RW' for one of ours, 'their CB' for one of theirs, 'nobody' for an empty carrier."""
    if not name:
        return 'nobody'
    e = directory.get(name)
    if not e:
        return str(name)
    if e.get('mine'):
        return e.get('pos') or name
    return 'their ' + (e.get('pos') or name)


def _phase_timeline(rows, team):
    """[{'phase', 't'}] from the rows' play_phase, one entry per change."""
    key = _team(team).lower()
    out = []
    last = None
    for row in rows or []:
        phase = (row.get('play_phase') or {}).get(key) or ''
        if phase != last:
            out.append(dict(phase=phase, t=round(float(row.get('t', 0.0)), 2)))
            last = phase
    return out


def _possession(rows, directory):
    """[{'who', 'from', 'to'}] spans of the carrier (the loose stretches included)."""
    out = []
    for row in rows or []:
        name = row.get('carrier') or ''
        t = round(float(row.get('t', 0.0)), 2)
        if out and out[-1]['name'] == name:
            out[-1]['to'] = t
            continue
        out.append(dict(name=name, who=_who(directory, name), **{'from': t, 'to': t}))
    return out


def _events(rows, directory, team):
    """Passes, steals, turnovers and goals inferred from the carrier and the score."""
    team = _team(team)
    ours = 0 if team == 'White' else 1
    out = []
    last_holder = ''
    prev_carrier = ''
    prev_score = None
    loose_since = None
    for row in rows or []:
        t = round(float(row.get('t', 0.0)), 2)
        carrier = row.get('carrier') or ''
        if carrier != prev_carrier:
            if not carrier:
                loose_since = t
                out.append(dict(t=t, kind='loose', detail='%s released it' % _who(directory, prev_carrier)))
            else:
                if last_holder and last_holder != carrier:
                    a, b = directory.get(last_holder, {}), directory.get(carrier, {})
                    if a.get('mine') == b.get('mine'):
                        kind = 'pass' if loose_since is not None else 'handover'
                        detail = '%s -> %s' % (_who(directory, last_holder), _who(directory, carrier))
                    else:
                        kind = 'steal' if b.get('mine') else 'turnover'
                        detail = '%s took it from %s' % (_who(directory, carrier), _who(directory, last_holder))
                    out.append(dict(t=t, kind=kind, detail=detail))
                elif not last_holder:
                    out.append(dict(t=t, kind='pickup', detail='%s picked it up' % _who(directory, carrier)))
                last_holder = carrier
                loose_since = None
            prev_carrier = carrier
        score = row.get('score')
        if isinstance(score, (list, tuple)) and len(score) == 2:
            if prev_score is not None and list(score) != list(prev_score):
                mine = score[ours] > prev_score[ours]
                out.append(dict(t=t, kind='goal' if mine else 'goal_against',
                                detail='score %d - %d' % (score[0], score[1])))
            prev_score = list(score)
    return out


def _row_at(rows, t):
    """The last row at or before `t` (the last row of all when `t` is past the end)."""
    best = None
    for row in rows or []:
        if float(row.get('t', 0.0)) <= float(t) + 1e-6:
            best = row
        else:
            break
    return best if best is not None else (rows[-1] if rows else None)


def _snapshot(row, team, directory, limit=8, court='standard'):
    """A one-line-per-swimmer picture of OUR side at a row: position, u/v, depth, breath."""
    if not row:
        return []
    out = []
    for p in row.get('pawns') or []:
        e = directory.get(p.get('n')) or {}
        if not e.get('mine'):
            continue
        u, v = to_uv(float(p.get('x', 0.0)), float(p.get('y', 0.0)), team, court=court)
        out.append(dict(pos=e.get('pos') or p.get('n'), u=round(u, 2), v=round(v, 2),
                        down=bool(p.get('swim') == 2 or float(p.get('z', 0.0)) < -150.0),
                        breath=round(float(p.get('breath', 1.0)), 2),
                        carrying=bool(p.get('carry')), rule=p.get('rule') or '',
                        state=p.get('detail') or p.get('state') or ''))
        if len(out) >= limit:
            break
    return out


def run_report(run, team='White', play=None):
    """The converter's verdict + failure report for one run file (docs/sim_harness.md "the run file").

    Pure: it reads the run dict the harness wrote (`expect`, `rows`, `play_status`) and returns
    `{ok, passed, total, verdicts, failed, timeline, possession, events, score, ended, text}`.
    `text` is the compact report the model is re-asked with."""
    team = _team(team)
    rows = run.get('rows') or []
    directory = _pawn_directory(rows)
    for name, e in directory.items():
        e['mine'] = (e.get('team') == team)
    verdicts = []
    for x in ((run.get('expect') or {}).get(team.lower()) or []):
        verdicts.append(dict(id=x.get('id'), ok=bool(x.get('ok')), at=x.get('at'), text=x.get('text') or ''))
    failed = [v for v in verdicts if not v['ok']]
    by_id = {}
    for x in ((play or {}).get('expect') or []):
        if isinstance(x, dict):
            by_id[x.get('id')] = x

    # Every time in the report is PLAY time. Rows carry sim time, and the play clock starts when
    # the play starts (after the warm-up and, for a kick-off, the 2 s Ready hold), so a `by`
    # deadline of 7.9 s is row t 9.9 s on a kick-off play; a snapshot taken at row 7.9 s was two
    # seconds early and in the wrong phase.
    offset = 0.0
    for row in rows:
        if (row.get('play_phase') or {}).get(team.lower()):
            offset = float(row.get('t', 0.0))
            break
    timeline = [dict(e, t=round(e['t'] - offset, 2)) for e in _phase_timeline(rows, team)]
    possession = [dict(p, **{'from': round(p['from'] - offset, 2), 'to': round(p['to'] - offset, 2)})
                  for p in _possession(rows, directory)]
    events = [dict(e, t=round(e['t'] - offset, 2)) for e in _events(rows, directory, team)]
    score = (rows[-1].get('score') if rows else None) or [0, 0]
    status = ((run.get('play_status') or {}).get(team.lower())) or {}
    ended = dict(t=round(float(status.get('t') or (rows[-1].get('t') if rows else 0.0)), 2),
                 phase=status.get('phase') or (timeline[-1]['phase'] if timeline else ''),
                 ended=bool(status.get('ended')))

    # Nothing after the play ended is the play's doing (the bots are back on the normal tree), so the
    # report stops there rather than describing somebody else's goal.
    if ended['ended'] and ended['t'] > 0:
        cut = ended['t'] + 0.4
        events = [e for e in events if e['t'] <= cut]
        possession = [dict(p, to=min(p['to'], cut)) for p in possession if p['from'] <= cut]

    for v in failed:
        spec = by_id.get(v['id']) or {}
        v['when'] = spec.get('when', '')
        deadline = float(spec['by']) if 'by' in spec else (v.get('at') if v.get('at') not in (None, -1) else None)
        v['kind'] = 'never' if spec.get('never') else 'by'
        v['deadline'] = deadline
        row = _row_at(rows, (deadline + offset) if deadline is not None else 1e9)
        if row is not None:
            v['at_t'] = round(float(row.get('t', 0.0)) - offset, 2)
            v['phase_then'] = (row.get('play_phase') or {}).get(team.lower()) or ''
            v['carrier_then'] = _who(directory, row.get('carrier') or '')
            v['players_then'] = _snapshot(row, team, directory, court=run.get('court', 'standard'))

    report = dict(ok=not failed, passed=len(verdicts) - len(failed), total=len(verdicts),
                  verdicts=verdicts, failed=failed, timeline=timeline, possession=possession,
                  events=events, score=list(score), ended=ended, team=team,
                  name=run.get('name') or '', sim_seconds=run.get('sim_seconds'))
    report['text'] = report_text(report)
    return report


def report_text(report):
    """The failure report as the compact text the converter puts back into the prompt."""
    lines = []
    lines.append('Run "%s" for %s: %.1f s simulated, final score White %d - %d Black.'
                 % (report.get('name', ''), report.get('team', 'White'),
                    float(report.get('sim_seconds') or 0.0), report['score'][0], report['score'][1]))
    lines.append('Expectations met: %d of %d.' % (report['passed'], report['total']))
    for v in report['verdicts']:
        when = ' at %.1f s' % float(v['at']) if v.get('at') not in (None, -1) else ''
        lines.append('  %s %s%s%s' % ('PASS' if v['ok'] else 'FAIL', v['id'], when,
                                      ' - ' + v['text'] if v.get('text') else ''))
    if report['timeline']:
        lines.append('Phase timeline: ' + ' -> '.join('%s @ %.1f s' % (e['phase'] or '(none)', e['t'])
                                                      for e in report['timeline'][:12]))
    ended = report.get('ended') or {}
    lines.append('The play %s at %.1f s in phase "%s".'
                 % ('ended' if ended.get('ended') else 'was still running', ended.get('t', 0.0),
                    ended.get('phase', '')))
    poss = [p for p in report['possession'] if p['to'] - p['from'] >= 0.2]
    if poss:
        lines.append('Possession: ' + ', '.join('%s %.1f-%.1f s' % (p['who'], p['from'], p['to'])
                                                for p in poss[:10]))
    if report['events']:
        lines.append('Events: ' + '; '.join('%s at %.1f s (%s)' % (e['kind'], e['t'], e['detail'])
                                            for e in report['events'][:12]))
    for v in report['failed']:
        head = 'Failed "%s"' % v['id']
        if v.get('when'):
            head += ' [%s]' % v['when']
        if v.get('kind') == 'never':
            head += ': it became true'
        elif v.get('deadline') is not None:
            head += ': still false at the %.1f s deadline' % float(v['deadline'])
        lines.append(head + '.')
        if v.get('at_t') is not None:
            lines.append('  At %.1f s: phase "%s", carrier %s.' % (v['at_t'], v.get('phase_then', ''),
                                                                   v.get('carrier_then', 'nobody')))
        for p in v.get('players_then') or []:
            lines.append('    %-3s u %.2f v %.2f %s breath %.2f%s%s'
                         % (p['pos'], p['u'], p['v'], 'down' if p['down'] else 'up  ', p['breath'],
                            ' CARRYING' if p['carrying'] else '',
                            ' rule ' + p['rule'] if p['rule'] else ''))
    return '\n'.join(lines)


def convert_check(play, team='White', seed=None, serve_dir=None, name=None,
                  config='DebugGame', seconds=None, timeout=300.0, poll=0.5, wait=True, court='standard'):
    """Run one play headlessly and return `run_report`'s verdict / report dict.

    The converter's inner loop (docs/coach_mode.md "Part 3"): build the run spec from the play's own
    `setup`, submit it to a warm `-SimServe` process when `serve_dir` is given (about 2 s per check)
    or start a one-shot batch otherwise, wait for `done.json`, then score. Extra keys on the way out:
    `run_path`, `out`, `spec` and, when something went wrong rather than merely failing, `error`."""
    S = _sim()
    play = load_play(play)
    group = _safe_name(name or play.get('name') or 'play')
    run_spec = run_spec_from_play(play, team=team, seed=seed, name=group, court=court)
    if seconds is not None:
        run_spec['seconds'] = float(seconds)
    run_spec['name'] = group + '_r0'
    errs = S.validate_run_spec(run_spec)
    if errs:
        return dict(ok=False, error='run spec: ' + '; '.join(errs), verdicts=[], failed=[], passed=0,
                    total=0, text='the play does not produce a valid run spec: ' + '; '.join(errs))
    batch = dict(batch=group, out=S.out_dir(group), hz=30, sample_hz=10, warmup=1.0, runs=[run_spec])
    out = batch['out']
    if serve_dir:
        S.serve_submit(batch, serve_dir)
    else:
        S.batch(group, spec=batch, build=False, launch=True, config=config)
    result = dict(out=out, spec=batch, run_path=out + '/' + run_spec['name'] + '.json')
    if not wait:
        result.update(ok=False, error='not waited for', verdicts=[], failed=[], passed=0, total=0, text='')
        return result

    import time
    deadline = time.time() + float(timeout)
    while time.time() < deadline:
        if os.path.exists(out + '/done.json'):
            break
        time.sleep(float(poll))
    else:
        result.update(ok=False, error='timed out after %.0f s waiting for %s/done.json' % (timeout, out),
                      verdicts=[], failed=[], passed=0, total=0,
                      text='the headless run did not finish within %.0f s' % timeout)
        return result

    done = {}
    try:
        with open(out + '/done.json', 'r', encoding='utf-8') as f:
            done = json.load(f)
    except Exception:
        pass
    if not os.path.exists(result['run_path']):
        msg = done.get('error') or 'the run produced no output file'
        result.update(ok=False, error=msg, verdicts=[], failed=[], passed=0, total=0,
                      text='the headless run failed: %s' % msg)
        return result
    with open(result['run_path'], 'r', encoding='utf-8') as f:
        run = json.load(f)
    report = run_report(run, team=team, play=play)
    report.update(result)
    return report


def help():
    return (
        'claude_playbook: coach-mode plays (docs/coach_mode.md)\n'
        '  pure: load_play(p) list_plays() validate_local(play) -> [errors]\n'
        '        frame(team) to_world(u, v, team, z) to_uv(x, y, team)   (u 0 own goal -> 1 their goal, v 0 left -> 1 right)\n'
        '        run_spec_from_play(play, team, seed, name, opponent_play) -> run spec\n'
        '        scenario_to_play(scenario) / load_scenarios()\n'
        '  editor: load(team, play) load_file(team, path) start() pause(on) step() restart() status()\n'
        '          validate(play) dump_vocabulary(path) run_spec_cpp(play, team)  (the engine\'s own BuildRunSpec)\n'
        '  demo:   cam(mode, position) speed(x) demo(on) ghost(team)   (Coach.Cam / Coach.Speed / Coach.Demo / Coach.Ghost)\n'
        '  batches: play_batch(name, plays, repeats, seed, build=True)   eval_batch(name, ids)   report(name)\n')
