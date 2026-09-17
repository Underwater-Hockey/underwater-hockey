# The same play, the same seeds, the same clocks: different verdicts between batches

**Updated 2026-09-17 (Windows).** The original version of this note is kept below under "As first
recorded", because the conclusion has changed: the wholesale disagreement recorded there was mostly
a *measurement* problem (a shared serve directory and editor rebuilds under a running server), and
the part that was real has a named cause, which is now fixed. What is left is small, and measurable.

## How to measure it

`Scripts/coach_matrix.py --repeat N` runs every (play, seed, clock) N times **with the same spec**
and prints every case whose verdicts disagreed. The simulator is meant to be deterministic in demo
mode, so anything it prints is the process carrying state from one run to the next:

```bash
python3 Scripts/coach_matrix.py --catalogue --examples --seeds 1 --clocks 30 --repeat 3
```

Two rules for anyone measuring: the binary must be **frozen** for the whole measurement (a rebuild
under a running server changes the answers mid-batch, which is what the table below was really
recording), and the serve directory must be **yours alone** (`--serve-dir`), because another agent's
specs interleave with yours in the same process.

## What it is now

52 plays (47 catalogue + 5 examples), 1 seed, clock 30, 3 identical repeats each, one frozen
Development binary, nobody else on the server:

| | plays whose identical spec disagreed |
|---|---|
| before the fix below | **8 of 52** |
| after it | **6 of 52** |

So about one play in ten is decided by something other than its own spec, not "no play can be
certified". Everything else repeated exactly.

## The cause that was real, and is fixed

`ASnorkelerAIController::SeedRandom` mixed a draw from the engine's **global** generator into each
bot's own stream:

```cpp
uint32 H = GetTypeHash(NameOf(Pawn));
H ^= static_cast<uint32>(FMath::Rand()) * 40503u;   // <- the coupling
```

`SetupScenario` re-seeds that generator per run, so this looks safe. It is not: in the warm
`-SimServe` process the generator has also been advanced by *every run before this one*, so a bot's
reaction delays and noise phases depended on the identity and order of the runs earlier in the
batch. That is exactly the symptom recorded below ("the order and identity of the runs before mine
changes my results"). It was the only place in the project that touched the global generator.

Fixed by `ASnorkelerAIController::SetDeterministicSeed`, called from `USimScenarioLibrary::SetupScenario`
and from coach mode's demo tuning: with a run seed pinned, the stream is a pure function of
(seed, profile name) and never reads the global generator. The profile name already tells two bots
apart, so the draw was only ever buying variety **between sessions** - which normal play still gets,
because nothing pins a seed there.

## What is left, and why it is not RNG

Two identical specs, 8 repeats, alone in the process (`offensive-push`, seed 41, clock 30): row 0
(t = 0.033 s) is **identical**, and the first difference appears at **t = 0.1 s**, three fixed ticks
in:

```
A  A-LF  x 2377 y 951  speed 254 ... B  A-LF  x 2377 y 950  speed 255
A  S-RB  x 2000        blade 639.3   B  S-RB  x 2001        blade 639.4
A  O-CF  state Position              B  O-CF  state ChasePuck(receive)
```

A centimetre of position and 0.1 cm of blade - and a bot has already taken a different branch off
it. That is floating-point divergence in the engine's own stepping (physics-scene query order,
task scheduling), not a random draw, and it is not something the project can seed away. It is then
amplified by every discrete decision the tree makes, which is why a *contested* outcome flips and an
uncontested one never does.

## What this means for a play

* A play that fails because a contest went the other way will show up in `--repeat`. A play that
  fails because it does not express the instruction will fail every repeat identically - that is the
  distinction the flag buys, and it is the first thing to check before editing a play.
* Differences of one run in six still mean nothing; certify a marginal play with 8+ seeds.
* But "no play can be certified" is too strong. 39 of the 50 plays now pass **every** run of
  3 seeds x 2 clocks, and the ones that do not are listed in `docs/coach_consistency_handoff.md`
  with the reason.

## Postscript: the aggregate drifts too

Running the *whole* matrix (52 plays x 3 seeds x 2 clocks = 312 runs) more than once on one frozen
binary does not give one number. Three consecutive runs of the final build are recorded in
`docs/coach_consistency_handoff.md`; the spread is several runs wide, so a difference of five or six
runs in 312 between two whole-matrix passes says nothing on its own. Attribute a change to a fix only
when a *named* play moves by more than a run or two, and re-measure that play on its own with 6+
seeds.

---

## As first recorded (2026-09-17, before the fix and before the measurement rules above)

This is the finding that matters most for the whole eval: **a coach-mode play's verdicts are not
reproducible between batches**, so "every expectation on every run" cannot currently be certified for
any play that involves a live defence.

### Evidence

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

### What it looks like

* Runs in one batch are executed back to back inside a single warm `-SimServe` process, and the
  **order and identity of the runs before mine changes my results** - the 11-play batch and the
  isolated run of the same play disagree, and two different 11-play batches disagree with each other.
* The server is shared: while I was working, other agents were dropping their own `*.spec.json` into
  the same serve directory, so their runs interleave with mine. If any state survives
  `SetupScenario` (the RNG stream, a cached float, a pooled actor, the physics scene's accumulated
  state), their batches move my verdicts.

*(Both of these were right. The first has a cause and a fix, above. The second is a measurement rule:
freeze the binary, take the serve directory for yourself.)*
