# A scripted pass released on the pick-up tick goes FORWARD, not at the receiver

Applies to every kick-off scenario in this batch (`strike-slide-back`, `strike-pair-drive`,
`strike-33-flick-right`, `strike-seconn-left`).

## What happens

`ASnorkelerAIController::PassToReceiver` aims at the receiver, sets the control rotation and then
guards the release with "the blade must point within 15 degrees of the aim"
(`SnorkelerAIController.cpp` ~line 951). In practice a `pass_to` that fires on the first tick after a
pick-up releases along the carrier's **travel direction** instead, whatever the receiver's bearing:

* `Saved/Experiments/sim/matrix/20260917-130541-95596-1/30/strike-slide-back_s3.json` -
  CF picks the puck up at 3.9 s on the centre spot (u 0.50, v 0.50) with CB **2.2 m behind him**
  (`pass_to: CB, kind: bump`). At 4.0 s the puck is released and slides to (u 0.56, v 0.53), i.e.
  150 cm *forward*, the full bump range, in the direction CF was swimming. The same happens for
  every striker in the batch; the direction is always ~the blade direction at the pick-up.
* The 15-degree gate never blocks it, so either `GetStickPushDirection()` is degenerate on that tick
  (the gate is skipped when `Push.IsNearlyZero()`) or the push direction is read before the carry
  moves `StickBladeTip`.

The receiver still ends up with the puck reasonably often, because the pass is reserved for the named
receiver and he runs onto wherever it stops - but the coach's direction ("straight back", "sideways",
"forward and left") is not what the simulator draws.

## Why waiting is not an option at a strike

Waiting for the body to turn loses the puck. With a 0.4 s delay before the same back pass
(`Saved/Experiments/sim/matrix/20260917-131003-97290-1/30/sb0_s3.json`): CF carries at 4.0 s, their
striker's blade is 100 cm away at 4.0 s and 47 cm at 4.1 s, and at 4.2 s their CF has the puck. Both
strikers arrive within 0.15 s of each other at a kick-off, so the carrier has ~0.2 s before a steal.
Delays of 0.3 / 0.6 / 0.9 s were measured on `strike-33-flick-right`: 11/12, 2/12, 0/12, 0/12 runs.

## Suggested engine change

Make the release direction the **aim**, not the blade: have `PassToReceiver` pass the aim direction
into `ReleasePuckWithStickRange` (or set the push direction for that one release) instead of relying
on the body yaw catching up, and drop the alignment wait. A pass is a wrist action in the real sport;
in the sim it currently costs a body turn the carrier never has time to make. That single change
would make "slide it back", "square it across" and "flick it left" expressible at a strike.
