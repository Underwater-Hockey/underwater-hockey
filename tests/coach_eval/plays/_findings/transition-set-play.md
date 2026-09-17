# transition-set-play: the goal is not reachable against a full live defence

**Play:** `tests/coach_eval/plays/transition-set-play.json` (best of 8 revisions).

## What fails

| expectation | rate over three full matrix passes (6 runs each) |
|---|---|
| `wall` (puck.v > 0.85 by 5 s) | 18/18, always at 2.9-3.1 s |
| `through` (pass received by CF or RF by 12 s) | 18/18, always at 5.0-5.2 s |
| `lead-pass` (no lateral pass) | 18/18 |
| `lf-drops` (LF down past u 0.6 by 30 s) | 17/18 |
| **`goal` (by 45 s)** | **3/18** (met at 18.2, 23.0, 28.2 s) |

Run files: `Saved/Experiments/sim/matrix/20260917-131713-455-1/30/transition-set-play_s112.json` (the run
that scores at 18.2 s) and `.../60j/transition-set-play_s111.json` (a typical failure).

## Evidence

The set play itself works: RB clears to the right wall by 3 s and the flick through their first
defender reaches CF at 5 s on every seed. What never survives is the 20 m of live traffic after it.
A typical phase timeline (`_s111`, clock 30):

```
wall @ 0.0 -> drive @ 5.2 -> recover @ 5.7 -> drive @ 6.2 -> recover @ 8.4 -> drive @ 10.7
     -> recover @ 13.0 -> drive @ 14.1 -> recover @ 19.3 -> drive @ 19.5 -> recover @ 23.7 ...
```

i.e. possession changes hands every 0.5-3 s and the puck oscillates between u 0.25 and u 0.5. A trace
of the same run (`trace.py ... W-LF,W-CF,W-RF 9 18`) shows the pattern:

```
11.2 finish  puck u0.31 | W-LF CARRY spd187 | W-CF blade123 | W-RF up BreatheUp(recovering)
12.8 recover puck u0.40 | W-LF Steal(blade) blade79 | B-CB CARRY
14.4 finish  puck u0.26 | W-LF CARRY | W-CF BreatheUp(recovering) | W-RF Scripted
16.8 recover puck u0.45 | W-LF Steal(blade) blade91 | B-LB CARRY blade13
```

Two engine behaviours drive this, both visible in the trace:

1. **We cannot take the puck back, they can.** Our `steal` verb parks a blade 70-130 cm from the puck
   and stays there (`W-LF ... Steal(blade) blade79 ... blade91`) because the carrier's body is
   between our swimmer and the puck and our steering goes round bodies. Their tree wins the puck off
   our carrier within a second or two of contact, over and over. The same asymmetry is what makes
   `backpick-via-back` need a `screen` to work at all (see that play's notes: with `press` the steal
   took 4.5-7.9 s and hovered at 70 cm for four seconds; with a screen in front of the carrier it
   takes 2.0 s every run).
2. **`breath: real` empties our forwards mid-pattern** (`W-RF up BreatheUp(recovering)` at 11-16 s),
   which the catalogue asks for, so we are effectively 4 v 6 in the middle third for much of the run.

Leapfrogging flicks up the wall (each forward flicking to the other as soon as he is clearly ahead
and inside 2.9 m) moves the puck faster than carrying and cannot be tackled in flight; it is what the
play does now, and it is what produced the three goals. It is still not enough to cross 20 m of pool
against six live bots inside 45 s.

## What would fix it

Any one of these would make the expectation reachable without weakening it:

* **Make `steal` able to win a puck from behind a carrier.** `ASnorkelerAIController::TickSteal`
  aims the body so the blade lands on the puck, but `SteerToward`'s swimmer avoidance pushes the
  presser off the line whenever the carrier's body is in the way, so the blade parks just outside
  `StealRadius` (61 cm). Letting a presser inside `StealHoldDistance` ignore the carrier's own body
  in the avoidance pass would give the scripted defence the same tool their tree effectively has.
* **Or give the play a way to say "hold the puck".** There is no `shield`/`protect` verb: a scripted
  carrier under pressure can only carry (and be tackled) or pass. A `carry_to` that keeps the body
  between the puck and the nearest blade for a second or two (the real curl) would make a 20 m
  advance possible.
* **Or stage this scenario with fewer live defenders** (`setup.opponent_count`), which the catalogue
  deliberately does not do.
