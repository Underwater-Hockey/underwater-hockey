# seven-back-cycle: passes 4-6 of 6, and the two failures are goal-area geometry

The play (Tier 1 stations plus a breathing cycle) meets `strong-down` and `relief` on every run.
The two that drift:

* **`line`** (`never player(LB).u > player(CB).u`): when the attack reaches our corner, the centre
  and weak stations - "380 cm behind the puck" and "260 cm behind CB" - both clamp against the end
  wall and the two backs end up at the same u, where floating-point noise decides the verdict:

```
Failed "line": it became true.
  At 27.9 s: phase "cb_drops", carrier RB.
    LB  u -0.23 v 0.11 up rule cb_drops/LB#1
    CB  u -0.23 v 0.05 up rule cb_drops/CB#2
```
(`Saved/Experiments/sim/matrix/20260917-131552-99748-1/60j/seven-back-cycle_s14.json`)

  The play now switches both to fixed points on the way to our goal (centre (0.14, 0.50), weak
  (0.02, 0.50)) whenever `puck.u < 0.25`, which removes the corner pile-up but not the case where
  the puck itself is deeper than u 0.02 - a swimmer's capsule cannot get past about u 0.001, while
  the puck clamps to u -0.01 and the goal trough is at u -0.007.

* **`one-down`** (`never no back underwater`): when CB dives into RB's spot, `UwhPlaybookIsDown` is
  `ESwimState::Underwater` only, so the ~0.3 s while the relieving back is still in the surface state
  and the relieved one has already left the bottom reads as "no back down".

Both would be stable with a small tolerance (a `dist`/depth margin in the sensor, or `after` gates),
and neither is expressible from the play side.

Verdicts drift between batches on this play too (6/6, 4/6, 2/6, 4/6 on identical input) - see
`_reproducibility.md`.
