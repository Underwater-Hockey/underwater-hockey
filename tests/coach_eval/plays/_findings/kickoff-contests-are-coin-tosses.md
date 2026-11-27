# Kick-off contests are coin tosses, and the same play scores differently between batches

Two measurement problems that affect every `setup.kickoff` scenario:

## 1. Both strikers arrive together, so the strike is decided by a tie-break
A kick-off is exactly symmetric: our striker and theirs leave identical walls at identical speeds and
their blades reach the puck within ~0.05 s of each other (traces show blade 85 cm vs 88 cm at 4.0 s,
`Saved/Experiments/sim/matrix/20260917-124426-86081-1/30/cfB_s3.json`). The winner is then decided by
`UpdatePuckInteraction`'s nearest-wins comparison over a few centimetres. The only lever a play has is
the approach geometry: steering at a point **40 cm to the side of the puck** (so the blade rather than
the body lands on it) turns a 2/6 into a 12/12 `cf-first` (`strike-33-flick-right`). That is a
useful trick but it is not something a coach would ever say, and it suggests the pick-up test could
use a small hysteresis - or that a striker should get the puck when its blade is closest at the
*moment the blade first reaches* it, not on the frame the lock happens to expire.

## 2. Results drift between batches
The same play file, same seeds, same clocks, re-run 20-30 minutes apart, scored 11/12, 9/12, 3/6 and
6/6 on `strike-33-flick-right`, and `equal-puck` scored 6/6, 5/6 and then 16/16. Part of it is the
documented floating-point divergence after ~5 s of a seed, but the swings are larger than that and
line up with other agents rebuilding the editor module under the shared headless server during this
session (`PuckActor`, `SnorkelerAIController` and `SnorkelerCharacter` all changed while these plays
were being measured). Anything that scores 60-90 % here should be re-measured against a frozen
binary before a play is called flaky.
