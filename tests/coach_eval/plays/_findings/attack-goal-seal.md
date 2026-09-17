# attack-goal-seal: the goal-mouth scrum is a coin toss, not a play

**Play:** `tests/coach_eval/plays/attack-goal-seal.json` (best of 9 revisions).

## What fails

Over three full matrix passes (`--seeds 3 --clocks 30,60j`, 6 runs each) plus one 6-seed pass:

| expectation | rate |
|---|---|
| `five-in` (4 of us within 4.5 m of their goal by 4 s) | 18/18, met at 1.6-2.7 s |
| `safety` (LB never past u 0.6) | 18/18 |
| `no-clear` (they never carry it out past u 0.7) | 14/18 |
| **`goal` (by 20 s)** | **13/18**; over six seeds, 6/12 |

Run files: `Saved/Experiments/sim/matrix/20260917-130701-96083-1/60j/attack-goal-seal_s81.json`
(a failure: no goal, and their RF carries out to u 0.66 at 6.2 s) versus `.../30/attack-goal-seal_s82.json`
(a goal at 2.0 s).

## Evidence

The staged picture is our five against their three backs on top of the puck, with the puck on CF's
stick 4 m from the trough. Their nearest back has a blade on the puck at t 0, so the first turnover is
at 0.2 s in **every single run** (`Events: pickup at 0.0 s (CF picked it up); turnover at 0.2 s (their RB
took it from CF)`), and from there the run is a scrum whose outcome is decided by which side's steal
lands first. Three passes gave 13, 5 and 6 goals in 18/12 runs with no rule change between them.

Two specific engine behaviours:

1. **A scripted carrier cannot make ground through bodies.** In
   `20260917-130141-93738-1/60j/attack-goal-seal_s81.json` our CB wins it at u 0.81 and runs
   `carry_to their_goal` for three seconds while the puck goes the **wrong way**, u 0.84 -> 0.76,
   because `SteerToward`'s swimmer avoidance walks him round their two backs; he is then tackled at
   u 0.72 and the `no-clear` corridor fails. `style: "shield"` does not help: it only re-scores the
   heading, it does not protect the puck.
2. **`steal` rarely wins the puck back from a carrier who is moving away** (the blade parks at
   70-130 cm, outside the 61 cm `StealRadius`; the same effect as in
   `_findings/transition-set-play.md`). Putting RB on `screen` (a body in front of their carrier)
   is what raised `no-clear` from 12/18 to 14/18, which is the trick `backpick-via-back` depends on.

Everything the coach actually asked for is in the play and does hold: three forwards down, LF and RF
on the ends of the trough, the backs sliding in (the `five-in` check is met by 2.7 s on every run),
LB home. The finish is even held back (`wait` inside 260 cm of the goal until four of us are inside
420 cm) so that the seal is in place before the goal stops play. Only the goal itself is a lottery.

## What would fix it

* The same `steal`/body-avoidance change as in `_findings/transition-set-play.md` would let the
  seal do what it is for: win the loose puck back inside the trough instead of shadowing it.
* A `carry_to` that does not treat opposing bodies as obstacles to swim around (a tackle-or-be-tackled
  push) would let "CF muscles it in" mean something; at the moment a carrier in traffic drifts
  backwards.
* Failing both, the expectation `goal by 20 s` in a 5 v 3 scrum on the goal line is a coin toss in
  this simulator and would be better written as "the puck is inside their 2 m arc for N seconds".
