# Coach-mode eval test bed

Documented underwater-hockey plays and scenarios, gathered from public coaching material
(2026-09-15) and written up as the input / expected-output pairs for the converter described in
`docs/coach_mode.md`. Each entry is what a coach would say (`coach_instruction`), the starting
picture (`setup`) and the machine-checkable outcome (`expect`). Nothing here runs yet: the runtime
in `docs/coach_mode.md` M1 and the converter in M3 consume it. `test_coach_eval.py` keeps the
catalogue well-formed and reports which sensors it needs beyond the plan's vocabulary.

## Files

| File | What |
|---|---|
| `scenarios.json` | The catalogue: 47 scenarios, 11 categories. |
| `sources.json` | Every source key used in `scenarios.json`: title, URL, what it contributed. |
| `../test_coach_eval.py` | Structural validation + vocabulary report (`python3 tests/test_coach_eval.py`). |

## Frame and naming

* `u` runs 0 at our own goal line to 1 at the goal we attack; `v` runs 0 at the attacker's **left**
  wall to 1 at the **right** wall. The wiki diagrams attack left-to-right, so the top of a diagram is
  `v = 0`. World conversion is in `docs/coach_mode.md` "The frame".
* Positions use the project's `EUwhPosition` names. The wiki's labels map as FL→`LF`, FC→`CF`,
  FR→`RF`, BL→`LB`, BC→`CB`, BR→`RB`, WL→`LW`, WR→`RW`, C→`C`, FB→`FB`. In the wiki's diagrams
  L / R are the attacker's left / right, which matches the `v` axis. (The AI's *internal* slot
  tables use R\* for the strong side instead; the converter, not the coach, deals with that.)
* `opponents`: `default` (their normal AI), `static`, `passive` (position, never steal), `scripted`
  (an opponent entry carries its own `script` text, to be converted like ours). `opponent_players`
  places named opposing positions; `opponent_carrier` hands them the puck; `opponent_count` limits
  their roster; `opponent_start` is a staging hook (`mirror_surface`, `advantage_line`,
  `advantage_taker`). `roster` limits our side. `kickoff: true` means a normal restart from the walls.
* `expect` entries are either `{"by": s, "when": cond}` (true by that time) or
  `{"never": true, "when": cond, "until": cond}`; `text` is the teaching summary line.

## Categories

| Category | n | Sources |
|---|---|---|
| strike | 6 | wiki 3-3 / 2-3-1 diagrams, Reaching the Puck, SECONN, Grissom |
| restart (equal puck, advantage puck, disadvantage puck, penalty shot) | 6 | wiki diagrams, SECONN, CMAS 17.5 / 17.6 / 17.8 |
| wall | 8 | wiki 3-3 / 2-3-1 wall diagrams, Playing at the Wall, WUHA wall skills, Grissom corridor |
| swing | 5 | wiki Swings, 3-3 switch principle |
| tackle (pinch, back-pick, 2 v 1) | 3 | wiki Pinches / Coordinating Tackles / Back-picks, WUHA 8.3 |
| corner | 3 | wiki corner diagrams, SECONN 45-degree exit |
| goal-attack / attack / defence | 8 | wiki Attacking / Defending the Goal, Offensive Push, Defensive Stand, SECONN breakaways + set play, WUHA 8.4 |
| zone | 3 | Willamette thirds, SECONN zones |
| formation (Tier 1) | 5 | wiki 2-3-1 / 2-1-2-1 / 2-2-2, SECONN seven, wiki penalty box |

## What the scenarios ask of the vocabulary

Writing 47 real plays exposed sensors the `docs/coach_mode.md` vocabulary did not have. The
validator lists them; the plan has been updated to include the ones worth adding:

* `opponent(POS).*` (their positions by name), `event.pass_received(POS)`, `event.goal_against`;
* aggregates over a run rather than per tick: `pass_count`, `possession_fraction`,
  `puck.middle_fraction`, `teammates_count`, `formation_override.positions`;
* two geometric helpers, `any_teammate_between(A, B)` and `backs_within(P, cm)`;
* one pass-direction sensor for "never a lateral pass" (`puck.u_delta_abs` / `puck.v_delta_abs`),
  which may be dropped rather than faked.

## Corrections (2026-09-17)

Four rows were impossible as written and were corrected when the reference conversions in
`plays/` were built (`docs/coach_mode.md` "Consistency"):

| Scenario / row | Was | Now | Why |
|---|---|---|---|
| `strike-231-flick-left` / `rf-first` | `by 4` | `by 5` | From a kick-off line-up RF is 3 m further from the spot than their striker; 4.1-4.2 s is the best a 1.5 m/s sprint can do. |
| `strike-231-flick-left` / `pair-close` | - | `after: t_in_play > 5` | The two forwards start 6 m apart on the wall, so "within 3 m" was false at t 0. |
| `formation-231-shape` / `forwards-ahead` | - | `after: t_in_play > 6` | Same: at a kick-off everybody is on the wall behind the puck. |
| `formation-222-middle` / `one-back-in` | - | `after: t_in_play > 6` | Same: both backs start on the surface. |

## Reference conversions (`plays/`)

`plays/<id>.json` is a worked conversion of that scenario's `coach_instruction`, carrying the
catalogue's `expect` list verbatim, verified with `python3 Scripts/coach_matrix.py --catalogue`.
They are the regression suite for the runtime and the bar a live converter is measured against
(`Scripts/coach_convert.py --eval --provider reference`). `plays/_findings/*.md` record what the
simulator could not do for the scenarios that do not pass.

## Things the sim cannot show (recorded per scenario under `sim_gaps`)

Curl technique and body shielding (expressed as `carry_to` style `shield` and `hold`), flipped
stick / gloving, a flick physically clearing a stick (the 25 cm arc is never blocked), the victim's
curl in a back-pick, and pass interception physics. Expectations are written so that these
limitations do not decide pass / fail.
