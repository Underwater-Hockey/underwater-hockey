# Coach mode: scripted plays for bots, and a coach-to-play converter

Status: **M1 (playbook runtime) built and verified headlessly, 2026-09-15**; M2 to M5 are still
plans. See "M1 as built" at the end for what landed and where it differs. Companion docs:
`docs/ai_tactics.md` (the bot tree the plays sit on top of), `docs/sim_harness.md` (the headless
runner that will verify plays), `docs/referees.md` (match phases the plays must respect).

## What the coach asked for, and the adjustments

Two ideas came in:

1. a **dynamic decision-tree format** that can be handed to a bot at run time;
2. an **LLM conversion** of a coach's plain-language instructions (formation + what each player
   does) into one of those trees per bot, so a play can be simulated and shown to a group.

Both are kept. Five adjustments make the result robust instead of fragile:

| # | Adjustment | Why |
|---|---|---|
| A | **A play is a layer over the existing bot tree, not a replacement for it.** Every scripted action is one of a small set of verbs that map onto helpers `ASnorkelerAIController` already has (`SwimToPoint`, `HoldStation`, `SwimToPuck`, the `Steal` branch, `TryHandoff` / `TrySwing` aiming, `ReleasePuckWithStick`). Breathing physics, the stuck watchdog, wall clamps, steering and depth discipline stay in C++. | A from-scratch tree would have to re-derive 3000 lines of tuned behaviour and would drown when the swimmer ran out of air. Keeping the verbs high level also keeps the LLM's job to *which* and *when*, never *how*. |
| B | **Team-level phases, per-position rule lists.** "When LW reaches the wall, CB passes" is a condition on the whole team, so phases and their transitions live in one place (a world subsystem) and each bot only evaluates the rules of its own position inside the current phase. Each rule list is a top-down first-match decision list, i.e. a flattened decision tree, with optional nesting for sub-trees. | Per-bot trees that each try to infer "the phase" from the world drift apart. One clock, one phase, every bot agrees. |
| C | **Whiteboard coordinates.** Plays are written in a team-relative pitch frame (`u` along the attack direction, `v` from the attacker's left wall to their right wall, both 0..1), plus named landmarks and puck/player-relative offsets. The same file runs for either team and mirrors on request. | Coaches draw on a pitch diagram. The bots' internal "strong side" frame is right for the AI and wrong for a human reading a play. |
| D | **Every play carries `expect` checks and is verified in the simulator before it is shown.** The converter's loop is convert, validate, run headless, score the expectations, revise (bounded), then present. | An LLM will get a side, a player or a timing subtly wrong on a real share of plays. The sim harness already runs 20x real time; using it makes the conversion self-checking instead of hopeful. |
| E | **Presentation is part of the deliverable**: a coach camera, on-screen phase captions and position labels, slow motion, pause / step / restart, a deterministic "demo" profile (no reaction delay, no steering noise, fixed skills, seeded RNG) and a ghost preview of the intended paths. | "Demonstrate to a group" is the whole point; a correct play nobody can read from the side of the pool is not a result. |

Two tiers of authoring fall out of this, and the converter picks the one the instruction needs:

* **Tier 1, a formation override**: a custom slot table in the exact shape of the existing
  `FSnorkelerAiPositionDef` rows (Loose / TeamCarries / OpponentCarries per position, plus the
  cycle / swing flags). "Play our 3-3 with the backs deeper and the weak-side forward wider" is a
  formation override and needs no script at all; the normal tree does the rest.
* **Tier 2, a scripted play**: phases, rules, expectations. "RW drives the right wall, when it is
  contained swing it across to LW, LW carries up the open side and shoots."

A play may use both (a formation for everybody not named in the rules).

---

## Architecture

```
                 coach's words
                      |
      [3] Converter (Python, Claude API, structured output)
            prompt = frame + vocabulary dump + glossary + example plays
                      |  play JSON (+ expect, + questions)
                      v
      validate (schema, then C++ condition/ref check) --> fix loop
                      |
      run headless (SimHarness, "plays" in the run spec) --> expectations pass/fail --> revise (<= 3)
                      |
                      v
      [1] Playbook runtime (C++)                      [2] Coach presentation (C++)
      UUwhPlaybookSubsystem: phases, clock, events    ACoachCameraPawn, HUD overlay,
      ASnorkelerAIController hook: scripted action    console: Coach.Load/Run/Pause/Step/Speed
      APuck / formation override / expectations       demo profile, ghost preview
```

Files (all new unless noted):

| File | Role |
|---|---|
| `Source/PoolSnorkeler/UwhPlaybook.h/.cpp` | Plain C++ data model for a play (no `USTRUCT`s except tunables), the JSON loader, the condition-expression parser, the validator, the vocabulary dump. |
| `Source/PoolSnorkeler/UwhPlaybookSubsystem.h/.cpp` | `UTickableWorldSubsystem`: loaded play per team, phase state machine, play clock, edge-triggered events (pass sent / received, steal, goal, puck loose), named points, expectation scoring, `GetActiveRule(bot)`. |
| `Source/PoolSnorkeler/SnorkelerAIController.*` (edit) | One hook in `Tick` after the breath / reaction bookkeeping: if the subsystem has a scripted action for me, execute it and return; `default` falls through to the existing tree. New helpers `PassTo`, `CarryToward`, `Screen`. `SnorkelerAiFindPosition` consults the formation override first. |
| `Source/PoolSnorkeler/SimHarness.*` (edit) | Run spec gains `"plays"`; rows gain `"play_phase"` and per-pawn `"rule"`; run file gains `"expect"` results. |
| `Source/PoolSnorkeler/CoachCameraPawn.h/.cpp` | Overhead / follow / player-eye camera for the demo, driven by console and touch. |
| `Source/PoolSnorkeler/SnorkelerHUD.*` (edit) | `DrawCoachOverlay`: phase caption, position labels, intent lines, expectation ticks, ghost paths. |
| `Content/Playbook/*.json` | Hand-written example plays (also the converter's few-shot examples and the test fixtures). |
| `Content/Python/claude_playbook.py` | Editor-side: load / run / validate / dump vocabulary / run-and-score through `claude_sim` and `claude_experiments`. |
| `Scripts/coach_convert.py` | Plain CPython converter: Claude API, schema, loop, report. |
| `tests/test_playbook.py` | Schema + example plays + a Python mirror of the coordinate frame. |
| `docs/coach_play.schema.json` | The JSON schema, exported from the converter's Pydantic model and checked in. |

**Rebuild note.** `UUwhPlaybookSubsystem` and `ACoachCameraPawn` are new `UCLASS`es, so the first
build is a full `setup.bat` / `rebuild_full` with the editor closed. Everything inside the play data
model is deliberately plain C++ (no reflection), so the parser, verbs and conditions iterate under
Live Coding and the DebugGame sim DLL.

---

## Part 1: the play format

A play is one JSON document. Top level:

```json
{
  "name": "wall-swing",
  "version": 1,
  "description": "Drive the right wall with RW; when contained, swing across to LW who carries up the open side and shoots.",
  "team": "any",
  "formation": "2-3-1",
  "formation_override": null,
  "points": { "wallLane": {"u": 0.62, "v": 0.94}, "swingSpot": {"u": 0.45, "v": 0.22} },
  "setup": { ... },
  "phases": [ ... ],
  "expect": [ ... ],
  "notes": "free text the coach sees on the HUD's play card"
}
```

* `team`: `"any"` (the file is written for "us", whichever side loads it), or `"White"` / `"Black"`.
  A run spec loads one play per side; an opponent side with no play runs its normal AI.
* `formation`: one of the five known names, or omitted to keep the game mode's setting.
* `formation_override`: Tier 1. Same rows as `docs/ai_tactics.md` "The tables", in play-frame
  centimetres, optional per position; anything omitted keeps the built-in value.

  ```json
  "formation_override": { "base": "3-3",
    "positions": { "LB": {"loose": [-520, -250], "team": [-480, -280], "opp": [-520, -250]},
                   "LF": {"loose": [300, -420]} } }
  ```

### The frame

Coordinates are given in one of four ways, and every place that takes a point takes any of them:

| Form | Example | Meaning |
|---|---|---|
| Pitch | `{"u": 0.62, "v": 0.94}` | `u` 0 = own goal line, 1 = the goal we attack; `v` 0 = the attacker's **left** wall, 1 = their **right** wall (facing the goal). World = `OwnGoalLine + A * u * 2500 + R * (v - 0.5) * 1500`, where `A` is the unit attack direction (+X White, -X Black) and `R = Up x A` is the attacker's right (+Y for White, -Y for Black; UE is left-handed). The court is X 1250..3750, Y 500..2000. |
| Landmark | `"their_goal"` | `own_goal`, `their_goal`, `centre`, `left_wall`, `right_wall`, `strong_wall`, `weak_wall` (the wall the puck is nearest / furthest, the AI's own idiom), `own_corner_left/right`, `their_corner_left/right`, `puck`, `puck_rest` (predicted stop point), `carrier`. |
| Relative | `{"from": "puck", "ahead": 250, "side": -300}` / `{"from": "RW", "behind": 200}` | Offsets in centimetres along `A` (`ahead` / `behind`) and `R` (`side`, + = right). `from` is a landmark or a position. |
| Named | `"wallLane"` | A key of `points`. |

**One whiteboard.** Every point in a play, including `setup.opponent_players` and any `opponent(POS)`
reference, is in OUR frame: the coach draws one picture, so "their last back at u 0.78" is deep in
the end we attack. Only an opposing bot's facing uses its own attack direction.

Rules of thumb for the converter: use pitch coordinates for where players start and where they go,
relative offsets for "support 2 m behind the carrier", landmarks for goals and walls.

### `setup`: the starting picture

```json
"setup": {
  "puck": {"u": 0.35, "v": 0.85},
  "carrier": "RW",
  "players": {
    "RW": {"at": {"u": 0.32, "v": 0.85}, "down": true, "breath": 0.9},
    "LW": {"at": "swingSpot", "down": true},
    "*":  {"down": true}
  },
  "opponents": "default",
  "breath": "generous",
  "referees": 0,
  "seed": 7
}
```

* `players` is keyed by position; `"*"` is the default for the rest. Anything not placed starts on
  its own wall as a kick-off does. Positions come from the roster the way they do today (the human
  first, then bots in name order), so a play written for six positions works with six bots. With
  fewer players the unfilled positions' rules are ignored; with more, the extra bots run the normal tree.
* `opponents`: `"default"` (their normal AI), `"static"` (they hold where they are placed),
  `"passive"` (position and cover but never steal), or `"scripted"` (the other side loaded its own play).
  The converter will set `"static"` or `"passive"` when the coach is teaching shape, `"default"` when
  teaching a play against a live defence.
* `breath`: `"real"`, `"generous"` (lung capacity x2, recovery /2), or `"off"` (never drains). A
  demonstration of a 40 s pattern under real breath rules simply cannot finish, and the failure
  ("CF surfaced at 22 s") is more useful reported by `expect` than hidden.
* `referees`: 0..3 (0 keeps the water clear for a whiteboard demo).
* `seed`: the run is deterministic in demo mode (below), so a coach sees the same clip twice.

### `phases`, rules and actions

```json
"phases": [
  { "id": "drive", "caption": "RW drives the wall; LW waits off the far wall",
    "rules": {
      "RW": [ {"when": "me.carrying", "do": {"carry_to": "wallLane", "style": "wall"}},
              {"do": "default"} ],
      "LW": [ {"do": {"hold": "swingSpot", "face": "puck"}} ],
      "C":  [ {"do": {"hold": {"from": "puck", "behind": 200}, "face": "puck"}} ],
      "*":  [ {"do": "default"} ]
    },
    "next": [ {"to": "swing", "when": "player(RW).stalled(2.0) or opponents_within(puck, 250) >= 2"},
              {"to": "fail",  "when": "puck.carrier is opponent"} ] },

  { "id": "swing", "caption": "Contained: swing across to LW",
    "rules": {
      "RW": [ {"when": "me.carrying", "do": {"pass_to": "LW", "kind": "flick"}}, {"do": "default"} ],
      "LW": [ {"when": "me.carrying", "do": {"carry_to": "their_goal", "style": "direct"}},
              {"do": {"hold": "swingSpot", "face": "puck"}} ] },
    "next": [ {"to": "finish", "when": "player(LW).carrying"},
              {"to": "fail",   "when": "puck.carrier is opponent or t_in_phase > 6"} ] },

  { "id": "finish", "caption": "LW cuts up the open side and shoots",
    "rules": {
      "LW": [ {"when": "me.dist_to(their_goal) < 230", "do": "shoot"},
              {"when": "me.carrying", "do": {"carry_to": "their_goal", "style": "direct"}},
              {"do": "default"} ],
      "*":  [ {"do": "default"} ] },
    "next": [ {"to": "end", "when": "event.goal"} ] },

  { "id": "fail", "caption": "Turnover: play normally", "rules": {"*": [{"do": "default"}]}, "terminal": true },
  { "id": "end", "terminal": true }
]
```

* A phase's `rules` map a position (or `"*"`) to an ordered list. Each tick the bot walks its own
  list top-down and takes the first rule whose `when` holds (no `when` = always). A rule may carry a
  nested `"rules"` list instead of a `do`, which is the sub-tree form:
  `{"when": "me.carrying", "rules": [ {"when": "threat < 150", "do": {"carry_to": ..., "style": "shield"}}, {"do": {"carry_to": ...}} ]}`.
* `next` is evaluated once per tick by the subsystem, in order, before any bot ticks; the first true
  transition wins. `terminal` phases end the play; a play with no terminal phase ends on `t_in_play`
  reaching `setup.seconds` (default 40). Every non-terminal phase must have at least one `next`
  (the validator enforces it), and `"when": "manual"` is allowed for a coach who wants to step through
  with `Coach.Next`.
* `caption` is what the group reads on screen when the phase starts.

**Verbs.** Each maps onto something the controller already does; the right column is the seam.

| `do` | Parameters | Controller seam |
|---|---|---|
| `"default"` | | Fall through to the normal tree for this tick. |
| `{"go_to": P}` | `speed`: `cruise` / `sprint`; `depth`: `bottom` / `surface` / `auto` | `SwimToPoint` with the depth intent forced instead of `UpdateDepth`'s own rule. |
| `{"hold": P}` | `face`: a point | `SwimToSupport` then `HoldStation`. |
| `"chase_puck"` | | `SwimToPuck` on `PredictPuckRest`; the pawn's own pick-up does the rest. |
| `"press"` / `"steal"` | `contain`: `open` / `wall` / `none` | The `Steal` branch (`press` approaches, `steal` also calls `TryStealPuck` inside `StealRadius`). |
| `{"carry_to": P}` | `style`: `direct` (straight line), `wall` (hug the nearest wall, `WallHugBodyDistance`), `shield` (run the existing threat-aware heading scorer with `P` as the goal) | `AttackGoal` with a new `ScriptCarryTarget` replacing `GetAttackGoalPoint`; `wall` and `shield` reuse the wall-drive and `ScoreCarryHeadings` code paths. |
| `{"pass_to": POS}` | `kind`: `bump` / `flick` / `auto` (by distance); `lead`: seconds (default `PassLeadSeconds`); `require_clear_lane`: bool (default false) | New `PassTo(Receiver, kind)`: the aiming half of `TryHandoff` / `TrySwing` with a chosen receiver, then `ReleasePuckWithStick`. Marks the receiver `expecting_pass` so their default tree treats it as `ChasePuck(receive)`. |
| `"shoot"` | | `ReleasePuckWithStick(false)` aimed at the goal mouth, inside `ShootDistance`; outside it the rule is a no-op and the next rule applies, so pair it with a `carry_to`. |
| `{"dump": DIR}` | `DIR`: a point or `"away_from_threat"` | The `BreatheUp(forced-dump)` code. |
| `"surface"` / `"dive"` / `"stay_down"` | | `SetVertical`. |
| `{"screen": {"opponent": "nearest" / POS-of-theirs, "from": P}}` | | Geometry: hold the point on the segment opponent-to-`P` at 120 cm from the opponent, face them. New small helper. |
| `{"face": P}` | | Control rotation only. |
| `"wait"` | | Hold station where I am. |

Verbs are the whole surface area a play can touch. Adding one is a C++ change and a vocabulary
change (below); do not add one until a real coaching instruction cannot be expressed without it.

**Conditions.** A tiny expression language; strings, because they are what the LLM and a human read
in a caption. Grammar (EBNF-ish):

```
expr    := or
or      := and ("or" and)*
and     := not ("and" not)*
not     := "not" not | cmp
cmp     := term (("<" | "<=" | ">" | ">=" | "==" | "!=" | "is" | "is not") term)?
term    := number | ident | call | "(" expr ")"
call    := ident "(" (arg ("," arg)*)? ")"
ident   := name ("." name)*
arg     := expr | string
```

Sensors (the `ident` / `call` set; all evaluated from the asking bot's point of view):

| Sensor | Type | Notes |
|---|---|---|
| `phase`, `t_in_phase`, `t_in_play` | string / s / s | |
| `me.carrying`, `me.down`, `me.surfaced`, `me.breath`, `me.speed` | bool / bool / bool / 0..1 / cm/s | |
| `me.at(P)`, `me.dist_to(P)`, `me.stalled(s)` | bool / cm / bool | `at` = inside `SlotHoldDistance`; `stalled` = under `StuckSpeed` x 3 for `s` seconds. |
| `player(POS).*` | same as `me.*` | A teammate by position; `opponent(POS).*` for theirs. |
| `puck.loose`, `puck.moving`, `puck.carrier` | bool / bool / `me` / `teammate` / `opponent` / `none` / a position | `puck.moving` is a LOOSE puck sliding or flying (a carried puck is not "moving"); `puck.carrier is opponent`, `puck.carrier == RW`. |
| `puck.at(P)`, `puck.dist_to(P)`, `puck.u`, `puck.v` | | Pitch coordinates of the puck. |
| `threat` | cm | Nearest opponent blade to the puck (`FindNearestThreat`). |
| `opponents_within(P, cm)`, `teammates_within(P, cm)`, `teammates_down` | int | |
| `lane_clear(A, B)` | bool | `IsLaneSafe`. |
| `event.goal`, `event.pass_sent`, `event.pass_received`, `event.steal`, `event.turnover`, `event.puck_loose` | bool | Edge-triggered: true for the one tick the event happened, per phase. `event.pass_received(LW)` narrows it. |
| `manual` | bool | True for the tick after `Coach.Next`. |

The parser lives in C++ (`UwhPlaybook.cpp`, a recursive-descent parser of about 300 lines) and is
the single evaluator. The validator reports `phase drive / RW / rule 2: unknown sensor "me.breth"`.

### `expect`: what the coach meant

```json
"expect": [
  {"id": "swing-by-8",  "by": 8,  "when": "phase == swing",           "text": "the wall drive gets contained and we swing"},
  {"id": "lw-has-it",   "by": 12, "when": "player(LW).carrying",      "text": "LW receives the swing"},
  {"id": "goal",        "by": 25, "when": "event.goal"},
  {"id": "no-turnover", "never": true, "when": "puck.carrier is opponent", "until": "phase == finish"}
]
```

Each entry is either "this becomes true by `by` seconds" or "this is never true (until `until`)".
The subsystem scores them live (the HUD shows a tick / cross per entry as the play runs) and the
sim harness writes them to the run file. They are the converter's success criterion, and they double
as the teaching summary ("LW received the swing at 9.4 s; goal at 17.1 s").

---

## Part 1 runtime: how it plugs into the existing bots

### The hook in `ASnorkelerAIController::Tick`

The order today is: dead ball, timers, `GatherTeam`, role / position dealing, stuck watchdog, puck
and holder, reaction events, `UpdateFieldContext` / `UpdateAssignments`, the breath rule, the
reaction gate, **pick the state**, act. The script hook goes between the reaction gate and "pick the
state":

```cpp
if (const FUwhPlayRule* Rule = Playbook ? Playbook->GetActiveRule(Me, AssignedPosition) : nullptr)
{
    if (!Rule->IsDefault())
    {
        ExecuteScriptedAction(Me, MC, *Rule);   // sets State = Scripted, SubState = "<phase>/<rule id>"
        return;
    }
}
// ... existing: EUwhAiState Want = ...
```

What still wins over a script, in order:

1. the dead ball (`TickReturnToWall`), unchanged: a play is paused between a goal and the buzzer;
2. an **empty chest**: `bBreathRecovering` from `IsLow()` still forces `BreatheUp` unless the play
   set `breath: off`. The play's `expect` reports it; the swimmer never drowns for a demo;
3. `Recover` (the stuck watchdog), unchanged;
4. the reaction gate, which the demo profile sets to zero anyway.

The early-surface team rule, `PressCount`, the claim / press assignment, the position slot tables and
the threat-aware carry are all *inside* the tree and therefore bypassed by any non-`default` rule.
A `default` rule hands the tick to the tree as if there were no play, so "everybody else plays
normally" costs nothing.

`EUwhAiState` gains `Scripted`; `GetAiDetail()` returns `Scripted(drive/RW#1)` so every existing
log, sample row and metric keeps working (`claude_metrics` reads unknown states as "other").

### The subsystem

`UUwhPlaybookSubsystem : UTickableWorldSubsystem`:

* `LoadPlay(EUwhTeam, const FString& Json, FString& OutError)`, `UnloadPlay(Team)`, `Start()`,
  `Pause()`, `Step()` (manual transition), `Restart()` (re-applies `setup`), `GetPhase(Team)`.
* Advances once per frame, **lazily on the first `GetActiveRule` call of that frame** (keyed on
  `GFrameCounter`), rather than from its own tick: a `UTickableWorldSubsystem` ticks from
  `UWorld::Tick` with no guaranteed order against actor ticks, and the play must advance before any
  controller reads it. The advance: clock, events collected from the puck / game mode delegates
  (`APuckActor` gets `OnReleased` / `OnPickedUp` / `OnTransferred` multicast delegates; the game
  mode's `ScoreGoal` raises `OnGoal`), then `next`, then `expect`. A frame in which no bot asks
  (every position `default`) still advances from a cheap `UTickableWorldSubsystem::Tick` fallback.
* `GetActiveRule(Bot, Position)`: walks the bot's rule list for the current phase and returns the
  first whose condition holds. Conditions are evaluated against a per-tick `FUwhPlayContext`
  (puck, holder, rosters, frame vectors) built once per tick, not per bot.
* `ApplySetup()` reuses `USimScenarioLibrary::SetupScenarioFromObject`: a play's `setup` is
  translated into the existing run-spec `place` / `carrier` / `puck` / `referees` fields, so the
  spawn and placement code is not duplicated.
* Formation override: `SnorkelerAiFindPosition` becomes `UwhFindPosition(World, Team, Formation,
  Position)` which asks the subsystem first and falls back to the static table.
* Exposes `DumpVocabulary()`: every verb with its parameters and every sensor with its type, as JSON,
  generated from the same registry tables the parser uses. The converter's prompt is built from this
  file, so the LLM can never be told about a verb the engine lacks.

### Demo profile (determinism)

`Coach.Demo 1` (also set by `Coach.Run`) applies, for every bot: `SteeringNoiseDegrees` 0,
`Skills.ReactionMin/Max` 0, a fixed `Demo` skill profile per position (so RW is the same swimmer in
every run), `FMath::RandInit(setup.seed)`, and `FApp::SetUseFixedTimeStep(true)` at 1/60 s while a
play runs in PIE (the same mechanism the headless harness uses; with `slomo 0.25` the render easily
keeps up). Runs are then reproducible for the length of a play. `Coach.Demo 0` restores the match
tuning.

### The sim harness

Run spec: `"plays": {"White": <play object or "file:Content/Playbook/wall-swing.json">, "Black": ...}`.
`SetupScenario` loads them after the bots exist and before the buzzer. Rows gain `"play_phase"`
(string) and each pawn `"rule"` (`"drive/RW#1"` or `""`). The run file gains
`"expect": [{"id", "ok", "at"}]`. `claude_metrics` adds `play_phase_times`, `play_expect_pass`,
`play_completed`. `claude_sim` gets a `play(seed, path, opponents='default')` preset.

For the converter's loop a 55 s process boot per check is too slow. Add `-SimServe=<dir>` to the
harness: the process stays up after its batch and runs any `spec.json` dropped into the directory,
writing results beside it. One warm process then verifies a play in about 2 s of wall time.

### Console

`Coach.Load <file|name> [team]`, `Coach.Unload [team]`, `Coach.Run`, `Coach.Pause`, `Coach.Resume`,
`Coach.Next`, `Coach.Restart`, `Coach.Status`, `Coach.Validate <file>`, `Coach.DumpVocabulary`,
`Coach.Speed <x>`, `Coach.Demo 0|1`, `Coach.Cam overhead|follow|eye [POS]|free|off`, `Coach.Follow 0|1`,
`Coach.Zoom <cm>`, `Coach.Ghost [team]`. They are `FAutoConsoleCommandWithWorldAndArgs` registered
by the subsystem, not `Exec` functions on the game mode, and are mirrored in `claude_playbook.py` so
Claude / the converter can drive them through `exec_python`. The overlay's toggles are console
variables: `snorkeler.CoachOverlay`, `snorkeler.CoachLabels`, `snorkeler.CoachGhost`.

---

## Part 2 of the runtime: showing it to a group

* **`ACoachCameraPawn`**: the human's pawn is parked as `bSpectator` (as the harness already does)
  and the player controller possesses the camera pawn. Modes: `overhead` (the Python recipe in
  `claude_sim._overhead_setup` made permanent: straight down from ~9 m with the water plane hidden,
  pan with the right stick / drag, zoom with the wheel / pinch, optional follow-puck), `follow`
  (chase cam behind the carrier), `<POS>` (that player's mask view via the existing FPV camera),
  `free`. On the phone the touch controller already knows how to read a drag and two buttons.
* **HUD overlay** (`DrawCoachOverlay`, canvas only): the play name and current caption top-centre;
  a position label above every swimmer (`Canvas->Project` on the skull joint, colour by team, the
  carrier boxed); an intent line from each scripted bot to its current target point; the `expect`
  list bottom-right with tick / cross / pending; the play clock. `Coach.Ghost 1` draws the setup
  positions and every `go_to` / `carry_to` / `pass_to` path of the *first* phase as dashed lines
  before `Coach.Run`, which is the whiteboard picture the coach starts from.
* **Pacing**: `Coach.Speed` (time dilation), `Coach.Pause`, `Coach.Next`. A phase with
  `"pause_on_enter": true` stops the clock when it starts so the coach can talk to the caption;
  `Coach.Run` continues.
* **The coach as a player**: with `human: "play"` the human takes a position (index 0 of the roster,
  as today) and the play's rules for that position become on-screen cues instead of control:
  the caption plus a target marker and a line to it ("LW: hold off the far wall"), scored by
  the same `expect` list. Stretch goal, but cheap once the overlay exists.
* **Replay**: because the demo profile is deterministic, `Coach.Restart` is the replay. A recorded
  clip for sharing is `claude_recorder` as today (`S.visual(...)`), later a `Coach.Record` that
  writes the frames without the Python.

---

## Part 3: the converter

### Pipeline

```
coach text (+ team, roster size, formation in force, optional pitch sketch as an image)
  -> Claude (claude-opus-5, structured output = the Play schema, adaptive thinking, effort high)
  -> Python schema validation (Pydantic)                     -> on error: re-ask with the error
  -> C++ validation (Coach.Validate via the editor)          -> on error: re-ask with the error
  -> headless run, 1 seed, opponents as the play says        -> expect results + event trace
  -> all expectations met? present. Otherwise re-ask with the play, the failed expectations and
     the trace ("RW never stalled; the defender did not commit; LW was 4 m off the spot at 8 s"),
     at most 3 revisions, then present the best attempt with the failures listed.
  -> questions[] non-empty at any point? stop and ask the coach (which side? who passes?).
```

The output object is `{ "play": <Play>, "questions": [..], "assumptions": [..] }`. Ambiguities the
model can resolve with a sensible default go in `assumptions` (shown to the coach, editable);
ones that change the play go in `questions` and block.

### The prompt

Static prefix (cached with `cache_control`, it is the bulk of the tokens):

1. the frame (`u` / `v`, landmarks, relative offsets) with two worked conversions;
2. the vocabulary dump (`Saved/Playbook/vocabulary.json`, regenerated by `Coach.DumpVocabulary`
   whenever the C++ changes, so the prompt and the engine cannot drift);
3. a UWH glossary (wall, curl, swing lateral / deep, cycle, press, contain, 2-on-1, dump, flick,
   strong / weak side, backs / forwards / wings, the five formations and what each is for) written
   from the same wiki notes `docs/ai_tactics.md` was built from;
4. five example plays from `Content/Playbook/` with the coach's original sentence for each
   (wall swing, corner exit, kick-off flick to the wall, 2-on-1 in the offensive third, a
   defensive shape only, i.e. a Tier 1 override);
5. rules: only verbs and sensors from the vocabulary; every non-terminal phase has a `next`; every
   play has at least three `expect` entries that encode what the coach said would happen; name the
   opponents' behaviour explicitly; prefer Tier 1 when the instruction is about shape; never place
   a player inside `GoalKeepOut`; ask rather than guess when a side or a player is unnamed.

Dynamic suffix: the coach's text, team, roster size, formation in force, and on a revision the
previous play plus the failure report.

### Where it runs

* **Phase A (first, no new plumbing)**: the coach types into the Claude desktop app, which already
  has the Unreal MCP link. A project skill (`.claude/skills/coach-play`) holds the prompt; Claude
  produces the play, then calls `claude_playbook.convert_check(play)` through `exec_python`, which
  validates, runs the warm sim, scores and loads it into PIE. No API key handling, and the whole
  loop is visible in one conversation.
* **Phase B (the product path)**: `Scripts/coach_convert.py` (plain CPython, `anthropic` SDK,
  `client.messages.parse(..., output_format=Play)`, `claude-opus-5`, thinking left adaptive,
  `output_config.effort = "high"`, the server-side `fallbacks` parameter on) exposed by a small
  local HTTP service. The game gets an in-viewport Slate text box (`SEditableTextBox` added with
  `AddViewportWidgetContent`, no .uasset) and calls the service with the engine `HTTP` module.
  Cost per conversion is a few cents (10-20k mostly-cached input tokens, 2-4k output, up to three
  revisions); latency 10-40 s including the sim check.
* **Phase C (iOS)**: the phone talks to the same service on the LAN or a hosted relay. The API key
  never ships in the app; the relay holds it. Headless verification runs on the Mac / PC, not the phone.

### Evaluating the converter

`tests/coach_eval/scenarios.json` holds **47 documented plays and scenarios** (strikes, restarts
including the CMAS equal puck / advantage puck / penalty shot procedures, wall play, swings,
pinches and back-picks, corners, goal attack and defence, the zone rules, and five formation
shapes) gathered from the UWH wiki's formation pages and tactical diagrams, the WUHA coaching
manual, the SECONN guide, Willamette's zone rules, Grissom's strategy page and the CMAS rules
(`tests/coach_eval/README.md` has the source map). Each entry is the coach's sentence, a staged
starting picture in the `setup` vocabulary above, and an `expect` list written by hand.
`coach_convert.py --eval` converts every one and reports the pass rate against those expectations
plus the number of revisions used. This is the hill-climb loop for the prompt and the vocabulary,
and it catches the classic failures: left / right swaps, the wrong passer, a phase that can never
transition, and plays that only work with breath off. `python3 tests/test_coach_eval.py` keeps the
catalogue well-formed today and lists every sensor it uses beyond the base vocabulary.

**Vocabulary additions from the eval set.** Writing real plays needed more than the table above,
and these go into M1 (all cheap, all per-tick unless noted):

| Addition | Why the plays need it |
|---|---|
| `opponent(POS).*` | Back-picks and wall plays are phrased against a named opposing position ("get behind their right back"). Opposing positions are dealt the same way ours are. |
| `event.pass_received(POS)`, `event.goal_against` | Almost every expectation names who receives; defensive scenarios need "they scored". |
| `any_teammate_between(A, B)`, `backs_within(P, cm)` | The backs' cycling rule: somebody always between the puck and our goal, never two backs in one contest. |
| `pass_count`, `possession_fraction`, `puck.middle_fraction`, `teammates_count`, `formation_override.positions` | Run aggregates for the Tier 1 (formation) scenarios and the five-player case; computed by the harness, not per tick, and only valid in `expect`. |
| `puck.u_delta_abs` / `puck.v_delta_abs` at a pass event | "Never a lateral pass". Optional: drop the expectation rather than approximate it. |

`setup` also grew: `kickoff`, `roster` (a short side), `opponent_players` / `opponent_carrier` /
`opponent_count` / `opponent_skills`, `opponent_start` staging hooks (`mirror_surface`,
`advantage_line`, `advantage_taker`), a per-opponent `script` sentence under `opponents: scripted`,
and `seconds`.

---

## Milestones

| # | Deliverable | Done when |
|---|---|---|
| M1 | Playbook runtime: data model, parser, validator, subsystem, controller hook, verbs, formation override, `plays` in the run spec, rows / metrics, console commands, five example plays, `tests/test_playbook.py` | The wall-swing example passes its own `expect` headlessly on 5 seeds with `opponents: passive`; a kick-off batch with no play loaded matches the current baseline within noise (`S.compare`). |
| M2 | Coach presentation: camera pawn, overlay, ghost preview, pacing, demo profile, human cues | The wall-swing play, run in PIE at 0.25 speed with captions and labels, reads correctly to somebody who has not seen the JSON; `Coach.Restart` reproduces the clip. |
| M3 | Converter, Phase A: vocabulary dump, schema, prompt + examples, `claude_playbook.convert_check`, the eval set | 16 of 20 eval instructions pass within three revisions; every failure is one the report explains. |
| M4 | Converter, Phase B + `-SimServe`: local service, in-game text box, HTTP client | A coach with no Claude window open types a sentence and sees the play run in under a minute. |
| M5 | iOS relay, play library on the phone, touch camera | Deferred until M1-M4 are in use. |

M1 is the load-bearing piece and the largest (roughly the size of the referee work). M2 and M3 are
independent of each other once M1 exists and can go in parallel.

---

## Risks and open questions

* **Verb creep.** The temptation is to add a verb for every sentence a coach says. The vocabulary is
  the contract between three things (the engine, the prompt, the coach's mental model); keep it to
  the table above until the eval set shows a real gap.
* **What the sim cannot do.** Passes are kinematic slides and arcs: no interception physics, no
  deflection, no body contact. A play that depends on "block the pass with your body" can only be
  approximated by `screen` and a `lane_clear` check. Say so in the glossary so the model does not
  promise it.
* **Left / right.** The single most likely LLM error. Mitigations: the whiteboard frame (no
  strong-side idiom unless the coach uses it), the ghost preview before the run, `assumptions`
  surfaced to the coach, and `expect` entries that name the side.
* **Roster size.** Plays are written for six positions. The converter is told the roster size and
  writes for it; unassigned positions are ignored at run time.
* **Breath.** `generous` is the honest default for teaching; `real` is for showing why a pattern
  fails. The HUD always shows which is on.
* **Determinism in PIE** depends on the fixed time step actually holding; verify on the M2 clip and
  fall back to the Python recorder's `dilation` if the editor stalls.
* **Text entry** is the one UI piece the canvas HUD cannot do; Slate in the viewport is the smallest
  answer and keeps the no-uasset rule.
* **Opponent scripting on both sides** is symmetric by construction, but two plays with contradictory
  `setup` blocks (both place the puck) need a rule: the White `setup` wins, the Black one may only
  place its own players. The validator enforces it.


---

## M1 as built (2026-09-15)

Everything in "Part 1: the play format" and "Part 1 runtime" exists and compiles (Mac, UE 5.8.2)
in `UwhPlayExpr.*`, `UwhPlaybook.*`, `UwhPlaybookSubsystem.*`, `SnorkelerAiFormationTable.h`, the
`ASnorkelerAIController` hook, `BreathComponent::SetBreathMode`, the harness keys and the Python
mirror (`claude_playbook.py`). Five example plays live in `Content/Playbook/`. Verification:
`bash tests/cpp/run.sh` (443 checks, every catalogue condition parses), `python3 tests/test_playbook.py`
(vocabulary read out of the C++ tables, frame round trips, run specs for every example and every
catalogue scenario), `python3 tests/test_coach_eval.py`, and headless batches through
`claude_playbook.play_batch` / `claude_sim.play`.

Differences from the plan above, all learned from the first headless runs:

* **Demo skills.** Every bot in a play gets `FlickDistance` 300, `BumpDistance` 150 and a 10 ms reaction
  delay (a zero range means "unset" to the AI and falls back to 0.15 to 0.7 s) (`UwhPlayApplyDemoSkills`, mirrored by `DEMO_SKILLS` in Python). The match default of a
  122 cm flick killed the first wall swing 1.2 m into a 4.6 m pass; a coach's whiteboard pass is
  2 to 4 m, which the CNN glossary's "about 12 feet" supports. The M2 demo profile will make this a
  `setup.skills` choice.
* **Kick-off line-up by position** (`UwhPlayKickoffV`): the striker on the centre line, forwards
  either side, backs outside, through each team's own frame. The game mode's even ladder put our CF
  five metres off the centre line and the other side won every strike.
* **Pinned positions.** A play's run spec names every bot's position (`"position"`) and
  `SetupScenario` calls `ASnorkelerAIController::PinPosition`, because the AI deals positions by
  roster index and that only matches the spec when the roster is a prefix of the formation order
  (a play against "their FB" in a 3-3, the penalty shot's two-man roster).
* **Receivers go and get the pass.** After a `pass_to` releases the puck, the named receiver runs an
  implicit `chase_puck` (`<phase>/receive`) while the puck is loose, for one pass window. Plays no
  longer need a "when the puck moves, chase it" rule on every receiver.
* **An aimed pass stops at the receiver.** `PassToReceiver` releases through
  `ASnorkelerCharacter::ReleasePuckWithStickRange(bFlick, Dist)`, which clamps the travel to the
  distance to the aim point (30 cm up to the skill's range) instead of always running the skill's
  full range; before this every pass shorter than 3 m sailed past the receiver into the next defender.
* **A scripted pass waits for the blade.** The puck leaves along the blade, not the control
  rotation, and the body turns at a finite rate, so `PassToReceiver` releases a scripted pass only
  once the blade points within 15 degrees of the aim (the verb holds facing the receiver until then).
  The tree's own handoff still releases at once, so unscripted play is unchanged.
* **Scripted stillness is not "stuck".** A `hold`, `wait`, `face`, `screen`, `stay_down`, `surface`
  or `dive` resets the stuck watchdog every tick; it used to lift every scripted receiver off the
  bottom two seconds into its hold.
* **Cones never take the puck.** A bot on a `static` or `passive` side fails
  `APuckActor::IsCarriableBy` and `APuckActor::TrySweptIntercept` (swept mid-travel interceptions also respect `GetTeamMode != Default`, `IsPassReservedAgainst`, and `PassArrivalRadius`), so a pass across a passive defence or past a non-target teammate is not ended by the pawn's own
  automatic pick-up when the puck slides into a defender's stick.
* **The passer lets the pass go.** While a `pass_to` is pending the passer holds (`<phase>/passed`)
  and `APuckActor::IsCarriableBy` refuses them, so their own tree cannot chase the pass and re-take
  it in front of the receiver (the strike play's CB did exactly that, then shot).
* **A drop is not a pass.** `APuckActor::OnPuckReleased` carries `EUwhPuckRelease` (Drop / Bump /
  Flick); only a bump or a flick raises `event.pass_sent` and opens the pass window, and
  `pass_count` counts completed passes.
* **`puck.carrier`** evaluates to `me`, the bare position name of a teammate (`puck.carrier == RW`),
  `opponent:POS`, or `none`; `is teammate` matches a bare position name.
* **One court box** everywhere: the runtime frame, the loader and Python all use X 1250..3750
  (the goal lines), never the arena kerb 36 cm outside them.
* **Run end settles expectations** (`UUwhPlaybookSubsystem::EndAllPlays`, called by the harness
  before it writes the run file): pending `never` pass, pending `by` fail, so no verdict is null.
* **`me`** is accepted as a point argument (`lane_clear(me, their_goal)`) but is not a sensor; the
  catalogue was rewritten from `puck.carrier is teammate or me` to `... or puck.carrier is me`.
* **`setup.players["*"]`** is a fallback for positions with no entry of their own, not a merge.
* **Terminal phases** never execute their rules (entering one ends the play in the same advance),
  so a `fail` phase's `{"*": [{"do": "default"}]}` is decorative: the bots are back on the normal
  tree the moment the play ends.
* **Static team mode** shows as `Scripted(static)` in rows and logs; it is a mode hold, not a rule.
* The subsystem creates nothing and ticks nothing until a play is loaded, and every
  `SetupScenario` unloads plays, resets both team modes and the breath mode, so a scripted run
  cannot bleed into the plain run after it.

**Measured (Mac, Development build, headless at 30 Hz, seed 11).** The five example plays score
19 of 19 expectations in one batch of 20 s wall time: wall swing 4/4 (contained on the wall at 0.7 s,
swing received at 2.3 s, goal at 10.3 s), 2-on-1 4/4 (pass at 2.1 s, goal at 5.1 s), corner exit 4/4
(goal at 5.7 s), strike 4/4, backs-deep shape 3/3. Getting there took nine build-and-run rounds,
each of which found a real rule (listed above); expect the same loop for every new play. The acceptance A/B for the untouched tree, three 60 s
kick-offs per side on the committed code versus this branch, moves no metric beyond one standard
error and has an identical first pick-up time (6.27 s); the runs are under
`Saved/Experiments/sim/ab_base_headcode` and `ab_new`.

Known limits carried into M2: no coach camera or HUD overlay yet (`S.visual` with the Python
overhead recipe is the only picture), no demo-profile toggle beyond the built-in one, and the
converter (M3) does not exist, so the catalogue runs through `scenario_to_play` with every bot on
the normal tree.

---

## M2 as built (2026-09-16)

The presentation layer of "Part 2" exists and compiles; none of it has been looked at on a screen
yet (no PIE session on the build machine), so the first coaching session should start with the
wall-swing play at `Coach.Speed 0.25` and a critical eye.

* **`ACoachCameraPawn`** (`Source/PoolSnorkeler/CoachCameraPawn.*`): modes Overhead (straight down
  from 9 m, the coach's team attacking UP the screen: pitch -90 with yaw 0 for White and 180 for
  Black, water plane hidden, follow-puck on `F`), Follow (3.5 m behind the carrier, 1.8 m up),
  Eye (a position's own cameras, `Tab` cycles the coach's team), Free (fly, `WASD` / `QE`, right-drag
  orbit, `Shift` fast); keys `1` to `4` switch modes, the wheel zooms 3..25 m. Input actions are
  built at run time like the character's. Underwater tint replicated from the character's post-process
  setup. `ASnorkelerPlayerController::SetCoachCamera(mode)` parks the human as a spectator and
  possesses the camera; `Off` restores. Touch: the floating stick pans, the look drag orbits, a second
  finger's vertical drag zooms.
* **HUD overlay** (`ASnorkelerHUD::DrawCoachOverlay`, canvas only): play name and phase caption
  with the clock, `PAUSED` / `x0.25` / `DEMO` tags and the breath and opponent modes; position labels
  above every swimmer (the carrier boxed); intent lines from each scripted bot to its target with the
  verb at the midpoint; the human's cue in amber with a ring; the expectation list bottom-right with
  tick / cross / pending; and the **ghost preview** (dashed first-phase intents) while a play is
  loaded but not started. Console variables `snorkeler.CoachOverlay` (-1 auto), `snorkeler.CoachLabels`,
  `snorkeler.CoachGhost`. Tunables under `HUD|Coach`.
* **Runtime additions**: `GetGhostPreview` (first-phase intents resolved against the staged picture),
  `SetDemoMode` (fixed 1/60 s step in PIE, `SteeringNoiseDegrees` 0 on every bot, the play's seed;
  `Coach.Run` turns it on, `Coach.Demo 0` off), `SetPlaySpeed` (`Coach.Speed 0.25`),
  `GetActiveRule` answers for the human too (a cue, never executed), and `FUwhResolvedAction::Position`.
* **Console**: `Coach.Cam overhead|follow|eye [POS]|free|off`, `Coach.Speed <x>`, `Coach.Demo 0|1`,
  `Coach.Follow 0|1`, `Coach.Zoom <cm>`, `Coach.Ghost [team]` (logs the ghost lines). Python:
  `claude_playbook.cam / speed / demo / ghost`.
* **M1 bug found here**: `Restart()` staged through `SetupScenario`, which unloads plays, and then
  had nothing to start. It now carries the plays across the staging. `Coach.Run` / `Coach.Restart`
  did not work before this.

Not done from the M2 plan: `Coach.Record`, the pause-on-phase demo captions beyond `pause_on_enter`,
and any check that the fixed step holds in PIE.

## M3 as built (2026-09-16)

Phase A (a Claude session as the converter) and the core of Phase B (the CLI, the schema, the loop,
the eval harness) exist. What is **not** verified: nothing on this machine has called the Claude API
- it has Python 3.9 only, no `anthropic` package and no key - so `--provider claude` is written
against the SDK docs and exercised only through the offline providers. Everything else (prompt
assembly, both validators, the loop, the report, the eval table, the headless run) is tested.

### Files

| File | Role |
|---|---|
| `Scripts/coach_convert.py` | The pipeline and the CLI. Plain CPython; `anthropic` / `pydantic` are imported lazily, so `--provider mock`, `--provider file`, `--prompt-only` and `--help` need no packages. On Python < 3.10 `--provider claude` prints what to do and exits 2. |
| `Scripts/coach_schema.py` | The Pydantic v2 models of the play format (`Play`, `Setup`, `PlayerSetup`, `Phase`, `Rule`, `Transition`, `Expect`, `FormationOverride`, the point union) plus `PlayResponse {play, questions, assumptions}`, which is the `output_format` of `client.messages.parse`. `--dump` writes `docs/coach_play.schema.json`. The `play_to_dict` / `response_to_dict` helpers work without pydantic. |
| `Scripts/coach_prompt/system.md` | The static frame: the `u` / `v` whiteboard with two worked conversions, the document shape, the two tiers, the 14 rules and the output contract. A `<!-- INSERT: ... -->` marker is where the generated middle goes. |
| `Scripts/coach_prompt/glossary.md` | A real UWH glossary (thirds, strong / weak side, the five formations, strike / equal puck / advantage puck / penalty shot, wall play, curl, swing lateral and deep, cycle, pinch, back-pick, press / contain, corner exit, attacking and defending the goal) written from `tests/coach_eval/sources.json`, ending with what the simulator cannot show. |
| `.claude/skills/coach-play/SKILL.md` | Phase A: the same loop with a Claude Code / desktop session as the model, under 200 lines. |
| `Content/Python/claude_playbook.py` | `run_report` / `report_text` / `convert_check` - the shared verdict-and-failure-report builder, so the editor and the CLI score a run identically. |
| `Source/PoolSnorkeler/SimHarness.cpp` | Writes `FUwhPlayLoader::DumpVocabulary()` to `Saved/Playbook/vocabulary.json` at every headless boot, so the prompt's vocabulary is always the engine's own. |
| `tests/test_coach_convert.py` | 20 checks, no engine and no key: the prompt's contents, both validators, the fix / revision loop against a fake runner, the eval table and report, the `file` provider, and the schema against every example play. |

### The prompt

Static prefix (one `cache_control` breakpoint on it, ~49 KB / ~13k tokens): `system.md` with the
generated middle spliced in at the marker - the **vocabulary** (verbs with their parameters, sensors
with type / arity / scope, landmarks, positions, the formations' dealing orders, the `setup` keys),
the **glossary**, then the **five example plays**, each under its own `description` as the coach
sentence. The vocabulary comes from `Saved/Playbook/vocabulary.json` when the harness has written
one, else straight out of `UwhPlaybook.cpp`'s tables with the `me.*` family expanded into
`player(POS).*` / `opponent(POS).*` exactly as `DumpVocabulary` does, else the documented list with a
warning. Dynamic suffix: team, roster size, formation in force, intended length, the coach's text,
and on a revision the previous play plus either the validation errors or the failure report. Each
request is stateless (the whole context is in the suffix), which keeps the cached prefix byte-stable.

### The loop

`convert()`: ask -> **validate** (`claude_playbook.validate_local` for structure plus a vocabulary
check that every verb, sensor, landmark and named point exists, the same reading
`tests/test_playbook.py` does) -> re-ask on errors, at most `--max-fix-rounds` (2) -> stop if
`questions` is non-empty -> **run** (`convert_check` -> `claude_sim.batch`, or `serve_submit` when
`--serve-dir` names a warm `-SimServe` process; `--no-run` skips) -> score -> on any failure re-ask
with the play and the report, at most `--max-revisions` (3) -> write the play to
`Saved/Playbook/converted/<name>.json` and print verdicts, questions, assumptions, revisions and
token usage. Exit codes: 0 all met, 1 some expectation failed, 3 blocked on questions, 4 still
invalid, 2 wrong Python for the live provider.

The **failure report** (`run_report`) is built from the run file and is what the model is re-asked
with: every verdict with the time it was met, the phase timeline, the possession spans, the passes /
steals / turnovers / goals inferred from the carrier and the score, and for each failure a snapshot
of all six of our swimmers at the deadline in `u` / `v` with breath and the rule they were running.

### Three providers

* **`claude`** - `client.messages.parse(model="claude-opus-5", max_tokens=16000,
  output_format=PlayResponse)`, thinking left at its adaptive default, `--effort` optional,
  `cache_control` on the system prefix, typed handling of `RateLimitError` (honours `retry-after`),
  `APIConnectionError` and `APIStatusError` (5xx retried, 401 explained). Needs Python 3.10+,
  `pip install anthropic pydantic`, and `ANTHROPIC_API_KEY` or `ant auth login`.
* **`mock`** - deterministic and offline: picks an example play by keyword ("swing" / "wall" ->
  wall-swing, "corner" -> corner-exit-45, "2-on-1" -> two-on-one, "strike" / "kick" ->
  strike-33-flick-right, else formation-backs-deep) and returns the same play on a revision, so the
  loop terminates at the revision limit. Tests use its `script=` form for exact sequences.
* **`file`** - no model: verify a play that already exists (`--play <path>`), which is how the
  `coach-play` skill and any hand-written play get the same validation, run, verdicts and report. It
  cannot revise, so the loop runs once.

### The eval

`--eval` converts `tests/coach_eval/scenarios.json` (`--scenarios id,id`, `--category`, `--limit`,
`--repeats`) and judges each play with **the catalogue's own `expect` list**, injected into the
produced play just before the run, not the model's - the model's expectations stay in the play that
is written out. `--eval-setup` additionally stages the catalogue's `setup` (off by default: a
converter that cannot stage its own picture from the instruction should be scored for that). Output
is a pass-rate table (scenario, met / total, revisions, questions, assumptions, status) and a JSON
report under `Saved/Playbook/eval/<stamp>.json` with every play, verdict list and report text. The
M3 acceptance bar - 16 of 20 within three revisions - is a live-provider measurement and has not
been taken.

### Measured here

`python3 tests/test_coach_convert.py`: 20/20. `python3 tests/test_playbook.py`: 16/16 and
`python3 tests/test_coach_eval.py`: unchanged. The integration check of the run step,
`--provider file --play Content/Playbook/wall-swing.json --config Development` on the Mac, scores
**4 of 4** expectations (`swing-by-10` at 0.6 s, `lw-has-it` at 2.2 s, `goal` at 10.6 s,
`no-turnover`) and exits 0; the 30 simulated seconds take 1.1 s of wall clock, the rest is the
process boot. That run also proved the `SimHarness` change: the log line
`[Sim] playbook vocabulary -> .../Saved/Playbook/vocabulary.json` appears before the batch starts,
and the engine's dump matches the C++-parsed fallback exactly (16 verbs, 62 sensor paths, 14
landmarks), so the converter's prompt is the engine's own table either way. `--eval --provider mock
--scenarios corner-exit-45 --config Development` closes the eval loop the same way: the catalogue's
own four expectations are injected into the produced play and scored 4 of 4 against the live
harness.

**Phase A measured (2026-09-16, Claude as the converter, following `.claude/skills/coach-play`).**
Three catalogue instructions of different kinds were converted by hand from the assembled prompt,
validated, run headlessly and revised within the skill's allowance: `pinch-2v1` 3/3 after one
revision (an outcome the steal overtook was rewritten as a never-drift check), `defensive-third-wall`
4/4 after one revision (sprint to the wall; a check that failed at t 0 rewritten), `strike-slide-back`
3/4 after two revisions (the slide back and the wall drive work; the middle pass is credited to the
wrong receiver in the live strike scrum). The converted plays are under `Saved/Playbook/converted/`.
Two runtime rules came out of it: the passer of a pending pass holds and cannot re-take it, and
phase / point / rule names must be identifiers (a hyphen parses as minus). The live `claude`
provider has still never run.

## Consistency (2026-09-17)

The complaint that started this: *"when running the coach's simulations, objectives are often not met."* They were
not, and the reason was not the plays. A play was written, run **once**, on one seed, at the harness's fixed 30 Hz
step, and called good; in the app it runs on a phone's own frame clock, from a different starting draw, and half the
objectives went red. Measured at the start: of the five example plays, **27 of 60** runs (5 plays x 4 seeds x 3 clocks)
met every expectation, and two of the five never met theirs at all.

### What "it works" now means

`Scripts/coach_matrix.py` runs every play across **seeds x frame clocks** on one warm `-SimServe` process and prints a
pass matrix, the per-expectation rates and the report of each failing run:

```bash
python3 Scripts/coach_matrix.py --examples --seeds 4 --clocks 30,60j,120j      # the shipped plays
python3 Scripts/coach_matrix.py --catalogue --seeds 3 --clocks 30,60j          # the 47 reference conversions
python3 Scripts/coach_matrix.py --baseline --seeds 1                           # the same scenarios with no script
python3 Scripts/coach_matrix.py Saved/Playbook/converted/my-play.json -v --build
```

A clock of `60j` is 60 Hz with +/-35 % of per-tick jitter (the batch spec's new `step_jitter`), which is what the app's
frame clock looks like to the game - coach mode in the app deliberately does **not** take the fixed step, because a
120 Hz phone would otherwise run the play at double speed. `coach_convert.py` verifies the same way (`--seeds 3
--clocks 30,60j` by default, `coach_matrix.consistency_report` folding the runs into one verdict list), so the
converter's own loop only calls a play converted when it met every expectation on every run, and each verdict prints
`(k/6 runs)`.

The bar is deliberately all-or-nothing: the simulator is chaotic (see `docs/sim_harness.md` "Determinism"), so a play
that passes 4 runs in 6 is a play that will embarrass the coach in front of the group.

### Why the objectives were missed

Every one of these was an engine fault, not a coaching fault:

| # | Fault | Fix |
|---|---|---|
| 1 | Coach mode inherited the **match swim speed**, which was cut from 150 to 105 cm/s after device playtesting. Every deadline in the plays and in `tests/coach_eval` was written at 150: a kick-off striker needed 5.3 s to reach a spot the catalogue gives it 4 s to reach. | `UwhPlayApplyDemoSkills` pins 150 cm/s (x1.6 sprint) the way it already pinned the 3 m flick. Coach timing no longer follows match tuning. |
| 2 | **Passive defenders body-blocked.** A cone on its way to its slot met our carrier head-on, both stopped dead, and the stuck watchdog lifted the carrier off the puck. | Coach-mode body avoidance: cones go round the side running the play, the play goes round anyone in its corridor. Clamped to `CoachBodyAvoidMaxAngle` 45 degrees off the intended line (unclamped it turned the wall swing's finisher through a full circle, carrying the puck back toward our own goal), only for a body inside `CoachBodyCorridor` 110 cm of the line, and faded out over the last metre so it never stops a swimmer reaching the puck. |
| 3 | **A pass went to the wrong player.** A teammate on the normal tree ran through the lane and picked up a swing meant for the named receiver. | `IsPassReservedAgainst`: while a named pass is on its way, the pick-up refuses every teammate but the receiver (it already refused the passer). |
| 4 | **The receiver could not collect it.** It chased the puck's *velocity* rather than its stopping place, sprinted past the landing spot and orbited it at its turn radius; a later version aimed the body a stick-length short and stalled 1.6-2.0 m away, because the stick sits ~35 degrees off the body axis. | `PredictPuckRest` asks the puck (`GetPredictedRestLocation`, exact for a bump and for a flick); the chase sprints in, brakes over the last stretch and **holds station** on the spot inside `CoachArriveStopDistance` 80 cm - which is inside ArmReach, so the pick-up fires whichever way the blade points. Holding there is not "stuck". |
| 5 | **Whoever ticked first took the puck.** On the frame a landed pass became carriable, the pick-up went to the first swimmer to tick, even with a teammate 45 cm away and the defender 100. | The pick-up defers to any eligible swimmer nearer than itself: nearest wins, whatever the tick order. |
| 6 | **A whole line surfaced at once.** Each bot checked "will enough teammates stay down if I go?" against a head count that did not know the others had already decided to go, in the same frame. | The count ignores teammates who are already on their way up; of a cycling pair of backs the **emptier** goes first; and the last back on the bottom never leaves for a top-up. |
| 7 | **An aimed pass flew along the blade.** A scripted `pass_to` waited for the body to turn within 15 degrees, which at a strike is time nobody has (0.2 s before the other striker's blade arrives), so "slide it back to CB" slid 150 cm *forward*. | `ReleasePuckWithStickAlong`: a scripted pass travels along the aim. The body still turns to the receiver, so it reads as a pass. |
| 8 | **A first touch was robbed 0.2 s after it was won.** Both strikers reach a kick-off within 0.15 s of each other, so no coached first touch was expressible. | `CoachCarryGraceSeconds` 0.7 s of possession for a fresh carrier, coach mode only. It also protects a staged carrier at t 0, which is what made the catalogue's "X drives the wall" pictures playable at all. |
| 9 | **A pass took ~3 s to become collectable**: 1.1 s of flight, up to 1.5 s of landing skid (a soft touchdown decelerated at 26 cm/s^2) and the 0.25 s pick-up lock. | The skid also stops within `LandingSlideSeconds` 0.5 s; it simply skids less far when it lands slowly. |
| 10 | A slide could **never end**: `SlideSpeed` kept a float epsilon, so the puck stayed `Sliding` - and un-carriable - on the spot for the rest of the run (twice in 1510 runs). | Under 1 cm/s it is stopped. |
| 11 | **One bad run killed a batch.** A run that could not be staged ended the batch, so every run after it vanished and the caller read it as "nothing passed". A `face: "RF"` that the Python validator accepted and the C++ rejected was enough. | The harness records the run's error and carries on; and a bare position name is a point in C++ too, which is what the Python validator always allowed. |
| 12 | `setup.opponent_skills` was **documented in M1 and never implemented**. | Implemented in both run-spec builders (`claude_playbook.run_spec_from_play` and `FUwhPlayLoader::BuildRunSpec`) and in the schema. |

### Four more, found on Windows (2026-09-17)

The hand-off was taken up on the Windows machine, where the whole pipeline was re-measured against a frozen
binary on a serve directory nobody else was using. That baseline was **277 of 312** - worse than the Mac's 289,
because those two numbers were never comparable (below). Four more faults came out of it, each with a failing
run as the evidence:

| # | Fault | Fix |
|---|---|---|
| 13 | **The receiver stood 80 cm off a puck that had already stopped.** `CoachArriveStopDistance` exists so a receiver does not orbit a landing pass, but it kept holding after the puck came to rest - and the pick-up goes to whoever is nearest when the lock expires, so a defender only had to be willing to close the last stretch (`_findings/swing-when-stacked.md`: their RF won a landed flick by 2 cm). | `CoachArriveRestStopDistance` 25 cm: once the puck is `Resting` and unheld, the receiver goes and gets it. |
| 14 | **A pass that had arrived was still a coin toss.** `IsPassReservedAgainst` reserved a named pass against our own side only, which is right for a teammate and did nothing about the defender the pass actually has to beat - so "swing it across to LF" failed about four times in ten with LF standing over the puck. | `PassArrivalRadius` 120 cm: the defence is refused a named pass in the one case it was already won - the puck has **stopped** and the receiver is standing inside that radius. A pass still travelling is anybody's, so reading a pass and getting there first still works. |
| 15 | **The passer was frozen for the whole flight.** To stop a passer chasing its own pass, its action was overwritten with `wait` for the entire receive window. That also forbade the thing coaches ask for constantly - "pass it and stay with him" - and `strike-231-flick-left`'s two forwards drifted past the 3 m the catalogue allows while RF stood still. | The passer runs its own rules again; only a **chase** (explicit, or fallen through to the normal tree) becomes a wait. The pick-up still refuses it (`IsPendingPasser`), which was always what stopped it taking its own pass back. |
| 16 | **Every bot's random stream was mixed with a draw from the engine's global generator.** `SetupScenario` re-seeds that generator per run, but in the warm `-SimServe` process it has also been advanced by every run before this one, so reaction delays depended on the identity and order of the runs earlier in the batch. It was the only place in the project that touched that generator. | `ASnorkelerAIController::SetDeterministicSeed`: with a run seed pinned the stream is a pure function of (seed, profile name). Normal play is untouched and still varies between sessions. |

13, 14 and 15 are coach mode only. 16 applies wherever a seed is pinned, which means the sim harness and coach
mode; match play still draws from the clock.

### Measuring it: the binary has to be frozen and the server has to be yours

Two numbers from different machines, or from before and after a rebuild, are not comparable. The Mac's 289/312
and the Windows 277/312 are the **same files** measured under different conditions, and the reason is in
`_findings/_reproducibility.md`: a rebuild under a running server changes the answers mid-batch, and another
agent's specs dropped into the same serve directory interleave with yours inside one process.

`Scripts/coach_matrix.py --repeat N` is the instrument for this. It runs every (play, seed, clock) N times with
the **identical** spec and prints every case whose verdicts disagreed - which, in a simulator that is meant to be
deterministic in demo mode, is the process and not the play:

```bash
python3 Scripts/coach_matrix.py --catalogue --examples --seeds 1 --clocks 30 --repeat 3
```

Frozen binary, exclusive server: **8 of 52 plays** disagreed with themselves before fault 16 was fixed, 6 after.
The residual is not RNG - two identical runs match exactly at t 0.033 s and differ by one centimetre at t 0.1 s,
which is floating-point divergence in the engine's own stepping, amplified by the next discrete decision. So a
*contested* outcome can still flip and an uncontested one never does. Use `--repeat` before editing a play: a
play that fails every repeat identically is a play that does not express the instruction, and that is the only
kind worth editing.

### Windows

The pipeline was Mac-only in three places, all now fixed: `coach_matrix.py` found the warm server with
`ps -axo` (Windows goes through CIM instead, cached for a few seconds because `wait_done` polls once a second)
and named `~/Library/Logs/...` in its errors; `tests/cpp/run.sh` required `python3` and `clang++` (it now falls
back to `python`, and to the MSVC `cl.exe` that built the project, via `vswhere`); and
`ASnorkelerPlayerController::ClearRoleState` took a parameter called `Role`, which MSVC rejects as C4458
(`AActor` has a member of that name) and clang does not, so the project did not compile on Windows at all.

Two of the original twelve (5, 6) and the puck fixes (9, 10) are not coach-mode-only: they are how the game behaves everywhere.
The rest are gated on a play being loaded, so match play is untouched.

### What is still a race

Nondeterminism did not go away. Bots now decide from one per-frame snapshot of the puck, which removed the biggest
source (tick order deciding who reacts first), but two identical runs still diverge after a second or two on
centimetre-scale differences, and a contested outcome can flip. The honest consequences:

* **A kick-off strike is a coin toss.** Both strikers arrive within 0.15 s of each other and the flick lands in the
  water their forwards are swimming into. `setup.opponent_skills` is the lever a coach's demo may pull ("their side
  15 % slower"), and the example play says so in its `notes`; even so it is the least reliable of the five.
* **A marginal play cannot be measured with 6 runs.** The same file scored 12/16 and 11/16 on two consecutive 16-run
  checks; 6-run differences of one or two runs mean nothing. Certify with more seeds.
* Anything phrased as `never ... until t_in_play > 40` over live play is a 40-second promise about an AI that is
  allowed to make mistakes; those scenarios are converted by scripting the positions the expectation names.

### Retrieval: the converter is shown what already works

The dynamic half of the prompt now carries, besides the coach's words, the **one or two verified reference
conversions whose own coach instruction is closest to this one** (`coach_convert.related_conversions`, word overlap
against `tests/coach_eval/scenarios.json`, the play read from `tests/coach_eval/plays/`). The five static examples
teach the format; a play that already works for "drive the wall and swing it" teaches the shape, the ranges and the
margins. An `--eval` run never sees its own answer (`exclude_reference`).

### The reference conversions

`tests/coach_eval/plays/<id>.json` is a worked conversion of every one of the 47 catalogue instructions, carrying the
catalogue's `expect` list verbatim (a test enforces that). They are three things at once: the evidence that the
descriptions can produce their objectives, the regression suite for the runtime
(`python3 Scripts/coach_matrix.py --catalogue`), and the bar a live converter is measured against
(`python3 Scripts/coach_convert.py --eval --provider reference`). `tests/coach_eval/plays/_findings/*.md` record what
the simulator could not be made to do, with the run files as evidence.

Four catalogue rows were impossible as written and were corrected (the table is in `tests/coach_eval/README.md`);
nothing else in the catalogue was weakened.

## In the app (2026-09-16)

Coach mode no longer needs the console, which a Shipping / TestFlight build does not have.

* **Home menu → COACH** (sixth game tile, key 8) opens the **PLAYBOOK** page: one tile per `.json` in
  `Content/Playbook`, titled from the play's `name` ("wall-swing" → WALL SWING) with its `description`
  underneath (plays are the coach's own text and are not translated). Keys 1-9 pick a play, 0 is back.
  The list is re-scanned on every visit.
* **Picking a play** (`ASnorkelerPlayerController::StartCoachPlay`): the play is loaded for White first
  (a broken file fails before anything is torn down and the page header says so), then
  `ASnorkelerGameMode::StartSetup(EUwhGameSetup::Coach)` empties the pool, the demo profile goes on
  **without** the fixed 1/60 s step (`UUwhPlaybookSubsystem::bDemoUsesFixedStep = false`: a 120 Hz phone
  would otherwise run the play at double speed), `Restart` stages the play's setup (which parks the
  swimmer as a spectator) and the overhead coach camera is possessed with follow-puck on.
* **The coach row** (touch, bottom-right, where the swimmer's thumb cluster sits): REPLAY, PLAY / PAUSE
  (larger), NEXT, SPEED (x1 → x0.5 → x0.25), CAMERA (TOP ↔ FOLLOW). Each acts on the press. PAUSE freezes
  the world (`SetGamePaused`) as well as the play clock, so the picture really stops; the camera pawn
  ticks while paused so the coach can still pan and zoom, and a menu opened over a frozen play leaves it
  frozen when it closes. PLAY on a play that has ended replays it. The left of the screen pans, the right
  orbits, a second right-hand finger zooms, MENU is unchanged; the expectation list moves to the
  bottom-left while the row is up. On a desktop the same actions are **P / N / R / X / C**, with a hint
  line along the bottom. The actions are also `Exec`s: `CoachPlayPause`, `CoachNext`, `CoachReplay`,
  `CoachCycleSpeed`, `CoachCycleCamera`.
* **Leaving** (`LeaveCoachMode`, from END GAME or by picking any other game): play unloaded, world
  unfrozen, swimmer re-possessed and un-parked, the player's saved GAME SPEED re-applied.
* **Packaging**: `Config/DefaultGame.ini` stages `Content/Playbook` with
  `+DirectoriesToAlwaysStageAsNonUFS=(Path="Playbook")`; the plays are loose JSON, not cooked assets.
* **Check**: `CoachSmokeTest [quit]` (dev builds only) walks the whole flow through the real menu and
  touch handlers and logs `[CoachSmoke] PASS/FAIL` lines plus a screenshot per stage. Under `-nullrhi`
  there is no viewport, so it opens the menu itself and calls the actions directly instead of
  hit-testing: `UnrealEditor-Cmd <uproject> /Game/Pool/Maps/PoolLevel -game -nullrhi -nosound -unattended
  -ExecCmds="CoachSmokeTest quit"` → 0 failures (2026-09-16). A rendered run from a shell on the Mac
  stalls at Metal init, so the on-screen layout (menu tiles, coach row) has not been seen rendered from here.

## Scenario editor

Coaches can author and edit plays directly in the app without hand-editing JSON:

* **Entry & landscape court framing**: **COACH -> NEW SCENARIO** opens a blank court under the
  overhead coach camera with nothing moving; **EDIT** on any row in **PLAYBOOK** loads that play into
  the editor. The court is framed horizontally (long side left to right, both goal lines visible)
  inside the free area between the top and bottom bars, including when the two-row swimmer panel is
  open and under phone notch safe-zone insets (`CanvasOrigin`).
* **Placing, single-finger dragging & input blocking**: drag swimmers of both teams (1-6 a side) and
  the puck with mouse or fingers. Positions are clamped to the court and kept separated from one
  another using the same team-relative pitch frame (`FUwhPlayFrame`) as the playbook loader. One
  finger owns an active touch drag (additional fingers are ignored, and focus loss cancels the drag).
  While the editor is open, keyboard, gamepad, and mouse-wheel inputs are consumed by the editor so
  nothing outside reacts (`M` / `Start` / `Escape` act like `BACK`).
* **Swimmer panel**: tapping a swimmer opens bottom controls (`>= 44 pt` inside the safe area) for
  formation position, starting depth (`BOTTOM` / `SURFACE`), puck possession (`PUCK`), `REMOVE`, and
  a simple first-phase job for attacking swimmers (`NORMAL`, `STAY`, `GO TO` with tap-on-court target,
  `CHASE`, `CARRY`, `PASS` to a teammate) mapping to the existing playbook verbs.
* **Scenario settings**: when no swimmer is selected, the bottom bar sets attacking side (`WHITE` /
  `BLACK`, serialized in the standard `"team"` field), formation (`3-3`, `2-3-1`, `3-2-1`, `3-1-2`,
  `2-2-2`), opponents (`DEFAULT`, `PASSIVE`, `STATIC`), breath (`GENEROUS`, `REAL`, `OFF`), referee
  count (`0-3`), and length (`15-120 s`).
* **Lossless multi-phase editing**: when editing an existing play with later phases, `rules`, `expect`,
  `notes`, or unknown keys, the engine-free model (`UwhScenarioEditor.h/.cpp`) preserves the original
  JSON tree and updates only the fields edited by the coach, while showing an on-screen notice that
  later phases stay unchanged.
* **Try, Edit, Unsaved Draft & Undo**: **TRY IT** launches the scenario immediately through
  `UUwhPlaybookSubsystem` (existing coach runtime); **EDIT** returns directly to the same editor
  layout and undo stack (at least 20 edits). If the coach leaves **TRY IT** via **MENU -> END GAME**,
  unsaved work stays available via **CONTINUE DRAFT** in **PLAYBOOK**.
* **Safe storage, paging & run-spec export**: user-authored plays are written atomically (`.tmp` then
  rename) to `Saved/Playbook/` (writable in packaged phone builds) with strict filename sanitization
  (no path separators, no Windows reserved names, length limit), a 512 KB read cap, and an own-play
  limit (`30`, with an on-screen notice when reached). Shipped plays in `Content/Playbook/` are never
  written to: saving one writes a copy to `Saved/Playbook/`. Own plays appear in **PLAYBOOK** marked
  `[OWN]` with a 2-press **DELETE** button; **PLAYBOOK** and **REPLAYS** paginate with **PREV** /
  **NEXT** so shipped plays and older replays remain reachable on phone screens. **EXPORT** writes a
  `docs/sim_harness.md` run spec to `Saved/Playbook/specs/` via `FUwhPlayLoader::BuildRunSpec` and
  shows the destination path on screen.
* **Checks**: `tests/test_scenario_editor.py` runs engine-free C++ and Python contract tests (lossless
  shipped-play round-trips, mirroring, `"team": "black"` serialization, 1-6 limits, bad names,
  broken/oversized files, schema validation); `ScenarioEditorSmokeTest [stills] [es31] [quit]` drives
  real pointer/button inputs and verifies court/goal fit, 5 cm by-name world placement, Black
  attacking from **PLAYBOOK**, 124 px simulated safe-zone inset, second-finger drag ownership,
  unsaved draft survival across **END GAME**, 12 own plays across pages, shipped-copy editing, and
  self-cleanup.

### Court-size scaling (Standard 25×15 m vs Club 21×12 m)

Plays authored in normalised `(u, v)` coordinates and the in-app Scenario Editor automatically read the active court geometry from `ASnorkelerGameMode` (`FUwhPlayFrame::For(Team, CourtBox)` and `UwhScenario::Editor::SetCourtGeometry(GM->GetCourtGeometry())`). Relative centimetre offsets (`ahead`, `behind`, `side`) divide by the active court length/width (`2100×1200 cm` on Club, `2500×1500 cm` on Standard) so editor previews and `TRY IT` / `EXPORT` world coordinates agree to within 1 cm. Every run spec generated by `BuildRunSpec`, `PlayToRunSpec(..., court)`, `claude_playbook.run_spec_from_play(..., court=...)`, and **EXPORT** writes `"court": "standard" | "club"` so headless replay uses the exact same court.

Switching to the **Club (21×12 m)** court scales every `(u, v)` start position and waypoint proportionally into `X 1450..3550, Y 650..1850`, while fixed CMAS features (3 m goal troughs, 3 m goal arcs, 6 m penalty arcs, 1 m corner arcs) and physical swimmer reach/speeds stay unscaled. Because the Club court is 16% shorter and 20% narrower than Standard, **fixed-second timings and fixed-centimetre spacing authored for 25×15 m do not all hold on Club**:
* Phase `after(t)` timers and `duration` windows tuned for a 25 m carry or wall drive fire *late* relative to when swimmers reach the end line or corner (~15–20% sooner on Club).
* `expect` time-budget checks and fixed-cm pass windows can fail on Club even when start positions are clean; expectations are intentionally left unchanged rather than weakened.

#### Shipped plays on Club court (`Content/Playbook/*.json`, 3 seeds × 3 repeats = 9 headless runs each)

| Play | Start invariants on Club | All-pass | Per-expectation pass rate on Club | Notes |
|---|---|---:|---|---|
| `corner-exit-45` | 0 OOB, 0 in-goal (`*` puts 3 opp forwards at same `(0.55, 0.5)` as on Standard) | 9/9 | `only-lf` 9/9, `out-45` 9/9, `follow` 9/9, `goal` 9/9 | Works reliably on Club. |
| `wall-swing` | 0 OOB, 0 in-goal, 0 overlap | 6/9 | `swing-by-10` 9/9, `lw-has-it` 9/9, `no-turnover` 9/9, `goal` 6/9 | Swing triggers cleanly; finish is tighter on Club. |
| `formation-backs-deep` | 0 OOB, 0 in-goal, 0 overlap | 4/9 | `backs-behind` 9/9, `one-back-down` 5/9, `goal-safe` 5/9 | Shorter court lets opponents reach goal faster under `breath: real`. |
| `strike-33-flick-right` | 0 OOB, 0 in-goal, 0 overlap | 4/9 | `cf-first` 9/9, `flick-right` 7/9, `right-side` 5/9, `lb-up` 8/9 | Tighter strike race; already the least reliable shipped example. |
| `two-on-one` | 0 OOB, 0 in-goal, 0 overlap | **0/9** | `not-early` 9/9, `nobody-else` 9/9, `pass` 4/9, **`goal` 0/9** | **Does not finish on Club:** fixed-cm `ahead: 120, side: 300` run and `2.4 m` defender-blade trigger leave too little room on 21×12 m; expectations kept intact. |

#### Court-relative AI / referee distance audit

* **Scaled with active court length (`CourtSpan / 2500.0`):** `DefensiveThirdDepth` (`1250 cm` on Standard → `1050 cm` on Club, keeping half-court semantics) and `ThirdLength` (`CourtSpan / 3` thirds for puck-zone classification). Standard values are bit-for-bit identical.
* **Kept fixed (physical swimmer reach / CMAS rule distances):** `StealRadius`, `DiveDistance`, `ShootDistance`, blade/stick reach, sprint/pass ranges, swimmer separation, `WallHugBodyDistance`, and referee contact/keep-clear radii — a swimmer's body and stick do not shrink on a club court.

