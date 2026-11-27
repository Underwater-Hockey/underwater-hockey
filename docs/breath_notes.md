# Breath-hold system — working notes (branch `breath`)

## 2026-09-12 — breath-hold system + HUD

Added `UBreathComponent` (drain/recover model), wired it onto `ASnorkelerCharacter`, and drew it on
the canvas HUD. Everything that is not `BreathComponent.*` / `SnorkelerHUD.*` was kept to the
absolute minimum, because `SnorkelerCharacter.*`, `PuckActor.*` and `SnorkelerGameMode.*` are being
edited concurrently on another branch.

### Files

| File | Change |
|---|---|
| `Source/PoolSnorkeler/BreathComponent.h` | Stub's public API kept verbatim; added tunables, `IsOutOfBreath()`, `GetEffort()`, `GetDrainPerSecond()`, `GetSnorkelTopWorldZ()`, cached-reference members. Now includes `SnorkelerMovementComponent.h` so the `TWeakObjectPtr` member never sees an incomplete type. |
| `Source/PoolSnorkeler/BreathComponent.cpp` | New. The whole model. |
| `Source/PoolSnorkeler/SnorkelerHUD.h` | Breath-bar tunables under `HUD\|Breath`, `DrawBreathIndicator()` declaration, two forward declarations. |
| `Source/PoolSnorkeler/SnorkelerHUD.cpp` | `DrawBreathIndicator()`, one call site inside the existing `if (PlayerOwner)` block, one file-local colour-blend helper. Scoreboard / GOAL! banner / FLICK marker untouched. |
| `Source/PoolSnorkeler/SnorkelerCharacter.h` | **3 hunks, 6 added lines**: `#include "BreathComponent.h"`, the `Breath` UPROPERTY and the `GetBreath()` getter. |
| `Source/PoolSnorkeler/SnorkelerCharacter.cpp` | **1 hunk, 2 added lines**: `CreateDefaultSubobject` in the constructor. |
| `README.md` | A "Breath" section. |

The include had to go in `SnorkelerCharacter.h` rather than the `.cpp`: `GetBreath()` is defined
inline in the class, so `UBreathComponent` has to be complete at that point for
`TObjectPtr<UBreathComponent>::operator T*()`. If that include is ever a merge nuisance, moving the
getter's body into the `.cpp` removes the need for it.

### Tunable defaults (all `EditAnywhere`, so they can be dialled live)

`UBreathComponent`, category `Breath` / `Breath|Tuning` / `Breath|Submersion`:

| Property | Default | Meaning |
|---|---|---|
| `LowThreshold` | 0.25 | `IsLow()` — HUD pulses, AI should be heading up |
| `BaseHoldSeconds` | 39 | resting hold (was 25; +20%, then +30% after device playtesting) |
| `EffortSpeedFactor` | 1.2 | extra drain per unit of `Speed / MaxUnderwaterSwimSpeed` |
| `MinHoldSecondsAtSprint` | 17.16 | floor on the hold (was 11); 0 disables the clamp |
| `RecoverSeconds` | 5.2 | surface time for a full refill (was 4; +30%) |
| `RecoveredThreshold` | 0.5 | breath needed before the forced ascent lets go |
| `FallbackMaxSwimSpeed` | 150 | effort denominator if there is no movement component |
| `SnorkelTopOffset` | 22 cm | snorkel top above the head joint, fallback path only |
| `SubmergeHysteresis` | 2 cm | dead band either side of the water plane |
| `bBreatheInSurfaceState` | true | see "the surface-pose problem" below |
| `SnorkelTopComponentName` | `SnorkelTop` | |
| `HeadComponentName` | `HeadGear` | |
| `ForcedAscendInterval` | 1 s | how often an empty swimmer is told to rise |

`ASnorkelerHUD`, category `HUD|Breath`: `BreathBarWidth` 260, `BreathBarHeight` 14,
`BreathBarMarginX` 28, `BreathBarMarginY` 34, `BreathBarBorder` 2, `BreathTextScale` 0.75,
`BreathEffortScale` 0.6, `BreathWarnScale` 2.4, `BreathWarnScreenY` 0.62, `BreathPulseHz` 2.2,
`BreathPulseMinAlpha` 0.35; colours `BreathFullColor` (0.55, 0.95, 1), `BreathMidColor`
(1, 0.72, 0.15), `BreathLowColor` (1, 0.24, 0.18), `BreathBackingColor` (0.015, 0.04, 0.06, 0.7),
`BreathLabelColor`, `BreathEffortColor`. All pixel sizes are quoted at 1280x720 and multiplied by
`min(ClipX / 1280, ClipY / 720)`, clamped to 0.5..4.

### The drain curve

    DrainPerSecond = (1 / BaseHoldSeconds) * (1 + EffortSpeedFactor * Speed / MaxUnderwaterSwimSpeed)

with `Speed` = `Velocity.Size()` (so sprint costs through the actual speed — nothing reads
`bSprinting`) and `MaxUnderwaterSwimSpeed` read off the movement component (150). At the defaults:

| Situation | Speed | Effort | Hold |
|---|---|---|---|
| still on the bottom | 0 | 1.00 | 39.0 s |
| easing along | 30 cm/s | 1.24 | 31.5 s |
| working | 100 cm/s | 1.80 | 21.7 s |
| full sprint | 240 cm/s | 2.92 | 13.4 s raw → **17.2 s** after the `MinHoldSecondsAtSprint` clamp |

**Longer hold, slower recovery (device playtests):** every hold was raised 20%, then another 30%,
and the surface recovery was lengthened 30% (`AirRecoverySeconds` random 3.9-7.8 s, default 5.2;
referees 3.9). In play the hold comes from each swimmer's `FSnorkelerSkills::LungCapacitySeconds`
(random 28.08-49.92 s, default 39; referees 46.8),
which `ApplySkills` copies to `BaseHoldSeconds` with `MinHoldSecondsAtSprint` at the same 11:25
ratio. The history below is quoted at the original 25 / 11.

The raw curve at full sprint was 8.6 s. That is inside the reference's 8-20 s band but under the
10-12 s the brief asked for, so `MinHoldSecondsAtSprint` = 11 caps the drain rather than bending
`EffortSpeedFactor` away from its specified 1.2. Setting `MinHoldSecondsAtSprint` to 0 restores the
pure curve; `EffortSpeedFactor` ≈ 0.95 would get the same 10-12 s without a clamp.

### How "submerged" is decided

Priority order in `TickComponent`, all of it off the owning actor — no `PlayerController`, no camera,
so an AI pawn runs the identical model:

1. `MovementMode == MOVE_Custom && CustomMovementMode == SnorkelerMove::CMOVE_Underwater` →
   submerged, whatever the geometry says.
2. `GetSwimState() == ESwimState::Surface` and `bBreatheInSurfaceState` → breathing (see below).
3. Otherwise, geometric: **snorkel-top world Z vs `GetWaterSurfaceZ()`**, with a two-sided 2 cm band
   (go under at `SurfaceZ - 2`, come back up at `SurfaceZ + 2`) so waterline chop cannot chatter it.

The snorkel-top Z is resolved once, by component name, on the owner:

* `SnorkelTop` — the procedural rig **does** have one: `BuildBody()` builds a sphere named
  `SnorkelTop` parented to `HeadGear` at gear-space (4, -11.5, 28). Its world Z is used directly,
  so it rides the prone tilt, the head look-at and the head lift for free, and it keeps working
  after `AttachGearToSkeleton()` re-parents the kit onto a mannequin's `head` socket.
* else `HeadGear` (the skull joint) world Z + `SnorkelTopOffset` (22 cm).
* else capsule centre + `SurfaceFloatDepth` + `SnorkelTopOffset` — only if the rig failed to build
  at all; the float depth is added back so a swimmer at the surface does not read as permanently
  under. A one-off `Warning` is logged if it comes to this.

### The surface-pose problem (`bBreatheInSurfaceState`)

Measured against the real rig geometry (mesh pivots about the capsule centre with `MeshHalfHeight`
90 as the lever; capsule centre floats at `WaterZ - SurfaceFloatDepth` = -65; water plane -10):

| Pose | Tilt | Head world Z | Snorkel-top world Z |
|---|---|---|---|
| idle float (`SurfaceIdleTilt`) | 22° | +7 | **+32** (clear of the water) |
| surface crawl (`SurfaceSwimTilt`) | 78° | -49 | **-47** (37 cm *under*) |
| underwater idle | 88° | -62 | -65 |

So the moment a surface swimmer passes 40 cm/s and goes prone, the pose sinks the whole rig —
snorkel included — about half a metre below the plane. Trusting the geometry alone would mean
breath only ever recovers while floating nearly still or standing on the deck, and a player who
surfaces and keeps swimming would be permanently drowning. `bBreatheInSurfaceState` (default true)
short-circuits that: being in `ESwimState::Surface` counts as breathing, which is what a snorkel is
for. Set it false to trust the geometry alone. **If the surface float pose is ever retuned so the
snorkel genuinely clears the water while swimming, this flag can go.**

### Out of breath

At `Breath <= 0`: `bOutOfBreath` latches, one `Log` line is written, and
`USnorkelerMovementComponent::SetAscendHeld(true)` is called once per `ForcedAscendInterval` (1 s)
so the pawn drifts up on the normal ascend path — no movement-component changes, no speed scaling,
no touching `SprintMultiplier`. Re-asserting once a second rather than every frame means a player
or AI fighting it still gets their own input through in between. The component releases the input
(`SetAscendHeld(false)`) once `bOutOfBreath` clears, which needs `Breath > RecoveredThreshold` (0.5)
at the surface — so an empty swimmer cannot tap the surface and immediately dive again. Known small
cost: that release can also clear an ascend the player is genuinely holding, costing them one
keypress at the moment they get their air back.

### Not verified

No UE toolchain in this container, so **nothing here has been compiled**. Reviewed by hand for
includes, `generated.h` ordering, `UPROPERTY`/`UFUNCTION` syntax and const-correctness. The spots I
would watch on the first build:

* `PrimaryComponentTick.TickGroup = TG_PostPhysics` on the component — chosen so the snorkel Z read
  is this frame's pose (the character writes it from its own `TG_PrePhysics` tick), not last
  frame's. Harmless if it has to be reverted to the default.
* `FMath::Lerp` on `FLinearColor` was deliberately avoided (it needs a `float * FLinearColor`
  overload); `SnorkelerHudBlendColor` in `SnorkelerHUD.cpp` blends component-wise instead. It lives
  in an anonymous namespace with a deliberately unique name because UBT unity-builds the module.
* `TInlineComponentArray<USceneComponent*>` + `GetFName()` comparison is the component lookup; if a
  future rig renames `SnorkelTop` or `HeadGear`, the two `FName` properties cover it without a
  recompile.
* Runtime sanity checks worth doing in PIE: dive to the bottom and watch the bar reach 0 at ~20 s
  resting / ~11 s sprinting; confirm the swimmer actually rises at 0; confirm the bar refills in
  ~4 s at the surface and that swimming *along* the surface still counts as breathing.
