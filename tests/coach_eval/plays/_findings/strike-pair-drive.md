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
