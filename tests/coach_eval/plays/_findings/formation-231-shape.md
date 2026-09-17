# formation-231-shape: two of the four expectations cannot hold as written

## 1. `forwards-ahead` is false at t = 0 of every kick-off (0/6, always at 0.0 s)

```
{"id": "forwards-ahead", "never": true,
 "when": "player(LF).u < puck.u - 0.05 and player(RF).u < puck.u - 0.05", "until": "t_in_play > 40"}
```

`setup.kickoff` is the catalogue's own picture. At the buzzer every one of ours is on our own wall
(u 0.05) and the puck is on the centre spot (u 0.50), so both forwards are 1000 cm behind the puck
and the `never` fires on the first scored tick, before anybody has moved:

```
Failed "forwards-ahead": it became true.
  At 0.0 s: phase "shape", carrier nobody.
    LF  u 0.05 v 0.30 up   breath 1.00
    RF  u 0.05 v 0.70 up   breath 1.00
```
(every run, e.g. `Saved/Experiments/sim/matrix/20260917-132816-5417-1/30/formation-231-shape_s13.json`)

No play can change this: `setup.kickoff` stages nobody (`claude_playbook.run_spec_from_play`:
"A restart from the walls: no staging at all"), and the play clock starts at the buzzer
(`SimHarness.cpp` section 12b), which is exactly the moment the shape is at its worst.

**Fix (catalogue):** give the entry the `after` gate the shipped Tier 1 example uses -
`Content/Playbook/formation-backs-deep.json` writes `"after": "t_in_play > 6"` on both of its shape
checks "because at a kick-off everybody starts on the surface at the wall". The same two words fix
this row. (Converter-side it is not fixable: a converter may add expectations, never edit the
catalogue's.)

## 2. `fb-deep` fails on any attack that reaches our goal line (1-3 of 6)

```
{"id": "fb-deep", "never": true, "when": "player(FB).u > puck.u", "until": "t_in_play > 40"}
```

The puck clamps to the arena box, `ClampToWater` with `WallInset` 10, so it reaches **u = -0.01**
(X 1224) in our corner and **u = -0.007** in the goal trough, while a swimmer's capsule (radius 38)
cannot get past about u 0.001, and a goal against is scored with the puck already in the trough - so
at that tick FB is by construction "ahead of the puck" and the `never` fires:

```
Failed "fb-deep": it became true.
  At 20.0 s: phase "shape", carrier nobody.
    LW  u 0.04 v 0.64 down ... FB  u 0.01 v 0.54 down
```
(`Saved/Experiments/sim/matrix/20260917-132816-5417-1/30/formation-231-shape_s14.json`, and the same
shape at 39.3 s in `_s13`)

The play already gives FB a goal-line station (`hold {u 0.03, v 0.5}` whenever `puck.u < 0.26`) and
breathes him there rather than letting the tree's `BreatheUp` drift him over the puck.

**Fix (engine or catalogue):** either measure "deep" against the puck's own clamp (e.g.
`player(FB).u > puck.u + 0.03`, one capsule radius), or arm the row with `"after"` and exclude the
dead-ball / goal tick, which is the only time the puck is behind the goal line.

## What the play does meet

`wings-behind` and `c-off-wall` pass 5/6: each wing only leaves its station when the puck is on ITS
side of the pool (so the other one is always behind it), and C is scripted onto a middle-channel
station 180 cm behind the puck and 250 cm off the strong side, with a top-up rule that surfaces him
at breath 0.75 - **above** the tree's `EarlySurfaceFraction` 0.6 - so `BreatheUp` never takes him to
the wall over the puck.
