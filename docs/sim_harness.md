# High-iteration simulation harness (headless) — design contract

Goal: run many short bot-vs-bot scenarios back to back, as fast as the CPU allows, with **no rendering**,
and get a metrics table out. Rendered / recorded runs (PIE + `claude_recorder`) are only made when
visual feedback is asked for, and they use the *same* scenario setup and the *same* sampler so the
numbers are comparable.

## Pieces

1. **C++ `Source/PoolSnorkeler/SimHarness.h/.cpp`**
   - `USimScenarioLibrary : UBlueprintFunctionLibrary` — static, callable from PIE Python too:
     - `static bool SetupScenario(UObject* WorldContextObject, const FString& SpecJson, FString& OutError)`
       Builds one scenario in the current game world from a run spec (below).
     - `static FString SampleRowJson(UObject* WorldContextObject, float T)`
       One sample row (schema below) as a condensed JSON string.
     - `static FString GetHarnessStatusJson()` — batch progress for the headless process (idle / run index / etc).
   - `USimHarnessSubsystem : UGameInstanceSubsystem` — only active when the command line carries
     `-SimSpec=<path to batch json>`. Sets `FApp::SetUseFixedTimeStep(true)` + `FApp::SetFixedDeltaTime(1/hz)`
     so every engine tick advances exactly `1/hz` s of game time regardless of wall time (no sleeping,
     no frame-rate throttling; `-nullrhi` means nothing is drawn). Ticks with an `FTSTicker` delegate:
     waits for the game world to begin play + the pool actor + the game mode, then for every run in the batch:
     `SetupScenario`, sample every `1/sample_hz` s of *world* time for `seconds` s of world time,
     write `<out>/<run name>.json`, write `<out>/progress.json`; after the last run write `<out>/done.json`
     and `FPlatformMisc::RequestExit(false)`.
   - Small hooks elsewhere:
     - `ASnorkelerCharacter::bSpectator` (UPROPERTY EditAnywhere BlueprintReadWrite, default false):
       `ASnorkelerGameMode::GetTeamPlayers` skips spectators, `ResetPlayerToOwnWall` skips a spectator human.
       The headless human pawn (there is always one in `-game`) is parked as a spectator outside the arena.
     - `UBreathComponent::SetBreathFraction(float)` (BlueprintCallable) — clamps 0..1, clears `bOutOfBreath` when > RecoveredThreshold.
     - `USnorkelerMovementComponent::ResetToBottomAt(const FVector&)` — like `ResetToSurfaceAt` but lands the swimmer
       in `CMOVE_Underwater` with `bDiving = true`, velocity zero, at the given location (Z ~ -260 = floor + capsule half height 40).
   - `PoolSnorkeler.Build.cs` adds `"Json"`, `"JsonUtilities"`.

2. **Python (editor side, `Content/Python/`)**
   - `claude_metrics.py` — pure Python (no `unreal` import): `run_metrics(run_dict) -> dict`, `aggregate(list_of_metric_dicts) -> {metric: (mean, std, n)}`,
     `summary_table(batch) -> markdown`, `compare(batch_a, batch_b) -> markdown`, `load_batch(dir)`. Works in the container too.
   - `claude_sim.py` — `presets`, `batch(...)` (writes the batch spec, optionally builds the DebugGame editor DLL with UBT, launches the headless
     process with `subprocess.Popen`), `status()`, `report(name)`, `compare(a, b)`, `visual(run, ...)` (PIE, recorder on request).
   - `claude_experiments.py` — `run(..., scenario=<run spec dict>)` uses `SetupScenario` instead of its own spawn/ResetMatch, and `_row` uses
     `SampleRowJson` when the class exists (fallback: the old Python sampler).

## Headless process

```
"<Engine>/Binaries/Win64/UnrealEditor-Win64-DebugGame-Cmd.exe" "<proj>/PoolSnorkeler.uproject" /Game/Pool/Maps/PoolLevel
    -game -nullrhi -nosound -unattended -nosplash -NoVerifyGC -log=Sim_<batch>.log -SimSpec="<out>/spec.json"
```
Why DebugGame: the running editor holds `Binaries/Win64/UnrealEditor-PoolSnorkeler.dll` (Development) open, so it cannot be relinked
while the editor is up. The DebugGame Editor configuration links the project module to
`UnrealEditor-PoolSnorkeler-Win64-DebugGame.dll` (engine modules stay the shipped Development ones), which UBT can rebuild at any time:
```
"<Engine>/Build/BatchFiles/Build.bat" PoolSnorkelerEditor Win64 DebugGame -Project="<uproject>" -WaitMutex -NoHotReload
```
Live Coding only patches the running editor's memory; the headless process always loads what is on disk, so the DebugGame build
is the way a code change reaches the sim. (The editor's own DLL still needs `live_coding_compile` / `rebuild_full` for PIE visuals.)

## Batch spec (`spec.json`)

```json
{
  "batch": "kickoff_ab",
  "out": "C:/.../Saved/Experiments/sim/kickoff_ab",
  "hz": 30,                 // fixed engine tick rate (game seconds per tick = 1/hz)
  "sample_hz": 10,          // sampler rate in world time
  "warmup": 1.0,            // world seconds after begin play before the first setup
  "runs": [ <run spec>, ... ]
}
```

## Run spec (one scenario; also what `SetupScenario` takes)

```json
{
  "name": "kickoff_33_r0",
  "seed": 1001,                                   // FMath::RandInit + SRandInit + skills stream
  "seconds": 90,                                  // sampling length (headless only); with stop_score set it is the safety cap
  "stop_score": 5,                                // optional: end the run as soon as either side has this many goals (a game to 5)
  "formations": {"White": "3-3", "Black": "2-3-1"},
  "bots": [                                       // spawn order = index used by place/carrier
    {"team": "White", "y": 700, "skills": null},  // null / missing = FSnorkelerSkills::MakeRandom(seeded stream, "Bot-White-1")
    {"team": "Black", "y": 700, "skills": {"Name": "Fast", "SwimSpeed": 170, "LungCapacitySeconds": 30}}   // UPROPERTY names, partial ok
  ],
  "puck": [2500, 1250],                           // optional; after ResetMatch, re-spot the puck here (Z = rest)
  "carrier": 3,                                   // optional bot index; puck handed to that bot via APuckActor::TransferTo (bot is placed at the bottom first)
  "place": [                                      // optional per-bot overrides applied after ResetMatch
    {"bot": 3, "x": 1500, "y": 600, "z": -260, "yaw": 180, "breath": 0.4, "down": true}
  ],
  "human": "spectator",                           // "spectator" (default): bSpectator = true, hidden, parked at (600, 1250) surface. "keep": untouched.
                                                  // "camera": the CAMERA RIG setup (docs/camera_rig.md): swimmer parked, the belt rig possessed and put in AUTO; rows gain a "rig" block.
  "referees": 3                                   // optional, 0..3 (default 3): water referees spawned BEFORE the players (docs/referees.md)
}
```
Setup order: `GM->bSpawnOpponent=false; GM->RemoveAllBots(); formations; seed; human (before the bots, so the roster the AI deals positions from never contains it); spawn bots (SpawnBot(team, y, skills)); GM->ResetMatch();
refill every breath to 1; puck; place (down -> ResetToBottomAt, else ResetToSurfaceAt; yaw via SetActorRotation + controller SetControlRotation;
breath); carrier (TransferTo); every AI controller ResetAiState()`.

## Sample row (identical from C++ and the old Python sampler)

```json
{"t": 12.3, "phase": "Playing", "puck": [x, y, z], "carrier": "<pawn n or ''>", "motion": <EPuckMotion int>, "score": [white, black],
 "pawns": [{"n": "Bot-White-1", "team": "WHITE", "ai": true, "x": .., "y": .., "z": .., "swim": <ESwimState int: 1 surface, 2 underwater>,
            "breath": 0.83, "speed": 120, "carry": 0, "state": "ChasePuck", "detail": "ChasePuck(claim)", "pos": "LF", "blade": 312.4},
           {"n": "Ref-2", "team": "REF", "ai": true, ..., "state": "Cover", "detail": "Cover(hold)", "pos": "East", ...}]}
```
`n` = `Skills.Name` when non-empty else the actor name. Spectators are not listed. `phase` is the match phase name
(`Playing` / `GoalSignal` / `PuckReturn` / `Ready`, docs/referees.md); referees are listed with `"team": "REF"` and their role
as `pos`. Rows written before the referee work have neither (`claude_metrics` reads a missing phase as `Playing`).

## Run output file `<out>/<run name>.json`

```json
{"name": "...", "spec": <run spec>, "bots": [{"team": "White", "y": 700, "skills": {<full FSnorkelerSkills as JSON>}}],
 "formations": {...}, "hz": 30, "sample_hz": 10, "sim_seconds": 90.0, "wall_seconds": 6.2, "rows": [ <row>, ... ]}
```
`progress.json`: `{"batch": .., "total": N, "done": k, "current": "<name>", "wall_seconds": .., "sim_seconds": ..}`;
`done.json`: same plus `"ok": true` and `"runs": [{"name", "sim_seconds", "wall_seconds", "rows"}]`.

## Implementation notes (C++ side, `Source/PoolSnorkeler/SimHarness.*`)

Things the Python half needs to know that the contract above leaves open, and the few places the C++ deviates:

- **Python signature.** `ok, err = unreal.SimScenarioLibrary.setup_scenario(world_context_actor, json_text)` (the `OutError` out-param
  comes back in the tuple). `unreal.SimScenarioLibrary.sample_row_json(actor, t)` and `unreal.SimScenarioLibrary.get_harness_status_json()`.
  `get_harness_status_json()` returns `{"active", "phase": idle|waiting|warmup|running|done|error, "batch", "total", "done", "current",
  "run_t", "wall_seconds", "sim_seconds", "error"}`; `active` is false in an editor session.
- **Row `n` / `carrier` are `Skills.Name`** (falling back to the actor name), per the contract - the old Python `_row` used `get_name()`
  for both, so the Python sampler should switch to `get_skills().name` to stay identical. `pawns` come in `TActorIterator` order.
- **Number formatting in rows:** x/y/z/speed/score are integers (round half away from zero, vs Python's banker's rounding - a
  difference only at exact .5); `t`/`breath` are written with up to 3 decimals and `puck[2]`/`blade` with 1, trailing zeros trimmed
  (`1.0` -> `1`). Numbers inside the echoed `"spec"` object are written by the engine's JSON writer (`%.17g`, e.g. `0.4` ->
  `0.40000000000000002`); they parse back to the same doubles.
- **Bot indices** (`place[].bot`, `carrier`) are **0-based** positions in `bots` (spawn order). `bots[].team` accepts any spelling
  starting with W / B; `bots[].y` defaults to 1375 (lane 5); default names are `Bot-White-1`, `Bot-Black-1`, ... numbered per team.
- **Skills echo** (`"bots"[].skills` in the run file) is the full `FSnorkelerSkills` with the **UPROPERTY spellings** (`Name`,
  `SwimSpeed`, `SprintMultiplier`, `FlickDistance`, `BumpDistance`, `Reach`, `LungCapacitySeconds`, `AirRecoverySeconds`,
  `ReactionMin`, `ReactionMax`) - `FJsonObjectConverter`'s camelCase output is re-keyed. Spec `skills` objects are matched
  case-insensitively, so either spelling works on input; a `skills` object without a `Name` gets the default bot name.
- **Formations:** a side missing from `"formations"` (or the whole key missing) is reset to `3-3`, so nothing leaks between the runs
  of a batch. The run file's `"formations"` echoes the names actually in force.
- **Seed:** missing `"seed"` means 0 (still applied, so a run is reproducible either way). The AI controllers' own streams are
  seeded from pawn name + spawn time and are only reproducible under the headless fixed step.
- **`place[]`:** missing `x`/`y` keep the bot's current value; a missing `z` is the natural height for the requested depth
  (`down:true` -> floor + 40 = -260, else the float depth -65); `yaw` sets the body and, if the bot has a controller, its control
  rotation; `breath` calls `SetBreathFraction`.
- **Carrier hand-over:** `APuckActor::TransferTo` accepts a puck nobody holds (the "victim" is simply nobody), so no extra helper
  was needed. A carrier with no `place` entry is put on the bottom at `puck.x -/+ 100` (toward its own goal: -100 for White,
  +100 for Black), same Y, Z -260, facing its attack direction; its stick point then lands roughly on the puck, so the first
  samples show almost no puck movement. A carrier explicitly placed at the surface will drop the puck on its first tick
  ("left the bottom") - place it `down`.
- **`"human": "keep"`** leaves the pawn exactly as it is, including a spectator flag from an earlier run in the same batch.
- **`"human": "camera"`** calls `ASnorkelerGameMode::EnterCameraRig()` in the spectator's place and switches the rig's AUTO on after `ResetMatch` (which resets the rig). Each row then carries `"rig": {"x", "vx", "pan", "tilt", "zoom", "fov", "auto", "tracked", "loc": [x, y, z], "aim": [x, y, z]}` (carriage X and belt speed, pan / tilt in degrees, zoom and horizontal FOV, the lens location and its unit aim vector), which is what `Scripts/camera_rig_check.py` scores.
  "spectator" also drops anything the human was carrying before parking it.
- **Headless timing:** the subsystem waits for `HasBegunPlay`, an `ASnorkelerGameMode` and an `AOlympicPoolActor`, then counts
  `warmup` world seconds from that moment. Rows are sampled between world ticks; the first row of a run is at `t = 1/hz` (the
  Python sampler likewise gets its first row one tick after setup), and one world tick passes between a run's last sample and
  the next run's setup. `progress.json` is written at the start and the end of every run (`done` = runs completed;
  `wall_seconds`/`sim_seconds` are totals over completed runs). `done.json`'s `"current"` is `""` on success or the failing run's
  name; `"runs"[].rows` is the row count.
- **Run file names** go through `FPaths::MakeValidFileName(name, '_')`, so keep run names filesystem-safe (letters, digits, `-`, `_`)
  and they are written verbatim.
- **Hooks added:** `ASnorkelerCharacter::bSpectator`, `UBreathComponent::SetBreathFraction(float)` (BlueprintCallable; also
  releases a forced ascend when the new value is above `RecoveredThreshold`), `USnorkelerMovementComponent::ResetToBottomAt(FVector)`
  (BlueprintCallable), and `Json` + `JsonUtilities` in `PoolSnorkeler.Build.cs`. `bSpectator` is a new UPROPERTY, so the editor
  needs a full rebuild (`setup.bat` / `rebuild_full`), not Live Coding.

## Measured (2026-09-12, dev-pc, 8 cores, DebugGame DLL)

- Process boot (map load to `[Sim] world ready`): ~55 s per batch, once. Runs then go back to back with one tick between them.
- Throughput at 30 Hz fixed step, 10 Hz sampling: 6 v 6 kickoff **x19-21 real time** (90 s of play in ~4.5 s), 12-bot corner / wall
  scenarios x20, 3-bot press / handoff **x43-46**. 18 runs / 990 sim s took 47 s of wall time.
- Incremental DebugGame build after editing one .cpp: 8.6 s; full module build 53 s.
- Reproducibility: with the AI RNG seeded off the profile name + `FMath::RandInit(seed)` (and the human parked before the bots spawn,
  so positions are dealt off the same roster), two runs of the same spec are bit-identical for the first ~5 s (kickoff: 50 of 301 rows,
  corner: 14 rows) and then diverge on floating-point noise from the engine's parallel ticks. Treat runs as samples: use `repeats`
  and `compare()`'s standard-error flags rather than a single seed.
- Headless numbers line up with the earlier PIE (dilation 0.2) 6 v 6 measurements: 3-3 kickoff 4.0-4.1 down per side, 2.1-2.2 bots
  inside 2.5 m of the puck, 3+ stacked 35-43 %, puck inside 150 cm of a wall 14-19 %, 6-7 handoffs / 11 steals / 90 s.

## Usage recipe for a feature

1. Edit the C++ (or a tunable default) → `S.batch('feature_x', runs=..., repeats=5, seed=<same as the baseline>, build=True)`.
2. `S.status()` until `done`, then `S.compare('baseline', 'feature_x')` — `**` marks a delta beyond two standard errors.
3. Only when the numbers need eyes: `S.visual(<run spec>, seconds=30, dilation=0.1)` in PIE for an overhead clip (frames in
   `Saved/Screenshots/WindowsEditor/`, samples + metrics from the same sampler), after `live_coding_compile` so the editor DLL matches.
