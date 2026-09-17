# Hand-off: coach-mode simulations that meet their objectives (2026-09-17)

State of the work in the worktree `.claude/worktrees/coach-simulations-objectives-939d24`
(branch `wt/coach-simulations-objectives-939d24`, based on `bd99c26`). **Everything below is
uncommitted.** Another machine needs the branch committed and pushed, or a patch
(`git diff > coach.patch` plus the untracked `Scripts/coach_matrix.py` and `tests/coach_eval/plays/`).

The design record is `docs/coach_mode.md` "Consistency (2026-09-17)"; the determinism note is
`docs/sim_harness.md` "Determinism"; the breathing change is `docs/ai_tactics.md` E.

## The problem, and where it stands

Plays were written, run **once**, on one seed, at the harness's fixed 30 Hz step, and called good.
In the app they run on a phone's own frame clock and from a different draw, and the objectives went
red. A play now counts as working only when it meets **every** expectation on **every** run of
several seeds x several frame clocks.

| Measurement | Before | Now |
|---|---|---|
| The five shipped example plays (`Content/Playbook`) | 27 of 60 runs | 26 of 30 runs (4 seeds x 3 clocks -> 3 seeds x 2 clocks) |
| The 47 catalogue scenarios, no script at all (`--baseline`) | 4 of 47 scenarios, 71 of 162 expectations | (unchanged: it is the baseline) |
| The 47 reference conversions + 5 examples, 3 seeds x 2 clocks | did not exist | **289 of 312 runs, 42 of 50 plays green** |

Last full run: `Saved/Playbook/matrix/20260917-165108-55617-1.json` (432 s wall).

## What to run

```bash
cd <worktree>
python3 Scripts/coach_matrix.py --catalogue --examples --seeds 3 --clocks 30,60j --build   # ~7 min
python3 Scripts/coach_matrix.py tests/coach_eval/plays/<id>.json --seeds 3 --clocks 30,60j -v
python3 Scripts/coach_matrix.py --baseline --seeds 1          # what the bare AI achieves
python3 Scripts/coach_matrix.py --stop                        # end the warm headless server
python3 tests/test_coach_convert.py && python3 tests/test_playbook.py && bash tests/cpp/run.sh
```

The server is a warm `-SimServe` process (one boot ~90 s, then seconds per batch). `--build` stops
it, rebuilds the editor module and restarts it; **do not rebuild while somebody else is verifying**.
On this Mac UBT needs `DEVELOPER_DIR=/Applications/Xcode.app/Contents/Developer` (the script sets it).
The sim server was stopped before this hand-off; the next matrix call starts a fresh one.

## What is still failing (8 plays, 23 of 312 runs)

| Play | Runs | The miss | Read first |
|---|---|---|---|
| `strike-pair-drive` | 0/6 | `progress` (puck past u 0.65 by 14 s) | `_findings/strike-pair-drive.md` |
| `swing-when-stacked` | 2/6 | `swing` - the receiver loses the landing race | `_findings/swing-when-stacked.md` |
| `transition-set-play` | 3/6 | `goal`, `lead-pass` | `_findings/transition-set-play.md` |
| `strike-33-flick-right` (example + catalogue) | 6/12 | `flick-right` - the flick lands where their forwards converge | `_findings/strike-33-flick-right.md`, `kickoff-contests-are-coin-tosses.md` |
| `formation-backs-deep` | 5/6 | `one-back-down`, `goal-safe` over 40 s of live play | - |
| `formation-231-shape` | 5/6 | `fb-deep` | `_findings/formation-231-shape.md` |
| `one-on-two-defence` | 5/6 | `lane` | - |
| `strike-231-flick-left` | 5/6 | `pair-close` | `_findings/strike-231-flick-left.md` |

Four revision agents were part way through these when they hit a model rate limit; their
prompts are in this conversation and the pattern is: change the CAUSE (staging, triggers, rule order,
margins) in `tests/coach_eval/plays/<id>.json`, never the catalogue's `expect` entries, and re-verify
twice. `tests/coach_eval/plays/_findings/*.md` hold the evidence gathered so far.

## What changed

**Engine (all with a failing run as evidence; `docs/coach_mode.md` has the table):**

1. Coach mode pins its own swim speed (150 cm/s cruise) - the match default was cut to 105 after
   device playtesting and silently broke every coach deadline.
2. Coach-mode body avoidance: cones and scripted swimmers go round each other, only for a body in
   the corridor, clamped to 45 degrees off the wanted line, faded out near the target.
3. A named pass is reserved for its receiver (`IsPassReservedAgainst`).
4. The receiver runs to the puck's own predicted resting place and holds station there.
5. Pick-up ties go to the nearest swimmer, not to whoever ticked first (match play too).
6. Breathing: teammates already on their way up do not count as down, the emptier of a cycling pair
   of backs goes first, the last back never leaves the bottom (match play too).
7. A scripted pass travels along the aim rather than along the blade.
8. `CoachCarryGraceSeconds` 0.7 s of possession for a fresh carrier.
9. A flick's landing skid stops within 0.5 s; a slide can no longer creep for ever on a float epsilon.
10. One unstageable run no longer kills its batch; a bare position name is a point in C++ too.
11. `setup.opponent_skills` implemented (Python + C++ + schema).
12. Bots read the puck from one per-frame snapshot, so tick order no longer decides who reacts first.

**Pipeline:** `Scripts/coach_matrix.py` (new), `step_jitter` in the batch spec, `coach_convert.py`
verifying over `--seeds` x `--clocks` with `consistency_report`, a `reference` provider, retrieval of
the closest verified conversion into the prompt, the simulator's real timings in
`Scripts/coach_prompt/glossary.md`, and 47 reference conversions under `tests/coach_eval/plays/`.

**Catalogue:** four rows were impossible as written and were corrected (table in
`tests/coach_eval/README.md`). Nothing else was weakened.

## Known limits (do not re-litigate)

* The simulator is **not reproducible run to run**. Identical specs diverge after a second or two on
  centimetre-scale differences, so a contested outcome can flip; 6 runs cannot separate a play that
  passes 75 % of the time from one that passes 95 %. Certify marginal plays with 8+ seeds.
* A kick-off strike is a genuine race (both strikers arrive within 0.15 s). `setup.opponent_skills`
  is the honest staging lever for a teaching demo, and the example play says so in its `notes`.
* No interception physics, no body shielding, no stick technique - see the glossary's last section.
