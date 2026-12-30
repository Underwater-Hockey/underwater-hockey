# Bot tactics (`ASnorkelerAIController`)

One controller per AI swimmer. No behaviour tree, no blackboard, no navmesh: a tick-driven decision
tree in C++ that turns the world into a single horizontal steering direction plus the movement
component's held descend / ascend flags. Bots play on **either** team, so every question is asked as
"my team" / "their team" via `Me->GetTeam()` and `ASnorkelerGameMode::GetTeamPlayers(EUwhTeam)` —
which returns every live swimmer on a side, the human included.

Two rules the whole file is built around:

* the control rotation **is** the aim. `ASnorkelerCharacter::GetStickPushDirection()` reads the
  controller's yaw, so a bump, a flick, a pass and a shot all travel along whatever the control
  rotation was when `ReleasePuckWithStick()` was called. Steering noise is therefore never applied
  to the control rotation, only to the movement input.
* the puck rides ~1.2 m ahead of the capsule at `GetStickPoint()`, and a steal is decided from the
  **blade tip**, not the body. Every distance that matters to possession is measured blade-to-puck.

## The tree

Evaluated top-down every tick; the first match wins.

| # | State | Entered when | Sub-states (`GetAiDetail()`) |
|---|-------|--------------|------------------------------|
| — | *(reaction gate)* | a reaction delay is still running and the lungs are not the problem | `reacting` |
| 1 | `BreatheUp` | breath is low, **or** an early top-up is allowed by the team rule | `handoff`, `parting-shot`, `forced-dump`, `holding`, `recovering`, `waiting-Ndown` |
| 2 | `Recover` | stuck: under `StuckSpeed` for `StuckSeconds` off the surface (holding a slot or a press hold does not count) | — |
| 3 | `AttackGoal` | I carry the puck | `clear`, `pressing`, `break±35/70/110`, `shield180`, `handoff` |
| 4 | `Steal` | an **opponent** carries it **and I am one of the `PressCount` nearest** | `press`, `blade` |
| 5 | `ChasePuck` | it is loose **and I hold the claim** (or I am the second man in) | `claim`, `double`, `receive` |
| 6 | `Position` | anything else: I am not on the puck | a position name (`RF`, `CB`, …) or an override slot (`swing-recv`, `contain`, `wall-exit`, `cut-swing`) |

`GetAiStateName()` is the bare state; `GetAiDetail()` is `State(sub)` — e.g. `AttackGoal(shield180)`,
`Position(RB)`, `ChasePuck(claim)`, `BreatheUp(waiting-3down)`. `GetRoleName()` is `Forward` /
`Back`, `GetPositionName()` is the position (`LF` … `FB`), `GetFormationName()` is the team's shape
and `GetDesiredDown()` is the live team target. All `BlueprintPure`. The full sub-state list is in
the Tunables section below.

Two changes worth calling out:

* a puck carried by a **teammate** is not a steal target — it routes to `Position`, whose `Receive`
  slot table is a set of receiving positions around the carrier;
* a loose puck is chased by **exactly one** bot (two when an opponent is nearer than our nearest),
  and a carried one is pressed by **exactly `PressCount`**. Everybody else is in `Position`. Before
  this, every bot on the team converged on the puck: the 6v6 study measured 2.5 swimmers per team
  inside 250 cm of it, three or more stacked on it over half the time, and every bot in `ChasePuck`
  40-80% of the match.

## A. Reaction randomness

Each controller owns an `FRandomStream` seeded in `OnPossess` from `GetTypeHash(pawn name)`, the
spawn time and the controller's own address, so two bots of the same class spawned in the same frame
behave differently.

An **event** samples a delay uniformly in `[Skills.ReactionMin, Skills.ReactionMax]` (falling back to
`ReactionMinFallback`..`ReactionMaxFallback` = 0.15..0.7 when the profile is unset) and logs
`reacting in 0.42 s`. The events are:

* possession / kickoff and every goal reset (`ResetAiState`),
* the puck's carrier changed,
* the puck came loose.

Winning the puck **myself** is never an event — nobody is surprised by their own pick-up.

While the delay runs the bot re-issues exactly the steering and vertical intent it had when the delay
started (`HeldSteerTarget` / `bHeldDescend` / `bHeldAscend`, recorded inside `SteerToward` and
`SetVertical`) and takes **no** new state decision. With nothing to hold — a restart — it floats
where it is. The one override is breath: if the bot is in the `BreatheUp` branch the gate is skipped,
because nobody fails to notice an empty chest.

Separately, a **steering wander** of up to `SteeringNoiseDegrees` (6°) is added to the movement
direction: two slow, incommensurate sine harmonics at `SteeringNoiseFrequency` (0.25 Hz) with
per-bot phases and rate. Paths bend slightly; aim does not.

## B. Team awareness

Every tick `GatherTeam()` refills `Teammates` (my team, me excluded) and `Opponents` from
`GetTeamPlayers`, falling back to a `TActorIterator` if there is no `ASnorkelerGameMode`.

* **down** = swim state `Underwater`. **down-or-diving** also counts `bDiving` / `bDescendHeld`.
* **threat** = an opponent whose **blade tip** is within `ThreatRadius` (180 cm) of the puck, or whose
  **body** is within `ThreatRadius + ThreatBodyMargin` (280 cm) *and closing*
  (`dot(velocity, puck − body) > 0`).

## C. Threat-aware carrying

When carrying with at least one threat present, the heading is chosen from a candidate set measured
off the direction to the goal I attack:

```
angles = { 0°, ±35°, ±70°, ±110°, 180° }
```

For each candidate heading **h** (the goal direction rotated by that angle):

```
puckPred   = body + h * (CarryLeadDistance + speed * t)          // t = LookaheadSeconds (0.8 s)
                                                                 // speed = max(my speed, CarryPredictMinSpeed)
bladePred  = opp.blade + dir(opp.body -> puck) * max(opp.speed, OpponentClosingMinSpeed) * t
exposure   = Σ over opponents  saturate(1 − |bladePred − puckPred|₂D / (StealRadius * ExposureRadiusFactor))
score      = ProgressWeight * cos(angle)  −  ExposurePenalty * exposure
```

with `ProgressWeight` 1.0, `ExposurePenalty` 2.5, `CarryLeadDistance` 120 cm, `ExposureRadiusFactor`
3 (so exposure reaches zero at ~91 cm) — every distance in 2D, the floor being the only plane that
matters.

The full 180° **shield** (body between the opponent and the puck) is a legal candidate and scores
well when one opponent is directly ahead: it loses 2.0 of progress but can zero out an exposure term
worth 2.5. With opponents on **both** sides the exposure term stays high on the shield too — the
classic two-man press, and the intended outcome: turning away does not save you.

**Hysteresis:** the current candidate is kept unless another beats it by `SwitchMargin` (0.15), so the
path does not flicker between neighbouring angles. Heading changes are logged
(`carry: shielding 180 deg, threat Kai at 95 cm`).

With no threat, the bot goes straight at the goal exactly as before (`AttackGoal(clear)`).

**Shooting** still happens inside `ShootDistance`, but the control rotation is re-aimed at the goal
immediately before the bump — while shielding, the steering heading is *not* the shot line — and the
shot is skipped if a threat covers the shot lane.

## D. Handoff before the air runs out

Triggered while carrying when breath < `HandoffBreathFraction` (0.45), and always in the `BreatheUp`
branch with the puck on the stick.

A receiver has to be a teammate who is **down or diving**, not himself nearly out of air, within
`PassRange = Skills.FlickDistance × PassRangeFactor` (1.6) of my blade, and reachable through a
**safe lane**. The aim point leads him: his blade tip, plus `PassAimAhead` (60 cm) along his own
blade direction, plus his velocity × `PassLeadSeconds` (0.5 s).

**Lane safety** (`IsLaneSafe`) samples `PassLaneSamples` (5) points from my blade to the target point. With swept pass interception enabled (`snorkeler.PuckIntercept 1`, `UwhPuckIntercept.h`), a defender or intended receiver on the bottom whose blade intersects a `Sliding` or low `Flying` puck (within `InterceptRadius` 26 cm horizontally and `InterceptMaxHeight` 22 cm above the floor) now stops or takes it mid-travel rather than letting it pass through until `Resting` (slow/facing pucks are taken cleanly; faster pucks are knocked down loose near the blade). `IsLaneSafe`'s 61 cm opponent clearance already keeps passers clear of most contested lanes without an AI rewrite. With wall rebounds and body deflections enabled (`snorkeler.PuckWallRebound 1`, `snorkeler.PuckBodyDeflect 1`, `UwhPuckRebound.h`), `APuckActor::GetPredictedRestLocation()` also accounts for wall reflections (including corners and mid-air wall hits) so bots chase the true post-rebound rest spot, while prone bottom swimmers' gameplay capsules deflect low passes/shots with strong loss (not predicted by AI).
Each sample *i* is at fraction f = i/(n−1) along the lane and at time `t = f × laneLength /
PassSpeedEstimate` (175 cm/s ≈ a bump's launch speed). Every opponent's blade is predicted forward to
that point over `t` with the same closing model as (C). The lane fails if any predicted blade comes
within `StealRadius × PassLaneClearFactor` (2 → ~61 cm) of any sample.

The release is a **bump** when the distance is within `Skills.BumpDistance`, otherwise a **flick**
(`ReleasePuckWithStick(true)` — the character function is called directly; `bFlickPrimed` and the hold
timing are the human input path's business, not the bot's). Logged as
`handoff to <name> at <dist> cm (flick|bump)`.

If there is no safe receiver, in order:

1. **parting shot** toward the goal — but only if the goal lane is safe over the actual bump distance;
2. otherwise, if the lungs are done (`IsOutOfBreath()` or breath ≤ `ForcedReleaseFraction` 0.05),
   a short **bump away from the nearest opponent** — a dump, not a gift;
3. otherwise **hold it**: stay down, turn away from the threat, and wait. The breath component's own
   forced surface at zero is the backstop, and case 2 fires just before it.

**Receiver side.** A bot in `ChasePuck` treats a `Sliding`/`Flying` puck as a pass and swims to where
it will stop: `puck + puckVelocity × ReceiveLeadSeconds` (0.5 s). The puck is kinematic, so its
velocity is differenced across ticks by the controller and lightly smoothed.

## E. Breathing coordination — "keep half the team down"

`DesiredDown` is how many of my side should be on the bottom at any moment. With a full team it is
no longer a constant:

```
EffectiveDesiredDown = max(DesiredDown 2, ceil(TeamSize × DownFraction 0.5))
```

so a 6-a-side team wants **3 down**, a 4-a-side team 2, and the old 1v1 / 2v1 cases are unchanged.
`TeamSize` counts the human. `GetDesiredDown()` reports the live figure.

* **Early surface.** Below `EarlySurfaceFraction` (0.6), not carrying, **and not the man on the puck**
  (chaser, second man or presser), a bot may top up *only* if at least `EffectiveDesiredDown`
  teammates stay down after it leaves. Logged as `surfacing early: 3 teammates down (want 3)`.
  The head count is `CountTeammatesStayingDown()`, which **ignores teammates who have already decided
  to go up** (2026-09-17): they are still Underwater for a second or two while they rise, so counting
  them let a whole line leave on the same tick, each of them satisfied that the others were staying.
  Two more rules keep a body on the tile: of a pair of **cycling** positions both still down, the one
  with **less air goes first** (the fuller one used to top up early and the emptier one was then held
  down to its low mark, so the two surfaced back to back), and the **last back on the bottom never
  leaves for a top-up** at all - "never leave the goal unattended" is the backs' job, and only the
  genuine low-breath rule moves them.
  Otherwise it postpones, logs `staying down: only 2 down (want 3)` once, and rides it out to
  `LowBreathFraction` (0.25) and the breath component's forced ascent beyond that.
* **Return.** A recovering bot goes back down as soon as breath ≥ `RecoverBreathFraction` (0.9) and
  the bottom needs a body (or its breath is essentially full), **or early** — as soon as breath ≥
  `EarlyDiveBreathFraction` (0.6) while fewer than `min(EffectiveDesiredDown, TeamSize - 1)` are
  down (the target is capped at what the rest of the team can field, or a lone bot is short for ever).
* **While up** it drifts toward the spot its role will come back down into (ahead of the puck for a
  forward, goal-side of it for a back) instead of hovering over the puck, so a recovering half-team
  does not stack up and then all dive onto the puck together.

Small teams degenerate gracefully: with the human plus one bot `TeammatesDown` can never reach 2, so
the bot never surfaces early; it dives back early only while the human is not down, and otherwise
returns at `RecoverBreathFraction`. A lone bot (1v1) never surfaces early and always returns at
`RecoverBreathFraction`.

## F. Support positioning

Superseded by the slot tables in G: the single "support spot" (`ComputeSupportPoint`,
`SupportDistance` / `SupportSideAngle` / the preferred-side draw) survives in the source as the
geometry behind the two `recv-L` / `recv-R` receiving slots, and `SwimToSupport` is still the
travel-and-hold routine — it now holds inside `SlotHoldDistance` rather than `SupportHoldDistance`.
`ShouldChaseLoosePuck` is likewise superseded by the claim rule in G, which is a team-wide ranking
rather than a pairwise comparison.

## G. Roles, formation slots and depth discipline

This is the layer the 6v6 study asked for. Measured over 90 s of a human idling at the surface plus
5 White bots against 6 Black bots: the puck was loose 49% of the time, 2.5 bots per team sat inside
250 cm of it, three or more were stacked on it more than half the time, **50-70% of every team was at
the surface** (fewer than two of six down 40% of the time), and there were 3 handoffs against 7
turnovers. Nobody ever held a receiving position. Real underwater hockey is 3 forwards + 3 backs,
players who are down stay on the bottom and move along it, and the surface is for breathing.

### Roles

`EUwhAiRole { Forward, Back }`, on the controller as **`AiRole`** — *not* `Role`: `AActor` already
owns a reflected property of that name (the private `ENetRole` behind `GetLocalRole()`) and UHT
refuses a `UPROPERTY` that shadows one in a parent class. `GetAiRole()` / `GetRoleName()` read it.

It is dealt at possession from the bot's rank in a **name-sorted roster of its own team** (the human
included): F, B, F, B, … so a six-a-side side is three forwards and three backs. The sort key is
`Skills.Name` falling back to the actor name, so every bot on the team derives the same answer for
every teammate, and the human's role follows the same rule even though there is no controller to ask.
The roster is still filling up while the game mode spawns the line-up, so the role is re-derived
whenever the team's size changes; after that it is stable. Clear `bAutoAssignRole` to pin it by hand.

* **Forwards** work *ahead* of the puck, toward the goal we attack.
* **Backs** cover the ground *between* the puck and our own goal.

### Who goes to the puck

Every tick the controller ranks its whole side by **predicted intercept cost**:

```
cost(player) = |player.xy − target.xy|  +  (player is not down ? SurfaceChasePenalty 150 : 0)
target       = loose puck → PredictPuckRest(puck), carried puck → the puck itself
```

Ties (inside 0.01 cm) break by name, so every bot computes the same ordering. Out of the ranking
come:

* anybody whose breath is under `LowBreathFraction` (they are on their way up),
* the carrier,
* **the human unless they are down-or-diving** — an idle human floating at the surface must never
  hold the claim and leave the whole team standing.

Then:

| Puck | Who goes | Sub-state |
|---|---|---|
| loose | rank 0 | `ChasePuck(claim)` |
| loose, **and the nearest opponent is nearer than our nearest** | rank 1 as well | `ChasePuck(double)` |
| carried by an opponent | ranks 0..`PressCount`−1 (2) | `Steal(press)` → `Steal(blade)` |
| carried by a teammate, or by me | nobody | — |

`ChaseClaimMargin` (100 cm) is the **hysteresis** on that: once I am on the puck I keep the job
unless somebody beats my intercept by more than the margin, at which point I swap out with the man on
the edge of the go-set. A presser whose breath drops below `LowBreathFraction` falls out of the
ranking on its own and the next-nearest takes over, with no special case.

Everybody else goes to `Position`.

### The slots

Let **A** be the unit attack direction (+X for White, −X for Black — the goals are at X 1250 / 3750)
and **S** = `Up × A`, i.e. the right-hand side looking along A. All slots are measured off an anchor:
the carrier for `Receive`, otherwise the puck (its predicted rest point while it is loose).

| Mode | Role | Slots |
|---|---|---|
| `Formation` (loose) | Forward | `fwd-L` A·350 − S·250, `fwd-R` A·350 + S·250, `fwd-C` A·500 |
| `Formation` | Back | `back-L` −A·300 − S·250, `back-R` −A·300 + S·250, `back-C` −A·500 |
| `Cover` (opponent carries) | Forward | the three forward slots, unchanged — ready for the turnover |
| `Cover` | Back | `cover-L` −A·250 − S·200, `cover-R` −A·250 + S·200, `back-C` −A·500 |
| `Receive` (teammate carries) | Forward | `recv-L` / `recv-R` at `SupportDistance` 250 swung ∓`SupportSideAngle` 45° off A, `recv-long` A·450 |
| `Receive` | Back | `trail` −A·250 (the safety pass), then `back-L`, `back-R` |

So a pressed carrier runs into a second line of backs sitting goal-side of him, and a teammate who is
carrying always has 2-3 receivers: two wide and one long in front, one trailing behind.

Every slot is clamped into the court (X 1250..3750, Y 500..2000), then into the basin
(`GetPlayBounds`), then pushed radially out of either goal trough by `GoalKeepOut` (250 cm) —
standing in the trough is a penalty, not a position.

**Assignment** is a nearest-slot greedy inside each role group: repeatedly take the closest
(swimmer, free slot) pair, ties resolving to the earlier swimmer in name order and then the earlier
slot. Two bots therefore never share a slot, and because every bot runs the identical greedy over the
identical inputs they all agree on who is where. A bot re-targets only when its slot has drifted more
than `SlotRefresh` (120 cm) from the one it is holding, so it settles instead of creeping after a
slot that shifts every frame. Inside `SlotHoldDistance` (70 cm) it gives **no movement input at all**
and simply puts its nose on the puck — a bot at its slot is a bot holding station on the bottom.

### Depth discipline

The single biggest change. `UpdateDepth()` owns the vertical axis for every non-`BreatheUp` state:

* **Down stays down.** In `ESwimState::Underwater` with breath ≥ `LowBreathFraction`, the descend
  flag is re-asserted and the bot swims *along the bottom* to wherever it is going — chase, press or
  slot — however far that is. The old `SwimToPuck` surfaced whenever the target was further than
  `DiveDistance`; by the time the bot arrived the puck had moved, so it went up again. That yo-yo is
  what put 50-70% of both teams at the surface.
* **Bottom travel is at cruise.** Sprinting along the tile burns the lungful that keeps the bot down.
  The only bottom sprint is the last stretch of a chase or a press, inside `SprintDistance` (500 cm).
* **At the surface** the bot swims on the top toward its slot or target (sprinting on a long leg, as
  before) and dives when
  * it is within `DiveDistance` (250 cm) of the target — plus the existing head-on term, the puck's
    closing speed × 2.5 s, for a chase or a press — **or** the puck itself comes within
    `PuckDiveDistance` (450 cm),
  * **and** it has the air: breath ≥ `RecoverBreathFraction` (0.9), or the team is short of bodies on
    the bottom and breath ≥ `EarlyDiveBreathFraction` (0.6).
* The stuck watchdog is untouched, and so is the reaction gate — except that a gate with nothing to
  steer (a bot holding station) now re-asserts the vertical intent it was holding instead of clearing
  it, which used to float a station-keeper off the bottom every time it hesitated.

## H. Formations, wall play, swings, corners and zones

Layer G answered "spread out and stop stacking on the puck". Layer H answers "play the sport": a
data-driven formation system, the wall, the swing, the corners, and the three zone rules. It is the
research from the UWH wiki (formations/3-3, /2-3-1, /teamwork/swings, /playing_at_the_wall) and the
Willamette zone notes, turned into slot tables and score terms.

Everything here is tunable under **`UWH|AI|Strategy`**.

### The play frame

Every slot in the tables below is a pair **(Ahead, Side)** in centimetres:

* **Ahead** — along **A**, the unit attack direction (+X for White, −X for Black). Positive is
  toward the goal we attack.
* **Side** — along **S**, the unit vector from the puck toward the **side wall it is nearest**.
  Positive is the **strong side** (the wall); negative is the **open water**.

The frame is anchored on the strong side, so every table mirrors itself when play switches walls —
which is exactly how the wiki phrases 3-3 ("with play on the right … play on the left mirrors").
That is why the **R\*** positions are the strong-side (wall-side) players and the **L\*** positions
are the weak-side (open-water) ones, whichever side of the pool the puck is actually on.

The slot is `Anchor + A·Ahead + S·Side`, where the anchor is the carrier for `TeamCarries` and the
puck (its predicted rest point while loose) otherwise. It then goes through exactly the same clamps
as layer G: court, basin, goal keep-out.

### Positions

`EUwhPosition { LF, CF, RF, LW, C, RW, LB, CB, RB, FB }`, with a behaviour class
`EUwhPositionClass { Forward, Wing, Centre, Back, FullBack }` (both in `UwhTypes.h`). The class maps
onto the old Forward/Back split — Forward and Wing → `Forward`, Centre / Back / FullBack → `Back` —
and `AiRole` is now **derived** from it, so older code keeps working.

* **Forward** — works ahead of the puck, toward the goal we attack.
* **Wing** — a mid. The **strong-side** wing sits just behind the puck on the wall and drives it;
  the **weak-side** wing holds off the wall at 45° back as the swing receiver.
* **Centre** — behind the puck in the middle, distributing and blocking the middle lane.
* **Back** — the ground between the puck and our own goal.
* **FullBack** — the deepest man, the stopper, and the one who starts deep swings.

### The tables

`EUwhFormation { F_3_3, F_2_3_1, F_3_2_1, F_3_1_2, F_2_2_2 }`, `UwhFormationName()`. Positions are
listed in **formation order** (offensive-leaning first), which is the order they are dealt.

#### 3-3 — LF, CF, RF | LB, CB, RB

| Pos | Class | Loose | TeamCarries | OpponentCarries | Flags |
|---|---|---|---|---|---|
| LF | Forward | (300, −300) | (250, −350) | (250, −300) | swing receiver |
| CF | Forward | (450, 0) | (420, +80) | (350, 0) | |
| RF | Forward | (350, +250) | (300, +280) | (300, +250) | |
| LB | Back | (−400, −250) | (−350, −280) | (−400, −250) | deep-swing starter |
| CB | Back | (−350, 0) | (−300, 0) | (−320, 0) | cycles |
| RB | Back | (−250, +250) | (−250, +250) | (−250, +220) | cycles |

The centre and strong-side forwards drop together ahead of the puck to take passes from the backs;
the weak-side forward sits further off the wall for a wall pass or to support the weak-side back.
The strong-side and centre backs **cycle** their breathing so one of them is always down; the
weak-side back stays deep for the deep swing.

#### 2-3-1 — LF, RF | LW, C, RW | FB

| Pos | Class | Loose | TeamCarries | OpponentCarries | Flags |
|---|---|---|---|---|---|
| LF | Forward | (350, −280) | (320, −320) | (300, −260) | |
| RF | Forward | (400, +250) | (350, +280) | (330, +220) | |
| LW | Wing | (0, −350) | (−60, −380) | (0, −320) | swing receiver |
| C | Centre | (−150, 0) | (−180, 0) | (−180, 0) | |
| RW | Wing | (−50, +300) | (−80, +320) | (−50, +280) | cycles |
| FB | FullBack | (−500, 0) | (−450, −60) | (−500, 0) | deep-swing starter |

Four players stay within reach of the puck, as the wiki says it should.

#### 3-2-1 — LF, CF, RF | LW, RW | FB

| Pos | Class | Loose | TeamCarries | OpponentCarries | Flags |
|---|---|---|---|---|---|
| LF | Forward | (320, −300) | (280, −330) | (260, −280) | |
| CF | Forward | (450, 0) | (420, +60) | (350, 0) | |
| RF | Forward | (350, +250) | (320, +280) | (300, +240) | |
| LW | Wing | (−30, −330) | (−80, −350) | (−30, −300) | swing receiver |
| RW | Wing | (−80, +280) | (−100, +300) | (−80, +250) | cycles |
| FB | FullBack | (−480, 0) | (−430, −60) | (−480, 0) | deep-swing starter |

#### 3-1-2 — LF, CF, RF | C | LB, RB

| Pos | Class | Loose | TeamCarries | OpponentCarries | Flags |
|---|---|---|---|---|---|
| LF | Forward | (320, −300) | (280, −330) | (260, −280) | |
| CF | Forward | (450, 0) | (420, +60) | (350, 0) | |
| RF | Forward | (350, +250) | (320, +280) | (300, +240) | |
| C | Centre | (−120, 0) | (−150, +40) | (−150, 0) | |
| LB | Back | (−400, −260) | (−360, −290) | (−400, −250) | swing receiver, deep-swing starter |
| RB | Back | (−330, +240) | (−300, +260) | (−300, +220) | cycles |

#### 2-2-2 — LF, RF | LW, RW | LB, RB

| Pos | Class | Loose | TeamCarries | OpponentCarries | Flags |
|---|---|---|---|---|---|
| LF | Forward | (340, −280) | (300, −320) | (280, −260) | |
| RF | Forward | (380, +240) | (350, +270) | (320, +230) | |
| LW | Wing | (−20, −330) | (−70, −350) | (−20, −300) | swing receiver |
| RW | Wing | (−60, +300) | (−90, +320) | (−60, +270) | cycles |
| LB | Back | (−420, −240) | (−380, −270) | (−420, −230) | deep-swing starter |
| RB | Back | (−350, +220) | (−320, +240) | (−330, +200) | cycles |

### Who plays where

The game mode owns the shape: `WhiteFormation` / `BlackFormation` (both 3-3 by default),
`GetFormation(EUwhTeam)`, and the console command

```
SetFormation Black 2-3-1        SetFormation W 3-3        SetFormation both 2-2-2
```

(dashes optional; an empty / `both` / `all` team sets both sides). Changing it re-deals every bot's
position on that side immediately through `ASnorkelerAIController::RefreshAssignedPosition()`.

Positions are dealt from a **position roster**: the human (if there is one on that side) first, then
the bots in name order. Roster index *i* takes the formation's *i*-th position, wrapping if a side
has more than six swimmers — so the human plays LF in every formation by default and the bots fill
the rest. It is re-derived while the line-up is still spawning and stable afterwards.
`GetAssignedPosition()`, `GetPositionName()`, `GetFormationName()` and `GetMyFormation()` are all
`BlueprintPure`; the position also shows in every state-transition log
(`[AI] Kai (RB/Back) ChasePuck -> Position`). Clear `bAutoAssignPosition` to pin one by hand, and
`bUseFormationPositions` to fall back on layer G's Forward/Back tables for an A/B experiment.

**Assignment** is the same nearest-slot greedy as layer G, but run over **positions**: every swimmer
holding shape contributes its own position's slot, and the greedy then matches swimmers to that set
of slots (nearest pair first, ties by name, then by slot). Two bots therefore never share a slot,
and every bot computes the same answer.

### The breathing cycle

Positions flagged **cycles** (the play-side backs, or the strong-side wing) alternate their
breathing: one of them may take an early top-up only when the other is **not** already up. Logged as
`staying down - my cycle partner is up`. Everything else in layer E is unchanged.

### Wall play

`WallAffinityDistance` (450 cm) from a **pool side wall** (Y 0 / Y 2500 — the court's own lines are
just floor markings) makes the carrier a wall player. Three things change:

* **Wall shield.** With a threat present and the nearest opponent on the **open-water** side of the
  puck, any heading that runs along the wall toward the goal (`dot(h, A) > 0.5` and not turning out
  of the wall) gets `+WallShieldBonus × dot(h, A)` (0.6). That is the curl the wiki describes: torso
  to the middle, shoulder on the wall, drive up it. Sub-state **`wall-drive`**, logged once as
  `carry: wall drive, 120 cm off the wall, threat Kai at 95 cm`.
* **Wall shadow in the exposure model.** With the predicted puck inside `WallBladeShadow` (60 cm) of
  the wall, an opponent blade that is *nearer the wall than the puck* is dropped from the exposure
  sum — there is no water on that side for a blade to be in. The 180° shield stops being scored as
  if the carrier were surrounded.
* **Defensive-third wall bias.** Inside `DefensiveThirdDepth` (1250 cm) of our own goal line, every
  heading gets `+DefensiveWallBias × dot(h, S)` (0.8) while the puck is off the wall: move it to the
  nearest side wall, never curl or pass through the centre in front of our own goal (Willamette).

The scorer now also runs with **nobody near** whenever the zone has something to say (defensive
third, either corner, a stacked wall), so a clear carrier still takes the puck to the wall rather
than straight up the middle.

**Pressers contain from the open water.** With the puck inside `WallContainDistance` (120 cm) of a
wall, a presser's approach target is offset `PressContainOffset` (90 cm) toward the centre of the
pool, faded out over the last 2 m so it shapes the approach without ever holding the blade off a
puck it could take. Sub-states **`press-contain`** / **`blade-contain`**.

### Swings

A swing moves the puck laterally to the open side to find space.

**When.** `ShouldLookForSwing` fires on any of:

1. a **contained wall drive** — `WallStallSeconds` (2.5 s) of driving a wall for less than
   `WallStallProgress` (60 cm) of ground along it;
2. the **forward lane is blocked** (`IsLaneSafe` fails over a bump toward the goal) with a threat on;
3. outside the offensive third, the **wall is stacked** — `WallStackCount` (2) or more opponents
   inside `WallStackRadius` (250 cm) of the puck on the wall side (swing when they stack, push when
   they spread);
4. we are pinned in **our own corner** with a threat on.

**Who.** `FindSwingTarget` takes a teammate who is down (or diving), has air, is inside pass range
(`Skills.FlickDistance × PassRangeFactor`), is on the **open** side, and whose lane passes
`IsLaneSafe`. The pass direction has to be in one of two windows measured off **A**:

* **deep** — `180 − SwingAngleMax` … `180 − SwingAngleMin`, i.e. **100°…150°** off A with the
  defaults (30 / 80) — the kick-back-and-outward angle;
* **lateral** — within `SwingLateralHalfAngle` (25°) of straight across, i.e. **65°…115°**.

It is logged as *deep* at or beyond `SwingDeepAngle` (105°), or when the receiver is the formation's
deep-swing starter. Designated receivers (weak-side wing/forward for lateral, deepest back for deep)
score +200 cm of preference. The release is a bump inside `Skills.BumpDistance`, else a flick, aimed
exactly as a handoff is. Logged `swing (lateral) to Kai at 180 cm (bump)`; sub-states
**`swing-lateral`** / **`swing-deep`**.

**Continuing it.** The passer calls `NotifySwingPass(bDeep, OpenDir)` on the receiver's controller,
handing over the open-water direction **as the passer saw it** — once the puck has crossed the pool
the receiver's own nearest wall is the other one, and re-deriving "open" every tick would turn the
carry straight back into the traffic the swing just left. That arms a pending offer for
`SwingPassWindowSeconds` (2 s, a file constant — the flight time); once the receiver actually wins
the puck it carries **diagonally into the open water** at `SwingCarryAngle` (45°) off A for
`SwingCarrySeconds` (2 s) before turning at the goal. Sub-state **`swing`** (i.e.
`AttackGoal(swing)`). The offer expires if the puck never arrives, or if somebody else picks it up.

**The receiving slot.** Positions flagged *swing receiver* (the weak-side wing, or the weak-side back
in 3-1-2 / the weak-side forward in 3-3) drop off the wall while the puck is on one: the slot moves
to `SwingSlotDistance` (300 cm) from the anchor along a direction `SwingSlotAngle` (45°) measured off
−A toward the open side — i.e. halfway between straight back and straight across. Sub-state
**`swing-recv`**.

**Cutting it off.** When an opponent carries on a stacked wall, the nearest of **our** forwards
(Forward or Wing class) takes a slot `SwingCutDistance` (250 cm) down the lane their swing would
take — 120° off *their* attack line toward the open water. Sub-state **`cut-swing`**.

### Corner play

A corner is a **pool** corner: the puck within `CornerRadius` (500 cm) of one, at our defensive end
(`bPuckInOwnCorner`) or theirs (`bPuckInTheirCorner`).

**Defending our own corner.** The carrier keeps the puck against the wall: every heading with a
component toward the pool's centre line is penalised `CornerOpenWaterPenalty` (1.5) × that component,
so it does not come off the wall into the open water in front of its own goal; the wall-shield and
wall bias still pull it up the wall. Its exits are the drive up the wall or a swing out of the corner
(rule 4 above). Sub-state **`corner-defend`**. Off the puck:

* one swimmer holds **`contain`** — `CornerContainDistance` (350 cm) out of the corner along the line
  to the centre of the pool, i.e. between the puck and the open water;
* a **Forward / Wing** waits at **`wall-exit`** — `CornerExitDistance` (500 cm) up the wall toward the
  goal we attack and `CornerWallBand` (150 cm) off it — for the exit pass;
* the backs' own slots already sit in front of our goal.

**Attacking their corner.** The two nearest press as usual (layer G's `PressCount`), one attacker
holds the same **`contain`** slot in the open water between the corner and the centre of the pool —
that slot is filled **first** and is never left empty, because it is what stops the breakaway — and a
carrier who wins it there gets `+CornerAttackBonus` (0.7) on the better of two directions: straight
at the goal (45° out of the corner into space and back at it) or **up the end wall** toward the
goal's own Y. Sub-state **`corner-attack`**.

### Zone rules

`GetThird()` splits the goal-to-goal span into thirds of `ThirdLength` (833 cm) measured from our own
goal line:

| Third | Carrier | Off the puck |
|---|---|---|
| Defensive | wall bias (`DefensiveWallBias`), never through the middle; corner rules if in one | backs cover the goal front, `contain` / `wall-exit` in a corner |
| Centre | swing to the open side when the wall is stacked, otherwise push straight | `swing-recv` off the wall |
| Offensive | aim at goal centre; headings that carry the puck into one of **their** corners lose `OffensiveCornerAvoid` (0.5); if it is already in one, extract as above | `contain` in their corner |

## Tunables

All `EditAnywhere, BlueprintReadWrite`. Layers A–F live under **`UWH|AI|Tactics`**, layer G under
**`UWH|AI|Formation`**, layer H under **`UWH|AI|Strategy`**; the original per-bot tunables
(`DiveDistance`, `SprintDistance`, `LowBreathFraction`, `RecoverBreathFraction`, `StealRadius`, …)
stay under **`UWH|AI`**.

### `UWH|AI|Tactics` (A–F)

| Property | Default | Meaning |
|---|---|---|
| `ReactionMinFallback` / `ReactionMaxFallback` | 0.15 / 0.7 s | used when the pawn's skills leave the reaction window unset |
| `SteeringNoiseDegrees` | 6° | peak wander on the movement heading (never on the aim) |
| `SteeringNoiseFrequency` | 0.25 Hz | how slowly that wander drifts |
| `ThreatRadius` | 180 cm | blade-to-puck distance that makes an opponent a threat |
| `ThreatBodyMargin` | 100 cm | extra body-distance band for a *closing* opponent |
| `ProgressWeight` | 1.0 | weight on cos(angle to goal) |
| `ExposurePenalty` | 2.5 | weight on predicted exposure |
| `LookaheadSeconds` | 0.8 s | prediction horizon |
| `SwitchMargin` | 0.15 | how much better a new heading must score |
| `CarryLeadDistance` | 120 cm | how far ahead of the capsule the puck rides |
| `CarryPredictMinSpeed` | 80 cm/s | floor under my own speed in the prediction |
| `OpponentClosingMinSpeed` | 100 cm/s | floor under an opponent's assumed closing speed |
| `ExposureRadiusFactor` | 3 | exposure reaches zero at `StealRadius ×` this |
| `CarrySteerDistance` | 400 cm | how far along a non-zero heading the steering target sits |
| `HandoffBreathFraction` | 0.45 | start looking for a receiver below this |
| `PassRangeFactor` | 1.6 | pass range = `Skills.FlickDistance ×` this |
| `PassLaneSamples` | 5 | points tested along a pass lane |
| `PassLaneClearFactor` | 2 | a lane point is unsafe inside `StealRadius ×` this |
| `PassLeadSeconds` | 0.5 s | lead on the receiver's velocity |
| `PassAimAhead` | 60 cm | aim this far in front of the receiver's blade |
| `PassSpeedEstimate` | 175 cm/s | assumed puck speed, for timing the lane prediction |
| `ForcedReleaseFraction` | 0.05 | dump the puck at or below this breath fraction |
| `ReceiveLeadSeconds` | 0.5 s | lead on a sliding / flying puck |
| `DesiredDown` | 2 | *minimum* swimmers my team wants on the bottom (see `DownFraction`) |
| `EarlySurfaceFraction` | 0.6 | breath at which a top-up is wanted (if allowed) |
| `SupportDistance` | 250 cm | receiving slot's distance from the carrier; also the ease-off distance onto any slot |
| `SupportSideAngle` | 45° | how far off the attack line the two receiving slots are swung |
| `SupportHoldDistance` | 80 cm | legacy; the formation layer holds inside `SlotHoldDistance` |
| `ChaseClaimMargin` | 100 cm | hysteresis on the claim: how much better somebody's intercept must be before I give up the puck |

### `UWH|AI|Formation` (G)

| Property | Default | Meaning |
|---|---|---|
| `AiRole` | Forward | this bot's half of the team; auto-dealt unless `bAutoAssignRole` is cleared |
| `bAutoAssignRole` | true | deal the role from the name-sorted team roster (F, B, F, B, …) |
| `PressCount` | 2 | how many press a puck an opponent is carrying |
| `DownFraction` | 0.5 | team fraction wanted on the bottom; `max(DesiredDown, ceil(TeamSize × this))` |
| `EarlyDiveBreathFraction` | 0.6 | dive back down at this breath when the bottom is short of bodies |
| `PuckDiveDistance` | 450 cm | a surfaced bot dives when the puck comes this close, whatever its slot says |
| `SurfaceChasePenalty` | 150 cm | added to the intercept cost of anybody who is not already down |
| `ForwardSlotAhead` / `ForwardSlotSide` | 350 / 250 cm | the two forward wing slots, off the puck along A |
| `ForwardCentreAhead` | 500 cm | the centre forward |
| `BackSlotBehind` / `BackSlotSide` | 300 / 250 cm | the two back wing slots, goal-side of the puck |
| `BackCentreBehind` | 500 cm | the deepest back |
| `CoverDistance` / `CoverSide` | 250 / 200 cm | the cover slots taken while an opponent carries |
| `TrailDistance` | 250 cm | the trailing safety-pass slot behind a carrying teammate |
| `LongOptionDistance` | 450 cm | the long forward option ahead of a carrying teammate |
| `SlotRefresh` | 120 cm | how far a slot must drift before it is re-targeted |
| `SlotHoldDistance` | 70 cm | inside this, no movement input at all — hold station facing the puck |
| `CourtMinX` / `CourtMaxX` | 1250 / 3750 | court clamp for slots (CMAS 25 m pitch) |
| `CourtMinY` / `CourtMaxY` | 500 / 2000 | " |
| `GoalKeepOut` | 250 cm | no slot within this of either goal mouth |

### `UWH|AI|Strategy` (H)

| Property | Default | Meaning |
|---|---|---|
| `AssignedPosition` | LF | this bot's position; auto-dealt unless `bAutoAssignPosition` is cleared |
| `bAutoAssignPosition` | true | deal it from the position roster against the team's formation |
| `FallbackFormation` | 3-3 | used when there is no `ASnorkelerGameMode` to ask (a test map) |
| `bUseFormationPositions` | true | clear to fall back on layer G's Forward/Back slot tables |
| `WallAffinityDistance` | 450 cm | a side wall this close to the puck makes the carrier a wall player |
| `WallShieldBonus` | 0.6 | score bonus for driving along the wall toward the goal, body outside |
| `WallBladeShadow` | 60 cm | inside this of the wall, blades on the wall side are dropped from the exposure model |
| `DefensiveWallBias` | 0.8 | pull toward the nearest side wall inside our own third |
| `DefensiveThirdDepth` | 1250 cm | how far from our own goal line that bias applies |
| `ThirdLength` | 833 cm | one third of the goal-to-goal span, for the zone rules |
| `WallContainDistance` | 120 cm | a presser contains from the open water while the puck is this close to a wall |
| `PressContainOffset` | 90 cm | how far toward the pool centre that approach is offset |
| `WallStallSeconds` | 2.5 s | a wall drive this long counts as contained… |
| `WallStallProgress` | 60 cm | …if it has made less than this much ground along the wall |
| `SwingAngleMin` / `SwingAngleMax` | 30° / 80° | a deep swing leaves this far back from A (window 100°…150° off A) |
| `SwingLateralHalfAngle` | 25° | a lateral swing is within this of straight across |
| `SwingDeepAngle` | 105° | at or beyond this off A the swing is logged as deep |
| `SwingCarrySeconds` | 2 s | how long the receiver carries the swing across before turning at the goal |
| `SwingCarryAngle` | 45° | how far off A that continuation runs, toward the open side |
| `SwingSlotDistance` | 300 cm | the swing-receiver slot's distance from the anchor |
| `SwingSlotAngle` | 45° | that slot's angle, measured off −A toward the open side |
| `SwingCutDistance` | 250 cm | how far down the predicted swing lane an intercepting forward sits |
| `WallStackCount` / `WallStackRadius` | 2 / 250 cm | the wall is "stacked" with this many opponents this close, wall side |
| `CornerRadius` | 500 cm | the puck is "in the corner" within this of a **pool** corner |
| `CornerContainDistance` | 350 cm | the containment slot, out of the corner toward the pool centre |
| `CornerExitDistance` | 500 cm | how far up the wall the forward waits for the exit pass |
| `CornerWallBand` | 150 cm | how far off the wall that forward stands |
| `CornerOpenWaterPenalty` | 1.5 | penalty for coming off the wall into the open water in our own corner |
| `CornerAttackBonus` | 0.7 | bonus for taking a puck won in their corner up the end wall or 45° out at the goal |
| `OffensiveCornerAvoid` | 0.5 | penalty, in the offensive third, on carrying the puck into one of their corners |

Game mode (`UWH|AI`): `WhiteFormation` / `BlackFormation` (both `3-3`), `GetFormation(EUwhTeam)` and
the `SetFormation` exec.

### Sub-state names

`GetAiDetail()` is `State(sub)`. The full set, for measuring out of a sample dump:

| State | Sub-states |
|---|---|
| `BreatheUp` | `handoff`, `parting-shot`, `forced-dump`, `holding`, `recovering`, `waiting-Ndown` |
| `AttackGoal` | `clear`, `pressing`, `break±35/70/110`, `shield180`, `handoff`, **`wall-drive`**, **`swing-lateral`**, **`swing-deep`**, **`swing`**, **`corner-defend`**, **`corner-attack`** |
| `Steal` | `press`, `blade`, **`press-contain`**, **`blade-contain`** |
| `ChasePuck` | `claim`, `double`, `receive` |
| `Position` | a position name — **`LF` `CF` `RF` `LW` `C` `RW` `LB` `CB` `RB` `FB`** — or an override slot: **`swing-recv`**, **`contain`**, **`wall-exit`**, **`cut-swing`**. (With `bUseFormationPositions` cleared, layer G's `fwd-L/R/C`, `back-L/R/C`, `cover-L/R`, `recv-L/R`, `recv-long`, `trail`.) |
| any | `reacting` |

## Logging

Everything above logs through `LogSnorkeler`, prefixed `[AI] <name>` where `<name>` is
`Skills.Name` (falling back to the actor name): state transitions (now carrying the position **and**
the role — `[AI] Kai (RB/Back) ChasePuck -> Position`), sub-state transitions (so every slot change
shows up as `now Position(swing-recv)`), position and role assignments
(`position RB (Back), 5 of 6 on BLACK, formation 3-3`), reaction samples, carry-heading changes,
wall drives (`carry: wall drive, 120 cm off the wall, threat Kai at 95 cm`), swings
(`swing (deep) to Ana at 190 cm (flick)` on the passer, `a deep swing is coming - will carry it
across for 2.0 s` on the receiver), handoffs, shots, dumps, steals, the breathing-coordination
decisions (including `staying down - my cycle partner is up`) and the stuck watchdog.
`SetFormation` logs `Formation: White 3-3, Black 2-3-1 (6 bots re-dealt).`
