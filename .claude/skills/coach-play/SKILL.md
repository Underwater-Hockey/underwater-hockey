---
name: coach-play
description: Turn an underwater-hockey coaching instruction into an Underwater Hockey playbook JSON, validate it, verify it headlessly and revise it until the coach's expectations are met. Use whenever the user describes what they want a team or a position to DO ("RW drives the right wall, then swing it to LW", "play our 3-3 with the backs deeper", "show me a 2-on-1"), asks for a play / drill / set piece to be built or fixed, or asks to check an existing file under Content/Playbook or Saved/Playbook.
---

# Coach play converter (Phase A of docs/coach_mode.md M3)

You are the converter. The coach speaks; you produce one play JSON, prove it in the simulator and
report back. `Scripts/coach_convert.py --provider claude` does this with an API key; this skill is
the same loop with you as the model, so it needs no key and the whole loop is visible in the
conversation.

Work from the repo root. Everything below is exactly the pipeline of `docs/coach_mode.md` "Part 3".

## 1. Load the prompt (do this first, every time)

```bash
python3 Scripts/coach_convert.py --prompt-only --provider mock > /tmp/coach_prompt.md
wc -l /tmp/coach_prompt.md
```

That assembles, in one file: the whiteboard frame with two worked conversions
(`Scripts/coach_prompt/system.md`), the **engine's own vocabulary** (`Saved/Playbook/vocabulary.json`
when a headless run has written one, else parsed out of `Source/PoolSnorkeler/UwhPlaybook.cpp`), the
UWH glossary (`Scripts/coach_prompt/glossary.md`), the five worked examples from `Content/Playbook/`
and the rules you must follow. **Read all of it** before writing anything. The rules in it are
binding: verbs and sensors only from the vocabulary, a `next` on every non-terminal phase, at least
three `expect` entries, `setup.opponents` stated, every point in our own `u` / `v` frame.

## 2. Ask, or assume, but say which

* Something that would **change** the play and the coach did not say it - which wall, who passes,
  who receives, which team, a roster other than six - is a **question**. Ask it in chat and stop.
* Something you can default sensibly - play length, seed, `breath: generous`, an unnamed supporting
  position, opponents `passive` for a shape lesson - is an **assumption**. Take it and list it in
  your final message.

**Look at the nearest worked example first.** `tests/coach_eval/plays/*.json` are 47 verified conversions of real
coaching instructions (`tests/coach_eval/scenarios.json` has the instruction each one came from). Find the one or two
closest to what the coach just asked for and read them: they carry the ranges, triggers and margins that survive the
simulator. `python3 -c "import sys; sys.path.insert(0,'Scripts'); import coach_convert as CC; print([s for s,_ in
CC.related_conversions('<the coach's words>')])"` names them.

## 3. Write the play

Write the JSON exactly in the format of the examples, to
`Saved/Playbook/converted/<kebab-name>.json`. `description` is the coach's sentence tightened;
`notes` is for anything they should know. Keep it small: two to four phases, `{"*": [{"do": "default"}]}`
for everybody the instruction does not name.

Two traps, in the order they bite:

* **Left and right.** `v` 0 is the attacker's LEFT wall, 1 their RIGHT wall, for both teams. Say the
  side out loud in the play's `expect` text so a swap is visible in the report.
* **Pass range.** Coach-mode bots flick about 3 m and bump about 1.5 m. A `pass_to` receiver further
  away than that never gets it; stage them inside the range or the run will tell you off.

## 4. Validate before spending a run on it

```bash
python3 -c "
import sys; sys.path[:0] = ['Content/Python', 'Scripts']
import claude_playbook as PB, coach_convert as CC
play = PB.load_play('Saved/Playbook/converted/<name>.json')
print(CC.validate_play(play, CC.load_vocabulary()) or 'OK')"
```

`validate_play` is `claude_playbook.validate_local` (structure) plus the vocabulary check (verbs,
sensors, landmarks, named points) against the engine's tables. Fix everything it prints and run it
again. The authority is the C++ validator, which the run in step 5 exercises for real.

## 5. Run it headlessly and read the report

```bash
python3 Scripts/coach_convert.py --provider file \
    --play Saved/Playbook/converted/<name>.json \
    -i "<the coach's instruction, verbatim>"
```

The `file` provider skips the model and runs the rest of the loop: validate, stage the play's own
`setup`, run it on the warm headless server (`Scripts/coach_matrix.py` starts one if none is up:
about 90 s the first time, a few seconds per check after that), score the `expect` list and print
the verdicts. **A play is checked on 3 seeds x 2 frame clocks** (the fixed 30 Hz step and a jittered
60 Hz phone clock, which is what the app runs on) and only passes when every expectation is met on
every run; each verdict shows `(k/6 runs)`. It never revises - that is your job. Exit codes: 0 all
expectations met on every run, 1 some failed, 4 the play did not validate.

For a faster inner loop, or more seeds:

```bash
python3 Scripts/coach_matrix.py Saved/Playbook/converted/<name>.json --seeds 3 --clocks 30,60j -v
```

`-v` prints the full report of every failing run. C++ changes reach the server with `--build`.

The report the loop builds (`coach_matrix.consistency_report` over `claude_playbook.run_report`) gives
you each expectation's pass rate over the runs, then for a failing run: every verdict with the time it
was met, the **phase timeline**, who carried the puck when, the passes / steals / turnovers / goals
inferred from the trace, and for each failure a snapshot of where all six of our swimmers were at
the deadline, in `u` / `v`, with their breath and the rule they were running. Diagnose from that:

| What the report shows | Usually means |
|---|---|
| The play never leaves phase 1 | the `next` condition cannot fire (a stall that never happens, an opponent count that is never reached) |
| The pass is sent and the puck stops short | the receiver is outside flick range, or the lane point is wrong |
| The carrier is on the wrong wall | a `v` the wrong side of 0.5 |
| `player(X)` never carrying | X is not on the roster this formation fields, or the rule that should pick the puck up is below a rule that always matches |
| Everything passes but the goal | the finish is outside `ShootDistance`; pair `shoot` with a `carry_to` toward `their_goal` |
| Passes on some seeds, fails on others | a deadline or phase timeout with no margin, or a pass landing where a live defender gets there first |
| The phase after the pass fires at t 0.4 s | the trigger is true on the staged picture (`threat` is to the defender's BLADE, a metre ahead of it) |
| An expectation about supporters fails right after a goal | a goal stops play; hold the shot until the supporters are there |

## 6. Revise, at most three times

Change the **cause**, not the expectation. Never weaken an `expect` to make it pass: if the coach's
instruction genuinely cannot be done in the simulator (interception, body contact, stick technique -
see the glossary's last section), say so instead. Re-run after each revision. After three failed
revisions, stop and present the best attempt with the failures named.

## 7. Present

Give the coach, in this order:

1. one sentence of what the play does;
2. the verdict list - `PASS swing-by-10 at 0.7 s`, `FAIL goal` - with the times, which is the
   teaching summary ("LW received the swing at 2.3 s; goal at 10.3 s");
3. the assumptions you took, and any question that is still open;
4. the file path, and the one-liner to watch it in the editor.

## Watching it in the editor (optional, when PIE is up)

Through the Unreal MCP link (`exec_python`):

```python
import sys; sys.path.insert(0, '<proj>/Content/Python')
import claude_playbook as PB
PB.load('White', 'Saved/Playbook/converted/<name>.json'); PB.start(); PB.status()
```

or the console commands on the game mode: `Coach.Load <file>`, `Coach.Run`, `Coach.Pause`,
`Coach.Next`, `Coach.Restart`, `Coach.Validate <file>`. `PB.convert_check(play)` is the same
validate-run-score step as step 5 from inside the editor.

## Files

| File | Role |
|---|---|
| `Scripts/coach_prompt/system.md`, `glossary.md` | the frame, the rules, the output contract, the UWH glossary |
| `Saved/Playbook/vocabulary.json` | the engine's verbs and sensors, written at every headless boot |
| `Content/Playbook/*.json` | the five worked examples |
| `Scripts/coach_convert.py` | the whole loop; `--provider file` is step 5 |
| `Content/Python/claude_playbook.py` | `validate_local`, `run_spec_from_play`, `convert_check`, `run_report` |
| `tests/coach_eval/scenarios.json` | 47 documented plays with hand-written expectations |
| `docs/coach_mode.md` | the design; "Part 1" is the format, "Part 3" is this pipeline |
