# formation-222-middle: `one-back-in` cannot hold, and it contradicts `one-back-out`

```
{"id": "one-back-out", "never": true, "when": "player(LB).down and player(RB).down", "until": "t_in_play > 40"}
{"id": "one-back-in",  "never": true, "when": "player(LB).surfaced and player(RB).surfaced", "until": "t_in_play > 40"}
```

## 1. Both backs are surfaced at t = 0 of a kick-off (0/6, always at 0.0 s)

`setup.kickoff` stages nobody; at the buzzer every swimmer is on the wall in `ESwimState::Surface`,
and `surfaced` is literally `!down` (`UwhPlaybookSubsystem.cpp`, `SubjectSensor`), so `one-back-in`
fires on the first scored tick:

```
Failed "one-back-in" [player(LB).surfaced and player(RB).surfaced]: it became true.
  At 0.0 s: phase "run", carrier nobody.
    LB  u 0.05 v 0.10 up   breath 1.00
    RB  u 0.05 v 0.90 up   breath 1.00
```
(the catalogue's own skeleton, and every version of this play; e.g.
`Saved/Experiments/sim/matrix/20260917-125102-89164-1/30/formation-222-middle_s13.json`)

## 2. Even after the start the pair demands a zero-tick handover

"never both down" and "never both up" together mean the two backs must swap states on the SAME tick.
A dive takes ~0.3 s from the surface state to `Underwater` and an ascent about 2 s, so any real cycle
has a gap on one side or the other; at 10 Hz sampling / 30-120 Hz ticks that gap is always observed.

**Fix (catalogue):** `"after": "t_in_play > 6"` on both rows (as `formation-backs-deep` does), and
give one of them a tolerance - e.g. keep `one-back-out` as a hard rule and express "one back in" as
a share of the run rather than an instantaneous `never`.

## What the play does meet

`one-back-out` and `middle-play` pass on every run: the play is a 2-2-2 override with small Side
values (the shape plays through the middle), a carry rule that brings any wall carry back inside,
and a four-phase LB/RB rotation (`rb_in` -> `swap_lb` -> `lb_in` -> `swap_rb`) in which the back
coming up only hands over once he is actually at the surface.

Note that `puck.middle_fraction` is true from the first tick of a kick-off (the puck is on the centre
spot, v 0.5), so `middle-play` passes at 0.0 s and measures nothing.
