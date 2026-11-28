# corner-defend-33: containing a live corner for 15 s, and a reproducibility problem

**Play:** `tests/coach_eval/plays/corner-defend-33.json` (best of 5 revisions).

## What fails

`contain` - *"the puck never reaches our three-metre arc while they have it"*, checked for 15 s.
Everything else (`no-goal`, `lb-mouth`, `win-up-wall`) holds on every run; we win the puck back off
their corner carrier at 1.1-1.6 s on every seed.

Measured rates for the **same file, same seeds, same clocks**, in four separate matrix batches:
6/6, 5/6, 3/6, 6/6 (and 7/12 - 8/12 over six seeds). Failing run file:
`Saved/Experiments/sim/matrix/20260917-130853-96859-1/60j/corner-defend-33_s91.json`.

## Evidence, part 1: what lets them in

The corner itself is contained. What breaks the corridor is their carrier driving **along the goal
line** out of the corner while our seal players trail behind him. From the failure snapshot at 11.7 s:

```
Failed "contain": at 11.7 s, carrier their RF
  CF u 0.13 v 0.69   RF u 0.10 v 0.50   CB u 0.12 v 0.76   RB u 0.19 v 0.64   LB u 0.04 v 0.50 (mouth)
```

and in the trace from 8.4 s the carrier runs u 0.26 -> 0.18 -> 0.12 with our RF's blade 78-244 cm away
the whole way: `steal` shadows him but never gets inside the 61 cm `StealRadius`, because he is
turning away and our swimmers steer round his body (the same engine behaviour documented in
`_findings/transition-set-play.md`). Putting a body in front (`screen` from `own_goal`) is the only
thing that actually turns a carrier in this engine, so CF screens all the time and CB screens once
the puck is inside 5.5 m of our goal; that took the play from 2/6 to 5-6/6, but their reinforcements
(the four bots the catalogue leaves on their kick-off wall arrive from about 8 s) then make it
three or four attackers against a shape that is pinned in the corner with LB unable to leave the
mouth.

## Evidence, part 2: the batch is not reproducible

Two identical invocations, back to back, of the identical file:

```
$ python3 Scripts/coach_matrix.py tests/coach_eval/plays/corner-defend-33.json --seeds 3 --clocks 30
2 of 3 runs met every expectation
$ python3 Scripts/coach_matrix.py tests/coach_eval/plays/corner-defend-33.json --seeds 3 --clocks 30
0 of 3 runs met every expectation
```

The fixed 1/30 s clock is supposed to be the deterministic one, and `setup.seed` seeds the AI RNG, so
two runs of one seed on the fixed step should be the same run. They are not: over the four batches
above the same seed swings between contained-for-15 s and broken-at-5 s. That makes "passes on every
one of 6 runs" unmeasurable for any play whose margin is thin, and it is worth chasing before more
scenarios are tuned against the matrix: candidates are state left in the warm `-SimServe` process
between specs (other agents' runs share it), `FMath::Rand` use that `SeedRandom` does not cover, and
anything reading `FApp::GetDeltaTime()`/real time rather than the fixed step.

## What would fix it

* Make one seed on the `30` clock bit-reproducible in a warm server (reset every global RNG and any
  per-process cached state in `SetupScenario`), so consistency can be measured at all.
* The `steal`-through-a-body problem in `_findings/transition-set-play.md`: with it fixed, RB and CB
  would win the corner back rather than shadow it out along the goal line.
