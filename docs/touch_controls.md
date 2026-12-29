# Touch controls

On-screen controls for iPhone / iPad, built in C++ with no new assets, no UMG and no Slate widgets —
the same house rules as the rest of the project. This closes blocker **#11** ("No touch UI
whatsoever") and half of **#12** ("Canvas HUD scaling / safe area") in `docs/ios_testflight.md`.

Two files do the work:

| File | Role |
|---|---|
| `Source/PoolSnorkeler/SnorkelerPlayerController.*` | Tracks the fingers, decides what each one is doing, injects the result into the pawn's own Enhanced Input actions. Draws nothing. |
| `Source/PoolSnorkeler/SnorkelerHUD.*` | Draws the overlay from `ASnorkelerPlayerController::GetTouchState()`. Decides nothing. |

`ASnorkelerGameMode`'s constructor sets `PlayerControllerClass = ASnorkelerPlayerController`.

---

## 1. Layout (landscape)

```
  safe area (notch / Dynamic Island / home indicator) inset on all four sides
 +--------------------------------------------------------------------------+
 | (MENU) [AIR =====--- 14 s]  [o WHITE  3 : 2  BLACK o]              (VIEW) |  <- MENU / VIEW: 48 pt; AIR beside MENU
 | (REF)                                3 v 3                                 |  <- REF: 48 pt, under MENU
 |                                                                           |
 |                                  |                                        |
 |        (  o  )                   |                                        |
 |       floating                   |                                        |
 |     move  stick                  |          look drag              (RISE) |  <- hold to ascend (60 pt)
 |   appears under                  |     (anywhere not on a button)          |
 |      the thumb                   |                          (DIVE)  .---. |  <- hold to descend (60 pt)
 |                                  |                                 (STICK)|  <- STICK: 84 pt, where the right thumb
 |                                  |                                  `---' |     rests. Tap = bump, hold = flick; arc =
 +--------------------------------------------------------------------------+     the hold, green ring = steal.
   |<----- LeftSplitFraction ------>|<-------------- look area ------------->|
                 0.45
```

| Control | Where | Enhanced Input action | Semantics |
|---|---|---|---|
| **Swim / strafe** | Floating thumbstick, left `LeftSplitFraction` of the screen. It anchors wherever the thumb lands. | `IA_Move` | `X` = right, `Y` = forward — `Input_Move`'s own convention. Radial dead zone `StickDeadZone`, then the live band is rescaled back to 0..1. |
| **Sprint** | No button — **auto-sprint** | `IA_Sprint` | Deflection ≥ `SprintThreshold` (0.85) latches it on, < `SprintReleaseThreshold` (0.75) drops it. A `SPRINT` pip appears over the stick ring. There is no fourth thumb on a phone. |
| **Look** | Free drag anywhere in the right `1 - LeftSplitFraction` that is not on a button | `IA_Look` | Per-frame delta × `LookSensitivity`, measured in 1280×720 reference pixels so it is resolution independent. `bInvertLookY` flips pitch. |
| **DIVE** | Thumb cluster, left of STICK (`DiveButtonAngle` 190°) | `IA_Descend` | **Held.** Same path as Space: duck-dive on the press, `SetDescendHeld(true)` for as long as it is down, hover on release. |
| **RISE** | Thumb cluster, above STICK (`RiseButtonAngle` 100°) | `IA_Ascend` | **Held.** Same path as Left Ctrl. |
| **STICK** | Thumb cluster, bottom-right corner, largest | `IA_Stick` | Press → `Input_StickStarted`: a quick arm reach (`StartStickReach`) on every press, then a steal if another swimmer's puck is in range (flat `StealRadius` 24 in from the stick point, on the bottom; the button wears a green `TouchStealColor` ring whenever that is true), else the hold clock starts. **Tap** (released within `FlickTapMaxSeconds` 0.2 s) = bump. **Hold** = flick power building from `FlickMinPower` 40% to 100% at `FlickHoldTime` **1 s**; the release flicks with that power (distance and arc height scale). The filling arc on the button closes at 1 s, and the `FLICK` pill under the screen centre shows the power as a bar. |
| **VIEW** | Top-right, 48 pt, camera icon | `IA_ToggleView` | One toggle per press (injected for exactly one frame, because the action is bound to `Started` only). |
| **MENU** | Top-left, 48 pt, menu icon; the AIR gauge sits beside it | none | Opens the menu (home / pause page, GAME SETTINGS, PLAYER). While the menu is open every press goes to its tiles, all fingers are released and nothing is injected. Also M, gamepad Start, console `ToggleMenu`. |
| **REF** | Top-left, under MENU, 48 pt | none (no pawn action) | Acts on the press, like MENU: reopens the level as the Ref Desk, the officiating / tournament mode (`AUwhRefDeskGameMode::OpenRefDesk`, docs/tournament_manager.md). Hidden in the camera rig and the coach camera. The console twin is `RefDesk`. |

Peak simultaneous fingers: stick + look + a button = **3**, occasionally 4 (STICK while diving).
`MaxTouchPoints` is 5.

**CAMERA RIG** (`docs/camera_rig.md`): with the belt camera possessed the same layout swaps its right-hand cluster. The floating stick drives the belt (X only, no sprint latch), the look drag pans and tilts, **AUTO** takes STICK's disc (lit with an outer ring while the rig tracks the puck, one toggle per press), and a **vertical ZOOM slider** (`ESnorkelerTouchRole::ZoomSlider`, `ZoomSliderLength` 150 pt x `ZoomSliderWidth` 34 pt, `ZoomSliderMarginX` 22 pt off the safe right edge) stands above it, 1x at the bottom and 3x at the top. DIVE / RISE / STICK / VIEW get radius 0, MENU is unchanged; `InjectTouchInput` hands the frame to `InjectRigTouchInput`, which injects into the rig pawn's own actions.

---

## 2. How it is plumbed

Everything goes through **`UEnhancedInputLocalPlayerSubsystem::InjectInputVectorForAction`** into the
*same* `UInputAction` objects `ASnorkelerCharacter::BuildInputAssets()` creates for the keyboard and
the gamepad. The controller reaches them through new public getters on the pawn
(`GetMoveAction()`, `GetLookAction()`, …). Nothing about the gameplay code changed.

Three consequences worth knowing:

- **Injection is per-frame.** An action injected this frame and not the next fires
  `Started → Triggered → Completed` exactly as a held key does. That is what preserves the stick
  button's 0.5 s bump/flick timing and the *held* (not toggled) semantics of dive and rise, which
  are the two things that make this game awkward to port (`ios_testflight.md` §3.8).
- **Injection happens before `Super::PlayerTick`**, so `ProcessInputStack` consumes it on the same
  frame instead of the next one.
- **No modifiers or triggers are passed.** The mapping-context modifiers (the swizzle on WASD, the
  negate on `Mouse2D`) exist to turn *keys* into the final value; the injected value is already final
  and must not be modified twice.

Touch events arrive through `InputComponent->BindTouch(IE_Pressed / IE_Repeat / IE_Released, …)`
rather than an `InputTouch()` override: the `(ETouchIndex::Type, FVector)` delegate signature has
been stable for a decade, while `APlayerController::InputTouch` has grown parameters more than once.
`ETouchType::Moved` and `::Stationary` both arrive as `IE_Repeat` — and a finger that is *not*
moving sends nothing at all, which is why positions are kept in a table and read from `PlayerTick`
instead of being acted on in the event.

A finger's **role is decided once, when it lands**, and kept until it lifts. Dragging the look finger
over a button does not press it; dragging the stick finger into the right half does not turn it into
a look.

---

## 3. Enabling it

```
snorkeler.TouchControls   -1 = auto (iOS / Android, or FPlatformMisc::GetUseVirtualJoysticks)
                           0 = forced off
                           1 = forced on
```

The cvar is **polled every frame**, so it takes effect live — no restart, no PIE stop.

On desktop, turning it on with `1` also flips Slate into mouse-as-touch
(`UInputSettings::bUseMouseForTouch` + `FSlateApplication::SetGameIsFakingTouchEvents(true)`) so the
overlay can be driven with the mouse. The previous value is restored in `EndPlay`, and it is **never**
`SaveConfig()`'d — your `Config/DefaultInput.ini` is not touched.

### Testing in PIE on Windows

1. Play in the editor (a **new editor window** or "Play in Standalone Game" is best — a floating PIE
   window resizes, and the layout follows the viewport, which is a fine thing to check).
2. Open the console (`~`) and type:

   ```
   snorkeler.TouchControls 1
   ```

3. Click and drag in the **left 45%** of the viewport: the stick ring appears under the cursor, the
   swimmer moves, and pushing to the rim lights the `SPRINT` pip.
4. Click and drag in the **right 55%**: the camera looks around.
5. Click the thumb cluster bottom-right. Hold `STICK` and watch the arc close; release after it
   completes for a flick, before it for a bump.
6. `snorkeler.TouchControls 0` puts everything back; `-1` returns to automatic.

Useful while tuning:

```
snorkeler.TouchControls 1        # overlay on
snorkeler.TouchControls 0        # overlay off
ResetMatch                       # restart, to try the dead-ball auto-pilot greying
ToggleCameraView                 # the same thing the VIEW button injects
AddBot Black 700                 # somebody to steal from, for the STICK button
stat unit                        # the overlay is a few hundred triangles and ~10 text items per frame
```

**Mouse-as-touch gives you exactly one finger.** Multi-touch (stick *and* look *and* a button at
once) cannot be tested this way — that needs a real device, or an editor Mobile Preview with a
multi-touch trackpad. Single-finger testing covers layout, hit targets, injection and the HUD; it
does not cover the interactions between simultaneous fingers.

---

## 4. Tunables

All on `ASnorkelerPlayerController`, category **Touch**, live-editable in the details panel. Sizes are
in **points** (`GetPointScale()`: viewport pixels per iOS point, measured from the game view's frame on
an iPhone, `min(X / 874, Y / 402)` elsewhere, so PIE shows the phone layout). Only `LookSensitivity`
and `FlickAimDeadZone` keep the 1280×720 reference pixels they were tuned in.

| Property | Default | What it does |
|---|---|---|
| `LeftSplitFraction` | `0.45` | Fraction of the width that belongs to the move stick. |
| `StickRadius` | `40` | Full deflection of the floating stick, pt. |
| `StickDeadZone` | `0.12` | Radial dead zone; the remainder is rescaled to 0..1. |
| `SprintThreshold` | `0.85` | Deflection that latches auto-sprint on. |
| `SprintReleaseThreshold` | `0.75` | …and the one that drops it (hysteresis). |
| `LookSensitivity` | `0.15` | `IA_Look` units per reference pixel. ×2.5 legacy input scale ⇒ ~0.37°/px. |
| `bInvertLookY` | `false` | Drag up looks up by default (the mouse convention). |
| `ButtonRadius` | `30` | DIVE and RISE (60 pt across). |
| `StickButtonRadius` | `42` | STICK (84 pt across). |
| `ViewButtonRadius` | `24` | VIEW, MENU and REF (48 pt across; Apple's minimum target is 44). |
| `ButtonSpacing` | `10` | Gap between STICK and the discs around it. |
| `ButtonMarginX` | `8` | Safe right edge → STICK disc. |
| `ButtonMarginY` | `8` | Safe bottom edge → STICK disc. |
| `DiveButtonAngle` | `190` | Where DIVE sits round STICK, degrees counter-clockwise from screen-right. |
| `RiseButtonAngle` | `100` | Where RISE sits round STICK. |
| `ButtonHitSlop` | `1.2` | Touch target ÷ drawn radius. Where two enlarged targets overlap, the press goes to the button the finger is most inside (distance ÷ radius). |
| `MaxTouchPoints` | `5` | Fingers tracked at once. |

On `ASnorkelerHUD`, category **HUD|Touch** (colour only; the controller owns every position):

| Property | Default |
|---|---|
| `TouchFaceColor` / `TouchStickFaceColor` | deep navy at 62% / 75% |
| `TouchOutlineColor` | chalk at 55% |
| `TouchActiveColor` / `TouchFlickArcColor` / `TouchStealColor` / `TouchSprintColor` | cyan / mint / green / court-line yellow |
| `TouchAutoPilotOpacity` | `0.4`: DIVE / RISE / STICK during a dead-ball restart (MENU and VIEW still work) |

The shared palette (`UiPlateColor`, `UiTileColor`, `UiTextColor`, `UiAccentColor`, ...) is under
**HUD|Style**; every colour is authored as sRGB bytes.

---

## 5. HUD scaling and the safe area

The whole HUD, the touch overlay and the menus are sized in **points**:
`ASnorkelerPlayerController::GetPointScale()` (mirrored by `ASnorkelerHUD::GetPointScale()`). On iOS
it is the viewport size divided by the game view's frame, which UIKit reports in points, so 11 pt text
is 11 pt on every iPhone whatever `r.MobileContentScaleFactor` renders at. Elsewhere the window is
treated as a landscape iPhone 16 Pro, `clamp(min(X / 874, Y / 402), 0.75, 4)`, so PIE shows the phone
layout. Nothing is drawn under 11 pt, and every touch target is at least 44 pt.

Safe-area insets come from `ASnorkelerPlayerController::GetUiSafeArea()`: the platform's own
`FDisplayMetrics::RebuildDisplayMetrics().TitleSafePaddingSize` (via `GetSafeAreaPadding()`, scaled
from display to viewport pixels and cached against the viewport size; on Android re-read every 0.5 s, because a display-cutout inset moves to the other edge when the phone is turned over and can arrive after the first frame, and the touch cluster is relaid whenever it changes), floored at 16 pt left / right
and 10 pt top / bottom. A desktop window reports no safe zone, so there it is just those floors.

The score plate sits at the top of the safe area, the AIR gauge beside MENU, the thumb cluster in the
bottom-right corner of the safe area: on an iPhone in landscape everything clears the Dynamic Island
and the home indicator, and nothing sits under a resting thumb.

---

## 6. Drawing

Pure `AHUD` canvas work, no UMG, no Slate widgets, no new .uasset:

- **Text** is the engine's own Roboto composite (`/Engine/EngineFonts/Roboto`, Regular and Bold faces)
  drawn through `FCanvasTextItem` with an `FSlateFontInfo` sized so the glyphs are rasterised at their
  real pixel size (sharp at any scale, unlike the scaled distance-field `GetLargeFont()` the HUD used
  before), measured with `FEngineFontServices::GetFontMeasure()`. Text over the 3D view gets a 1 pt
  drop shadow. If the runtime font is unavailable it falls back to the scaled large font and logs once.
- **Shapes** (discs, rings, arcs, rounded plates and outlines, thick lines, chevrons) are translucent
  triangle lists on the canvas's white texture. Triangles only share edges, so a translucent colour
  has an even alpha; AHUD's `DrawRect` / `DrawLine` overlap at their seams and doubled it.
- The arc starts at 12 o'clock and sweeps clockwise, because that is how a filling timer reads.

With everything visible that is a few hundred triangles and a dozen text items a frame, which is noise
next to the pawn draw calls in `ios_rendering.md`.

---

## 7. Known limitations

1. **Mouse-as-touch is one finger.** PIE cannot exercise simultaneous stick + look + button. Layout,
   hit targets, injection and drawing all test fine; finger interactions need a device.
2. **The stick has no visual until a thumb is down.** That is deliberate (it floats), but a first-time
   player gets no hint that the left half is a stick. A one-off "hold anywhere on the left to swim"
   prompt on the first launch would fix it; there is no save game to remember that in yet
   (`ios_testflight.md` §3.9).
3. **Auto-sprint is a compromise**, not a preference. A player who wants to cruise at full stick
   without burning breath cannot. The alternative is a fourth button nobody has a thumb for. Watch
   `stat` / playtest feedback before changing it.
4. **No settings UI.** `LookSensitivity`, `bInvertLookY` and the left/right handedness of the layout
   are the three things testers will ask for first, and all three are currently `EditAnywhere`
   properties, which means a rebuild. They want a settings screen and a `USaveGame` — the project has
   neither (`ios_testflight.md` §3.9 "Save data: none exists").
5. **Left-handed layout is not supported.** Mirroring is a matter of flipping `LeftSplitFraction` and
   the thumb cluster (`DiveButtonAngle` / `RiseButtonAngle` and the STICK corner), but it is not wired up.
6. **The HUD canvas is not the viewport on a phone.** `UGameViewportClient` draws every HUD inside
   `UCanvas::ApplySafeZoneTransform`: the canvas is shrunk to the safe region and its origin moved in
   by the left / top insets (on a 2x iPhone 16 Pro in landscape: origin X 124, `ClipX` 1500 of a
   1748 px viewport). The controller lays out and hit-tests in viewport pixels, which is where touches
   arrive, so the HUD used to draw every button 124 px right of its hit target. On device every
   right-edge press logged ~120 px right of the button it was aimed at, and only the big STICK disc
   ever caught one. `ASnorkelerHUD::CanvasOrigin` (from `Canvas->Canvas->GetTransform()`) is now
   subtracted from every overlay position, and the HUD's own safe-area insets are re-expressed from
   the canvas edges instead of being applied a second time on top of the engine's.
   **Touch scale:** separately, `FIOSView` scales each UITouch by `_ViewSize / frame.size`, and
   `FIOSWindow::OnScaleFactorChanged` (the `r.MobileContentScaleFactor` sink) can rewrite `_ViewSize`
   in points, which would halve every touch position until the next `RebuildDisplayMetrics`.
   That did NOT happen on the test phone (measured scale 1.000), but `GetTouchLocationScale()` reads
   `IOSAppDelegate.IOSView.ViewSize` back and multiplies by `viewport / ViewSize` as a guard.
   `snorkeler.TouchScale <f>` overrides it (0 = automatic).
   **Diagnosing it:** `snorkeler.TouchDebug 1` (default off in every build) draws a magenta crosshair
   on every finger, a readout of the last press (raw location, scale, scaled location, viewport and
   canvas size) and logs `[Touch] press ...` per press. If the crosshair is not under the finger,
   the spaces disagree.
   **Taps shorter than a frame:** BindTouch delegates fire inside `ProcessInputStack`, i.e. after
   that frame's `InjectTouchInput`, so a press and release in one frame used to vanish. A button
   finger released before it was ever injected is kept (`bReleasePending`) for exactly one injected
   frame.
7. **`bEnableGestureRecognizer` is still false.** No pinch for camera distance, no two-finger tap.
8. **The console is a four-finger tap on device** (`bShowConsoleOnFourFingerTap=True` is already in
   `DefaultInput.ini`) — and only in a Development/Test build. `snorkeler.TouchControls` is
   unavailable in Shipping, where the automatic mode is the only one.
