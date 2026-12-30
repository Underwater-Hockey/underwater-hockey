# Water referees, dead-ball restarts and signals — design contract

Three AI water referees in orange vests officiate every match. They keep the play in view from a triangle
around the puck, signal goals, return the puck to the centre spot after a goal, take their restart positions,
give the ready signal, and play resumes on the chief referee's buzzer. Players (bots AND the human) swim back
to their end walls during the restart and nobody controls a player until the buzzer.

## Rules basis (CMAS International Rules for UWH, Vol. 2 "Rules of Play", 10th/11th ed.; NZ UWH "Intro to refereeing")

- 12.1.1 — three (preferred) or two water referees. We field three.
- 12.5.2 — a clearly distinguishable shirt, a RED cap with ear protectors, bright ORANGE (or yellow) gloves. Ours: orange vest, red cap, orange gloves on both hands, no stick.
- 12.3 (duties) — enforce the rules, "signaling the Chief Referee to stop play when a goal is scored", "ensuring the puck is placed in the correct position and indicating the match is ready to be re-started to the Chief Referee".
- NZ UWH — water referees are stationed at the pool bottom and "rotate their position in the pool around the play to ensure that all play is seen by at least one Water Referee"; the Chief Referee (poolside) sounds a buzzer to start and stop play in answer to their hand signals.
- 15.1.1 — at the start of play every player is alongside their end line with at least one hand on it.
- 15.1.4 — with three referees one is in the water at the centre of a sideline, the other two "near the 5 and 2 metre intersecting lines closest to the goal they are watching".
- 15.1.6 — after a goal the Chief Referee restarts "when the scoring team is ready or thirty (30) seconds after a goal has been scored, whichever occurs sooner".
- 13.1.1 READY signal — one arm raised straight up, hand open, fingers together (17.5.1.2 / 17.6.2: given by the water referee once the puck is placed and the referees are in position).
- 13.1.2 STOP signal — one arm extended straight up, open hand waved rapidly side to side.
- 13.1.8 GOAL signal — the STOP signal followed by both arms raised straight up with open hands.

## Match phases (`ASnorkelerGameMode`, `EUwhMatchPhase`, `GetMatchPhase()`, `IsPlayLive()`)

| phase | what happens | leaves when |
|---|---|---|
| `Playing` | normal play; referees hold the triangle | a goal is scored (`ScoreGoal`) → `GoalSignal` |
| `GoalSignal` | play is dead. The referee nearest the scoring goal (the "goal referee") surfaces on the spot and gives the GOAL signal: STOP (wave, `StopSignalSeconds` 1.5) then both arms up (`GoalSignalSeconds` 2.0). Every player starts swimming to its end wall; the human loses control. | the goal referee's signal ends → `PuckReturn` |
| `PuckReturn` | the goal referee dives, picks the puck out of the trough (referees may carry only in this phase), carries it along the bottom to the centre spot, drops it exactly there (`APuckActor::ResetTo` once inside `PuckPlaceRadius` 40 cm), then swims to its restart spot. The other two referees swim to their restart spots. Players keep returning to their walls. | puck placed AND every referee within `RefereeReadyRadius` 100 cm of its spot AND every player within `PlayerReadyRadius` 150 cm of its wall spot, OR `RestartTimeout` 30 s after the goal → `Ready` |
| `Ready` | all three referees give the READY signal (one arm up) for `ReadySignalSeconds` 1.5; HUD shows "READY". | timer → buzzer (`OnBuzzer`: log, HUD "PLAY", a HUD flash) → `Playing`; AI kickoff reactions start here, the human gets control back |

`ResetMatch` (console / scenario setup) and BeginPlay go straight to `Ready` with the puck on the centre spot, players teleported to their walls
(as today — it is a match start, not a goal), referees teleported to their restart spots; the buzzer follows after `KickoffReadySeconds` 2.0.
`ScoreGoal` is ignored unless the phase is `Playing` (this replaces the timer-based dead-ball guard). The old `GoalResetDelay` timer path is gone:
`ResetAfterGoal` is no longer called after a goal; the puck is carried back by a referee and the players swim back.

While the phase is not `Playing`:
- `APuckActor::IsCarriableBy(Who)` is false for every non-referee (players cannot touch the puck); a referee may carry only in `PuckReturn`
  (`ASnorkelerCharacter::bReferee && GM->GetMatchPhase() == PuckReturn`). `TryStealPuck` is refused. A referee is never stealable from.
- Player AI (`ASnorkelerAIController`) enters state `ReturnToWall` (`GetAiStateName()` "ReturnToWall", detail `ReturnToWall(swim|wall)`): surface, swim to its own
  restart spot (`ASnorkelerGameMode::GetTeamStartLocation` X with its `RestartWallY`), stop within 60 cm, face the centre, breathe. On the buzzer it runs the normal
  kickoff reaction (`ResetAiState` semantics without the teleport).
- The human pawn: `ASnorkelerCharacter::SetAutoPilot(true, WallSpot)` — the character ignores move / stick / descend input (the PlayerController keeps look),
  and `Tick` steers it itself: hold ascend until at the surface, add movement input toward the spot, ease off inside 150 cm, stop inside 60 cm, face the centre.
  `SetAutoPilot(false)` on the buzzer. The HUD shows "GOAL! WHITE — returning to walls", then "READY", then "PLAY!".

## Referee bots (`ASnorkelerRefereeController : AAIController`, new file `SnorkelerRefereeController.h/.cpp`)

Pawn: an `ASnorkelerCharacter` spawned by `ASnorkelerGameMode::SpawnReferee(Index)` with `bAiPawn = true` and `bReferee = true` set before `FinishSpawning`
(`RefereeCount` 3 at BeginPlay, `Referees` array, `GetReferees()`, `RemoveAllReferees()`, console `AddReferee` / `RemoveReferees`). Skills fixed:
Name "Ref-1..3", SwimSpeed 165, SprintMultiplier 1.6, LungCapacitySeconds 30, AirRecoverySeconds 3, Reach 150. `Team` stays White but `GetTeamPlayers` skips
referees (like spectators), so no roster, formation or threat scan ever sees them.

Roles by index: 0 = `West` (watches the West goal, X 1250), 1 = `East` (X 3750), 2 = `Side` (the sideline referee).
**Restart spots are now the cover-triangle vertices around the centre spot** (`ASnorkelerRefereeController::KickoffVertex`: West (1937, 925), East (3063, 925), Side (2500, 1880)), and `TickCover` holds them from the buzzer until the puck is played (`bHoldKickoff`), because the rule layout below is a different shape from the triangle the referees cover from and they visibly swam into a new formation at every buzzer. Original restart spots (rule 15.1.4, arena X 1214..3786 / Y 500..2000, 5 m from the end line and 2 m off the sideline): West (1750, 700), East (3250, 700), Side (2500, 1940) —
the two goal referees on the south sideline, the side referee at the centre of the north sideline, so the three already form a triangle around the centre spot.

State machine (`ERefState`, `GetRefStateName()` / `GetRefDetail()` "State(sub)"):
- `Cover` (during `Playing`): hold the triangle. Target = puck + `TriangleRadius` (450 cm, shrinks toward 300 when the puck is within 300 cm of a wall) at the role's
  bearing: West 150°, East 30°, Side 270° when the puck is in the north half of the arena (Y > 1250), mirrored (210°, 330°, 90°) in the south half, with 150 cm of
  hysteresis about the centre line so the Side referee does not flip-flop. Targets are clamped `ArenaInset` 120 inside the arena. That keeps the three 120° apart
  around the puck so the play is always between them ("all play seen by at least one referee") and each goal referee stays goal-side of the puck.
  Movement: on the bottom, face the puck at all times (control rotation toward the puck), swim toward the target with arrive easing (full input beyond 250 cm,
  proportional inside, dead zone 60 cm), sprint beyond 700 cm. Breath: surface at `LowBreath` 0.3 (`Cover(breathe)`), keep tracking the target at the surface, dive
  again at 0.9. Never picks the puck up, never steals.
- `SignalGoal` (`GoalSignal`, goal referee only): ascend to the surface where it is, tread upright, STOP wave then both arms up (via `SetSignal`), then → `FetchPuck`.
  The other two: `ToSpot`.
- `FetchPuck` (`PuckReturn`, goal referee): dive to the puck, pick it up (normal pick-up rules apply, referees allowed in this phase), `Carry` it along the bottom to the
  centre spot, inside `PuckPlaceRadius` call `GM->PlacePuckAtCentre()` (puck `ResetTo` centre, carrier cleared), then → `ToSpot`.
- `ToSpot`: swim (surface if far, bottom for the last 300 cm) to the restart spot, face the centre spot, hold (`ToSpot(hold)`), report ready to the game mode
  (`IsAtSpot()`).
- `SignalReady` (`Ready`): all three, one arm up (`SetSignal(Ready, ReadySignalSeconds)`), hold position; on the buzzer → `Cover`.

## Kit and signal poses (`ASnorkelerCharacter`, new file `SnorkelerCharacterReferee.cpp` for the referee-only code)

- `bReferee` (UPROPERTY EditAnywhere BlueprintReadOnly, default false). `ApplyRefereeKit()` (called from BeginPlay when set): red cap (`RefereeCapColor` 0.85,0.05,0.05),
  orange gloves on BOTH hands (`RefereeGloveColor` 1.0,0.45,0.0 — the left hand's skin boxes are re-tinted too), an orange vest — front and back panels
  (boxes ~34 × 3 × 40 cm) hung off `JointChest`, two shoulder straps and a waist band, `RefereeVestColor` 1.0,0.42,0.0, high roughness — the pusher hidden
  (`StickMeshes` `SetVisibility(false)`), suit stays dark. Everything through `UMaterialInstanceDynamic` over the same `M_Plastic` path `ApplyGearMaterials` uses.
- `GetStickPoint()` for a referee returns the point 55 cm ahead of the capsule centre along the facing direction, floor-snapped (a referee carries the puck in the
  hand, not on a stick), so the existing carry / pick-up code works unchanged.
- `ESnorkelerSignal { None, Ready, Stop, Goal }`, `SetSignal(ESnorkelerSignal, float Seconds)`, `GetSignal()`, `IsSignalling()`: `UpdateSignalPose(DeltaSeconds)`
  (called from Tick right after `UpdateBodyAnimation`, so it overrides the arm targets) drives: body upright (tilt driven to 0 while signalling at the surface),
  `Ready` = right arm straight up (shoulder pitch so the upper arm points along body +Z, elbow straight, hand open), `Stop` = right arm up with a ±35° side-to-side
  wave at 3 Hz (shoulder roll oscillation), `Goal` = both arms straight up. Blends in / out over 0.25 s. The timer clears the signal to `None`.

## Sim harness / metrics

- Sample row: every referee is listed with `"team": "REF"`, `"pos"` = role ("West" / "East" / "Side"), `"state"` / `"detail"` from the referee controller; the row
  carries `"phase": "<match phase name>"`. `SetupScenario` spawns `referees` (default 3; 0 to play without them) BEFORE the players, keeps them across runs, and
  the run spec may set `"referees": 0`.
- `claude_metrics`: pawns with team REF are excluded from every team metric, and every play metric (possession, steals / handoffs / turnovers / pickups,
  carries, puck bands, down counts, state shares, formation shape) is computed over the `Playing` samples only - a referee carrying the puck reads as a loose
  puck, a goal closes the running carry, and the pickup after the buzzer is a pickup but never a handoff / turnover. New metrics (`REFEREE_METRICS`, shown by
  `summary_table` / `compare` whenever a run has referees or restarts): `ref_count`, `ref_puck_dist_mean`, `ref_triangle_min_edge_mean` (smallest side of the
  referee triangle), `ref_puck_inside_triangle_frac`, `ref_bearing_spread_mean` (mean over samples of the smallest angular gap between referees as seen from the
  puck; 120 is perfect), `ref_down_frac`, `ref_cover_state_frac` (all over `Playing` samples), `playing_frac`, `restart_count` (Playing → GoalSignal edges),
  `restart_mean_s` (goal → buzzer), `puck_return_mean_s` (goal → first PuckReturn / Ready sample with the puck inside 60 cm of the centre spot),
  `players_at_wall_at_buzzer_frac` (at every Ready → Playing edge, the kickoff included: players inside 200 cm of X 1364 / 3636 on the last Ready sample).
  Everything is None (counts 0) without referees / restarts, and files without a `phase` field give exactly the old numbers. `claude_games` adds a per-game
  `restart mean s` column and a totals line "restart (goal → buzzer) mean" when any game has one; `claude_sim` presets take `referees=0..3` (default 3)
  and `goal_restart(seed, seconds=60)` puts a White carrier 150 cm short of the East goal so one full restart is measured.

## Implementation notes (core: game mode, referee controller, player AI, puck, HUD, harness)

Where the code deviates from, or pins down, the contract above:

- **Referee spots** are measured off the active court's goal LINES (`UwhCourt::CourtGeometry` owned by `ASnorkelerGameMode`), not fixed literals: West = `WestGoalX + 500`, East = `EastGoalX - 500`
  (1250 / 3750 on Standard 25×15 m; 1450 / 3550 on Club 21×12 m), Y = arena `Min.Y + 200`; Side = arena centre X, `Max.Y - 60`. That gives
  exactly (1750, 700), (3250, 700), (2500, 1940) on Standard and (1950, 850), (3050, 850), (2500, 1790) on Club. `KickoffVertex` and `GetRefereeSpot(Index)` clamp inside the active `GetArena()` kerb on both courts.
- **`ToSpot` is a surface swim the whole way** (ascend held, no bottom leg for the last 3 m): referees wait and signal at the surface.
- **Phase advancement** is polled from `ASnorkelerGameMode::Tick` (`UpdateMatchPhase`), not timers. `GoalSignal -> PuckReturn` when the
  goal referee reports `IsGoalSignalDone()`, with a backstop of `StopSignalSeconds + GoalSignalSeconds + 5 s`; with **no referees**
  (`RefereeCount` 0) the two signal timers run in the mode and it re-spots the puck itself on entering `PuckReturn` (`PlacePuckAtCentre`),
  so the match still restarts. `RestartTimeout` applies in both `GoalSignal` and `PuckReturn` (`ForceRestartPositions`: puck placed if
  it is not, bots / human / referees outside their radius teleported, then `Ready`).
- **A kickoff (BeginPlay / ResetMatch) also holds the human**: `SetAutoPilot(true, own spot)` for `KickoffReadySeconds`, released on the
  buzzer, so nobody moves before it at a match start either. A spectator human (sim harness) is never put on auto-pilot.
- **`BeginRestart` force-drops the puck** from whoever is carrying it (both sides of the carry) so it is at rest in the trough at once.
- **Carry / place**: the goal referee steers its BODY at `centre - approach * RefereeCarryOffset` (the puck rides that far ahead) with a
  20 cm dead zone, and calls `PlacePuckAtCentre()` when the puck is inside `PuckPlaceRadius` OR the body is inside `DeadZone` of its target
  and the puck inside `2 x PuckPlaceRadius` (a puck lagging its stick point).
- **Goal referee** = the referee nearest the mouth of the goal the puck went into (`LastGoalDefendingTeam`, `GetGoalX`), picked once in
  `ScoreGoal`; `GetGoalReferee()`. `ASnorkelerRefereeController::OnGoalScored(bIsGoalReferee)` / `OnBuzzer()` / `ResetRefState()` are the
  hooks; the state itself is re-derived from `GetMatchPhase()` every tick, so a referee spawned mid-restart falls in line.
- **Player AI**: `ReturnToWall` is phase-driven - the guard at the top of `Tick` runs `TickReturnToWall` and returns whenever
  `!GM->IsPlayLive()`. `BeginReturnToWall()` only clears the tactical hold / reaction and logs; `OnBuzzer()` is `ResetAiState()` (which never
  teleports) plus a log line. Stop distance is `ReturnToWallStopDistance` 60. Detail: `ReturnToWall(swim|wall)`.
- **Names the Python side sees.** Row: `"phase"` (after `"score"`) is `Playing` / `GoalSignal` / `PuckReturn` / `Ready`; a referee pawn
  is `"team": "REF"`, `"pos": "West" | "East" | "Side"`, `"ai": true`, `"n": "Ref-1".."Ref-3"`, `"carry"` 1 while it carries the puck,
  `"state"` one of `Cover`, `SignalGoal`, `FetchPuck`, `Carry`, `ToSpot`, `SignalReady`, `"detail"` = `State(sub)` with subs
  `Cover(move|hold|breathe|avoid)`, `SignalGoal(surfacing|stop|goal|done)`, `FetchPuck(dive|approach|breathe|no-puck)`, `Carry(carry|place)`,
  `ToSpot(swim|hold)`, `SignalReady(ready)`. Players: `ReturnToWall(swim|wall)` while the ball is dead.
- **Sim harness**: `"referees"` (default 3) are respawned only when the live count differs; `GM->RefereeCount` is set from the spec so
  `ResetMatch` neither adds nor doubles them. New run-spec key **`"kickoff"`**: default `true` for a plain line-up (the run's first
  `KickoffReadySeconds` are the Ready phase), default **`false` whenever `place`, `carrier` or `puck` is given** - those scenarios are
  mid-play by construction, so `SetupScenario` ends with `GM->OnBuzzer()` and play is live from the first row (otherwise the dead-ball
  rule would send every placed bot back to its wall and drop the carried puck).
- **Game mode API added**: `MatchPhase` / `GetMatchPhase()` / `IsPlayLive()` / `IsPuckPlaced()`, `LastBuzzerTime`, `LastGoalDefendingTeam`,
  `GetGoalX(EUwhTeam)`, `GetGoalReferee()`, `OnBuzzer()`, `PlacePuckAtCentre()`, `GetTeamStartLocationAt(EUwhTeam, float WallY)`,
  `GetCentreSpot()`, `Referees` / `SpawnReferee(int32)` / `SpawnReferees()` / `GetReferees()` / `RemoveAllReferees()` /
  `ResetRefereesToSpots()` / `GetRefereeSpot(int32)`, console `AddReferee` / `RemoveReferees`. `GoalResetDelay` / `GoalResetTimer` are gone.
- **Wiring left to the kit side** (`SnorkelerCharacterReferee.cpp`): `ApplyRefereeKit()` from `BeginPlay` when `bReferee`, and
  `UpdateSignalPose(DeltaSeconds)` from `Tick` right after `UpdateBodyAnimation`. The core calls `SetSignal` (game mode + referee
  controller) and `GetSignal`, so the branch links only once both halves are merged.

## Player avoidance

Referees officiate the play, they do not take part in it: a referee that drifts into a swimmer's line
is a bug you can see and a bug you can measure. The rule is a steering-level repulsion from every
player, plus a cover triangle that is pushed off them before the referee ever swims at it.

### Tunables (`ASnorkelerRefereeController`, `UWH|Referee`)

| tunable | default | meaning |
|---|---|---|
| `PlayerClearance` | 260 cm | the horizontal distance a referee tries to keep from every player |
| `PlayerAvoidLookahead` | 0.6 s | seconds of a player's (horizontal) velocity used to predict where they are going |
| `PlayerAvoidGain` | 1.6 | strength of one player's repulsion right on top of them |
| `PlayerHardClearance` | 150 cm | inside this the avoidance takes over completely |
| `PlayerAvoidDepthBand` | 120 cm | a player further than this above / below the referee is ignored, fading in linearly |

`PlayerAvoidDepthBand` is not in the original sketch and is what makes the rule usable: the pitch is
~290 cm deep, so a swimmer at the surface is ~195 cm above a referee lying on the tile and is directly
overhead constantly. Purely horizontal avoidance would have the referees fleeing that all match. Set
it very large for the literal horizontal rule.

### The rule

`PlayerAvoidance(Me, OutUrgency, OutNearestDist)` sums, over every live non-referee, non-spectator
`ASnorkelerCharacter` (`GM->GetTeamPlayers(White)` + `GetTeamPlayers(Black)`, which already skip
referees and spectators), a horizontal repulsion from that player's **predicted** position
(`location + horizontal velocity * PlayerAvoidLookahead`):

- magnitude `PlayerAvoidGain * (1 - d / PlayerClearance)^2 * depth` for `d < PlayerClearance`,
  direction away from the prediction, `d` horizontal, `depth = clamp(1 - |dz| / PlayerAvoidDepthBand)`;
- summed first and clamped to length 1 afterwards, so two players on opposite sides partly cancel and
  what is left is the perpendicular slide out from between them;
- `OutUrgency` = max over players of `(1 - d / PlayerClearance) * depth`, `OutNearestDist` = the
  smallest depth-faded distance `d / depth` (so a half-faded player has to be twice as close to count).

`SwimTowardAvoiding` is `SwimToward` with that blended in:
`Dir = Dir * Scale * (1 - Urgency) + Avoid * Urgency`, the input magnitude clamped to 1, no sprinting
while dodging, and a referee sitting in its dead zone still slides away if somebody closes on it. When
`OutNearestDist` is inside `PlayerHardClearance` the target is dropped entirely and the referee swims
straight away from the players at full input.

Where it applies:

- **`Cover`** — full weight, hard override on. A covering referee that has a player inside
  `PlayerHardClearance` and is not breathing also **releases descend and holds neither**, so it floats
  off the tile and lets the play pass underneath, and settles back on the bottom as soon as it is
  clear. Sub-state `Cover(avoid)` whenever urgency > 0.5 (before `move` / `hold`, after `breathe`), so
  the harness rows show it; nothing is logged per tick.
- **`ToSpot`** — full weight, hard override on: the referee gives way to the players swimming back to
  their own walls.
- **`FetchPuck` / `Carry`** — weight 0.35 and the hard override **suppressed**. The puck has to reach
  the centre spot whatever is in the way, so the referee only leans around people. The goal-signal /
  puck-return sequence timings are unchanged.
- **`SignalGoal` / `SignalReady`** — not applied at all: the referee stands still and signals.

`ComputeCoverTarget` also keeps the triangle itself off the players: after the arena clamp, if the
target is within `PlayerClearance` of any predicted player position it is walked radially outward from
the puck along the same role bearing (so the triangle keeps its shape) in 50 cm steps up to
`TriangleRadius + 250`, taking the first clear radius. If nothing out there is clear either - a
crowded corner - the original target stands and the steering avoidance deals with it.

### Metrics (`claude_metrics`, `REFEREE_METRICS`)

Over the `Playing` samples, for every referee and every player pawn, the **3D** distance between
capsule centres (`x`, `y`, `z`). Contact is `< REF_CONTACT_CM` **110** (two 38 cm capsules touch at
76; 110 catches the gap a 10 Hz sample rate hides), "close" is `< REF_CLOSE_CM` **200**. Samples with
no referee or no player are skipped; a dead ball clears the pair state.

| metric | meaning |
|---|---|
| `ref_player_contacts_per_min` | contact **events** per minute of live play - a referee-player pair entering contact counts once until it leaves contact, so one long scrape is one contact |
| `ref_player_contact_frac` | fraction of counted `Playing` samples with at least one referee in contact with a player |
| `ref_player_close_frac` | same for the 200 cm band (the nearest referee-player pair inside it) |
| `ref_player_min_dist_mean` | mean over samples of the smallest referee-player distance |
| `ref_player_min_dist_p10` | 10th percentile of that per-sample minimum (linear interpolation) |

`ref_puck_dist_mean` and the rest of the triangle metrics are unchanged. All five are `None` without
referees (or without players), like every other `ref_*` metric. **The target is
`ref_player_contacts_per_min` at 0 with `ref_player_min_dist_p10` as high as the coverage metrics
(`ref_bearing_spread_mean`, `ref_puck_inside_triangle_frac`) will bear** - pushing the referees out
costs triangle quality, so A/B the two together. Hand-checked synthetic case:
`tests/test_metrics.py::test_ref_player_distance_synthetic`.
