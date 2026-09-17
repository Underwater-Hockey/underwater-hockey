# strike-pair-drive: the pass works, driving the puck up the pool does not

**Play**: `tests/coach_eval/plays/strike-pair-drive.json`. `pass` (event.pass_received(RF) by 6 s)
5 of 6, `together` (CF and RF within 3 m until 12 s) 5-6 of 6, `progress` (puck.u > 0.65 by 14 s)
**0 of 6**.

CF wins the strike at 3.9 s and bumps at once; RF, waiting level and 1.5 m to the right, collects at
5.3 s (the bump is short and fast, so this link is much more reliable than a flick, see
`strike-33-flick-right.md`). From there the two of them have to carry the puck 2.5 m up the pool
against five live opponents who are all inside 2 m of the strike spot:

* `Saved/Experiments/sim/matrix/20260917-131958-1828-1/30/c0_s3.json` - RF collects at 5.3 s
  (u 0.56), their RF takes it at 6.1 s (u 0.59); the puck's best u before the deadline is 0.66 while
  loose, never carried.
* Every variant tried behaved the same way: carry with `shield` and sprint (the carrier and the
  chaser have identical top speeds, so a tackle always arrives), pass forward to the trailing partner
  once he is goal-side, and both together. The carrier's life expectancy after any pick-up within
  3 m of an opponent blade is ~0.5 s.

This is the generic "the carrier cannot survive a live defence" limitation rather than a bug: at the
demo profile every bot swims at exactly the same speed, so a carrier can never break contact, and the
only progress possible is a chain of passes, each of which is itself a coin toss at the landing spot.
Worth considering: a small carrier speed advantage (or a steal cooldown after a pick-up, the way
`StealProtectSeconds` already protects a victim) so that possession means something.

---

## Update, 2026-09-17 (Windows): 6 of 12, and the exchange the instruction asked for

The `drive` phase's caption said "pass when a defender commits" and its rules contained no pass at
all, so the only mechanism the play had was carrying - which is exactly what this note measured as
impossible. The instruction's own words are "those two drive it together and **pass between them
whenever a defender commits**", so the exchange is now in the rules: a `pass_to` the partner, `kind`
`bump`, when a blade is inside 150 cm, the partner is clear (`opponents_within(partner, 200) == 0`)
and within 240 cm.

Two details cost several revisions each:

* **It has to be gated on `t_in_phase > 1.5`.** A defender is always inside 150 cm at a strike, so
  without the gate the pair's first act was to give the puck away on the pick-up tick
  (`pickup at 5.3 s (RF picked it up); loose at 5.4 s (RF released it)`), which is not driving.
* **The partner has to be close.** At 320 cm a "bump" decelerates for 1.4 s, and the partner was
  still 3 m adrift when it landed, which broke `together` more often than the carry did. 240 cm.
* Making the pair swim **level** with the puck instead of trailing it (the instruction's "sprint
  level with each other") was tried and is much worse - 1 of 8 - presumably because a supporter
  abreast of the carrier contests its own puck. The trailing offsets are kept.

It is also the play that gained most from the engine fix that stopped freezing a passer for the
whole flight (`docs/coach_mode.md` fault 15): a `pass_to` here used to cost the passer its
"swims alongside as support", which is why the first ball is still a `dump`.

Measured over `--seeds 6 --clocks 30,60j`: **6 of 12**, `together` 9/12, `progress` 8/12, against
1-2 of 6 before. The underlying limitation in this note is unchanged - a carrier is tackled about
0.8 s after any pick-up made inside 3 m of a defender - and it is why this is still the weakest play
in the catalogue.
