#!/usr/bin/env python3
"""Pydantic v2 models for the coach-mode play format (docs/coach_mode.md "Part 1: the play format",
`Source/PoolSnorkeler/UwhPlaybook.h` as the engine parses it).

Two halves, so the file is useful with and without pydantic:

* **Pure** (no pydantic, runs on this project's Python 3.9): `play_to_dict` / `response_to_dict`,
  which turn either a plain dict or a parsed model into the exact JSON the engine's loader reads
  (aliases applied, `None`s dropped), and `POINT_FORMS` / `VERB_PARAMS` documentation constants.
* **Models** (`models()`, imports pydantic lazily): `Play`, `Setup`, `PlayerSetup`, `Phase`, `Rule`,
  `Transition`, `Expect`, `FormationOverride`, the point union and `PlayResponse`
  (`{play, questions, assumptions}`), which is what `Scripts/coach_convert.py` hands to
  `client.messages.parse(..., output_format=...)`.

    python3 Scripts/coach_schema.py --dump      # -> docs/coach_play.schema.json

The models are deliberately permissive where the engine is (a `do` may be a bare verb string or an
object; a point may be pitch / landmark / relative / named): the authority on what is legal is
`FUwhPlayLoader::Validate`, and `claude_playbook.validate_local` plus the vocabulary check in
`coach_convert` catch the rest before a play reaches the sim.
"""
import json
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
SCHEMA_PATH = os.path.join(ROOT, 'docs', 'coach_play.schema.json')

# The four ways of writing a point, for the prompt and for anyone reading this file.
POINT_FORMS = (
    ('pitch', '{"u": 0.62, "v": 0.94}', 'u 0 = our goal line, 1 = the goal we attack; '
                                        'v 0 = the attacker\'s LEFT wall, 1 = their RIGHT wall'),
    ('landmark', '"their_goal"', 'one of the landmark words'),
    ('relative', '{"from": "puck", "ahead": 250, "side": -300}', 'centimetres along the attack '
                                                                 'direction and the attacker\'s right'),
    ('named', '"wallLane"', 'a key of the play\'s "points" table (one level only)'),
)

TEAMS = ('any', 'White', 'Black')
FORMATIONS = ('3-3', '2-3-1', '3-2-1', '3-1-2', '2-2-2')
OPPONENT_MODES = ('default', 'static', 'passive', 'scripted')
BREATH_MODES = ('real', 'generous', 'off')

_MODELS = None


# ---- pure helpers (no pydantic) ---------------------------------------------------------------
def _plain(value):
    """A pydantic model / list / dict -> plain JSON data with aliases applied and Nones dropped."""
    dump = getattr(value, 'model_dump', None)
    if callable(dump):
        value = dump(by_alias=True, exclude_none=True)
    if isinstance(value, dict):
        return dict((k, _plain(v)) for k, v in value.items() if v is not None)
    if isinstance(value, (list, tuple)):
        return [_plain(v) for v in value]
    return value


def play_to_dict(play):
    """The play as the engine's loader wants it: a plain dict, aliases applied, `None`s dropped.

    Accepts a `Play` model, a `PlayResponse` model (its `play`), a JSON string or a dict."""
    if isinstance(play, str):
        return json.loads(play)
    inner = getattr(play, 'play', None)
    if inner is not None and not isinstance(play, dict):
        play = inner
    out = _plain(play)
    if isinstance(out, dict) and isinstance(out.get('play'), dict):
        out = out['play']
    return out


def response_to_dict(response):
    """`{play, questions, assumptions}` as plain data, whatever form the provider returned."""
    if isinstance(response, str):
        response = json.loads(response)
    data = _plain(response)
    if not isinstance(data, dict) or 'play' not in data:
        data = dict(play=data if isinstance(data, dict) else {}, questions=[], assumptions=[])
    return dict(play=data.get('play') or {},
                questions=list(data.get('questions') or []),
                assumptions=list(data.get('assumptions') or []))


# ---- the models (pydantic, imported lazily) ----------------------------------------------------
def available():
    """True when pydantic v2 can be imported in this interpreter."""
    try:
        import pydantic  # noqa: F401
        return int(str(pydantic.VERSION).split('.')[0]) >= 2
    except Exception:
        return False


def _build():
    from typing import Any, Dict, List, Optional, Union
    from pydantic import BaseModel, ConfigDict, Field

    class Base(BaseModel):
        model_config = ConfigDict(populate_by_name=True, extra='forbid')

    class PitchPoint(Base):
        """{"u": 0.62, "v": 0.94}: u along the attack direction, v across the pool."""
        u: float = Field(description='0 = our goal line, 1 = the goal we attack')
        v: float = Field(description="0 = the attacker's LEFT wall, 1 = their RIGHT wall")

    class RelativePoint(Base):
        """{"from": "puck", "ahead": 250, "side": -300}: centimetres off a landmark or a position."""
        from_: str = Field(alias='from', description='a landmark, a named point, or a position name')
        ahead: Optional[float] = Field(None, description='cm along the attack direction')
        behind: Optional[float] = Field(None, description='cm against the attack direction')
        side: Optional[float] = Field(None, description="cm along the attacker's right (+ = right)")

    # A landmark word or a key of the play's "points" table is written as a bare string.
    Point = Union[PitchPoint, RelativePoint, str]

    class ScreenTarget(Base):
        opponent: Optional[str] = Field(None, description='"nearest" or one of THEIR position names')
        from_: Optional[Point] = Field(None, alias='from', description='the point being screened off')

    class Action(Base):
        """The object form of a `do`. Exactly one verb key is set; the rest are its parameters."""
        go_to: Optional[Point] = None
        hold: Optional[Point] = None
        carry_to: Optional[Point] = None
        pass_to: Optional[str] = Field(None, description='the receiving position name')
        dump: Optional[Union[Point, str]] = Field(None, description='a point or "away_from_threat"')
        screen: Optional[Union[ScreenTarget, str]] = None
        face: Optional[Point] = Field(None, description='the verb when alone, else a modifier of hold / go_to')
        press: Optional[Dict[str, Any]] = None
        steal: Optional[Dict[str, Any]] = None
        # parameters
        speed: Optional[str] = Field(None, description='cruise | sprint')
        depth: Optional[str] = Field(None, description='auto | bottom | surface')
        style: Optional[str] = Field(None, description='direct | wall | shield')
        kind: Optional[str] = Field(None, description='auto | bump | flick')
        contain: Optional[str] = Field(None, description='none | open | wall')
        lead: Optional[float] = Field(None, description='seconds of receiver velocity to lead a pass by')
        require_clear_lane: Optional[bool] = None

    class Rule(Base):
        """One row of a position's first-match decision list: a `when` plus a `do` OR nested `rules`."""
        id: Optional[str] = None
        when: Optional[str] = Field(None, description='a condition; omitted = always')
        do: Optional[Union[str, Action]] = Field(None, description='a bare verb, or the object form')
        rules: Optional[List['Rule']] = Field(None, description='the sub-tree form, instead of `do`')

    class Transition(Base):
        to: str = Field(description='a phase id, or "end"')
        when: str = Field(description='a condition, or "manual"')

    class Phase(Base):
        id: str
        caption: Optional[str] = Field(None, description='what the group reads on screen')
        rules: Optional[Dict[str, List[Rule]]] = Field(None, description='position (or "*") -> rule list')
        next: Optional[List[Transition]] = Field(None, description='required unless terminal')
        terminal: Optional[bool] = None
        pause_on_enter: Optional[bool] = None

    class Expect(Base):
        """Either "true by `by` seconds" or "never true (until `until`)"; exactly one of the two."""
        id: str
        when: str
        by: Optional[float] = None
        never: Optional[bool] = None
        until: Optional[str] = Field(None, description='required with `never`')
        after: Optional[str] = Field(None, description='the check only arms once this is true')
        text: Optional[str] = Field(None, description='the teaching summary line')

    class PlayerSetup(Base):
        at: Optional[Point] = None
        u: Optional[float] = None
        v: Optional[float] = None
        down: Optional[bool] = Field(None, description='true = on the bottom, false = at the surface')
        breath: Optional[float] = Field(None, description='0..1')
        script: Optional[str] = Field(None, description='an opponent sentence under opponents: scripted')

    class Setup(Base):
        kickoff: Optional[bool] = Field(None, description='a plain restart from the walls')
        puck: Optional[Point] = None
        carrier: Optional[str] = Field(None, description='one of OUR positions')
        players: Optional[Dict[str, PlayerSetup]] = Field(None, description='position (or "*") -> placement')
        roster: Optional[List[str]] = Field(None, description='our positions when short-handed')
        opponents: Optional[str] = Field(None, description='default | static | passive | scripted')
        opponent_players: Optional[Dict[str, PlayerSetup]] = None
        opponent_carrier: Optional[str] = None
        opponent_count: Optional[int] = None
        opponent_skills: Optional[Dict[str, Dict[str, float]]] = Field(
            None, description='their position (or "*") -> skill values over the demo profile, e.g. {"CF": {"SwimSpeed": 190}}')
        opponent_start: Optional[str] = Field(None, description='mirror_surface | advantage_line | advantage_taker')
        breath: Optional[str] = Field(None, description='real | generous | off')
        referees: Optional[int] = Field(None, description='0..3')
        seed: Optional[int] = None
        seconds: Optional[float] = Field(None, description='play length when no terminal phase ends it')

    class PositionOverride(Base):
        """One position's row, play-frame centimetres [ahead, side] (side + = the strong side)."""
        loose: Optional[List[float]] = None
        team: Optional[List[float]] = None
        opp: Optional[List[float]] = None
        cycles: Optional[bool] = None
        deep_swing: Optional[bool] = None
        swing_receiver: Optional[bool] = None
        class_: Optional[str] = Field(None, alias='class',
                                      description='Forward | Wing | Centre | Back | FullBack, for a custom base')

    class FormationOverride(Base):
        base: Optional[str] = Field(None, description='one of the five names, or "custom"')
        order: Optional[List[str]] = Field(None, description='dealing order for a custom base')
        positions: Optional[Dict[str, PositionOverride]] = None

    class Play(Base):
        """One coach-mode play (docs/coach_mode.md "Part 1")."""
        name: str
        version: int = 1
        description: str = Field(description="the coach's sentence, in the coach's words")
        team: Optional[str] = Field('any', description='any | White | Black')
        formation: Optional[str] = Field(None, description='3-3 | 2-3-1 | 3-2-1 | 3-1-2 | 2-2-2')
        formation_override: Optional[FormationOverride] = None
        points: Optional[Dict[str, Union[PitchPoint, RelativePoint]]] = None
        setup: Optional[Setup] = None
        phases: Optional[List[Phase]] = Field(None, description='empty for a Tier 1 formation-only play')
        expect: Optional[List[Expect]] = Field(None, description='at least three')
        notes: Optional[str] = Field(None, description="free text for the coach's play card")

    class PlayResponse(Base):
        """What the converter asks the model for."""
        play: Play
        questions: List[str] = Field(default_factory=list,
                                     description='ambiguities that CHANGE the play; non-empty blocks')
        assumptions: List[str] = Field(default_factory=list,
                                       description='defaults taken, shown to the coach')

    Rule.model_rebuild()

    class NS(object):
        pass

    ns = NS()
    for name, obj in (('PitchPoint', PitchPoint), ('RelativePoint', RelativePoint),
                      ('ScreenTarget', ScreenTarget), ('Action', Action), ('Rule', Rule),
                      ('Transition', Transition), ('Phase', Phase), ('Expect', Expect),
                      ('PlayerSetup', PlayerSetup), ('Setup', Setup),
                      ('PositionOverride', PositionOverride), ('FormationOverride', FormationOverride),
                      ('Play', Play), ('PlayResponse', PlayResponse)):
        setattr(ns, name, obj)
    return ns


def models():
    """The model namespace (built once). Raises ImportError with a clear message without pydantic."""
    global _MODELS
    if _MODELS is None:
        try:
            _MODELS = _build()
        except ImportError as e:
            raise ImportError('coach_schema needs pydantic v2 (pip install pydantic): %s' % e)
    return _MODELS


def play_model():
    return models().Play


def response_model():
    return models().PlayResponse


def json_schema(which='play'):
    """The JSON schema of the Play (default) or of the whole PlayResponse."""
    model = response_model() if which == 'response' else play_model()
    return model.model_json_schema(by_alias=True)


def parse_play(data):
    """Validate a play dict against the model; returns the model instance (raises ValidationError)."""
    return play_model().model_validate(data)


def validate_play_dict(data):
    """[] when the play matches the schema, else a list of 'loc: message' strings."""
    try:
        parse_play(data)
        return []
    except Exception as e:
        errors = getattr(e, 'errors', None)
        if callable(errors):
            return ['%s: %s' % ('.'.join(str(p) for p in err.get('loc', ())), err.get('msg'))
                    for err in errors()]
        return [str(e)]


def dump_schema(path=None):
    """Write the Play schema to docs/coach_play.schema.json (checked in). Returns the path."""
    path = path or SCHEMA_PATH
    schema = json_schema('response')
    schema['$schema'] = 'http://json-schema.org/draft-07/schema#'
    schema['title'] = 'Underwater Hockey coach-mode play (docs/coach_mode.md Part 1)'
    d = os.path.dirname(path)
    if d and not os.path.isdir(d):
        os.makedirs(d)
    with open(path, 'w') as f:
        json.dump(schema, f, indent=1, sort_keys=True)
        f.write('\n')
    return path


def main(argv=None):
    argv = list(sys.argv[1:] if argv is None else argv)
    if '--dump' in argv:
        if not available():
            sys.stderr.write('coach_schema --dump needs pydantic v2 (pip install pydantic)\n')
            return 2
        i = argv.index('--dump')
        path = argv[i + 1] if len(argv) > i + 1 and not argv[i + 1].startswith('-') else None
        print('wrote %s' % dump_schema(path))
        return 0
    print(__doc__.strip())
    print('\npydantic available: %s' % available())
    return 0


if __name__ == '__main__':
    sys.exit(main())
