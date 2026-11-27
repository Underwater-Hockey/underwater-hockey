# strike-slide-back: a back pass at the strike is not expressible

**Play**: `tests/coach_eval/plays/strike-slide-back.json`. `first-touch` passes on every run,
`back-pass` on 4-5 of 6, `out-pass` on 2-5 of 6, `wall` on 0-3 of 6.

The coach asks for three touches in a row in the middle of the pool immediately after the strike:
CF slides it **back** to CB, CB curls and passes **back and out** to RB, RB carries to the wall.
Both of the engine behaviours in `_findings/strike-releases-go-forward.md` bite here:

* CF's "slide it straight back" is released along the blade and travels 150 cm **forward** into the
  middle (`.../20260917-130541-95596-1/30/strike-slide-back_s3.json`, 3.9 s pick-up, 4.0 s release,
  puck at u 0.56 v 0.53). CB collects it at 5.3 s only because it is the reserved receiver and runs
  onto it - the puck never goes backwards.
* Holding the puck to turn first loses it: with a 0.4 s delay their striker takes it at 4.2 s
  (`.../20260917-131003-97290-1/30/sb0_s3.json`), and 0/6 runs then reach the back pass at all.
* CB collects at 5.3 s in the middle of five converging opponents and is tackled within ~0.5 s, so
  the second pass lands about half the time and the third link (RB to the right wall) about a fifth.
  Best measured configuration (out pass aimed at RB standing out by the right wall at u 0.55 v 0.88):
  back-pass 4/6, out-pass 4/6, wall 3/6.

With a directional release (the change proposed in `strike-releases-go-forward.md`) this play becomes
writable as drawn: the slide would actually go back into CB's blade while their striker is still
arriving, and CB's curl would have the 1.5 m of separation the coach is counting on.
