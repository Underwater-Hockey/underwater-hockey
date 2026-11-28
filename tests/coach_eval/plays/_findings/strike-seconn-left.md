# strike-seconn-left: the striker cannot carry the puck anywhere

**Play**: `tests/coach_eval/plays/strike-seconn-left.json`. `five-down`, `lb-trail` and `rb-air` pass
on every run; `cf-left` (`player(CF).carrying and puck.v < 0.4` by 7 s) **0 of 6**.

CF wins the strike at 3.9-4.0 s, and their striker's blade is 80-120 cm away at that instant, closing
head-on at ~480 cm/s of relative speed. Their steal lands at 4.1-4.2 s in every run
(`Saved/Experiments/sim/matrix/20260917-131958-1828-1/30/b0_s3.json`: 4.0 s W-CF carries, 4.2 s B-CF
carries). Going "to his left" means moving the puck 150 cm across, which takes ~0.7 s of carrying -
three times longer than the carrier survives.

Tried, all 0-1 of 6:
* `carry_to` left with `direct` / `shield`, cruise and sprint;
* a curved approach from the right so the body is already heading left at the pick-up (the puck does
  start left, but the steal still lands within 0.2 s);
* CB screening their striker (`screen: CF, from: puck`) - it helps the strike itself but not the
  carry;
* re-stealing after their striker takes it: CF does win it back at 5.4-6.8 s, but at v 0.5-0.6 and
  too late for the 7 s deadline.

Same root cause as `strike-pair-drive.md`: with equal speeds and a 61 cm steal radius, a puck won at
the centre spot cannot be carried while the other striker is on top of it. Either the expectation
needs to allow the re-steal (`by 9`), or the engine needs a brief post-pick-up protection (the mirror
of `StealProtectSeconds`) so that winning the strike is worth something.
