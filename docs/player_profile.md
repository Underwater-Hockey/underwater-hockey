# Player profile: body type, stick hand and preferred position

The player chooses, on the home menu's **SETTINGS** page, a **male or female** swimmer, a
**right- or left-handed** stick, and a **preferred position** on the team. All three are remembered
across app restarts and apply immediately. The same settings pages also hold the preferred **formation**
for 3 v 3 and 6 v 6, and the menu doubles as a **pause menu** with END GAME (section 7).

Code:

| File | What it holds |
|---|---|
| `Source/PoolSnorkeler/UwhTypes.h` | `ESnorkelerBodyType`, `ESnorkelerHandedness`, `EUwhPreferredPosition` |
| `Source/PoolSnorkeler/SnorkelerPlayerProfile.h/.cpp` | `USnorkelerPlayerProfile`: persistence, apply-now setters, menu text, parsing |
| `Source/PoolSnorkeler/SnorkelerBodyMesh.h/.cpp` | female tables and shape, stick-side hand, `bFemale` / `bLeftHanded` build options |
| `Source/PoolSnorkeler/SnorkelerCharacter.h/.cpp` | `BodyType`, `Handedness`, `PreferredPosition`, `SetBodyType`, `SetHandedness`, the mirrored arm animation and pusher rig |
| `Source/PoolSnorkeler/SnorkelerCharacterReferee.cpp` | signals on the stick-side arm |
| `Source/PoolSnorkeler/SnorkelerAIController.h/.cpp` | `ResolvePreferredPosition`, the dealing order in `ComputePositionFor` |
| `Source/PoolSnorkeler/SnorkelerGameMode.h/.cpp` | `RedealPositions`, `BotLeftHandedFraction`, profile re-applied at `ResetMatch` |
| `Source/PoolSnorkeler/SnorkelerPlayerController.h/.cpp`, `SnorkelerHUD.cpp` | the PLAYER rows on the settings page, keys, console commands |

The rule that shapes everything below: **the choices are presentation or a mirror, never a different
game.** Both bodies hang off the one joint tree with the same capsule, kit and lengths; a left-hander
is the right-handed rig reflected across the body's midline.

---

## 1. Female body

### 1.1 What changes

The generated body (`SnorkelerBodyMesh.*`) is lofted rings skinned to the joints. The female body is
the same lofts on the **same joints with the same offsets**, reshaped through the ring radii:

| Part | Change against the male body |
|---|---|
| Torso | own table `SnkTorsoRowsFemale`: hips / seat 17.8 half-width (male 16.8) and fuller behind (13.6 vs 12.5), waist 12.8 (14.0) and flatter, shoulder line 15.8 (17.2), slimmer neckline, trapezius and neck (5.5 vs 6.2). One extra ring: 122 / 128 / 133 replace 124 / 132, giving an under-bust line |
| Bust | `FSnkRing::LobeAmp`: two soft lobes ~26 deg either side of the front centre line (cos^10 falloff, ~1/3 depth between them), 2.6 cm at the bust rings, 0.6 under, 0.9 above. Symmetric, so it survives the mirrored U axis |
| Arms | male table x 0.86 (deltoid, upper arm), x 0.87 (forearm), x 0.9 (wrist, palm) |
| Hands | 10 % narrower palm, fingers, thumb, thenar and glove padding, fingers 7 % shorter. Palm length unchanged, so the fingers still start where the fist closes round the handle (`StickGripOffset`) |
| Legs | male table x 1.0 at the hip and thigh root, tapering to x 0.93 by mid-thigh, x 0.92 knee, x 0.9 calf, x 0.88 ankle |
| Feet | radii x 0.92 (length unchanged; still inside the fin pocket) |
| Head | own table `SnkHeadRowsFemale`: ~6 % narrower, ~4 % shorter front to back, narrower rounder jaw and chin, smaller nose (nose amplitude 1.4 vs 1.9), softer brow, crown 12.7 (13.0), chin -11.0 (-11.6). Same ring count |
| Suit | a competition one-piece (below) |

The suit, by section (`SnkBuildBodyMesh`):

| Body | Torso Suit band | Legs in Suit |
|---|---|---|
| Male player | crotch to the waistband (jammers); + chest to the neckline with `bSuitCoversTorso` | down to mid-thigh (Z 60) |
| **Female player** | **crotch to the shoulder line (Z 145)**, a high-necked racer-back one-piece; to the neckline with `bSuitCoversTorso` | **cut high, just above the crotch line (Z 82)**; mid-thigh with `bSuitCoversTorso` |
| Referee (either) | crotch to the waistband, shirt (Top) above to the neckline | male mid-thigh, female high-cut |

The table officials (`SnorkelerRefTable.cpp`) set `bSuitCoversTorso` by reflection and tint the
`SkinnedBody` component's Suit and Glove sections by name. Neither the property nor the component
was renamed, and a female official gets suit legs to mid-thigh with `bSuitCoversTorso`, so her
"shirt and shorts" read the same as a male official's.

### 1.2 Why the sexes play identically

Nothing gameplay reads comes from the mesh. The joints (`BuildBody`), `MeshHalfHeight`, the capsule,
`StickGripOffset` / `StickAnchorOffset` / the carry anchor, `FpvEyeOffset` (off `HeadGear`), the
kit transforms (cap, mask, snorkel, `SnorkelTop` for breathing) and every reach are untouched and
shared. The body mesh is not even built under `-nullrhi`, so a headless sim cannot tell them apart.

Kit fit, checked against the numbers: the female face reaches X ~8.95 at the eyes and the nose tip
~10.1, inside the mask frame (X 7..12); the cranium sits further inside the cap's ellipsoid than the
male one (worst normalised radius ~0.76 vs 0.88); the sides of the head (half-width 7.7) still reach
the ear guards' inner faces (Y 7.45).

### 1.3 Render budget

Computed by compiling `SnorkelerBodyMesh.cpp` natively against a small type shim and counting the
generated meshes (the male numbers match `docs/ios_rendering.md` 0.2 exactly):

| Mesh | Tier 0 tris / verts | Tier 1 | Tier 2 | Sections |
|---|---:|---:|---:|---:|
| Male player body | 3,672 / 1,932 | 2,008 / 1,058 | 768 / 424 | 3 |
| **Female player body** | **3,708 / 1,950** | **2,032 / 1,070** | **768 / 424** | **3** |
| Male referee body | 3,672 / 1,962 | 2,008 / 1,078 | 768 / 438 | 4 |
| Female referee body | 3,708 / 1,980 | 2,032 / 1,090 | 768 / 438 | 4 |
| Head, either | 400 | 240 | 80 | 1 |
| Left-handed body | identical to the right-handed one | | | |

Female: **+36 triangles (+1.0 %) at tier 0, +24 at tier 1, none at tier 2; the same sections, so the
same draw calls** (28 / 15 / 15 for a player pawn, 20 / 13 / 13 for a referee). The CPU skinning cost
scales with vertices: +18 at tier 0. Each (tier, referee, suit, female, left) combination is
generated once and shared by every pawn wearing it.

### 1.4 Who gets which body

* **The human**: the profile's choice.
* **Bots, water referees and table officials**: `ASnorkelerCharacter::PickBodyTypeForName` at
  `BeginPlay` (`bPickBodyTypeByName`, on by default for AI pawns): a salted CRC of the pawn's
  `Skills.Name`, 50 % female. It is fixed per name, so the same bot looks the same every match and
  every sim run, and it is independent of the skin-tone pick. With the shipped names:
  `Bot-Black-1..6` F F M F M F, `Bot-White-1..6` M F M F M F, `Ref-1..3` F F M, `Table-1/2` F M.
  `SetBodyType` on a pawn overrides the pick.

---

## 2. Left / right handed

### 2.1 What is mirrored

For a left-hander, everything that belonged to the right arm moves to the left arm, and vice versa:

* **The pusher**: `StickRoot` is re-attached to `JointHandL`; the grip (`StickGripOffset`,
  `StickGripRotation` plus the flick wind-up) is applied mirrored every tick by `UpdateGear`; the
  nine stick parts are laid out mirror-image once (`ApplyHandednessRig`), so the hook still curls
  back toward the swimmer, from the other side.
* **The puck anchor**: `StickAnchorOffset` mirrored; the front-of-stick carry anchor is computed in
  world space off the (mirrored) stick axis, as before. `GetStickPoint`, pick-up reach, steals and
  the carry all read `StickBladeTip`, so they follow automatically.
* **The hands**: the fist, the glove section and its padding are built on the left hand
  (`FSnkBodyBuildOptions::bLeftHanded`); the relaxed, bare hand on the right.
* **The arm animation** (`UpdateBodyAnimation`): the stick arm's swim pitch / roll,
  `SurfaceStickArmForwardAngle`, the elbow, the wrist pronation (`SwimStickWristRotation`), the
  stick-press reach (`StickReachShoulderPitch`, `StickReachShrug`) go onto the left arm; the trailing
  arm, its scull and the **glove floor plant** servo go onto the right. On the deck each arm still
  counter-swings with the opposite leg.
* **Referee signals**: READY / STOP use the stick-side arm (`GetArmJoints(true, ...)`). Referees are
  spawned right-handed.

Not mirrored: the snorkel stays on the left of the head (it is kit, not handed, and its top is only
read for its height), the head look, and the legs.

### 2.2 How

The tunables stay written for the right hand. The pose members became per **role**
(`PoseStickShoulder` / `PoseFreeShoulder` / ... instead of `PoseShoulderR` / `L`), interpolated in the
right-handed frame, and written through `GetArmJoints(bStickArm, ...)` and `ToHandSide()`. Because
every joint rests at identity rotation, reflecting the body across its XZ plane maps a joint's
relative rotation `(pitch, yaw, roll)` to `(pitch, -yaw, -roll)` and its offset's Y to `-Y`; the stick
parts reflect the same way in stick space, and the parts are boxes, cylinders and a sphere symmetric
about their own axes, so the reflected layout is the mirror-image stick.

This was checked numerically outside the engine: the rig's forward kinematics with UE's
`FRotationMatrix` convention, the default swim pose, right-handed and left-handed. The stick root,
the blade anchor, the front-of-stick carry contact and the stick's axis of the left-handed pose are
the exact mirror images of the right-handed ones (error 0.0 in every component).

The mannequin fallback (`bHasSkeletalBody`) parks the pusher at a fixed spot by the hand; the
left-hand spot is its mirror across mesh X, with the frame rotation `MirrorY * R * MirrorX`.

### 2.3 Bots: right-handed

`ASnorkelerGameMode::BotLeftHandedFraction` (0..1, **default 0**) gives a deterministic share of
bots a left hand, picked from the bot's name (`PickHandednessForName`), set before the bot's
`BeginPlay`. It defaults to 0 because the AI's wall drives (`WallHugBodyDistance`), presses,
containment and exposure model were tuned and measured with the pusher on the right, and every
headless sim baseline was taken that way; a left-handed bot is mirrored-identical as a rig, but its
puck rides on the other side of its body relative to a wall, which would shift those metrics. The
mirrored path is exercised by the human's option. Raise the fraction to mix them in (reproducibly).

---

## 3. Preferred position

### 3.1 Why coarse

The five formations field different sets of positions (3-3 has no wings, 2-2-2 no centre, only the
x-2-1 shapes have a full back), and the L / R letters are the **play-frame** weak / strong side, not a
side of the pool. A menu of ten specific positions would mean something different, or nothing, in
most formations. So the choice is a line: **ANY, FORWARD, WING, CENTRE, BACK**, each with an ordered
fallback list (`ASnorkelerAIController::ResolvePreferredPosition`); the first entry the formation
fields wins.

| Preference | Fallbacks | 3-3 | 2-3-1 | 3-2-1 | 3-1-2 | 2-2-2 |
|---|---|---|---|---|---|---|
| ANY | the first slot | LF | LF | LF | LF | LF |
| FORWARD | CF, LF, RF | CF | LF | CF | CF | LF |
| WING | LW, RW, LF, RF | LF | LW | LW | LF | LW |
| CENTRE | C, CB, FB, RW, LF | CB | C | FB | C | RW |
| BACK | CB, FB, RB, LB, LF | CB | FB | FB | RB | RB |

WING falls back on LF because the weak-side forward in 3-3 / 3-1-2 is the swing receiver, which is
the wing's job. CENTRE and BACK coincide in 3-3 (CB) and 3-2-1 (FB); those shapes have one central
defender.

### 3.2 Dealing

Positions are dealt from the position roster: humans first, then bots by name, index *i* taking the
*i*-th entry of the dealing order. The dealing order is the formation table **with the human's
resolved position moved to the front** and the rest closing up behind it, so the human plays that
position and the bots fill the others in table order. With no human on the side (bot-vs-bot, the sim
harness's spectator) or ANY, the order is exactly the table, as before. Every bot reads the same
pawn property over the same roster, so the team still agrees on one line-up.

### 3.3 When it applies

* **Immediately**: `SetPreferredPosition` calls `ASnorkelerGameMode::RedealPositions()`, which runs
  `RefreshAssignedPosition` on every bot, the same live re-deal `SetFormation` has always done.
* **At every `ResetMatch` / `StartSetup`**: the game mode re-applies the profile to the human pawn
  and re-deals (only for a human in the match and only where something can render).
* **Free swim**: there is no team, so there is nothing to deal; the setting is kept for the next game.

---

## 4. Persistence

`GConfig` in **`GGameUserSettingsIni`**, next to the venue choice, flushed on every change:

```ini
[/Script/PoolSnorkeler.SnorkelerPlayerProfile]
BodyType=Male|Female
Handedness=Right|Left
PreferredPosition=Any|Forward|Wing|Centre|Back
PreferredFormation=3-3|2-3-1|3-2-1|3-1-2|2-2-2
```

On iOS the file lives in the app container (not purged by the OS, survives updates, removed with the
app); on desktop `Saved/Config/<Platform>/GameUserSettings.ini`. Unknown or missing values read as
Male / Right / Any. Tokens are the UENUM names, which cooked builds keep; menu labels are literal
strings, because cooked builds strip `UMETA(DisplayName)`.

The human's pawn loads the profile at `BeginPlay` (before its body is built). It never does in a
render-less process, so a headless sim is the default rig on every machine whatever that machine
has saved.

---

## 5. Menu integration (implemented)

### 5.1 API

All static on `USnorkelerPlayerProfile` (`#include "SnorkelerPlayerProfile.h"`), Blueprint-exposed:

| Call | Does |
|---|---|
| `GetBodyType()` / `GetHandedness()` / `GetPreferredPosition()` | the persisted value |
| `SetBodyType(WorldContext, ESnorkelerBodyType)` | save, re-rig the human's body now |
| `SetHandedness(WorldContext, ESnorkelerHandedness)` | save, move pusher / glove / arm poses now |
| `SetPreferredPosition(WorldContext, EUwhPreferredPosition)` | save, re-deal positions now |
| `ApplyToPawn(ASnorkelerCharacter*)` | push all three onto a pawn (BeginPlay, ResetMatch) |
| `GetResolvedPosition(WorldContext, OutPosition, OutFormation)` | what the preference gives in the human's team's formation now |
| `GetBodyTypeLabel` / `GetHandednessLabel` / `GetPreferredPositionLabel` | tile labels |
| `GetPreferredPositionDetail(Value)` | a generic second line when there is no match to ask |
| `GetSummary()` | "female, left-handed, back" |
| `ParseBodyType` / `ParseHandedness` / `ParsePreferredPosition` | token, label or unambiguous prefix |

On the pawn: `SetBodyType`, `SetHandedness`, `GetBodyType`, `GetHandedness`, `IsLeftHanded`, the
`PreferredPosition` property. On the AI: `ASnorkelerAIController::ResolvePreferredPosition(Formation,
Preference)`. On the game mode: `RedealPositions()`, `BotLeftHandedFraction`.

### 5.2 Enums and tile labels

| Enum | Values (int) | Labels |
|---|---|---|
| `ESnorkelerBodyType` | Male 0, Female 1 | MALE, FEMALE |
| `ESnorkelerHandedness` | Right 0, Left 1 | RIGHT-HANDED, LEFT-HANDED |
| `EUwhPreferredPosition` | Any 0, Forward 1, Wing 2, Centre 3, Back 4 | ANY, FORWARD, WING, CENTRE, BACK |

Each has a hidden `Count`.

### 5.3 The menu pages

`ESnorkelerMenuAction` ranges (blocks of ten, clear of the setups 0..3 and the venues 200+):

| Action | Meaning |
|---|---|
| 100 / 101 / 102 | open GAME SETTINGS / back to home / open PLAYER |
| 103 | END GAME (first press arms, second press within `EndGameConfirmSeconds` 4 s ends the game) |
| 300 + `ESnorkelerBodyType` | 300 MALE, 301 FEMALE |
| 310 + `ESnorkelerHandedness` | 310 RIGHT-HANDED, 311 LEFT-HANDED |
| 320 + `EUwhPreferredPosition` | 320 ANY ... 324 BACK |
| 330 + `EUwhFormation` | 330 3-3, 331 2-3-1, 332 3-2-1, 333 3-1-2, 334 2-2-2 |
| 340 | the GAME SPEED slider (`ESnorkelerMenuItemStyle::Slider`; the value comes from the press position, see 7.4) |

The settings were split over two pages (`ESnorkelerMenuPage::Settings` and `::Player`) once FORMATION
joined them: on one page the rows would have run into BACK on a landscape phone.

* **Home** (`Main`): over a running game, a slim **RESUME** and **END GAME** side by side (subtitle
  "paused"); the 2x2 grid FREE SWIM / 1 v 1 / 3 v 3 / 6 v 6; two slim tiles in the same columns,
  **GAME SETTINGS** ("outdoor pool, formation 3-3") and **PLAYER** ("female, left-handed, back").
* **GAME SETTINGS** (`Settings`): the **VENUE** row (unchanged), a **FORMATION** row of five
  full-height tiles (label "2-3-1", second line the line-up "LF RF | LW C RW | FB"), then the full-width
  **GAME SPEED** slider along the bottom (7.4), BACK.
* **PLAYER** (`Player`): **BODY** (MALE "jammers" / FEMALE "one-piece suit") and **STICK HAND**
  (RIGHT-HANDED / LEFT-HANDED) side by side, then **PREFERRED POSITION** (five tiles, second line
  "plays CF" for the team's formation now), BACK. Full-height tiles.

The current value of each group carries the "current" badge; choosing a tile applies and saves it and
the page stays open.

Fit on an iPhone 16 Pro in landscape (1748 x 804 px, UI scale 1.117, safe insets 124 left / right,
~42 bottom), both settings pages: title block to 166 px, first heading + row to ~338 px, second
heading at ~365 px, second row to ~537 px, BACK from ~682 px. Home page: RESUME / END GAME row ends at
~233 px, the grid at ~577 px, the GAME SETTINGS / PLAYER row at ~662 px. Widths: five tiles of
230 x 1.117 = 257 px plus gaps are ~1,420 px of the 1,500 usable; the four BODY / HAND tiles are 250
reference px.

### 5.4 Controls

| Input | Home | GAME SETTINGS | PLAYER |
|---|---|---|---|
| Touch / mouse | tap a tile | tap a tile or the LANGUAGE chip; drag the GAME SPEED track, tap its value for x1 | tap a tile |
| Keys | 1-4 setups, 5 game settings, 6 player, 9 end game (twice) | 1-3 venue, 4 next formation, 5 / 6 game speed down / up a quarter, 7 language, 0 / BackSpace back | 1 body, 2 hand, 3 next position, 0 / BackSpace back |
| Console | `EndGame`, `PlayMode 3v3` | `Venue beach`, `PlayerFormation 2-3-1`, `GameSpeed 0.5`, `Language fr` | `PlayerBody female`, `PlayerHand left`, `PlayerPosition back` |

M / gamepad Start / the touch MENU button open and close the menu as before. The LANGUAGE page under GAME
SETTINGS, and the translated labels on these pages, are in `docs/localization.md`; the console parsers
still take the English labels whatever language the menu is in.

---

## 7. Preferred formation, pause menu, flick aim

### 7.1 Preferred formation

`USnorkelerPlayerProfile::GetPreferredFormation` / `SetPreferredFormation(WorldContext, EUwhFormation)`
(ini key `PreferredFormation=2-3-1`, default 3-3). `ASnorkelerGameMode::ApplyPreferredFormation(bRedeal)`
puts it on **the human's team** (`PlayerTeam`'s formation) only when a **3 v 3 or 6 v 6** has been
chosen, a human is in the match and something renders; 1 v 1 (no teammates) and free swim (no team)
ignore it, and so does the headless sim. It runs at every `ResetMatch` (so every `StartSetup`), and
from the setter, where a change mid-game re-deals the bots at once, the same live re-deal
`SetFormation` does. The opposing team keeps the game mode's own formation. A console `SetFormation`
on the human's team lasts until the next match start, which re-applies the preference.

### 7.2 Pause menu and END GAME

Opening the menu over a running game (a setup chosen, not awaiting one) calls
`UGameplayStatics::SetGamePaused(true)`; closing it (RESUME, M, Start), starting a new game from it, or
END GAME unpauses. The controller only undoes a pause it made. The level-start setup menu never pauses.
While paused, `ASnorkelerPlayerController` keeps a full tick (`PrimaryActorTick.bTickEvenWhenPaused`,
`bShouldPerformFullTickWhenPaused`) and its touch and key bindings run (`bExecuteWhenPaused`); the pawn's
Enhanced Input actions do not trigger and nothing is injected while the menu is open; the HUD draws as
usual. A body or hand change made while paused is posed and skinned once on the spot
(`ASnorkelerCharacter::RefreshPoseWhilePaused`), since the pawn itself is not ticking.

END GAME needs two presses: the first turns the tile into a highlighted "TAP AGAIN TO END" for
`EndGameConfirmSeconds` (4 s, real time); any other tile disarms it. Confirmed, it calls
`ASnorkelerGameMode::ReturnToSetupMenu()`: unpause, remove all bots and referees (their pucks dropped),
score 0-0 and the goal / buzzer banners cleared, both formations back to the game mode's defaults, no
setup chosen and awaiting one (RESUME disappears, the match phases stand still), puck on the centre
spot, the human teleported to its own spot with full breath and held there on auto-pilot, phase Ready -
the state BeginPlay leaves behind. The referees' table and its officials (spawned once at BeginPlay),
the venue and the player profile are not touched.

### 7.3 Flick aim on touch

The right thumb holds STICK, so it cannot look-drag. Once the finger holding STICK slides
`FlickAimDeadZone` (14 reference px) from where it landed, its horizontal drag is injected into the
pawn's look action as yaw only, at `LookSensitivity` like the look drag (both fingers' look input is
summed and injected once per frame). Hold, slide to aim, release: `GetStickPushDirection` reads the
controller yaw at release, so the bump or flick goes along the new heading. Bump versus flick is still
the hold time alone, and a tap inside the dead zone never turns the view. While aiming the HUD draws a
thin line from STICK to the finger and a small ring under it, brighter once the hold has become a flick.
Mouse aiming on desktop is unchanged.

### 7.4 Game speed (slow motion)

`USnorkelerPlayerProfile::GetGameSpeed` / `SetGameSpeed(WorldContext, Speed, bFlush)` / `ApplyGameSpeed`
(ini key `GameSpeed=0.500000` in the same section, default 1). The value is a multiplier on the normal
game speed, **x0.25 to x1.50** in 0.05 steps (`SanitizeGameSpeed`), applied as the world's global time
dilation (`UGameplayStatics::SetGlobalTimeDilation`), so everything that runs on game time slows together:
swimmers, bots, referees, the puck, breath, restart timers, HUD fades, the flick hold. Pause is separate,
so a speed chosen over the pause menu takes hold on RESUME. It is applied at the player controller's
BeginPlay and on every change; `ApplyGameSpeed` does nothing without rendering or with `-SimSpec=`, so
headless batches always run at x1. `claude_recorder` / `claude_experiments` still set their own dilation
and put it back to 1 when they stop, which overrides the saved speed for the rest of that PIE session.

The slider (`ESnorkelerMenuItemStyle::Slider`, 52 pt tall, full width, no heading) sits under the
FORMATION row, which gives up that height. Left: GAME SPEED over the value ("x0.50 slow motion", the
value yellow when it is not x1); right: the track from 176 pt to 28 pt short of the right edge, filled
yellow between x1 and the value, a labelled mark every x0.25. The controller stores the track's ends in
viewport px on the item (`SliderTrackLeft` / `SliderTrackRight`) and the HUD draws from the same numbers.
A press on the track starts a drag owned by that finger (`MenuSliderPointer`; the mouse is polled with
`IsInputKeyDown` from `PlayerTick`), each move applies the speed without flushing, and the release (or the
menu closing) writes the ini once. A press on the label / value resets to x1. In play the score plate's
caption adds "SLOW MOTION x0.50" / "FASTER x1.25" whenever the speed is not x1, and the home page's GAME
SETTINGS row reads "Outdoor pool, 3-3, speed x0.50".

## 6. Verified and not verified

Verified here:
* The iOS target compiles with these changes (see the build note in the hand-off).
* The body mesh builds for every option combination; triangle, vertex and section counts above; the
  male body is byte-for-byte the previous one in counts.
* Offline renders of the bind pose (front, side, back) for both bodies, and of the swim pose for both
  hands: the one-piece, proportions and the mirrored stick arm look as intended.
* The left-handed stick frame, blade anchor and carry contact are exact mirrors of the right-handed.

Not verified (no editor, device or PIE view here):
* The female body and head in the real lighting and materials, under the cap, mask and strap, in the
  mask view (FPV), and at detail tiers 1 / 2.
* The left-handed swimmer in motion: the fist on the handle, the blade on the tile, the glove plant
  with the right hand, the stick reach, a flick wind-up, carrying against a wall, and a steal from
  the left side.
* The settings page on a device: text widths with the engine font, the badge line on slim tiles.
* A live switch while carrying the puck (the anchor jumps to the other side; the puck interpolates
  after it) and a live switch mid-signal on a referee.

What to check on the phone: open SETTINGS, flip FEMALE / MALE and LEFT / RIGHT and watch the swimmer
behind the menu change; play 1 v 1 left-handed and pick up, bump, flick and steal; play 3 v 3 with
BACK and confirm (`[AI] ... position` in the log) the bots took the other slots; restart the app and
confirm all three choices are still selected.
