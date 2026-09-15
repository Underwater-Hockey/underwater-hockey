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
 |                        WHITE  3  :  2  BLACK                       (VIEW) |  <- VIEW: small, top-right
 |                     otter:  swim 210  sprint x1.35 ...                    |
 |                                                                           |
 |                                                                           |
 |                                  |                                        |
 |        (  o  )                   |                             .-----.    |  <- STICK: big. Tap = bump,
 |       floating                   |                            ( STICK )   |     hold = flick, power builds to full at 1 s.
 |     move  stick                  |                             `-----'    |     Filling arc = the hold; green ring = steal.
 |   appears under                  |          look drag                     |
 |      the thumb                   |     (anywhere not on a button)   (RISE)|  <- hold to ascend
 |                                  |                                        |
 |                                  |                                 (DIVE) |  <- hold to descend
 | BREATH  12.3 s   effort x1.6     |                                        |
 | [========------]                 |                                        |
 +--------------------------------------------------------------------------+
   |<----- LeftSplitFraction ------>|<-------------- look area ------------->|
                 0.45
```

| Control | Where | Enhanced Input action | Semantics |
|---|---|---|---|
| **Swim / strafe** | Floating thumbstick, left `LeftSplitFraction` of the screen. It anchors wherever the thumb lands. | `IA_Move` | `X` = right, `Y` = forward — `Input_Move`'s own convention. Radial dead zone `StickDeadZone`, then the live band is rescaled back to 0..1. |
| **Sprint** | No button — **auto-sprint** | `IA_Sprint` | Deflection ≥ `SprintThreshold` (0.85) latches it on, < `SprintReleaseThreshold` (0.75) drops it. A `SPRINT` pip appears over the stick ring. There is no fourth thumb on a phone. |
| **Look** | Free drag anywhere in the right `1 - LeftSplitFraction` that is not on a button | `IA_Look` | Per-frame delta × `LookSensitivity`, measured in 1280×720 reference pixels so it is resolution independent. `bInvertLookY` flips pitch. |
| **DIVE** | Right edge, bottom | `IA_Descend` | **Held.** Same path as Space: duck-dive on the press, `SetDescendHeld(true)` for as long as it is down, hover on release. |
| **RISE** | Right edge, above DIVE | `IA_Ascend` | **Held.** Same path as Left Ctrl. |
| **STICK** | Right edge, above RISE, larger | `IA_Stick` | Press → `Input_StickStarted`: a quick arm reach (`StartStickReach`) on every press, then a steal if another swimmer's puck is in range (flat `StealRadius` 24 in from the stick point, on the bottom; the button wears a green `TouchStealColor` ring whenever that is true), else the hold clock starts. **Tap** (released within `FlickTapMaxSeconds` 0.2 s) = bump. **Hold** = flick power building from `FlickMinPower` 40% to 100% at `FlickHoldTime` **1 s**; the release flicks with that power (distance and arc height scale). The filling arc on the button closes at 1 s, and the `FLICK n%` marker under the crosshair shows the power. |
| **VIEW** | Small, top-right | `IA_ToggleView` | One toggle per press (injected for exactly one frame, because the action is bound to `Started` only). |
| **MENU** | Small, top-left (mirror of VIEW) | none | Opens the game setup menu (Resume / Free swim / 1v1 / 3v3 / 6v6). While the menu is open every press goes to its tiles, all fingers are released and nothing is injected. Also M, gamepad Start, console `ToggleMenu`. |

Peak simultaneous fingers: stick + look + a button = **3**, occasionally 4 (STICK while diving).
`MaxTouchPoints` is 5.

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
5. Click the buttons up the right edge. Hold `STICK` and watch the arc close; release after it
   completes for a flick, before it for a bump.
6. `snorkeler.TouchControls 0` puts everything back; `-1` returns to automatic.

Useful while tuning:

```
snorkeler.TouchControls 1        # overlay on
snorkeler.TouchControls 0        # overlay off
ResetMatch                       # restart, to try the dead-ball auto-pilot greying
ToggleCameraView                 # the same thing the VIEW button injects
AddBot Black 700                 # somebody to steal from, for the STICK button
stat unit                        # the overlay is ~60 DrawRect + ~130 DrawLine calls per frame
```

**Mouse-as-touch gives you exactly one finger.** Multi-touch (stick *and* look *and* a button at
once) cannot be tested this way — that needs a real device, or an editor Mobile Preview with a
multi-touch trackpad. Single-finger testing covers layout, hit targets, injection and the HUD; it
does not cover the interactions between simultaneous fingers.

---

## 4. Tunables

All on `ASnorkelerPlayerController`, category **Touch**, live-editable in the details panel. Every
pixel value is quoted at the same **1280×720 reference** the breath bar uses and multiplied by
`min(ViewportX / 1280, ViewportY / 720)`.

| Property | Default | What it does |
|---|---|---|
| `LeftSplitFraction` | `0.45` | Fraction of the width that belongs to the move stick. |
| `StickRadius` | `70` | Full deflection of the floating stick, reference px. |
| `StickDeadZone` | `0.12` | Radial dead zone; the remainder is rescaled to 0..1. |
| `SprintThreshold` | `0.85` | Deflection that latches auto-sprint on. |
| `SprintReleaseThreshold` | `0.75` | …and the one that drops it (hysteresis). |
| `LookSensitivity` | `0.15` | `IA_Look` units per reference pixel. ×2.5 legacy input scale ⇒ ~0.37°/px. |
| `bInvertLookY` | `false` | Drag up looks up by default (the mouse convention). |
| `ButtonRadius` | `46` | DIVE and RISE. |
| `StickButtonRadius` | `62` | STICK. |
| `ViewButtonRadius` | `28` | VIEW. |
| `ButtonSpacing` | `22` | Gap between stacked buttons. |
| `ButtonMarginX` | `62` | Safe right edge → column centre. |
| `ButtonMarginY` | `34` | Safe bottom edge → bottom of DIVE. |
| `ButtonHitSlop` | `1.2` | Touch target ÷ drawn radius. Fingers are not cursors. |
| `SafeAreaFallbackFraction` | `0.04` | Floor on the safe-area inset when the platform reports none. |
| `MaxTouchPoints` | `5` | Fingers tracked at once. |

On `ASnorkelerHUD`, category **HUD|Touch** (colour and line weight only — the controller owns every
position):

| Property | Default |
|---|---|
| `TouchOpacity` | `0.26` |
| `TouchActiveOpacity` | `0.62` |
| `TouchLineThickness` | `2` (reference px) |
| `TouchThumbFraction` | `0.42` of the ring radius |
| `TouchLabelScale` | `0.72` |
| `TouchCircleSegments` | `32` |
| `TouchBaseColor` / `TouchActiveColor` / `TouchFlickArcColor` / `TouchSprintColor` / `TouchLabelColor` | see the header |

---

## 5. HUD scaling and the safe area

`ASnorkelerHUD::GetUiScale()` is now the single scale for the **whole** HUD:
`clamp(min(ClipX / 1280, ClipY / 720), UiScaleMin, UiScaleMax)`. The scoreboard, the skill caption,
the GOAL/READY/PLAY banners, the `FLICK` marker, the breath bar and the touch overlay all multiply by
it. Before this only the breath bar scaled, so on a 2556×1179 phone the scoreboard rendered at about
60% of its intended relative size (`ios_testflight.md` §3.7).

Safe-area insets come from `ASnorkelerPlayerController::GetSafeAreaPadding()`, which reads
`FDisplayMetrics::RebuildDisplayMetrics().TitleSafePaddingSize` (left, top, right, bottom, in
*display* pixels), scales it into viewport pixels, and takes `max(that, SafeAreaFallbackFraction × the
viewport dimension)` so there is always a margin. A desktop monitor reports no safe zone, so on
Windows this is simply a 4% inset. The result is cached against the viewport size — the rebuild walks
the monitor list and is not something to do 60 times a second.

The scoreboard is inset from the top and the breath bar from the bottom-left, so on an iPhone in
landscape the score clears the Dynamic Island and the bar clears the home indicator.

---

## 6. Drawing

The overlay is pure `AHUD` canvas work, like the rest of this HUD: rectangles, lines and text and
nothing else.

- `DrawDisc` — a filled circle as ≤96 horizontal scanline rectangles.
- `DrawRing` / `DrawArc` — a closed (or partial) polyline of `TouchCircleSegments` `DrawLine` calls.
  The arc starts at 12 o'clock and sweeps clockwise, because that is how a filling timer reads.
- `DrawCentredText` — a label centred on a point.

No texture, no material, no `UCanvas::K2_DrawPolygon`, no new .uasset. It costs on the order of 60
`DrawRect` and 130 `DrawLine` calls a frame with everything visible, which is noise next to the
~1,200 pawn draw calls that `ios_testflight.md` §3.4 is about.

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
   the button column, but it is not wired up.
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
   **Diagnosing it:** `snorkeler.TouchDebug 1` (default on outside Shipping) draws a magenta crosshair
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
