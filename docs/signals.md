# Underwater signals — design contract

Play starts and stops on a sound the players can hear on the bottom of the pool. Real underwater-hockey
matches do that in one of two ways, and the game ships both; which one a match uses is a setting.

| mode | what it is | who works it |
|---|---|---|
| `Buzzer` (default) | an electronic **underwater buzzer**: a speaker hung off the pool wall a metre under the surface, cabled to a control box on a stand beside the referee | the deck referee presses the box's red button |
| `Pipe` | a **5 ft (152.4 cm) steel pipe** clamped to the coping, standing half submerged against the wall, struck with a **12 in (30.5 cm) pipe** | the deck referee, seated in a chair, swings the striker |

The deck referee here is the **chief referee**: poolside, not in the water. The three water referees
(`docs/referees.md`) give the hand signals; the chief referee is the one who makes them audible under
water. That division is why the stop signal sounds `ASnorkelerGameMode::StopSignalDelay` (0.35 s)
after the goal rather than on the same frame: the water referee signals, the chief referee answers.

He is a **different person from the two table officials** who man the scoreboard at the officials'
table (`docs/ref_table.md`). He sits along the same south deck, east of their table.

## Where each signal is used (`ASnorkelerGameMode`)

| moment | call | when it sounds |
|---|---|---|
| a goal (`ScoreGoal`) | `SoundSignal(Stop, StopSignalDelay)` | 0.35 s after the puck lands in the trough, while the goal referee is still surfacing |
| the restart (`EnterReady`) | `SoundSignal(Start, ReadyDuration)` | scheduled for the buzzer moment at the *start* of the READY phase, so the referee's wind-up is visible before the sound |
| the buzzer itself (`OnBuzzer`) | `SoundSignal(Start, 0)` | normally swallowed by the station's dedupe window; it is what makes a caller that skips the READY phase (the sim harness, the setup menu) still sound |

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

Spawned by `ASnorkelerGameMode::SpawnSignalStation()` at BeginPlay — in the same delimited block as
the officials' table, before the setup-menu return, so he is on the deck behind the menu too. A
station already placed in the level wins. **Never spawned when `FApp::CanEverRender()` is false**, so
the headless `-nullrhi` sim batches are untouched.

Placement: the pool's south side at pool-local **X = `SignalStationX` 2950**, Y 0, deck top Z 0,
facing the water. That is east of the officials' table (X 2340..2660) and **clear of the deck box it
reserves** (`ASnorkelerVenue::GetReservedDeckBox()`, X 2150..2850, Y -450..-80), so the two never
overlap and no venue dressing intrudes on either.

Everything is engine primitives with `M_Plastic` / `M_Metal` dynamic instances — no new .uassets,
the same rule the swimmers follow. In the station's own space **+Y points into the pool, the wall face
is Y 0, deck top is Z 0**, the chair faces +Y (so the referee's right hand is on −X) and the control
stand is on his left:

- a folding chair at Y −55, and a small **control stand** at X 46 (a post, a foot and a 38 × 34 top at
  Z 75). It is deliberately not a second table: the officials' table proper is `ASnorkelerRefTable`;
  this only carries the buzzer's control box within reach of the seated referee;
- the seated referee: white polo, navy shorts and cap, sunglasses, shoulders at (±19, −51, 106);
- **pipe mode** — the pipe at (−28, 8), from `WaterZ − 76.2` to `WaterZ + 76.2` (so exactly half of it
  is under water), a clamp and collar on the coping, and the striker in the right hand;
- **buzzer mode** — the yellow control box and red button on the stand at (42, −53), a cable down the
  post and across the deck and the grate, and the speaker 110 cm below the surface at X 38.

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
editing the timings). Nothing is rendered at all when `FApp::CanEverRenderAudio()` is false. It is a
simpler path than the swimmers' own water audio (`docs/audio.md`, a `USynthComponent` generating on
the audio render thread) because a signal is a handful of fixed, short, identical sounds: they can be
rendered once and replayed, with no per-frame control block.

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

The same idiom as the venue and the language (`SnorkelerVenue.h`, `SnorkelerLocalization.h`): static
getter and setter over `GConfig` in **GameUserSettings.ini**, section
`/Script/PoolSnorkeler.SnorkelerSettings`, key `SignalMode` (`Buzzer` / `Pipe`), flushed on every
change and cached after the first read. On an iPhone that file is in the app's own container, so the
choice survives relaunches and app updates.

Ways to change it:

- **In game**: the **SIGNAL** row on the GAME SETTINGS page (MENU / M / Escape → GAME SETTINGS). There
  are only two modes, so the row is a toggle rather than a page of its own: pressing it switches,
  saves, and the deck referee swaps his rig on the next tick.
- **Console**: `SetSignalMode buzzer` / `SetSignalMode pipe`, and `TestSignal start` / `TestSignal stop`.
- **C++ / Blueprint**: `USnorkelerSettings::SetSignalMode()`.

The mode is read **at the moment each signal sounds**, so a change applies from the next signal on.

## Strings

Every player-readable string goes through the ten-language table (`docs/localization.md`):
`SettingsSignal`, `SignalBuzzer` / `SignalBuzzerDetail`, `SignalPipe` / `SignalPipeDetail`, and
`HudSignalStart` / `HudSignalStop` for the in-game caption. `USnorkelerSettings::GetSignalModeLabel`
and `GetSignalModeDetail` are the accessors the menu and the HUD use, exactly like
`ASnorkelerVenue::GetVenueLabel`.

## HUD

While a signal sounds, a caption pulses under the score plate — `ELECTRONIC BUZZER   STOP`,
`PIPE  x6   STOP` — with one pulse per blast / strike, in the accent colour. It is deliberately not
optional: the signal is the one piece of the match a player with the sound off would otherwise miss
entirely, and the headless recordings have no audio at all.
