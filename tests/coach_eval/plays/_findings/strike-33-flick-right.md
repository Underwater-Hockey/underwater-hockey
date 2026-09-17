# strike-33-flick-right: the flick is won or lost at the landing spot (3-6 runs of 6)

**Play**: `tests/coach_eval/plays/strike-33-flick-right.json`. `cf-first`, `right-side` and `lb-up`
pass on every run; `flick-right` (event.pass_received(RF) by 7 s) passes on 10 of 16 runs
(62 %, measured `--seeds 8 --clocks 30,60j`).

## What works
* CF wins the strike at **3.9 s** on every run by steering at a point **40 cm to the left of the
  puck** instead of at the puck: the blade, not the body, is what has to arrive, and aiming straight
  at the puck is a coin toss with their striker (side -40: 12/12 `cf-first`; straight at the puck:
  2/6; from the surface: 0/6; diving early from 7.5 m out: 0/6).
* CB screening their striker (`screen: CF, from: puck`) instead of sitting behind the puck is worth
  roughly 20 points of `cf-first` / first-touch reliability.
* The flick is released on the pick-up tick and travels its full 3 m forward-and-right, landing at
  about (u 0.55, v 0.71), which is why `right-side` (puck.v > 0.62) always passes at 4.4 s.

## What fails
The landing spot is a foot race that RF loses about 4 times in 10. Example:
`Saved/Experiments/sim/matrix/20260917-132153-2671-1/30/strike-33-flick-right_s4.json`
- 3.9 s CF picks up, 4.0 s flick released, the puck skids to rest at ~5.7 s,
- `PickupCooldown` frees it at ~5.95 s; at that instant RF's blade is 21-32 cm from it and their CB's
  blade is 23 cm (`.../20260917-125055-89088-1/30/r0_s4.json`, rows 5.7-6.0 s),
- their CB takes it at 6.0 s; RF steals it back at 6.1 s, which is not a `pass_received`.

Two engine behaviours decide it:
1. **The receiver drifts off the spot.** Under the implicit `receive` rule RF closes to 13 cm at
   5.5 s and then drifts back out to 32-46 cm while the puck finishes its landing skid, because the
   approach eases the input off and lets it coast (`SwimToPoint`, coach-mode blade steering). A
   receiver that is already on the spot should hold the blade on the *predicted rest* point and stop.
2. **A flick is slow.** Release 4.0 s, rest 5.7 s, carriable 5.95 s - about 2 s in which three of
   their bots converge on the predicted rest (`ChasePuck(receive)` is entered by every opponent
   within range as soon as the puck moves). A bump lands in 0.9 s and is collected reliably (10/12),
   but it does not carry the puck to the right side, so the catalogue's `right-side` then fails.

Suggested change: hold a named receiver's blade on `GetPredictedRestLocation()` with no easing while
the pass is in flight (and/or give the reserved receiver a short grace window after the pickup lock
expires, the same way `IsPassReservedAgainst` already protects the pass from our own teammates).
