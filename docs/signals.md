# Underwater signals — design contract

Play starts and stops on a sound the players can hear on the bottom of the pool. Real underwater-hockey
matches do that in one of two ways, and the game ships both; which one a match uses is a setting.

| mode | what it is | who works it |
|---|---|---|
| `Buzzer` (default) | an electronic **underwater buzzer**: a speaker hung off the pool wall a metre under the surface, cabled to a control box on the referees' table | the deck referee presses the box's red button |
| `Pipe` | a **5 ft (152.4 cm) steel pipe** clamped to the coping, standing half submerged against the wall, struck with a **12 in (30.5 cm) pipe** | the deck referee, seated in a chair beside the table, swings the striker |

The deck referee is the **chief referee**: poolside, not in the water. The three water referees
(`docs/referees.md`) give the hand signals; the chief referee is the one who makes them audible under
water. That division is why the stop signal sounds `ASnorkelerGameMode::StopSignalDelay` (0.35 s)
after the goal rather than on the same frame: the water referee signals, the chief referee answers.

## Where each signal is used (`ASnorkelerGameMode`)

| moment | call | when it sounds |
|---|---|---|
| a goal (`ScoreGoal`) | `SoundSignal(Stop, StopSignalDelay)` | 0.35 s after the puck lands in the trough, while the goal referee is still surfacing |
| the restart (`EnterReady`) | `SoundSignal(Start, ReadyDuration)` | scheduled for the buzzer moment at the *start* of the READY phase, so the referee's wind-up is visible before the sound |
| the buzzer itself (`OnBuzzer`) | `SoundSignal(Start, 0)` | normally swallowed by the station's dedupe window; it is what makes a caller that skips the READY phase (the sim harness) still sound |

Nothing in the match rules waits on the station — it is presentation. A match with no station (no
renderer, or `bSpawnSignalStation` off) plays exactly as before.

## Signal shapes (tunable on the station)

| | start play | stop play |
|---|---|---|
| buzzer | one blast, `BuzzerStartBlastSeconds` 1.0 s | `BuzzerStopBlasts` 3 blasts of `BuzzerStopBlastSeconds` 0.30 s, `BuzzerStopGapSeconds` 0.18 s apart |
| pipe | `PipeStartStrikes` 1 strike | `PipeStopStrikes` 6 strikes, `PipeStrikeInterval` 0.20 s apart |

One sound to start and a rapid series to stop is the common convention, not a quoted rule; every
count and length above is an `EditAnywhere` tunable on `AUwhDeckRefereeStation` under `UWH|Signal`.

## The station (`AUwhDeckRefereeStation`, `UwhDeckRefereeStation.h/.cpp`)

Spawned by `ASnorkelerGameMode::SpawnSignalStation()` at BeginPlay on the middle of the pool's south
side (the pool actor's own transform, local X = `PoolLength * 0.5`, Y 0, deck top Z 0), facing the
water. A station already placed in the level wins. **It is never spawned when `FApp::CanEverRender()`
is false**, so the headless `-nullrhi` sim batches are untouched.

Everything is engine primitives with `M_Plastic` / `M_Metal` dynamic instances — no new .uassets,
the same rule the swimmers follow. In the station's own space **+Y points into the pool, the wall face
is Y 0, deck top is Z 0**, the chair faces +Y (so the referee's right hand is on −X) and the table is
on their left:

- folding chair at Y −55, table (140 × 70, top Z 73.5) at X 100 with a clipboard, a score sheet and
  a game clock;
- the seated referee: white polo, navy shorts and cap, sunglasses, shoulders at (±19, −51, 106);
- **pipe mode** — the pipe at (−28, 8), from `WaterZ − 76.2` to `WaterZ + 76.2` (so exactly half of it
  is under water), a clamp and collar on the coping, and the striker in the right hand;
- **buzzer mode** — the yellow control box and red button on the table at (42, −53), a cable across
  the deck and down the wall, and the speaker 110 cm below the surface at X 38.

Only one mode's parts are visible at a time (`ApplyModeVisibility`), re-checked every tick against
the setting, so changing the mode in the menu re-dresses the deck immediately.

### The referee's arms

No skeleton and no anim assets: both arms are a two-bone analytic IK (`PoseArm`, law of cosines with
a pole vector) over cylinder segments, re-placed every tick.

- The **striker** is driven by its *tip*, not by joint angles: rest (across the thigh) → raised →
  contact on the pipe surface. If the wrist that the tip demands is out of reach, the striker is
  swung toward the shoulder-to-tip line until it is, so the tip always lands on the pipe.
- Timing per hit: an accelerating wind-up over ≤0.11 s into the strike, a recoil over ≤0.24 s after
  it, both shortened to fit `PipeStrikeInterval` when the strikes are hammered.
- `RaiseLeadSeconds` (0.8) is why the start signal is scheduled at the *beginning* of the READY
  phase: the referee lifts the striker while the water referees hold their READY arm up, and the
  hit lands on the buzzer.
- In buzzer mode the same machinery drives the **left** hand onto the button, one press per blast.
- The head follows the puck (±70°, `HeadPivot` yaw), and glances at the pipe while striking.

## The sound (`UwhSignalSynth.h/.cpp`)

Synthesised to 16-bit PCM at runtime and played through a `USoundWaveProcedural`; the four buffers
(mode × kind) are rendered once at BeginPlay and cached (`RebuildSignalSounds`, `CallInEditor` after
editing the timings). Nothing is rendered at all when `FApp::CanEverRenderAudio()` is false.

- **Buzzer**: a band-limited square at 440 Hz plus a second oscillator a fifth up, amplitude-buzzed at
  55 Hz and soft-clipped — harsh, and nothing high enough to alias.
- **Pipe**: the free-free bending modes of a steel tube. `f1 = 22.37 c r / (2π L²)` with c ≈ 5100 m/s,
  radius of gyration ≈ 1.07 cm and L = 1.524 m gives ≈ **84 Hz**, and the inharmonic series 1, 2.756,
  5.404, 8.933, 13.345, 18.64 on top of it, each with a slightly detuned twin for the beating a real
  pipe has. Damping is short because half the pipe is in the water. Added to that: the 30 cm
  striker's own ≈ 2.1 kHz ring and a 2.5 ms contact click. Alternate strikes in a series land softer.

### How it is heard

Two mixes, crossfaded by where the **local player's camera** is (`ASnorkelerCharacter::IsCameraUnderwater()`,
the same test that drives the underwater post-process), interpolated at 8/s:

| | camera under water | camera above water |
|---|---|---|
| buzzer | full, **non-directional** (you cannot place a sound under water) | `BuzzerAirFraction` 0.18 of it, low-passed at `BuzzerAirLowPassHz` 900 — a speaker in the water is faint on the deck |
| pipe | full, non-directional | spatialised from the pipe top, linear falloff over `PipeAirFalloff` 6000 cm — it is being struck in the air |

A volume floor of 0.001 is used instead of 0: a silenced source can be virtualised, and a procedural
one would not come back.

## The setting (`USnorkelerSettings`, `SnorkelerSettings.h/.cpp`)

`UDeveloperSettings` with `Config = GameUserSettings`, so the choice is per user, persists across
runs in `Saved/Config/<Platform>/GameUserSettings.ini`, and never touches the checked-in
`Config/Default*.ini`. It also shows up in the editor under **Project Settings ▸ Game ▸ Pool Snorkeler**.

Ways to change it:

- **In game**: `O` (or `Escape`, or the gamepad menu button, or the **MENU** button top-right on a
  touch build) opens the settings panel; it pauses the match, and the *Underwater signal* row toggles
  the mode with ←/→ or a click. Two rows below it play a test signal (audible even while paused).
- **Console**: `SetSignalMode buzzer` / `SetSignalMode pipe`, and `TestSignal start` / `TestSignal stop`.
- **Blueprint / C++**: `USnorkelerSettings::SetSignalMode()`.

The mode is read **at the moment each signal sounds**, so a change applies from the next signal on,
and the station re-dresses the deck on its next tick.

## The settings panel (`ASnorkelerPlayerController` + `ASnorkelerHUD`)

Canvas only, like the rest of this game's UI (no UMG, no new assets). The controller owns the layout,
the selection and the input; the HUD paints what `GetSettingsMenu()` reports — the same split the
touch overlay uses (`docs/touch_controls.md`).

- Opening it **pauses the game** and pushes an input component of its own on top of the input stack,
  so none of the swimmer's Enhanced Input bindings need to know a menu exists. Every binding is
  `bExecuteWhenPaused`.
- Mouse clicks activate on **release**, so the click that closes the panel cannot reach the pusher on
  the way out. The cursor is shown while it is open (`FInputModeGameAndUI`) and hidden again after.
- On a touch build a finger on the panel works it directly (`OnTouchBegin` tests the panel first and
  never tracks that finger as gameplay), and the new **MENU** touch button sits beside VIEW.
- `EndPlay` closes the panel, so a PIE session can never be left paused or cursor-locked.

## HUD

While a signal sounds, a caption pulses under the scoreboard — `UNDERWATER BUZZER  -  STOP PLAY`,
`PIPE  x6  -  STOP PLAY` — with one pulse per blast / strike. It is deliberately not optional: the
signal is the one piece of the match a player with the sound off would otherwise miss entirely, and
the headless recordings have no audio at all. A keyboard build also gets a faint `[O]  SETTINGS`
reminder in the bottom-right corner.
