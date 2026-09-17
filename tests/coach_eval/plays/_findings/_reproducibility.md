# The same play, the same seeds, the same clocks: different verdicts between batches

This is the finding that matters most for the whole eval: **a coach-mode play's verdicts are not
reproducible between batches**, so "every expectation on every run" cannot currently be certified for
any play that involves a live defence.

## Evidence

`tests/coach_eval/plays/penalty-box-five.json` was not edited after 2026-09-17 12:59. Running it
through `Scripts/coach_matrix.py --seeds 3 --clocks 30,60j` (or `--clocks 30`) on the same warm
server gave, within 45 minutes:

| when | batch | verdict |
|---|---|---|
| 12:59 | 9 plays in one batch | **6/6** (`Saved/Playbook/matrix/20260917-125918-92792-1.json`) |
| 13:15 | 11 plays in one batch | **6/6** (`20260917-131552-99748-1.json`) |
| 13:20 | 11 plays in one batch | **2/6** (`20260917-132*`, run above) |
| 13:24 | alone, clock 30 | **3/3** (`20260917-132433-3814-1.json`) |
| 13:25 | alone, clock 30, immediately again | **3/3** (`20260917-132513-4080-1.json`) |
| 13:29 | alone, both clocks | **5/6** (`20260917-132918-5909-1.json`) |

Same for `seven-back-cycle` (unchanged file, isolated runs): 6/6, then 4/6, then 2/6, then 4/6; and
for `defensive-third-wall`: 6/6, then 4/6 twice.

Both the seeds and the frame clocks are the same in every one of those runs, and the harness is meant
to be deterministic in demo mode (`docs/coach_mode.md` "Demo profile (determinism)":
`UwhPlaybookApplyDemoTuning` zeroes the steering noise and seeds `FMath` from the play's seed).

## What it looks like

* Runs in one batch are executed back to back inside a single warm `-SimServe` process, and the
  **order and identity of the runs before mine changes my results** - the 11-play batch and the
  isolated run of the same play disagree, and two different 11-play batches disagree with each other.
* The server is shared: while I was working, other agents were dropping their own `*.spec.json` into
  the same serve directory, so their runs interleave with mine. If any state survives
  `SetupScenario` (the RNG stream, a cached float, a pooled actor, the physics scene's accumulated
  state), their batches move my verdicts.

## Why it matters

The skill's contract is "a play that works 'usually' is a failed play", and the eval scores plays by
`k/6 runs`. With this much run-to-run drift, a play can be handed back as 6/6 and score 2/6 on the
next check, and a genuine regression cannot be told apart from noise. Everything I report below is
therefore a best measurement with a note, not a certification.

## Suggested engine work

1. Make one run independent of the runs before it in the same process: re-seed every global RNG
   stream at `SetupScenario` (not only `FMath`), reset the accumulated physics/anim state that
   survives a bot respawn, and assert at the end of a run that the same spec twice in a row gives an
   identical trace hash.
2. Until then, have `coach_matrix` run each play in its own process (or at least warn in the report
   that verdicts are only comparable inside one batch), and add a `--repeat N` that re-runs the same
   spec back to back and prints how far the verdicts drift - that number belongs in every report.
3. Make the serve directory per-agent (or lock a batch) so that concurrent users cannot interleave
   runs in one process.
