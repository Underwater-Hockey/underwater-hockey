# backs-cycle-goal-line: the two aggregate checks fight each other in our own goal area

## What fails

`always-goalside` (`never not any_teammate_between(puck, own_goal)`) 0-2 of 6 and `no-double`
(`never backs_within(puck, 150) >= 2`) 0-4 of 6, depending on the version. Best version measured:
no-double 4/6, always-goalside 0/6 (`Saved/Playbook/matrix/20260917-131052-98130-1.json`).

## Evidence

`any_teammate_between(A, B)` is "a teammate within `UwhPlaybookBetweenRadius` **120 cm** of the
segment" (`UwhPlaybookSubsystem.cpp`). With the puck deep and wide the segment is short and diagonal,
so a back holding a station on the line still misses the corridor by a few centimetres:

```
 4.5 cb_on puck u0.02 v0.66 | backs [LB 309, CB 355, RB 107] | nearest-to-segment: RB 107, LF 181
 4.8 cb_on puck u0.01 v0.65 | backs [LB 349, CB 336, RB 128] | nearest: RB 128 -> FAIL
```
(`Saved/Experiments/sim/matrix/20260917-131052-98130-1/30/backs-cycle-goal-line_s13.json`, scanned
with the same maths the sensor uses)

And when the puck IS on our goal line, the two checks contradict: the only way to be inside 120 cm of
a 100-200 cm segment that ends in our trough is to stand in the goal mouth, which is inside the 150 cm
`no-double` radius of the puck, so as soon as the covering back or the breathing back drifts back
onto the goal line the pair fails. A goal against is worse: the puck is then INSIDE the trough
(u -0.007), the segment is ~17 cm long, and the goal tick is scored (dead ball is skipped, but a goal
runs with dt 0 - `UUwhPlaybookSubsystem::Advance`), so `always-goalside` fails unless somebody is
standing on the goal line at that instant.

## What the play does

Both stations are computed on the line from the puck to the middle of our goal, in four direction
sectors a side (the condition language has only `+` and `-`, so the sector test is
`puck.v - 0.5 + puck.v - 0.5 < puck.u` and so on): the engaged back 200 cm from the puck, the cover
400 cm, the third back breathing 620 cm back, all with `depth: bottom` so the tree's early-surface
rule (`EarlySurfaceFraction` 0.6) cannot take them off station. In our own goal area the stations
collapse into the end wall, so there the engaged back guards the goal mouth, the cover holds 420 cm
up-pool and the breather waits at (0.30, 0.50). Forwards `steal`.

## What would make it measurable

* A tolerance on `any_teammate_between` (the 120 cm corridor is tighter than `SlotHoldDistance` 70
  plus a body radius 38 plus one frame of lag at 150-240 cm/s), or an `after`/`until` that excludes
  the goal tick, when the puck is behind the goal line and nobody can be "between" it and the goal.
* `backs_within` counts a back **at any depth**, so the back that is up breathing counts as being
  "in the contest" whenever its 2D position is within 150 cm of the puck. "Never two backs in the
  same contest" means two backs ON THE BOTTOM; a depth filter (or a `backs_down_within`) would make
  the check say what the coach means.
