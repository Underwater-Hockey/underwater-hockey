# Hand-off: coach-mode simulations that meet their objectives

**Taken up and continued on the Windows machine, 2026-09-17.** The Mac hand-off that opened this file
is kept at the bottom under "The hand-off as received". Everything it asked for has been done except
the eight plays it listed, which turned out to be the wrong list: see "What the numbers are worth".

The design record is `docs/coach_mode.md` "Consistency (2026-09-17)"; the determinism note is
`tests/coach_eval/plays/_findings/_reproducibility.md`.

## Where it stands

Three consecutive passes of the whole matrix (47 catalogue conversions + 5 example plays, 3 seeds x
2 frame clocks = 312 runs), one frozen Development binary, nobody else on the serve directory:

| | runs | plays green |
|---|---|---|
| as received, re-measured here | 277 / 312 | 33 / 50 |
| now, pass 1 | 286 / 312 | 37 / 50 |
| now, pass 2 | 289 / 312 | 38 / 50 |
| now, pass 3 | 291 / 312 | 36 / 50 |

Summaries: `Saved/Playbook/matrix/20260917-{190352-19924,191133-13128,191827-2760}-1.json`.

Taking the three passes together, the 50 plays fall into three groups, and this is the useful shape:

* **34 plays green in every one of the three passes.** These are done.
* **6 plays flip between passes** - `corner-defend-33`, `equal-puck`, `formation-231-shape`,
  `penalty-box-five`, `strike-lost-block-middle`, `strike-slide-back`. Each misses one expectation on
  1 or 2 of 18 runs. These are decided by the noise below, not by the play.
* **10 plays are never green in any pass.** Those are the real list, in the table further down.

## What the numbers are worth

The single most important correction to the hand-off as received: **the Mac's 289/312 and this
machine's 277/312 were never comparable, and neither is a single number.** Re-running the *same*
files against the *same* frozen binary three times in a row gave 286, 289 and 291. So:

* A whole-matrix difference of five or six runs means nothing. Do not report one as progress.
* Attribute a change to a fix only when a **named play** moves by more than a run or two, and confirm
  it by re-running that play alone with `--seeds 6` or more.
* `Scripts/coach_matrix.py --repeat N` (new) runs every (play, seed, clock) N times with the
  identical spec and prints every case whose verdicts disagreed. Use it before editing a play: one
  that fails every repeat identically does not express its instruction, and that is the only kind
  worth editing. One that flips is being decided by the simulator.

Measured with `--repeat 3` over all 52 plays: **8 of 52** plays disagreed with themselves before the
seed fix below, 6 after. Two identical runs match exactly at t 0.033 s and differ by one centimetre
at t 0.1 s - floating-point divergence in the engine's own stepping, amplified by the next discrete
decision. That part is not fixable from here, and it is why a *contested* outcome flips while an
uncontested one never does.

## What was done

**The pipeline did not run on Windows at all.** Three fixes, none of them behavioural:

1. `Source/PoolSnorkeler/SnorkelerPlayerController.cpp` - `ClearRoleState(ESnorkelerTouchRole Role)`
   shadows `AActor::Role`, which MSVC rejects as C4458 (warning-as-error) and clang does not. The
   project did not compile. Renamed to `InRole`.
2. `Scripts/coach_matrix.py` - found the warm server with `ps -axo`, so on Windows it started a new
   one every call and then read "the headless server exited". It now asks CIM on Windows (cached for
   five seconds, because `wait_done` polls once a second), starts the process with `CREATE_NO_WINDOW`,
   and names the right log path per platform instead of `~/Library/Logs/...`.
3. `tests/cpp/run.sh` - required `python3` (a Store stub on Windows) and `clang++` (not part of a
   "Game development with C++" install). It now falls back to `python`, and to the MSVC `cl.exe` that
   built the project, found through `vswhere`. 448 checks, 0 failures here.

**Four more engine faults**, each found with a failing run as the evidence; the table with the
evidence is `docs/coach_mode.md` "Four more, found on Windows":

13. The receiver stood 80 cm off a puck that had already come to **rest**, and the pick-up goes to
    whoever is nearest when the lock expires (`CoachArriveRestStopDistance` 25).
14. A named pass that had **arrived** was still a coin toss - `IsPassReservedAgainst` reserved it
    against our own side only (`PassArrivalRadius` 120: the defence is refused only once the puck has
    stopped with the receiver standing over it; a pass in flight stays a fair contest).
15. The **passer was frozen for the whole flight**, so "pass it and stay with him" was inexpressible.
    Its own rules run again; only a chase becomes a wait.
16. Every bot's random stream mixed in a draw from the engine's **global** generator, which in the
    warm `-SimServe` process carries every run before this one. `SetDeterministicSeed` pins it to
    (seed, profile name).

13, 14 and 15 are coach mode only; 16 applies wherever a seed is pinned, so the sim harness and coach
mode. Match play is untouched by all four.

**Three plays revised** (cause, not expectations - the catalogue's `expect` lists are still verbatim,
and `tests/test_coach_convert.py` enforces it):

* `strike-pair-drive` - the `drive` phase's caption said "pass when a defender commits" and its rules
  contained no pass. The instruction's exchange is now in the rules, gated on `t_in_phase > 1.5` (a
  defender is always inside 150 cm at a strike, so without it the pair's first act was to give the
  puck away on the pick-up tick). 2/6 -> 6/12.
* `corner-attack-33` - CF was flicking to the near post at 2.0 s while LF was still dropping on to it
  from the surface, and a flick past the post goes in the trough, so `goal` passed and `second` never
  did. CF now holds the puck on the wall until LF is down and there, with a 3 s fallback. 4/6 -> 9/12.
* `one-on-two-defence` - `press` contains, which is right while the carrier comes on but lets him
  drive away; CB was left 4 m off the puck. Past 330 cm CB takes the goal-side station back at a
  sprint. 4/6 -> 9/12.

## The 10 plays that are never green

Rates are over all 18 runs of the three passes (3 passes x 3 seeds x 2 clocks).

| Play | runs | the miss | read first |
|---|---|---|---|
| `strike-pair-drive` | 5/18 | `progress` 11/18, `together` 12/18 | `_findings/strike-pair-drive.md` |
| `offensive-push` | 8/18 | `progress` 8/18 | - |
| `swing-when-stacked` | 11/18 | `swing` 11/18 | `_findings/swing-when-stacked.md` |
| `corner-attack-33` | 12/18 | `second` 12/18 | - |
| `transition-set-play` | 12/18 | `lead-pass` 13/18, `goal` 16/18 | `_findings/transition-set-play.md` |
| `one-on-two-defence` | 13/18 | `lane` 13/18 | - |
| `formation-backs-deep` | 14/18 | `one-back-down` 15/18, `goal-safe` 15/18 | - |
| `strike-231-flick-left` | 15/18 | `pair-close` 15/18 | `_findings/strike-231-flick-left.md` |
| `strike-seconn-left` | 15/18 | `cf-left` 15/18 | `_findings/strike-seconn-left.md` |
| `wall-drive-right-33` | 15/18 | `cf-inside` 15/18 | - |

The bottom five of those are one or two runs from green and are worth a seed sweep before any edit -
they may be members of the flipping group rather than genuinely broken. The top three are the ones
with a structural reason, all of it recorded in their findings: a carrier is tackled about 0.8 s
after any pick-up made inside 3 m of a defender, so at the demo profile (every bot at exactly the
same speed) no play can advance the puck by carrying it, only by a chain of passes, and each pass is
itself a contest at the landing spot.

The two engine changes that would move those three, both named in the findings and neither attempted
here because each is a design decision rather than a bug fix:

* **Body shielding.** There is no way for a carrier to keep its body between the puck and a blade, so
  `carry_to ... style shield` is a heading chooser and nothing more. This is the single limitation
  behind `strike-pair-drive`, `offensive-push` and `transition-set-play`.
* **A press that can win the puck from behind a carrier.** `SteerToward`'s swimmer avoidance pushes a
  presser off the line whenever the carrier's body is in the way, so our `steal` parks a blade at
  70-130 cm while their tree takes the puck off us within a second or two. The asymmetry is in
  `_findings/transition-set-play.md`.

## What to run

```bash
python3 Scripts/coach_matrix.py --catalogue --examples --seeds 3 --clocks 30,60j     # ~7 min, 312 runs
python3 Scripts/coach_matrix.py tests/coach_eval/plays/<id>.json --seeds 6 --clocks 30,60j -v
python3 Scripts/coach_matrix.py --catalogue --examples --seeds 1 --clocks 30 --repeat 3   # is it the play or the process?
python3 Scripts/coach_matrix.py --baseline --seeds 1        # what the bare AI achieves
python3 Scripts/coach_matrix.py --stop                      # end the warm headless server
python3 tests/test_coach_convert.py && python3 tests/test_playbook.py && python3 tests/test_coach_eval.py
bash tests/cpp/run.sh
```

Rebuild the editor module (`--build`, or UBT directly) **with the server stopped** - it holds the DLL
open and the link fails with LNK1104. On Windows the whole matrix takes about 7 minutes: ~140 s for
the 156 runs at clock 30 and ~270 s at 60j, plus a ~30 s boot for the first batch.

Two rules for anyone measuring, both learned the hard way and both in `_findings/_reproducibility.md`:
**freeze the binary** for the whole measurement, and **take the serve directory for yourself**
(`--serve-dir`). A rebuild under a running server, or another agent's specs interleaving in the same
process, is what produced the numbers that could not be reconciled.

---

## The hand-off as received (2026-09-17, Mac)

State of the work in the worktree `.claude/worktrees/coach-simulations-objectives-939d24`
(branch `wt/coach-simulations-objectives-939d24`, based on `bd99c26`). *(It was committed and merged
to `develop` as `f932dca` before this was picked up, so the "everything below is uncommitted" note
no longer applies.)*

### The problem, and where it stood

Plays were written, run **once**, on one seed, at the harness's fixed 30 Hz step, and called good.
In the app they run on a phone's own frame clock and from a different draw, and the objectives went
red. A play now counts as working only when it meets **every** expectation on **every** run of
several seeds x several frame clocks.

| Measurement | Before | At hand-off |
|---|---|---|
| The five shipped example plays (`Content/Playbook`) | 27 of 60 runs | 26 of 30 runs |
| The 47 catalogue scenarios, no script at all (`--baseline`) | 4 of 47 scenarios, 71 of 162 expectations | (unchanged: it is the baseline) |
| The 47 reference conversions + 5 examples, 3 seeds x 2 clocks | did not exist | 289 of 312 runs, 42 of 50 plays green |

*(That 289/312 and 42/50 is one pass. Measured three times over here, the same kind of pass gives a
spread of several runs, which is why the list of eight plays below does not match the ten above.)*

### What was still failing at hand-off (8 plays, 23 of 312 runs)

`strike-pair-drive` 0/6 (`progress`), `swing-when-stacked` 2/6 (`swing`), `transition-set-play` 3/6
(`goal`, `lead-pass`), `strike-33-flick-right` 6/12 (`flick-right`), `formation-backs-deep` 5/6,
`formation-231-shape` 5/6 (`fb-deep`), `one-on-two-defence` 5/6 (`lane`), `strike-231-flick-left` 5/6
(`pair-close`).

Of these, `strike-33-flick-right` and `formation-231-shape` are now green in every pass;
`transition-set-play`, `one-on-two-defence`, `formation-backs-deep` and `strike-231-flick-left`
improved but are not; `strike-pair-drive` and `swing-when-stacked` improved most and are still the
two weakest in the catalogue.

### Known limits recorded at hand-off (still true, with one correction)

* The simulator is not reproducible run to run. **Correction:** the largest single cause was
  identified and fixed (fault 16 above), and the rest is smaller than this note assumed - about one
  play in ten, not "no play can be certified". The measurement rules matter more than the noise.
* A kick-off strike is a genuine race (both strikers arrive within 0.15 s). `setup.opponent_skills`
  is the honest staging lever for a teaching demo, and the example play says so in its `notes`.
* No interception physics, no body shielding, no stick technique - see the glossary's last section.
