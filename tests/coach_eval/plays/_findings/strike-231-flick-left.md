# strike-231-flick-left: two of the catalogue's expectations cannot be met from a kick-off

**Play**: `tests/coach_eval/plays/strike-231-flick-left.json`. 0 of 6 runs pass; `fb-deep` passes
always, `pair` (LF carrying by 8 s) on 2-5 of 6, and the two below never.

## `pair-close` is false at t = 0
`{"never": true, "when": "player(RF).dist_to(LF) > 300", "until": "t_in_play > 10"}`.
At a kick-off nobody is staged: `claude_playbook.KICKOFF_V` puts LF at v 0.3 and RF at v 0.7 on the
wall, which is **600 cm apart** (`v` spans 1500 cm), so the expectation is violated on the first
sample of every run - `Saved/Experiments/sim/matrix/20260917-131958-1828-1/30/a2_s3.json`,
`pair-close` fails at 0.0 s with both forwards still touching the wall. No play can fix this: with
`setup.kickoff: true` the harness does no staging at all (`run_spec_from_play`, "A restart from the
walls: no staging"). The scenario needs either `"after": "t_in_play > 3"` on that expectation, or a
kick-off line-up hook that lets a play name the wall order.

## `rf-first` (RF carrying by 4 s) is a race RF cannot win
RF starts on the wall at v 0.7, so its swim to the centre spot is 1044 cm against their striker's
1000 cm from v 0.5, and their striker is the one on the centre line. Measured pick-ups: RF at
**4.1-4.2 s**, their CF at 4.0-4.1 s (`.../20260917-130541-95596-1/30/strike-231-flick-left_s3.json`).
Approach angles of -90, -40, 0 and +60 cm off the puck were tried (the offset that wins the strike
for a centre striker, see `strike-33-flick-right.md`); none brings RF inside 4.0 s, and the best of
them only wins the loose ball afterwards. Either the expectation should be `by 5`, or the 2-3-1
kick-off line-up should put the striker on the centre line as the coach's picture says.
