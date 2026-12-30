# Water audio: surfacing, diving and swimming underwater

All swimmer water sounds are **synthesised at runtime in C++**. There are no new sound .uassets, so
nothing has to be imported in the editor and nothing extra has to be cooked for iOS.

| File | What it is |
|---|---|
| `Source/PoolSnorkeler/SnorkelerWaterDsp.h` | The synthesiser (`FSnorkelerWaterDsp`) and its shared control block (`FSnorkelerWaterParams`). Plain C++: no UObjects, no allocation after construction, no locks. It compiles outside the engine too (`#define SNORKELER_WATER_DSP_STANDALONE`), which is how it is rendered to WAV and level-checked. |
| `Source/PoolSnorkeler/SnorkelerWaterAudio.h/.cpp` | `USnorkelerWaterAudioComponent : USynthComponent`. It polls the pawn on the game thread and writes atomics. Its `ISoundGenerator` wraps the DSP on the audio render thread. |
| `SnorkelerCharacter.h/.cpp` | Creates the component in `BeginPlay`. Three read-only getters (`GetUnderwaterBlend`, `GetKickPhase`, `GetKickWeight`), the ambience properties and `UpdateAmbience`. |
| `PoolSnorkeler.Build.cs` | Adds `AudioMixer`, which provides `USynthComponent` and `ISoundGenerator`. It is a core runtime module with no platform restriction, and iOS's `AudioMixerAudioUnit` backend is built on it. |

## Design rule: events, not beds

Real pool water at 1-3 m is **quiet**. What a snorkeler actually hears is their own body: fins,
bubbles, the snorkel, and the splash going in and coming out. The first device build (iPhone 16 Pro)
got this wrong. Its continuous beds sounded like "sitting under a waterfall":

* a 150 Hz rumble, a 700 Hz hiss and band-passed flow noise under water (-27 dBFS lying still,
  -22 cruising, -17 sprinting);
* a continuous slosh plus closely spaced laps at the surface (-31 dBFS);
* the kept `S_AmbientSurface` WAV (continuous wind noise, -21 dBFS RMS) at volume 0.8 on top, kept at
  30% and low-passed under water as a low roar.

The rule now: **the only continuous sound is a near-silent, very dark underwater hush.** Everything
characteristic is an event.

## Architecture

```
game thread (TG_PostPhysics)                        audio render thread
USnorkelerWaterAudioComponent::TickComponent        FSnorkelerWaterGenerator::OnGenerateAudio
  polls: swim state, velocity, KickPhase/Weight       FSnorkelerWaterDsp::Render
         breath, UnderwaterBlend, first person           every 32 frames: read atomics, fire events,
  writes: std::atomic floats (continuous)                    envelopes, filter sweeps, bubble streams
          ++sequence counters (events)  ───────────►     every frame: hush + grains + bubbles, muffle
```

* **Events are sequence counters.** The game thread writes an event's arguments, then bumps its counter
  (`DiveSeq`, `SurfaceSeq`, `KickSeq`, `ExhaleSeq`). The DSP compares each counter with the last value
  it saw. There is no queue and no allocation.
* **Nothing writes back to the pawn.** Movement, breath, animation and gameplay are untouched.
* **Headless safe.** `CanPlayWaterAudio` returns false, so no component is created, when any of these
  holds: not a game world, a dedicated server, `!FApp::CanEverRender()` (`-nullrhi`),
  `!FApp::CanEverRenderAudio()` (`-nosound`), no audio device, or `snorkeler.WaterAudio 0` at spawn.

## Two kinds of voice

| | Local (the listening player's pawn) | Remote (bots, water referees) |
|---|---|---|
| Created | `!bAiPawn && !bReferee` in `BeginPlay` | every other pawn |
| Voice | 1 stereo, non-spatialised, always running | 1 mono, spatialised, **started only for an event** |
| Sounds | everything below | dive splash + bubble burst, surfacing wash + snorkel blast + drips |
| Muffle | the player's own camera blend, updated continuously | the listener's camera state when the event fires |
| Cost bound | 1 voice | `RemoteMaxDistance` 2500 cm cull, `RemoteMaxVoices` 3 world-wide, stops `RemoteTailSeconds` 2 s after its last event |

## Building blocks

* **Grains** (14 voices): white noise through a Simper state-variable filter (LP/BP/HP), with an
  exponential cutoff sweep, attack/hold/exponential-release envelope, optional delay and optional
  "sputter" (random gating).
* **Bubbles** (28 voices): Minnaert bubbles. Each is a magic-circle sine with an exponential pitch rise
  and van den Doel damping `d = 0.043 f + 0.0014 f^1.5` (slowed 30%).
* **Streams** (6): stochastic bubble emitters with a decaying rate.
* **Buses**:
  * **Water**: bubbles, kicks, plunge rush and the hush. At the surface they play at 30%.
  * **Air**: laps, surface kick slaps, breathing, the dive's air-side splash. They pass through a
    2-pole low-pass that moves from 16 kHz down to 420 Hz as the ears go under.
  * **Direct**: surfacing wash, blast, drips. Never muffled.

## The sounds

### 1. Surfacing (`Underwater -> Surface`)

| Layer | Synthesis |
|---|---|
| Break-through rush | LP noise with the cutoff **opening 450 Hz -> 7 kHz over 0.3 s**, so you hear the muffling lift. |
| Water sheeting off | HP noise 1.8-2.6 kHz, 60 ms later. |
| Drips | A 1.6 s stream of high (1.3-3.8 kHz) chirping droplets. |
| **Snorkel-clearing blast** | After at least `SnorkelClearMinSubmerged` (1 s) under, 0.18 s after the break, fuller the longer you were under. Three layers: BP 1.5 kHz "pfff" sputtering at 38 Hz, HP 3.8 kHz spray sputtering at 52 Hz, and a 200 Hz "thup". |
| Gasp | An inhale 0.55 s after the blast. Breathing then restarts. |

### 2. Diving (`Surface -> Underwater`; a deck entry `None -> water` is louder)

| Layer | Synthesis |
|---|---|
| Air-side splash | BP 3.2 -> 1.5 kHz, 120 ms (220 ms for an entry). On the Air bus, so it is swallowed by the muffle as the camera goes under. |
| Plunge rush | LP noise sweeping 2.4 kHz -> 260 Hz over about 0.3-0.45 s. |
| Bubble burst | A 70/s stream decaying at 2.8/s over 0.9 s (1.3 s for an entry), 380-1500 Hz. |
| Snorkel flooding | Local voice only: a glug of big bubbles (22/s, 210-520 Hz). |

A teleport (a move longer than `TeleportDistance` 250 cm in one tick) fires nothing.

### 3. Swimming underwater

* **Hush** (the only continuous sound): two cascaded 70 Hz one-poles of independent noise per ear,
  a gentle 0.07 Hz swell, about **-50 dBFS**, and half that lying still on the bottom. No hiss.
* **Flow**: silent at or below cruising speed. Above it, a low-passed (160-420 Hz) rush that fades in
  with `((speed - 0.75) / 0.85)^2`, reaching about -39 dBFS (bed alone) at a full sprint.
* **Fin-kick whooshes**: one per leg down-stroke, detected as `KickPhase` crossing 0 or pi, so they stay
  locked to the animation. Each is BP noise from about 380 Hz down to 150 Hz, 60 ms attack, 130 ms
  release, alternating left and right. Strength is `KickWeight x (0.45 + 0.55 x min(speed, 1.4))`.
  Sprint strokes add a short, low 600 Hz turbulence layer, and sometimes a fin-tip bubble. If a
  mannequin freezes `KickPhase`, a private accumulator takes over.
* **Stray bubbles**: a small trickle every 5-11 s (more spread out when still).
* **Exhale**: one bubble column per dive, when breath drops below `ExhaleBreathFraction` 0.3, or when
  rising close to the surface after more than 2 s under.

### 4. At the surface

* **No continuous bed.** An occasional small lap against the mask or shoulder every 1.4-3.8 s (up to
  1.8x as often when swimming): BP 320-850 Hz, 12-30 ms attack, 35-80 ms release, with silence between,
  and now and then a quiet droplet.
* **Snorkel breathing** while the snorkel is out: the inhale is BP 1.15 -> 1.4 kHz with a faint
  2.6 kHz tube resonance; the exhale is BP 1.1 -> 0.85 kHz. The period goes from 3.6 s to 2.0 s when
  recovering. In third person it plays at `ThirdPersonBreathingScale` 0.6.
* **Surface kicks**: fewer than half of the strokes make a soft 900 Hz slap, sometimes with a droplet.

## The WAV ambience

* **`S_AmbientUnderwater`** is superseded: it is not played while the procedural voice runs, and is kept
  only as the fallback.
* **`S_AmbientSurface`** (wind, lapping, birds) stays, but while the procedural voice runs:
  * at the surface it plays at `SurfaceAmbienceVolume` 0.8 x `SurfaceAmbienceWaterVoiceScale` 0.2,
    about -35 dBFS, as faint distant air;
  * under water it fades to `SurfaceAmbienceMuffledVolume` **0** through a low-pass closing to
    `SurfaceAmbienceMuffledCutoff` 350 Hz.
* **Without the voice**, the old crossfade applies unchanged.

## Venue ambience

`S_AmbientSurface` is outdoor air: wind and birds. It is right for the OUTDOOR POOL and wrong inside a
hall or beside the sea, so `ASnorkelerVenue` (`docs/venues.md`) swaps the sound on the swimmer's
surface-ambience voice while one of the other venues is chosen:

| Venue | Bed | What is in it |
|---|---|---|
| OUTDOOR POOL | the level's `S_AmbientSurface` | unchanged |
| INDOOR POOL | hall | ventilation rumble (38-150 Hz) and a broader rush of air, a faint 87 Hz fan note, laps and a few far splashes through a 2.8 s reverberation, the gutter's trickle. No voices, whistles, wind or birds. |
| BEACH POOL | shore | four waves in 30 s, each a 3 s swell, a break and a hiss back down the sand, none the same size or gap, over a far roar and a light breeze |

Only the sound changes. The swimmer's own `UpdateAmbience` still sets the volume and the low-pass, so
every venue's bed has the same level at the surface, closes down the same way as the camera goes
under, and is silent on the bottom.

* **No assets.** `SnorkelerVenueAmbienceDsp.h` (plain C++17, no Unreal types) renders each bed once,
  the first time its venue is chosen, into a 30 s stereo loop at 22.05 kHz (2.6 MB as 16-bit).
  `SnorkelerVenueAmbience.cpp` plays it through a `USoundWaveProcedural` that is handed the next half
  second of the loop whenever the mixer runs short.
* **Off the game thread.** The render runs as a background task (93-192 ms on the development PC when idle, 522 ms once while the level was still loading;
  not timed on a phone, where it will be several times longer). The task owns only the loop it
  is filling. `ASnorkelerVenue::RefreshAmbience`, on its 0.5 s timer, looks whether the current
  venue's render has finished and only then wraps it in a sound and swaps; until then the swimmer
  keeps playing what it was playing. So a venue's first visit changes its sound up to about half a
  second after the picture (longer on a slow device), nothing hitches, a venue switched away from
  mid-render simply keeps its finished loop for the next visit, and a destroyed venue actor leaves
  the task nothing to touch.
* **No seam.** Nothing is crossfaded: every noise source is filtered round the loop (one settling pass,
  then the pass that is kept), every slow modulation has a whole number of cycles in 30 s, the fan
  note is snapped to a whole number of cycles, the reverberation is run round the loop the same way,
  and every splash or wave that runs past the end wraps to the start.
* **Level.** Both beds are normalised to the RMS of `S_AmbientSurface` (-21.1 dBFS) and soft-limited
  (linear to 0.5, a tanh shoulder toward 0.9; peaks are 0.52 and 0.76).
* **Where it is heard.** Wherever the level's bed is: with the camera above the water, i.e. third
  person at the surface and on the deck. In the mask view the eye rides 10 cm under the surface, so
  the surface bed is already faded out there and stays so.
* **Off switch.** `snorkeler.VenueAmbience 0` (or `bVenueAmbience` on the venue actor) puts the
  level's bed back in every venue, live. `IndoorAmbienceVolume` / `BeachAmbienceVolume`
  (`Venue|Sound`) scale a bed; they are read when the bed is first rendered.
* **Inert** under `-nullrhi` and `-nosound`, and when the level's bed is missing (the swimmer then
  plays no surface bed at all, and the venue leaves that alone).

Checked without the engine by `python3 tests/test_venue_ambience.py` (loop seam, level against the
outdoor bed, clipping, DC, stereo width, same output on every run, hall steadier and duller than
surf; `--wav DIR` writes both beds to listen to). Checked in the engine by recording the master
output through the non-realtime renderer (`-DeterministicAudio`, which opens no sound device), in
third person at the surface, through a dive, on the bottom and back up:

| | OUTDOOR | INDOOR | BEACH |
|---|---|---|---|
| At the surface, RMS (water voice muted) | -39.8 dBFS | -40.3 dBFS | -40.4 dBFS |
| On the bottom | below -95 dBFS | below -95 dBFS | below -95 dBFS |
| Share of energy above 4 kHz | -15.2 dB | -17.1 dB | -10.3 dB |

With the water voice on the three venues measure -38.7 / -39.1 / -39.3 dBFS, and with
`snorkeler.VenueAmbience 0` all three record the outdoor bed's spectrum. The recording ran through
the loop seam in each venue with no gap and no step larger than the signal's own. **Nobody has listened to these beds on a device**: what is known is how they measure,
not how they sound.

## Levels (offline render, 48 kHz, 10 s of each steady state)

"Mix" includes kicks, laps, breathing and trickles. "Bed" mutes every event, so it is only what plays
continuously. Numbers are dBFS RMS; "floor" is the quietest 10% of 50 ms windows.

| State | Before: mix | Before: bed | After: mix | After: floor | After: bed |
|---|---|---|---|---|---|
| Surface, still | -28.6 | -31.7 | **-37.6** | -78 (silence between breaths and laps) | -67 |
| Surface, swimming | -28.0 | -31.2 | **-37.6** | -81 | -61 |
| Underwater, still on bottom | -27.3 | -27.3 | **-49.8** | -53 | -50 |
| Underwater, cruising | -21.5 | -22.0 | **-34.0** | -43 | -44 |
| Underwater, sprint | -17.0 | -17.4 | **-30.9** | -37 | -39 |

The WAV surface bed goes from -23 dBFS (0.8 x -21) to about -35 dBFS, and to silence under water.

## Tunables

`USnorkelerWaterAudioComponent`, all `EditAnywhere`:

* `Audio|Water`: `MasterVolume` 0.9, `BedVolume`, `KickVolume`, `BubbleVolume`, `SplashVolume`,
  `BreathingVolume` (all 1), `ThirdPersonBreathingScale` 0.6.
* `Audio|Water|Triggers`: `KickMinWeight` 0.12, `SnorkelClearMinSubmerged` 1 s, `ExhaleBreathFraction`
  0.3, `TeleportDistance` 250.
* `Audio|Water|Remote`: `RemoteMaxDistance` 2500, `RemoteInnerRadius` 250, `RemoteVolume` 0.8,
  `RemoteMaxVoices` 3, `RemoteTailSeconds` 2.

`ASnorkelerCharacter` (`Audio`): `SurfaceAmbienceVolume` 0.8, `SurfaceAmbienceWaterVoiceScale` 0.2,
`SurfaceAmbienceMuffledVolume` 0, `SurfaceAmbienceMuffledCutoff` 350.

Timbre constants (cutoffs, envelope times, per-layer gains) are literals in `SnorkelerWaterDsp.h`.
Console: `snorkeler.WaterAudio 0|1` mutes or unmutes the local voice live (the WAV surface bed keeps
playing), and stops new remote voices.

## Cost

* **Voices:** the local swimmer uses 1 synth voice plus 1 WAV bed (it was 2 WAV beds). Remote voices
  add at most 3 at once.
* **Audio thread:** the hush and flow noise are 4 one-pole pairs and are skipped entirely at the surface.
  The rest is the active grains (typically 1-4) and bubbles, with control-rate work every 32 frames.
  Offline on the Mac host this renders at **0.12-0.18% of one core** (0.15-0.25% before the rework).
  Estimate about 1% of a phone core.
* **Game thread:** a few getters and atomics per pawn per tick.

## What to listen for on the phone

1. Floating at the surface: near-quiet, with slow snorkel breaths and an occasional soft lap. No wash.
2. Hold DIVE: a splash cut off by a downward roar, a fizz of bubbles and a glug, then almost silence.
3. Swim along the bottom: a soft whoosh per leg stroke in time with the fins. Sprinting adds a gentle
   low rush. Stopping on the bottom is nearly silent.
4. Rise after a few seconds: a bubble column, the sound opening up as you break through, a sputtering
   snorkel blast, drips, a gasp, then breathing.
5. A bot diving or surfacing within about 25 m: a positional splash.
