# Camera rig

The **CAMERA RIG** game setup (`EUwhGameSetup::CameraRig`): the player does not swim, they operate the
sport's belt camera and film a 3 v 3 between bots. The pawn is `ASnorkelerCameraRigPawn`
(`Source/PoolSnorkeler/SnorkelerCameraRig.*`); the game mode parks the human swimmer as a hidden spectator
and possesses the rig (`ASnorkelerGameMode::EnterCameraRig` / `LeaveCameraRig`); the controller, the HUD
and the menu treat it as a different kind of pawn (this document). Everything is C++ and engine
primitives, no new .uassets.

## 1. The real thing, and the model

An underwater hockey broadcast camera is sealed in a plexiglass sphere and hung from one strand of a belt
loop that runs the length of the pool along the officials' side wall, tethered to both end walls, at
about half the pool's depth. A motor drives the belt, so the camera travels along the field of play; the
head inside the sphere pans, tilts and zooms. The operator sits at the table with a jog control for the
belt, a joystick for the head and a zoom rocker.

In the model (units cm / degrees / seconds like the rest of the project):

| Thing | Where / how much | Why |
|---|---|---|
| Belt strand, carriage, sphere | Y = `RigY` **90**, Z = `RigZ` **-155** (half the pool's depth; the surface is at -10, the floor at -300), along the SOUTH wall (Y = 0), where the referees' table stands (`docs/ref_table.md`) | The camera looks NORTH across the pool; pan 0 = +Y |
| Belt travel | X `BeltMinX` **150** .. `BeltMaxX` **4850** (the pool runs X 0..5000, the court X 1250..3750), pulleys `BeltEndMargin` 100 past each end | The carriage can reach both goals with room to spare |
| Belt motor | `BeltMaxSpeed` **100** cm/s (1 m/s), `BeltAccelSeconds` **2** from rest to top speed and back | The user's numbers for the real motor |
| Head | pan +/- `PanLimitDegrees` **120**, tilt `TiltMinDegrees` **-60** .. `TiltMaxDegrees` **30** | Never looks into its own wall; more down than up because the play is on the floor |
| Lens | `BaseFieldOfView` **70** deg horizontal at 1x, `MaxZoom` **3** (FOV = 2 atan(tan(70/2) / zoom)), `ZoomPerSecond` 1 on the keys, `ZoomInterpSpeed` 6 easing | A 3x zoom is what the slider covers |
| AUTO | target = puck led by `AutoLeadSeconds` 0.3 of its velocity; belt proportional over `AutoBeltSlowdownDistance` 250 with a `AutoBeltDeadBand` 30; pan / tilt slew `AutoSlewDegreesPerSecond` 90 smoothed at `AutoAimInterpSpeed` 4; zoom = clamp(distance / `AutoZoomDistance` 600, 1, MaxZoom) | Keeps the puck centred like a good operator, never snaps |
| AUTO cancel | belt axis > `AutoCancelMoveAxis` 0.25, look > `AutoCancelLookUnits` 2 per frame, zoom axis > `AutoCancelZoomAxis` 0.25 | Cruise-control: touching a control takes it back |

Sign conventions, because two of them are easy to get backwards: **positive pan = right in the picture =
toward -X (west)** for a camera on the south wall (world yaw = 90 + pan); **stick RIGHT drives the belt
toward -X**, i.e. the rig moves to the right of the picture when it looks straight across. White defends
the WEST goal (X 1250), Black the EAST one (X 3750).

## 2. Controls

| Control | Touch (`snorkeler.TouchControls`) | Keyboard / mouse | Gamepad | Action on the pawn |
|---|---|---|---|---|
| Belt | Floating stick, left `LeftSplitFraction` of the screen; X only, no sprint latch | A / D | Left stick X | `RigMoveAction` (Axis2D, X = belt axis) |
| Pan / tilt | Drag anywhere on the right that is not AUTO or the ZOOM track; same `LookSensitivity` / `bInvertLookY` as the swimmer | Mouse | Right stick | `RigLookAction` (Axis2D delta; the pawn divides by the zoom) |
| Zoom | **Vertical ZOOM slider** up the right edge above AUTO: 1x at the bottom, 3x at the top, the finger drags the knob (a tap jumps there) | Q / E, mouse wheel | Left / right trigger | slider: `SetZoom(1 + fraction x (MaxZoom - 1))`; keys: `RigZoomAction` rate |
| AUTO | **AUTO** button where STICK sits (84 pt, bottom-right); lit with an outer ring while tracking; one toggle per press | Space | A (face button bottom) | `ToggleAutoTracking()` |
| Menu | MENU top-left (unchanged) | M | Start | pause menu |

DIVE, RISE, STICK and VIEW have radius 0 in rig mode: `ASnorkelerPlayerController::UpdateLayout` lays
them out with no size, and both the hit test and `ASnorkelerHUD::DrawTouchControls` skip a button whose
radius is 0. The layout is rebuilt whenever the pawn under the controller changes kind
(`bLayoutForCameraRig`), so entering and leaving the setup swaps the clusters at once.

The touch plumbing is the swimmer's, shape for shape (`docs/touch_controls.md`):
`InjectTouchInput()` casts the pawn and hands a rig to `InjectRigTouchInput()`, which injects the stick
into `GetMoveAction()`, the drag into `GetLookAction()` (once per frame, both fingers summed), sets the
zoom from the `ZoomSlider` finger's Y on the track (`ESnorkelerTouchRole::ZoomSlider`, one finger at a
time, tested before the left / right split because the track lives in the look area) and toggles AUTO
through the same one-per-press latch VIEW uses. `FSnorkelerTouchState` carries `bCameraRig`,
`bAutoTracking`, `ZoomTrackTop` / `ZoomTrackBottom` / `ZoomTrackWidth` (viewport px), `ZoomFraction`
(0..1, the rig's own zoom when no finger holds the slider, so AUTO and the keys move the knob too),
`bZoomActive` and `MaxZoom`; the swimmer flags (auto-pilot, steal, CALL SUB, flick arc) read as off.

Tunables (`ASnorkelerPlayerController`, category `Touch|Camera rig`): `ZoomSliderLength` 150 pt,
`ZoomSliderWidth` 34 pt (the touch target; the drawn track is a quarter of it), `ZoomSliderMarginX` 22 pt
from the safe right edge. The track's bottom sits 26 pt above the AUTO disc (room for the "1x" label) and
its top is held 40 pt under the safe top edge on a short screen.

## 3. HUD

`ASnorkelerHUD::DrawCameraRigHud(Status, TouchState)`, from `DrawHUD` after the score plate whenever the
player's pawn is a rig (the AIR gauge, FLICK pill and bench prompt are skipped; the touch overlay and
the GOAL / READY / PLAY! banners still draw). One plate at the bottom centre (`RigStripWidth` 340 pt,
clamped to the safe width, 104 pt tall):

- **Readouts** along the top: `BELT 25.0 m` (metres from the WEST wall, one decimal), `PAN +12°`,
  `TILT -8°` (signed whole degrees), `ZOOM 1.5x`. Four equal slots; a long translated label is
  ellipsised beside its value.
- **Position strip**, drawn in the OPERATOR'S frame. The camera looks north, so **+X / east is on the
  LEFT** of the strip and the west wall on the RIGHT: the pool as a faint bar, the court span lighter,
  a white goal pip at the west goal line (right) and a black one at the east (left), the carriage as a
  disc with a ring at `BeltX`, and a translucent **wedge** from it (`RigWedgeColor`) whose opening is
  the current horizontal FOV and whose centre line (`RigAimColor`) is the vector the lens points along.
  Pan 0 points straight up the strip; a positive pan turns it clockwise (toward the west end), which is
  "right in the picture". The puck is a `UiAccentColor` dot on the strip while `bPuckTracked`.
- **Tilt gauge** at the right end of the strip: a side view with the camera on the right looking left,
  an arc over `TiltMinDegrees..TiltMaxDegrees`, a faint horizon and the needle at the tilt (up = positive).
- **Mode word** bottom-left: `AUTO TRACKING` in the accent, or `MANUAL` in the secondary tint.
- On desktop (no touch overlay) a key-hint line sits above the plate:
  `A / D belt   mouse pan and tilt   Q / E or wheel zoom   Space auto`.

Every string is an `ESnorkelerText` row in all ten languages (`SetupCameraRig`, `HomeCameraRigDetail`,
`HomeCameraRigCaption`, `TouchAuto`, `TouchZoom`, `HudRigBelt` / `Pan` / `Tilt` / `Zoom`, `HudRigAutoOn`,
`HudRigManual`, `HudRigKeyHints`); the referees' scoreboard, ASCII only, shows `PLAY  CAM`.

## 4. Menu

The home page has a fifth GameTile, **CAMERA RIG** ("Drive the belt camera and film the bots' match",
3 v 3 pips with no "you" ring, `FSnorkelerMenuItem::bPipsShowYou` false, caption "bots only"). The grid
is now three tiles across the top row and two across the bottom, still filling the safe area. Key **7**
on the home page picks it (1-4 the other setups, 5 settings, 6 player). On the pause menu the tile
carries the PLAYING pill while the rig is the current setup and RESUME works as for any game; choosing
another setup, END GAME, or the menu's return to the setup page all go through `LeaveCameraRig()`, which
gives the swimmer back.

## 5. Trying it in PIE

1. Play `PoolLevel`; in the console: `PlayMode camera` (or pick CAMERA RIG on the menu, or press 7).
2. A / D drive the belt (watch BELT ramp over 2 s), the mouse pans and tilts (the strip's wedge turns,
   the gauge needle moves), Q / E or the wheel zoom (the wedge narrows), Space toggles AUTO (the mode
   word turns yellow and the rig follows the puck; touching any control drops back to MANUAL).
3. `snorkeler.TouchControls 1` for the touch layout: the floating stick on the left, AUTO bottom-right,
   the ZOOM track above it, MENU top-left; drag the knob with the mouse (one finger at a time).
4. `ResetMatch` puts the carriage back at X 2500 aimed straight across at 1x.

Pure maths (`StepBeltVelocity`, `StepBeltPosition`, `ZoomToFieldOfView`, `SolveAim`, `AimDirectionFor`,
`AutoBeltAxis`, `AutoTargetPoint`, `AutoZoomFor`) is pinned by `SnorkelerCameraRigTests.cpp`:
`UnrealEditor-Cmd <uproject> -ExecCmds="Automation RunTests PoolSnorkeler.CameraRig; Quit" -unattended -nullrhi -nosound`.

### 25 m pool

In the 25 m pool (`X 1250..3750`, `Y 590..2190`), the camera rig rail and belt limits read the active pool geometry (`1400..3600` X, `Y = 680`), and the HUD `BELT` readout reports metres from the active pool's west wall (`0.0..25.0 m`, centre `12.5 m`).
