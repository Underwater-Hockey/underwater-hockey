# defend-goal-drive-to-corner: the staged picture is lost before the play can start

## What fails

All four expectations, on most runs (best measured: to-corner 3/6, not-middle 2/6, up-side 3/6,
no-goal 2/6; earlier versions 0/6). Reports: `Saved/Playbook/matrix/20260917-131552-99748-1.json`,
runs under `Saved/Experiments/sim/matrix/20260917-131552-99748-1/{30,60j}/defend-goal-drive-to-corner_s1*.json`.

## Evidence

The catalogue stages CB carrying at (u 0.06, v 0.50) - 150 cm from our own goal line - with THEIR
CF at (0.12, 0.50), LF at (0.14, 0.40) and RF at (0.14, 0.60), opponents `default`. A trace of the
first second (`_s11`, clock 30):

```
0.0 out  puck u0.08 v0.50 | W-CB CARRY spd33 | B-CF u0.12 v0.50 blade 100.3 Idle(reacting)
0.2 out  puck u0.08 v0.53 | W-CB CARRY spd74 | B-CF blade 65.5 Steal(blade)
0.3 out  puck u0.08 v0.53 | B-CF CARRY   (turnover at 0.3 s: their CF took it from CB)
```

Their CF's **blade** starts 100 cm from the puck (the blade rides ~1 m ahead of the body) and
`StealRadius` is 61 cm; coach mode gives every bot a 10 ms reaction (`UwhPlayApplyDemoSkills`), so
the steal lands 0.3 s in, before a carrier accelerating from 33 cm/s has moved 30 cm. This happened
in **every one of the 24 runs** I measured across four versions of the play, whatever CB was told to
do (direct carry, sprint, shield, an immediate pass - a `pass_to` cannot beat it either, because a
scripted pass waits for the blade to come within 15 degrees of the aim).

Then, because the contest is 150 cm from our own trough, a goal follows within 1-4 s on about half
the runs, and `no-goal` (`never event.goal_against until t_in_play > 16`) fails with it. Twice the
goal was **our own**: a swimmer who wins the puck at u 0.02-0.04 and turns for the corner pushes it
over our own goal line (the puck rides on the blade ahead of the body):

```
1.0 out  puck u0.02 v0.49 | W-RB u0.03 v0.55 CARRY Scripted(out/RB#2)
1.2 out  puck u0.00 v0.49 | ... ReturnToWall   (goal_against at 1.1 s, score 0-1)
```

## What the play now does about it

Every rule set wins the puck straight back (`steal`), the exit is broken into two legs - first a step
off the goal mouth to (0.13, 0.68), then the corner at (0.06, 0.92), because a straight run along the
end wall is what pushed the puck into our own trough - and LB never leaves the goal mouth. That took
to-corner from 0/6 to 3/6 and no-goal from 0/6 to 2/6, but the first touch is still lost every time.

## What would make it runnable

* Stage the three attackers further off (3 m, like the CMAS advantage-puck picture the scenario is
  really describing), or set `opponents: "passive"` for the shape lesson, or give the side that owns
  the puck the same restart grace a dead ball gives (a short "no steal" window after `SetupScenario`).
* Independently: `APuckActor` lets a carrier push the puck into its OWN trough while carrying, which
  scores against the carrier's team. Guarding the carried puck against the defending trough (or
  ignoring a goal scored by the defending team's own carry) would remove a failure mode that no play
  can code around.
