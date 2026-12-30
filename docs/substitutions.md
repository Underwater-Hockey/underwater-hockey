# Substitutions: sub boxes, benches, CALL SUB and the sub boost

Rolling substitution for the human player in 3 v 3 and 6 v 6. Bots do not substitute on their own yet;
they only come on for the human and go back when called.

## Rules basis (CMAS)

- **Where** (Volume 1, Playing Area Requirements, 12th edition): each team's substitution area runs along
  the sideline in the 5 m between 5 m and 10 m from the end line of the goal the team defends. Both teams'
  areas are on the same side of the pitch, preferably opposite the chief referee and the table officials,
  and immediately adjacent to the playing area (no neutral area in between). Figure 1D is the in-water
  variant, which is what this game uses.
- **How many**: a match roster is up to ten, six in the water, so a 6 v 6 has 4 substitutes per team. A
  3 v 3 gets 3 (the game's choice, not a CMAS number).
- Sources: [CMAS UWH rules, Volume 1 v12](https://www.vdst.de/wp-content/uploads/UWH_Volume_1_Playing_Area_Requirements_V12.pdf),
  [CMAS hockey regulations](https://www.cmas.org/hockey/how-to-regulations.html).

## Geometry (`ASnorkelerGameMode::GetSubBox`)

| Court | | White (defends West) | Black (defends East) |
|---|---|---|---|
| **Standard (25×15 m)** | Goal line X | 1250 | 3750 |
| | X (5–10 m from own goal line) | 1750 .. 2250 | 2750 .. 3250 |
| | Y (`CourtMaxY + 10 .. + 310`) | 2010 .. 2310 | 2010 .. 2310 |
| **Club (21×12 m)** | Goal line X | 1450 | 3550 |
| | X (5–10 m from own goal line) | 1950 .. 2450 | 2550 .. 3050 |
| | Y (`CourtMaxY + 10 .. + 310`) | 1860 .. 2160 | 1860 .. 2160 |
| Both | Z | floor to water surface | floor to water surface |

Per **CMAS Underwater Hockey Rules of Play, Volume 1, Version 13 (February 2025)**, the substitution area keeps its fixed 5 m × 3 m size and 5–10 m offset from each team's defended goal line on both courts; `ASnorkelerGameMode::GetSubBox` reads the active `UwhCourt::CourtGeometry` and `RefreshSubBoxMarkerGeometry()` moves the rope markers when switching courts.

North sideline (the officials' table is on the south deck). The box starts `SubBoxSidelineGap` 10 cm past
the kerb's inner face (Y 2000), reaches `SubBoxDepth` 300 cm into the pool and is `SubBoxLength` 500 cm
long, `SubBoxStartFromGoalLine` 500 cm from the goal line. Everything is under `UWH|Subs` on the game mode;
`bSubBoxesOnNorthSide` false mirrors both boxes to the south sideline. Bench spots are spread evenly along
the back of the box, 80 cm in from its far rope (Y 2230), one slot per substitute.

`ASnorkelerSubBox` (SnorkelerSubBox.*) is only the marker: a floating rope in the team colour with yellow
floats and corner buoys, the same outline on the floor, and a WHITE SUBS / BLACK SUBS board on two posts
at the back facing the pitch. 3 draws per box, no collision, hidden unless `HasSubstitutes()`. Spawned by
the game mode in render-capable processes only.

## Flow

1. **Setup**: `StartSetup` sets `SubstitutesPerTeam` (free swim 0, 1 v 1 0, 3 v 3 3, 6 v 6 4).
   `SpawnOpponent` spawns that many `Bot-<Team>-Sub-N` bots per side after the line-up, with
   `SubStatus = Bench` set before `FinishSpawning`, each on its bench slot.
2. **Sub off**: the human, in the game and not on the dead-ball auto-pilot, is inside their team's box
   (XY) in the **Surface** swim state. That instant (`SubOffHuman`): the human drops any puck, becomes
   `Bench`, is confined to the box (`USnorkelerMovementComponent::SetConfineXY`) and starts charging the
   sub boost; the bench bot nearest them becomes `Active` with `SubStandInFor = Human` and the human's
   wall spot, and positions are re-dealt. The stand-in sorts where the human would in
   `GetPositionRoster` and plays the human's preferred position, so it takes the human's exact position
   and nobody else's changes.
3. **Call sub**: while held, the stick button (LMB / RT / touch STICK, labelled CALL SUB) calls
   `RequestSubReturn`: the stand-in leaves the game at once (drops the puck, `ToBench`), takes a free
   bench slot and swims there at the surface (`ASnorkelerAIController::TickBench`, sprinting across a long
   leg). The team plays one short and re-deals positions until the human is back.
4. **Unlocked**: the stand-in reaching the box (XY) becomes `Bench` and the confinement is lifted.
5. **Rejoin**: the human swimming more than `SubRejoinMargin` 40 cm outside the box is `Active` again,
   charging stops, positions are re-dealt. During a dead ball they are put on the auto-pilot to their wall.

`ResetMatch` / `ReturnToSetupMenu` run `ResetSubstitutions`: the human back in the game with no sub boost,
every stand-in and called-off bot back on the bench (teleported to its slot by `ResetBotToOwnWall`).

Off-court swimmers (`!IsActivePlayer()`) are left out of `GetTeamPlayers` (so every roster, formation,
threat scan and referee avoidance), cannot pick up, carry or steal the puck (`APuckActor::IsCarriableBy`,
`CanStealNow`, `TryStealPuck`, `UpdatePuckInteraction`), are not sent to a wall or waited for at a restart,
and their AI runs only `TickBench`.

## Sub boost (`UBreathComponent`, `Breath|SubBoost`)

- Fills from empty in `SubBoostChargeSeconds` **15 s** while the swimmer is subbed off and breathing (snorkel
  out of the water). Nowhere else.
- A full bar is `SubBoostCapacity` **0.5 lungfuls**: leaving the box full means 50% more air.
- Spent **before** the normal breath whenever the snorkel is under, at the same effort-scaled drain.
- While anything is left the movement component's `SpeedBoostMultiplier` is `SubBoostSpeedMultiplier`
  **1.15** (both swim speeds, sprint included); it drops to 1 the moment the bar is empty. The effort term of
  the drain is measured against the boosted cruise, so the extra speed does not cost extra air.
- Surface swimming uses no air, so the bonus lasts until the next dive empties the bar.
- `GetSecondsRemaining` counts the boost.

## HUD and touch

- A **BOOST** plate under the AIR gauge while charging (percentage) or while anything is left (`+15%`).
- A bottom-centre plate while subbed off: SUBBED OFF (how to call the sub), SUB CALLED (the stand-in's
  distance to the box), YOU'RE UP (swim out to rejoin).
- Touch: the STICK button reads CALL / SUB with a yellow ring while a press would call the sub, dimmed
  once it is called; no flick arc (`FSnorkelerTouchState::bStickCallsSub` / `bSubCallAvailable`).
- Every HUD string above is in the ten-language table (`ESnorkelerText::HudBoost` .. `TouchCallSubBottom`,
  docs/localization.md). The WHITE SUBS / BLACK SUBS boards are world text and stay English, like the
  referees' table scoreboard.

## Not done yet

- Bots never choose to substitute; opposing benches just wait.
- No penalty for entering the pitch before the outgoing player reaches the box (the lock makes it
  impossible for the human).
- The headless sim harness spawns no benches (`SubstitutesPerTeam` defaults to 0), so no metrics change.

## Build note

New UPROPERTYs on the character, movement, breath, game mode, touch state and a new actor class: a full
build (`setup.bat` / `setup.sh` / `rebuild_full`), not Live Coding.

## Checklist

1. Play 3 v 3: two boxes with WHITE SUBS / BLACK SUBS boards on the north side, 3 bots floating in each.
2. Swim at the surface into the White box (X 1750..2250): a sub leaves the box at once, you cannot swim
   out, SUBBED OFF shows, STICK reads CALL SUB, BOOST fills.
3. Press STICK: SUB CALLED with a shrinking distance; the sub swims back; YOU'RE UP when it arrives.
4. Swim out: back in play, `+15%` on the BOOST plate, faster swim; dive and watch BOOST drain before AIR.
5. 6 v 6: 4 bots per box. Free swim and 1 v 1: no boxes.
