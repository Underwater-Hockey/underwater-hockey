# Graphics quality settings

Core preset table, persistence, runtime application, console commands (#25), and runtime material quality switches via `MPC_Quality` (#26) — part of #31. Menu UI (#27) and per-device auto-detection (#29) build on this layer.

## Architecture

- **`Source/PoolSnorkeler/UwhGraphicsPreset.h/.cpp`**: plain C++17 (no Unreal headers) holding the Desktop, iOS, and Android preset tables, `Auto` resolution, `Custom` detection, value clamping, and `GameUserSettings.ini` key/value serialization. Unit-tested without Unreal via `python3 tests/test_graphics_preset.py` (`tests/graphics_preset/test_graphics_preset.cpp`, 209 checks, plus a check that iOS/Android `DeviceProfiles.ini` startup `r.MobileContentScaleFactor` lines agree with the table).
- **`Source/PoolSnorkeler/SnorkelerGraphicsSettings.h/.cpp`**: `USnorkelerGraphicsSettings` (`UBlueprintFunctionLibrary`) reading/writing `GGameUserSettingsIni` section `/Script/PoolSnorkeler.SnorkelerGraphicsSettings`, registering `snorkeler.DefaultQuality`, applying console variables, scaling pawn LOD/skinning, toggling the sun's caustic light function, and hiding/restoring minimal scenery.
- **PC display settings**: window mode, resolution, and VSync remain owned by `UGameUserSettings` (one owner per value).
- **Headless / sim-harness guard**: `USnorkelerGraphicsSettings::ShouldApplyGraphics()` (cached once per process) returns `false` on dedicated servers, under `-nullrhi` (`!FApp::CanEverRender()`), and whenever `-SimSpec=` is on the command line. Nothing is applied in headless sims.
- **Pre-write CVar snapshot & PIE cleanup**: Before our first write to any CVar, we capture its value and `SetBy` priority. Returning to PC `Auto` or ending Play In Editor (`FWorldDelegates::OnWorldCleanup` for `EWorldType::PIE`) restores every CVar still owned by `ECVF_SetByGameOverride` via `ClearFlags(ECVF_SetByMask)` + `Set(SavedValue, SavedSetBy)` — Shipping-safe (does not rely on `IConsoleVariable::Unset()` / CVar history, and re-runs `sg.*` scalability callbacks) — and resets detail/scenery/sun state so the editor viewport and Scalability menu keep working after PIE ends.

## Console variable SetBy priority (UE 5.8)

From `Engine/Source/Runtime/Core/Public/HAL/IConsoleManager.h` (`EConsoleVariableFlags`, sorted weak to strong):

1. `ECVF_SetByConstructor` (`0x00000000`)
2. `ECVF_SetByScalability` (`0x02000000`) — `Scalability.ini` groups
3. `ECVF_SetByGameSetting` (`0x03000000`) — engine `UGameUserSettings`
4. `ECVF_SetByProjectSetting` (`0x04000000`)
5. `ECVF_SetBySystemSettingsIni` (`0x05000000`) — `[SystemSettings]` / `[ConsoleVariables]`
6. `ECVF_SetByPluginLowPriority` (`0x06000000`)
7. `ECVF_SetByDeviceProfile` (`0x07000000`) — `DeviceProfiles.ini` / `-dpcvars`
8. `ECVF_SetByPluginHighPriority` (`0x08000000`)
9. **`ECVF_SetByGameOverride` (`0x09000000`)** — **used by `USnorkelerGraphicsSettings`**
10. `ECVF_SetByConsoleVariablesIni` (`0x0A000000`)
11. `ECVF_SetByHotfix` (`0x0B000000`)
12. `ECVF_SetByPreview` (`0x0C000000`)
13. `ECVF_SetByCommandline` (`0x0D000000`)
14. `ECVF_SetByCode` (`0x0E000000`)
15. `ECVF_SetByTemp` (`0x0F000000`)
16. `ECVF_SetByConsole` (`0x10000000`) — interactive console & `-ExecCmds`

Using `ECVF_SetByGameSetting` (`0x03`) would silently fail against any device profile (`0x07`) or `[SystemSettings]` (`0x05`) line. `USnorkelerGraphicsSettings` therefore applies every CVar with **`ECVF_SetByGameOverride` (`0x09`)**.

**Verified in UE 5.8 (`-game -RenderOffScreen -dpcvars="sg.ShadowQuality=2,r.ScreenPercentage=88"`):**
- `Graphics low` overrode `-dpcvars` (`DeviceProfile`): `sg.ShadowQuality=0(GameOverride)`, `r.ScreenPercentage=67(GameOverride)`.
- Entering `sg.ShadowQuality 3` in the console set `sg.ShadowQuality=3(Console)`, and a subsequent `Graphics low` preserved `sg.ShadowQuality=3(Console)` while still updating the other CVars (`GameOverride`).

## Preset table

| Setting | Low | Medium | High | Ultra (PC only) |
| --- | --- | --- | --- | --- |
| Render scale, phone (`r.MobileContentScaleFactor`) | `1.0` | `1.5` | `2.0` iOS / `0` (native) Android | n/a |
| Render scale, PC (`r.ScreenPercentage`) | `67%` | `83%` | `100%` | `100%` |
| Frame cap (`t.MaxFPS`) | `30` | `60` | `60` | `0` (display rate) |
| `sg.ShadowQuality` | `0` | `1` | `2` | `3` |
| `sg.GlobalIlluminationQuality` / `sg.ReflectionQuality` (PC) | `0` | `1` | `2` | `3` |
| `sg.PostProcessQuality` (never `< 1`) | `1` | `1` | `2` | `3` |
| `sg.AntiAliasingQuality` | `0` | `1` | `2` | `3` |
| Volumetric fog (PC, `r.VolumetricFog`) | `0` (off) | `0` (off) | `1` (on) | `1` (on) |
| Water (`Water`, `MPC_Quality.WaterQuality`) | `simple` | `simple` phone / `full` PC | `full` | `full` |
| Underwater light shafts (PC, `MPC_Quality.LightShaftSamples`) | `0` | `8` | `16` | `16` |
| Caustic light function (PC, sun `LightFunctionMaterial`) | `off` | `on` | `on` | `on` |
| Pawn detail distance & skinning-Hz multiplier | `0.5x` | `0.75x` | `1.0x` | `1.5x` |
| Scenery (`Scenery`) | `minimal` | `full` | `full` | `full` |

On phones, the additional scalability groups moved out of `Config/IOS/IOSDeviceProfiles.ini` and `Config/Android/AndroidDeviceProfiles.ini` stay in the phone preset columns: `r.ScreenPercentage=100`, `sg.GlobalIlluminationQuality=0`, `sg.ReflectionQuality=0`, `sg.ViewDistanceQuality=2`, `sg.TextureQuality=2`, `sg.FoliageQuality=0`, `sg.EffectsQuality=1/1/2`, `sg.ShadingQuality=1/1/2`. `Ultra` is not offered on phones (requests clamp to `High`).

## Default behaviour & differences vs. previous device profiles

- **PC (no saved setting, `snorkeler.DefaultQuality=-1`)**: **`Auto` is a passthrough** — it leaves all console variables (including `sg.ResolutionQuality=0` / `r.ScreenPercentage=0` so Unreal's `FStaticResolutionFractionHeuristic` picks scale from window size, plus any `sg.*` already in `GameUserSettings.ini`), the sun light function, and the `1.0x` pawn detail multiplier untouched, matching `main` identically at every resolution (verified at `1280×720` and `3840×2160`). Switching to a preset (e.g. `Graphics low`) and then back to `Graphics auto` restores every previously snapshotted CVar (value and original `SetBy`), the sun light function, `1.0x` detail distance, and full scenery.
- **Phone startup scale (no live resize on first launch, #28)**: Each active phone device profile keeps a startup `+CVars=r.MobileContentScaleFactor=...` matching its `snorkeler.DefaultQuality` preset (`IOS`: `1.5`, `Android`: `1.5`, `Android_Low`: `1.0`), enforced by `tests/test_graphics_preset.py`.
- **Android (`[Android DeviceProfile]`: `snorkeler.DefaultQuality=1`, Medium)**: every CVar matches the previous `[Android DeviceProfile]` (`r.MobileContentScaleFactor=1.5`, `t.MaxFPS=60`, `sg.ShadowQuality=1`, `sg.AntiAliasingQuality=1`, `sg.PostProcessQuality=1`, etc.). Only `PawnDetailMultiplier` changes (`1.0x` → `0.75x`, per table).
- **Android Low (`[Android_Low DeviceProfile]`: `snorkeler.DefaultQuality=0`, Low)**: `r.MobileContentScaleFactor=1.0`, `t.MaxFPS=30`, `sg.ShadowQuality=0`, `sg.PostProcessQuality=1` match the previous profile; per the table, `sg.AntiAliasingQuality` drops `1` → `0`, `PawnDetailMultiplier` drops `1.0x` → `0.5x`, and `Scenery` switches `Full` → `Minimal`.
- **iOS (`[IOS DeviceProfile]`: `snorkeler.DefaultQuality=1`, Medium)**: every `sg.*` group matches the previous `[IOS DeviceProfile]`; per the table, `r.MobileContentScaleFactor` changes `2.0` → `1.5` (`2.0` is now `High`), `t.MaxFPS` is set to `60`, and `PawnDetailMultiplier` changes `1.0x` → `0.75x`.
- **Android Emulator (`[Android_Emulator DeviceProfile]`)**: `r.Vulkan.UseChunkedPSOCache=0` and `r.SkyLight.RealTimeReflectionCapture=0` are preserved untouched; `r.RHIThread.Enable` is never added to any profile.

## Runtime material switches (`MPC_Quality`, #26)

`Scripts/build_level.py` builds `/Game/Pool/Materials/MPC_Quality` with full-quality defaults (`WaterQuality = 1.0`, `LightShaftSamples = 16.0`) so the editor, untouched PC `Auto`, and `-SimSpec=` runs stay identical to `main`. `USnorkelerGraphicsSettings` soft-loads `MPC_Quality` once; if the asset is missing, it logs a single warning (never per frame) and leaves materials at their compiled defaults. Before the first write in a world, the prior `MPC_Quality` values are snapshotted and restored on returning to PC `Auto` or ending PIE (`FWorldDelegates::OnWorldCleanup`).

- **`PP_Underwater` (`LightShaftSamples`: `0` / `8` / `16`)**: `_UW_SHAFT_HLSL` reads `MPC_Quality.LightShaftSamples` on the desktop branch (`mobile_switch` still compiles shafts out on ES3.1). At `0`, `[branch] if (N <= 0) return float3(0,0,0);` skips the entire loop and all texture reads. At `8` and `16`, the midpoint integral divides by `N` so overall brightness matches (`< 0.12%` mean RGB delta) without banding.
- **`M_Water` (`WaterQuality`: `0` Simple / `1` Full)**: Uniform `[branch]` on the **front face only**; the underside Snell's window and TIR floor mirror are identical in both modes.
  - **Desktop**: `Full` uses `SceneDepth` Beer-Lambert transmittance plus sun glitter (identical to `main`). `Simple` uses the analytic `MobileWaterDepth` transmittance path (same Schlick Fresnel + Beer-Lambert blend, no pale sheet and no beaded lane lines) and skips sun glitter.
  - **Phones / ES3.1**: `mobile_switch` keeps analytic `MobileWaterDepth` transmittance (no `SceneDepth` resolve pass) and keeps sun glitter active in both `Full` and `Simple`, so the default phone preset (`Medium` / `Simple`) looks identical to `main` with zero runtime branch overhead on mobile. **`Full` and `Simple` are identical on phones for now.**
- **Shader permutations**: `MPC_Quality` is a uniform buffer read (no `StaticSwitchParameter`), adding **0** shader permutations (`M_Water`: `18 -> 18` shaders, `ps_inst 2212 -> 2221`, `ps_tex 7 -> 7`, `samplers 10 -> 10`; `PP_Underwater`: `8 -> 8` shaders, `ps_inst 205 -> 215`, `ps_tex 5 -> 5`, `samplers 3 -> 3`).

## What applies live

- **CVars & scene switches**: `r.ScreenPercentage`, `r.MobileContentScaleFactor`, `t.MaxFPS`, `sg.ShadowQuality`, `sg.GlobalIlluminationQuality`, `sg.ReflectionQuality`, `sg.PostProcessQuality` (hard-floored at `>= 1`), `sg.AntiAliasingQuality`, phone `sg.*` groups, `r.VolumetricFog` (PC), sun `LightFunctionMaterial` for `CausticLightFunction` (PC, cached and restored), `MPC_Quality.WaterQuality` (`M_Water` front face), `MPC_Quality.LightShaftSamples` (`PP_Underwater` desktop light shafts), `PawnDetailMultiplier` (scales `ASnorkelerCharacter::UpdateDetailLod` distances and `UpdateSkinnedBody` Tier 1/2 Hz caps — visual-only), and `Scenery` (`Minimal` hides venue deck kit, outdoor trees/fence/changing block, indoor spectator stand and banners, beach palms/canopies, painted deck markings, and the two table officials, while keeping structural indoor hall walls/floor/roof, beach sand/sea, and the scoreboard table visible; **visibility only — collision is left untouched** so a graphics setting never changes what a player can walk into or what a puck or swimmer can hit; restores every hidden component identically even across venue changes).

## Persistence & console commands

- Ini section: `[/Script/PoolSnorkeler.SnorkelerGraphicsSettings]` in `GameUserSettings.ini`.
- Keys: `Preset` (`auto`, `low`, `medium`, `high`, `ultra`, `custom`) plus only those toggle keys that differ from the active base preset. Unknown or malformed keys are ignored safely; `PostProcessQuality < 1` clamps to `1`.
- Console commands (`ASnorkelerPlayerController`):
  - `Graphics` — log current preset, resolved settings, and active CVar values with their `SetBy` owners.
  - `Graphics low|medium|high|ultra|auto` — switch preset live and save.
  - `GraphicsScale <value>` — override render scale (`0.75` or `75` on PC; `1.5` or `0` native on phones), mark `custom` if differing from preset, save, and apply live.
  - `GraphicsFps <fps>` — override frame cap (`0` = display rate, `30`, `60`, ...), mark `custom` if differing from preset, save, and apply live.

## PC verification measurements (not real-phone numbers)

60 s rendered offscreen 6v6 (`-game -RenderOffScreen -unattended -nosplash -nosound`, same fixed camera across all presets, `stat dumpframe -ms=0` at `t = 30 s`):

| Renderer (PC) | Preset | Frame cap | Wall median (ms) | Wall mean (ms) | RHI draws | RenderViewFamily (ms) |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| Desktop (`1280×720`) | Low | 30 | `33.271` | `33.568` | `732` | `1.507` |
| Desktop (`1280×720`) | Medium | 60 | `16.646` | `16.804` | `870` | `2.508` |
| Desktop (`1280×720`) | High | 60 | `16.662` | `16.878` | `897` | `2.305` |
| Desktop (`1280×720`) | Ultra | 0 (uncapped) | `4.970` | `5.342` | `913` | `2.448` |
| ES3.1 (`1748×804`, PC preview) | Low | 30 | `33.304` | `33.640` | `624` | `1.342` |
| ES3.1 (`1748×804`, PC preview) | Medium | 60 | `16.612` | `16.850` | `679` | `2.604` |
| ES3.1 (`1748×804`, PC preview) | High | 60 | `16.623` | `16.808` | `762` | `1.927` |

## GRAPHICS menu page (#27)

- Opened from the **GRAPHICS** chip on **GAME SETTINGS**, following the **LANGUAGE** page pattern (safe-area `BACK` chip, `0` / `BackSpace` / `Esc` back, `1-5` preset keys on PC, action IDs in the `380+` block).
- Single code path: every control calls `USnorkelerGraphicsSettings` setters (preset, render scale, frame cap, shadows, water, player detail, scenery, Lumen, anti-aliasing, VSync, window mode, resolution).
- **Platform filtering**:
  - **Phones / ES3.1**: shows `AUTO`, `LOW`, `MEDIUM`, `HIGH`, display-supported `FRAME RATE` stops (default never above `60`), `SHADOWS`, `PLAYER DETAIL`, and `SCENERY`. Omits `ULTRA`, `WATER` (`Full` and `Simple` are identical on phones for now), `RENDER SCALE` (live phone resize is untested and tracked under #28), `LUMEN`, `ANTI-ALIASING`, `VSYNC`, `WINDOW MODE`, and `RESOLUTION`.
  - **PC**: shows all five presets (`AUTO`–`ULTRA`), `RENDER SCALE`, `FRAME RATE`, `SHADOWS`, `WATER`, `PLAYER DETAIL`, `SCENERY`, `LUMEN`, `ANTI-ALIASING`, `VSYNC`, `WINDOW MODE`, and `RESOLUTION`.
  - `RERUN BENCHMARK` is omitted here (belongs to #29).
- **PC `AUTO` → `CUSTOM`**: with `AUTO` active, rows display the live values currently in use. Changing any row seeds `CUSTOM` from those active values (`UwhGraphics::SeedCustomFromActive`) instead of jumping to `Ultra`. Values the page does not offer (`sg.* = 4` Cinematic, `r.AntiAliasingMethod` TAA/MSAA, or `r.ScreenPercentage = 0` auto heuristic) are normalized into the page's range (`0..3`, Off/FXAA/TSR, `50..100%`) when entering `CUSTOM`; switching back to `AUTO` restores the original snapshotted values.
- **PC display settings & `sg.*` isolation**: `VSYNC`, `WINDOW MODE`, and `RESOLUTION` go through `UGameUserSettings` (project subclass `USnorkelerGameUserSettings` with `bEnableScalabilitySettings = false`, configured globally in `Config/DefaultEngine.ini`, so mobile `sg.*` values also stay owned by device profiles and `USnorkelerGraphicsSettings::Apply()` rather than `UGameUserSettings`). That keeps `ApplySettings()` from undoing our `ECVF_SetByGameOverride` preset and keeps `SaveSettings()` / `UGameEngine::PreExit()` from writing our active preset back into `[ScalabilityGroups]` (`sg.*`). Resolution changes start a 10-second confirm/revert banner (`DefaultResolutionConfirmSeconds = 10.f`, `KEEP` / `REVERT`): while pending, any `SaveSettings()` (from `VSYNC`, `WINDOW MODE`, or `UGameEngine::PreExit()`) writes the last confirmed resolution and window mode to disk while leaving the live preview untouched; `KEEP` commits and saves what is on screen; `REVERT`, timeout, or exiting without confirming keeps the previous resolution and window mode both live and on disk.
- **Live FPS / frame-time readout**: top-right header readout updated at ~2 Hz (`0.5 s` interval) only while `MenuState.bOpen && MenuState.Page == ESnorkelerMenuPage::Graphics` (zero cost when closed).
- **Localization**: all new labels and values live in `Source/PoolSnorkeler/SnorkelerLocalization.cpp` across all 10 languages.
