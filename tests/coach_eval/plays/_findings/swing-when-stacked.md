# swing-when-stacked: 4 of 6 runs, and why the last two do not come

Best version checked twice over `--seeds 3 --clocks 30,60j`: **4/6 both times**
(`Saved/Playbook/matrix/20260917-150307-39071-1.json`, `Saved/Playbook/matrix/20260917-150340-39260-1.json`).
`drive-first` is met on every run; `swing` (`event.pass_received(LF)` by 12 s) is the one that misses.

Sixteen revisions were tried. What moved the number: shortening both passes inside their ranges
(1/6 -> 3/6), dropping a lost puck back to `drive` instead of ending the play (3/6 -> 3/6 but the
play now gets several attempts), turning RF back down the wall so the back pass leaves the crowd
rather than crossing it (3/6 -> 4/6), and giving every one of our positions a rule in every phase.
What did not: slowing their side from 150 to 95 cm/s, cutting their reach to 70 cm, parking their
other four up the far end, `require_clear_lane`, `opponents_within(receiver, r) == 0` gates, and
timed fallbacks. Sprinting the drive made it 0/6 (RF outruns his own receiver and the stack never
forms).

## 1. A pass is a coin toss whenever a defender can reach its landing point

The receiver goes to the puck's stopping place and then holds station **about 40 cm off it**, and the
puck is not carriable until `PickupCooldown` 0.25 s after it stops. So the pick-up goes to whoever is
nearest at that instant, and a converging defender only has to end up 40 cm nearer.

Measured, run `swing-when-stacked_s26`, seed 26, clock 30 (body-to-puck, cm):

```
 t    puck motion   our LF   their RF   carrier
6.2   sliding          50        55       -
6.3   RESTING          46        46       -
6.4   resting          41        40       -
6.5   resting          39        37       -
6.6   carried          68        39       their RF
```

Their RF covered 363 cm in the 1.7 s the flick was in the air and won the tie by 2 cm. The same
picture appears on the back pass: a 1.2 m bump lands, both receivers arrive, the defender takes it.

`APuckActor::IsCarriableBy` -> `UUwhPlaybookSubsystem::IsPassReservedAgainst` reserves a named pass,
but only against **our own side** (`const FTeamState& S = TeamState(Who->GetTeam())`), which is right
for a teammate and does nothing about the defender the pass actually has to beat.

What would fix it: let the named receiver win a tie inside some small radius of a pass that was aimed
at him - e.g. a short grace on `PickupCooldown` during which only the reserved receiver may take the
puck, or have the receiver close the last 40 cm instead of holding station off it. Either would make
a pass whose lane was clear at release actually arrive, which is what a coach means by a pass.

## 2. There is no way to hold a swing inside a flick

`FlickDistance` is 300 cm and the court is 1500 cm wide, so the widest "swing across to the open
water" the engine can express from the right wall is v 0.95 -> v 0.75, two lanes. LF has to stand at
2.1-2.5 m to be reachable at all, which is inside the press rather than in the open water the
instruction describes, and a longer flick is 1.6 s in the air, which is exactly the window problem 1
describes. Nothing in the play can work around this.

## 3. A position with no rule in a phase runs the default tree, and robs its own side

In an early revision RF had rules in `drive` and `back` but none in `swing`. He fell through to the
normal bot tree, chased the puck he had just played back and took it off RB
(`handover at 7.2 s (RB -> RF)`), which both killed the swing and never counted as a pass. Adding
`RF: [{ hold ... }]` to `swing` fixed that instance. Worth considering: a phase inheriting the
previous phase's rule for a position it does not mention, or defaulting a named position to `wait`
rather than to the full tree, so a play cannot quietly fight itself.

## 4. What the remaining two failures actually look like

Both are the same shape - the chain never starts inside 12 s because RF is dispossessed in the first
3-4 s by their LB, whose blade starts on the puck, and the puck is then loose or theirs for another
5-9 s:

```
seed 27, clock 30: loose 4.3 -> their LB 4.4 -> loose 4.7 -> LF 6.6 -> their LF 7.4 -> RF 8.9 -> loose 12.6
seed 26, clock 60j: loose 3.0 -> their LB 3.3, who then drops and re-takes it six times to 7.4 -> their LF 7.9 -> RF 10.4
```

Note the second line: their carrier released the puck six times in four seconds (the threat-aware
carry churning), which is its own oddity and is what keeps the puck loose long enough for the play
clock to run out.
