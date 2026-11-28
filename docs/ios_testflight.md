# Shipping Underwater Hockey to iOS / TestFlight

An honest assessment of what it takes to get this UE 5.8.2 C++ project onto an iPhone via
TestFlight. Written against the code as it stands (`Source/PoolSnorkeler/*`, 13,974 lines across
13 .cpp / 13 .h), `PoolSnorkeler.uproject`, `Config/Default{Engine,Game,Input}.ini` and
`Scripts/build_level.py`.

Nothing in this document has been applied to the project. It is a plan, not a changelog.

---

## 1. TL;DR — go / no-go per blocker

| # | Blocker | Verdict | Why |
|---|---|---|---|
| 1 | **A Mac is required** | **GO, but mandatory purchase/rental** | arm64 clang compile, `codesign`, and App Store Connect upload are all macOS-only. A C++ project cannot be signed or uploaded from Windows. Remote Build moves the *compile* to a Mac over SSH; it does not remove the Mac. |
| 2 | **Apple Developer Program** | **GO** | $99/yr, mandatory for TestFlight. No free path. |
| 3 | **Xcode 26.1.1 / macOS Sequoia 15.x** | **GO** | Exactly what UE 5.8 requires. Minimum device OS is iOS 17. |
| 4 | **No platform-specific code in the module** | **GO — clean** | Zero `#if PLATFORM_*`, zero `#if WITH_EDITOR`, zero Windows-only includes across all 26 source files. Every include is portable engine API. This is the single best thing about the port. |
| 5 | **7 plugins in the .uproject; 6 must be editor-denied** | **GO — config only, ~1 hour** | Only `ModelingToolsEditorMode` has `TargetAllowList: ["Editor"]`. `PythonScriptPlugin`, `EditorScriptingUtilities`, `ModelContextProtocol`, `AllToolsets`, `ToolsetRegistry` would otherwise cook into the .ipa. `Water` is enabled but unused (`USE_WATER_PLUGIN = False`) and should be disabled outright. |
| 6 | **Lumen / Nanite / VSM / distance fields in DefaultEngine.ini** | **GO — config only** | Nanite is "current console and desktop platforms … DirectX 12 with Shader Model 6" ([Nanite docs](https://dev.epicgames.com/documentation/en-us/unreal-engine/nanite-virtualized-geometry-in-unreal-engine)); Lumen is "designed for next-generation consoles". Neither runs on Metal mobile. They are silently ignored at runtime but cost cook time, shader permutations and mesh-distance-field memory. Turn them off in an iOS-specific ini. |
| 7 | **~1,200 static-mesh components across 16 pawns → draw calls** | **NO-GO at 12 bots without work** | 72 `UStaticMeshComponent`s per pawn × 16 pawns ≈ **1,150–1,200 draw calls from pawns alone**, plus a shadow-depth pass. Epic's mobile budget is **≤700 draw calls per view**, "less than 500 on lower-end hardware". This is the #1 engineering item. Fix: batch to ISM/HISM per (mesh × material), or swap to a real skeletal mesh. |
| 8 | **~258k triangles from pawns** | **CAUTION** | Engine `Sphere` is the expensive primitive: 12 spheres/pawn ≈ 11.5k of the ~16.2k tris/pawn. Epic's budget is ≤500k tris/view and the pool + court are on top. Replacing spheres with a low-poly variant is a cheap 3× win. |
| 9 | **Full-screen translucent water material + DepthFade** | **CAUTION — needs a mobile variant** | A two-sided translucent plane that covers the whole screen whenever the camera is underwater is worst-case overdraw on a tiler. Two `DepthFade` nodes need a readable scene depth. Budget a simplified `M_Water_Mobile`. |
| 10 | **`PP_Underwater` post-process blendable on both cameras** | **GO with care** | `build_level.py`'s `set_blendable_location(mat, want_after_tonemap=True)` already puts it *After Tonemapping*, the cheapest mobile-compatible slot. Requires `r.MobileHDR=1`, which in turn rules out MSAA. |
| 11 | **No touch UI whatsoever** | **NO-GO — must be built** | `DefaultInput.ini` has `bAlwaysShowTouchInterface=False`, no `DefaultTouchInterface` key, `bUseMouseForTouch=False`, `bEnableGestureRecognizer=False`. Zero `EKeys::Touch*` references in the source. Seven Enhanced Input actions are built at runtime for keyboard/mouse/gamepad only. This is the #2 engineering item. |
| 12 | **Canvas HUD scaling / safe area** | **CAUTION — half a day** | `ASnorkelerHUD` scales only the breath bar by `clamp(min(ClipX/1280, ClipY/720), 0.5, 4)`. Score, goal banner and `FLICK` marker use fixed scales, so they render ~half relative size on a 2556×1179 phone. Nothing accounts for the Dynamic Island or home indicator. |
| 13 | **`SimHarness` headless subsystem** | **GO — harmless, optionally excluded** | Inert without `-SimSpec=` on the command line (`SimHarness.cpp:767`), which iOS will never supply. It costs the `Json`/`JsonUtilities` deps in the shipping binary and ~1,105 lines of dead code. Wrap in `#if !UE_BUILD_SHIPPING` if you care; otherwise ignore. |
| 14 | **`-nullrhi` sim harness relevance** | **N/A** | The whole headless-sim loop (`claude_sim.py`, DebugGame editor DLL, `-nullrhi -nosound`) is a Windows-side development tool. It has no bearing on the iOS build and nothing about it needs to ship. Keep using it on the PC. |
| 15 | **Save data** | **GO** | The game itself saves nothing (no `USaveGame`). The Ref Desk (`docs/tournament_manager.md`) writes plain-text files under `Saved/RefDesk` with `FFileHelper` (tournament, match logs, reports). On iOS that is the app's Documents folder, which `bSupportsFilesApp` / `bSupportsITunesFileSharing` now expose in the Files app so reports can be shared. |
| 16 | **Content footprint** | **GO — tiny** | 21 `.uasset`/`.umap` files, 9 raw source assets (7 PNGs, 2 WAVs). The .ipa will be dominated by the engine binary, not content. Expect roughly 150–300 MB. |
| 17 | **Console commands in Shipping** | **CAUTION** | `AddBot`, `SetFormation`, `ResetMatch`, `ToggleCameraView`, `AddReferee`, `RemoveBots` are `UFUNCTION(Exec)`. The console is compiled out of Shipping. Ship **Development** to TestFlight while iterating — and note `DefaultInput.ini` already has `bShowConsoleOnFourFingerTap=True`, so a four-finger tap gives you the console on device. |

**Overall verdict: shippable, not trivially.** There is no architectural blocker — no Windows lock-in,
no middleware, a clean portable C++ module and a procedurally-built level. The work is real but
bounded: roughly **22–38 working days** (5–8 weeks, one person), of which the first playable-on-device
milestone is about a week. The two items that actually cost time are the **draw-call batching of the
procedural body** and the **touch control scheme** — everything else is configuration, signing
paperwork and tuning.

---

## 2. Hard prerequisites

### Mandatory

| Item | Cost | Notes |
|---|---|---|
| **Apple Developer Program** | **$99/yr** | Non-negotiable for TestFlight. Individual enrolment usually clears in 24–48 h; organisation enrolment (needs a D-U-N-S number) can take 1–2 weeks. Enrol as **Individual** unless you need a company name on the listing. |
| **A Mac** | **$599+ (Mac mini M4) or ~$25–80/mo rented** | Unavoidable. See below. |
| **Xcode 26.1.1** | free | UE 5.8's stated requirement. Not "26.x" — Epic names 26.1.1 specifically. |
| **macOS Sequoia 15.x** | free | UE 5.8's stated requirement. |
| **An iOS 17+ device** | you presumably have one | UE 5.8's minimum is iOS/iPadOS/tvOS 17. A8/A8X devices (iPad Air 2, iPad mini 4) are explicitly **not supported**. |
| **UE 5.8.2 with the iOS target platform installed** | free | Epic Games Launcher → UE 5.8.2 → Options → **Target Platforms → iOS**. Without this the Windows side has no iOS toolchain at all. |
| **iTunes on Windows** (if using Remote Build) | free | Epic's Remote Build doc explicitly requires it — "to ensure you have the necessary binaries for iOS projects", from Apple's site rather than the Microsoft Store. |

### Where the Mac is genuinely unavoidable

Three separate things need macOS, and Remote Build only solves the first:

1. **Compiling arm64 C++.** This project has a C++ Runtime module, so there is no
   "Blueprint-only, package directly from Windows" escape hatch. Epic's signing doc is explicit:
   Blueprint-only projects can package from Windows without signing; C++ projects need the full
   signing/provisioning process or the remote build. Remote Build ships the source to a Mac over
   SSH/rsync and compiles there.
2. **Code signing.** `codesign` is macOS-only. Epic's Remote Build doc: the Mac "must have your iOS
   Developer Certificates installed to the System Keychain, and you must set up your Provisioning
   Profile." The certificate lives in the Mac's keychain; there is no Windows equivalent.
3. **Uploading to App Store Connect.** Apple's supported uploaders — the Transporter app and
   `xcrun altool` / `notarytool` — are macOS-only. Third-party Windows uploaders exist; they are
   unsupported, they want your Apple credentials, and I would not put a signing identity through
   one. Treat the upload as a Mac step.

**Recommendation:** buy a Mac mini (M4, 16 GB, ~$599). You will be round-tripping builds constantly
during the touch-input and performance work, and a rented cloud Mac at $30–80/month pays for a
Mac mini inside a year while being slower to iterate on. If you would rather not buy: MacStadium /
MacinCloud with a persistent volume. GitHub-hosted macOS runners are impractical here — a UE install
is ~100 GB and gets wiped between jobs.

### Two viable topologies

**(A) Windows-primary + Remote Build Mac** — you keep working in the editor on your Windows PC; UBT SSHes to
the Mac to compile and sign. Configured in **Project Settings → Platforms → iOS → Build**:
`Remote Server Name` (Mac hostname or IP), `Remote User Name`, and the **Generate SSH Key** button.
The Mac needs **Remote Login** enabled in System Settings → General → Sharing. Per Epic, "The Mac
does not need to have a copy of your project or Unreal Engine installed" — just Xcode.
*Pro:* one editor, one workflow. *Con:* the slowest, most failure-prone link in the chain; SSH/rsync
breakage is the classic UE-iOS time sink.

**(B) Mac-primary for the port** — install UE 5.8.2 on the Mac, work on the iOS branch there,
keep the Windows PC for the sim harness and desktop builds. *Pro:* everything (build, deploy, profile with
Xcode Instruments and the Metal frame debugger, sign, upload) happens in one place; the Metal GPU
profiler alone justifies it for the water-material work. *Con:* two engine installs, and you'll want
the project in git (it already is).

**I would do (B) for the initial port and (A) for maintenance once it's stable.**

---

## 3. Code and content audit

### 3.1 What is already portable (the good news)

- **Zero platform conditionals.** `grep -rn "PLATFORM_\|#if WITH_EDITOR\|WITH_EDITORONLY_DATA\|UE_BUILD_SHIPPING"` across all 26 source files returns **nothing**. No Windows API, no DX-specific code.
- **All 95 unique includes are portable engine headers.** No `Windows/`, no `HAL/Windows*`.
- **`Build.cs` dependencies are all cross-platform:** `Core`, `CoreUObject`, `Engine`, `InputCore`, `EnhancedInput`, `AssetRegistry`, `AIModule`, `Json`, `JsonUtilities`. `PrivateDependencyModuleNames` is empty. Nothing to change.
- **Both `.Target.cs` files are default** (`BuildSettingsVersion.Latest`, `EngineIncludeOrderVersion.Latest`). No target changes needed for iOS.
- **The pool already uses instanced rendering.** `AOlympicPoolActor` builds the entire pool through **24 `UInstancedStaticMeshComponent`s** (`MakeISM` at `OlympicPoolActor.cpp:135`) — floor, walls, coping, deck, grates, lane markings, 5 colours of rope float, cable, hooks, blocks, touchpads. The whole 50 m pool is ~24 draw calls. This is exactly right for mobile and needs no work.
- **Soft asset references with graceful fallbacks everywhere**, per the house convention. No hard-crash on a missing asset.
- **Tiny content footprint:** 21 `.uasset`/`.umap`, 9 raw assets.

### 3.2 `.uproject` plugins — 7 entries, 6 need denying

```
ModelingToolsEditorMode   TargetAllowList: ["Editor"]   ✓ already correct
Water                     Enabled: true                  ✗ UNUSED — disable entirely
PythonScriptPlugin        Enabled: true                  ✗ needs ["Editor"]
EditorScriptingUtilities  Enabled: true                  ✗ needs ["Editor"]
ModelContextProtocol      Enabled: true                  ✗ needs ["Editor"]
AllToolsets               Enabled: true                  ✗ needs ["Editor"]
ToolsetRegistry           Enabled: true                  ✗ needs ["Editor"]
```

Why each matters:

- **`PythonScriptPlugin`** is a *runtime-capable* plugin. Left enabled, it embeds CPython in the
  .ipa and, at startup on device, runs `Content/Python/init_unreal.py` → `claude_dev_tools.py`.
  That's dead weight and a crash surface. Also add `Content/Python` to
  **Project Settings → Packaging → Directories to never cook** so the 6 `claude_*.py` files and the
  `__pycache__/` don't ride along.
- **`ModelContextProtocol` / `AllToolsets` / `ToolsetRegistry`** are the Unreal MCP stack that serves
  `http://127.0.0.1:8000/mcp`. A shipped app that opens a listening socket is a review risk and an
  export-compliance question you don't want to answer. Deny them.
- **`Water`** is enabled but `build_level.py` has `USE_WATER_PLUGIN = False`, and CLAUDE.md records
  that the plugin lake "rendered as a torn surface without a landscape". Disabling it removes a large
  cook (water mesh, GPU wave sim, Niagara deps). Also delete the two orphaned lines it left in
  `DefaultEngine.ini`: the `WaterBodyCollision` collision profile and `r.Water.EnableUnderwaterPostProcess=1`.
- **`EditorScriptingUtilities`** is editor-only in practice; mark it explicitly so a future engine
  version doesn't decide otherwise.

The form is:
```json
{ "Name": "PythonScriptPlugin", "Enabled": true, "TargetAllowList": [ "Editor" ] }
```

A plugin change needs a full rebuild — `rebuild_full(force_level=false)` per CLAUDE.md, with the
editor closed.

### 3.3 `DefaultEngine.ini` — what I read, and what has to change

Everything currently in `[/Script/Engine.RendererSettings]`, with the iOS verdict:

| Setting | Current | iOS action |
|---|---|---|
| `r.DynamicGlobalIlluminationMethod` | `1` (Lumen) | `0` (None) in the iOS ini — Lumen does not run on Metal mobile |
| `r.ReflectionMethod` | `1` (Lumen) | `2` (None) |
| `r.Lumen.TraceMeshSDFs` | `1` | `0` |
| `r.GenerateMeshDistanceFields` | `True` | `False` — pure cook cost and runtime memory with Lumen off |
| `r.Shadow.Virtual.Enable` | `1` | `0` — VSMs are not a mobile path |
| `r.Nanite.ProjectEnabled` | `True` | `False` for iOS |
| `r.SkinCache.CompileShaders` | `True` | `False` — the procedural body has no skinning; only matters if you keep the optional mannequin path |
| `r.VolumetricFog` | `True` | `False` — not viable on mobile |
| `r.SupportSkyAtmosphere` | `True` | keep, but measure; `r.SupportSkyAtmosphereAffectsHeightFog=True` should go to `False` |
| `r.AllowStaticLighting` | `False` | keep `False` — the level is fully dynamic, which is the right call for a single sun on mobile forward |
| `r.Substrate` | `False` | correct as-is |
| `r.DefaultFeature.AutoExposure.ExtendDefaultLuminanceRange` | `True` | keep |
| `r.DefaultFeature.LocalExposure.*Scale` | `0.8` / `0.8` | Local Exposure is expensive/unsupported on mobile — neutralise to `1.0` |
| `r.Water.EnableUnderwaterPostProcess` | `1` | **delete** — Water plugin is unused |

`[/Script/HardwareTargeting.HardwareTargetingSettings]` is `TargetedHardwareClass=Desktop`,
`DefaultGraphicsPerformance=Maximum`. Per Epic's mobile setup guide, a mobile project wants
**Target Hardware = Mobile / Scalable**, which also disables Bloom, Separate Translucency, Motion
Blur, Ambient Occlusion and sets Anti-Aliasing to None. Don't flip this globally — it would wreck the
desktop build, which is the primary target. Put the mobile values in **`Config/IOS/IOSEngine.ini`**
instead, which is the whole point of platform-specific ini files.

Things that are **absent and must be written**:

- **No `[/Script/IOSRuntimeSettings.IOSRuntimeSettings]` section at all.** Every iOS setting in §4.1 is new.
- **No `[/Script/UnrealEd.ProjectPackagingSettings]` section.** You get the default map only. The hardcoded `StaticLoadObject` fallback in `ApplyGearMaterials` (`/Engine/BasicShapes/BasicShapeMaterial`) is a *string* load the cooker cannot see — it needs an entry in **Additional Asset Directories to Cook**. The `ConstructorHelpers::FObjectFinder` loads of `/Engine/BasicShapes/{Cube,Cylinder,Sphere}` in `BuildBody()` create real CDO references and *are* cooked automatically.
- **No `r.MobileHDR` setting.** It defaults on, which is what you want (`PP_Underwater` and the colour grading need it) but it means **MSAA is unavailable** — deferred mobile can't do MSAA anyway.
- **`[/Script/AndroidFileServerEditor.AndroidFileServerRuntimeSettings]` is present** and irrelevant; harmless, but delete it while you're in there.

**Audio:** the `AudioSampleRate=48000`, `AudioCallbackBufferFrameSize=1024`, `AudioNumBuffersToEnqueue=1`
block lives under `[/Script/WindowsTargetPlatform.WindowsTargetSettings]` and does **not** apply to
iOS. The iOS equivalents live in `IOSRuntimeSettings`. Set `AudioSampleRate=48000`,
`AudioCallbackBufferFrameSize=1024`, `AudioNumBuffersToEnqueue=2`. The two ambience assets
(`S_AmbientSurface.wav`, `S_AmbientUnderwater.wav`, generated by `gen_assets.py`) will cook to the
iOS default codec (ADPCM/BinkAudio) — verify they're not left as PCM, and mark them **Streaming** if
they're long loops.

### 3.4 The procedural body — the real engineering problem

`ASnorkelerCharacter::BuildBody()` (`SnorkelerCharacter.cpp:585–816`) creates, per pawn:

| Group | Count | Meshes used |
|---|---|---|
| `USceneComponent` joints (`MakeJoint`) | **20** | — |
| `PrimitiveBody` (flesh + suit) | **22** | 13 Cyl, 7 Sphere, 2 Cube |
| `HandMeshes` (both hands) | **26** | 24 Cube, 2 Sphere — 12 left (bare, `Curl 0.28`) + 14 right (gloved + pad + knuckle bar, `Curl 1.00`) |
| `GearMeshes` (mask, lens, strap, snorkel ×3, cap, 2 ear guards) | **9** | 2 Cube, 5 Cyl, 2 Sphere |
| `FinMeshes` (2 pockets + 4 blade segments) | **6** | 2 Cyl, 4 Cube |
| `StickMeshes` (handle, butt, 2 grooves, guard, 4 blade boxes) | **9** | 6 Cube, 2 Cyl, 1 Sphere |
| **Total `UStaticMeshComponent`** | **72** | **38 Cube, 22 Cylinder, 12 Sphere** |

Plus the inherited capsule, skeletal mesh, arrow, `CameraBoom`, `FollowCamera`, `FirstPersonCamera`,
`SurfaceAmbience`, `UnderwaterAmbience`, `Breath` and the movement component:
**≈ 101 components per pawn.**

`ASnorkelerCharacterReferee` adds 5 vest boxes plus a re-built open right hand (~14 parts) on top,
hides the 14 gloved `GloveR_*` parts and carries no stick: **~91 SMCs, ~68 visible.**

At the stated worst case — 12 bots + 3 referees + the human = **16 pawns**:

```
13 player pawns × 72 SMC  =   936
 3 referees    × 91 SMC   =   273
                            -----
                             1,209 static mesh components
+ 16 × ~29 non-SMC components ≈ 464
                            -----
                            ~1,673 components   (matches the ~1,600 estimate)
```

**Draw calls.** Each SMC with one material slot is one draw call in the base pass, and
`MakePart` sets `bCastDynamicShadow = true` on every single one, so each also draws in the shadow
depth pass. Call it **~1,140 base-pass draws from pawns** (sticks are hidden on the deck, visible in
the water) and roughly **double** that including shadows, before the pool's 24 ISM draws, the 78
`StaticMeshActor`s of the UWH court from `build_uwh_court`, the sky, the sun and the water plane.

Epic's number is **≤700 draw calls per view**, and "roughly 700 on a Galaxy Tab S6, and less than
500 on lower-end hardware". **You are 2–4× over budget on pawns alone.** 12 bots will not run.

**Triangles.** Using the standard engine primitives (Cube = 12 tris; `Cylinder` and `Sphere` are the
32-segment shapes at roughly 190 and 960 tris respectively — *measure these, don't trust my numbers*):

```
per pawn ≈ 38×12 + 22×190 + 12×960 = 456 + 4,180 + 11,520 ≈ 16,200 tris
16 pawns                                                  ≈ 259,000 tris
```

Against Epic's ≤500k/view that is survivable but tight — and note **the 12 spheres are 71% of it**.

#### Proposed fixes, cheapest first

1. **Swap the sphere.** Replace `/Engine/BasicShapes/Sphere` with a ~80-triangle icosphere for the
   12 sphere parts (shoulders, elbows, knees, head, chest-top, thenar ×2, snorkel top, cap, stick
   butt). At the scale these render — a 13 cm shoulder ball — nobody will see it.
   **~16,200 → ~5,500 tris/pawn. Half a day. Do this first.**

2. **Batch to ISM/HISM per (mesh × material) — the main fix.** Every part is one of 3 meshes with one
   of a small set of `UMaterialInstanceDynamic`s built in `ApplyGearMaterials` (black suit, lens,
   orange, fin yellow, skin, glove blue, cap tint per bot index, stick colour). A single
   world-level "body batcher" actor holding one ISM per (mesh, material) pair across *all* pawns
   collapses ~1,200 components to roughly **30–40 ISM components ⇒ 30–40 draw calls.**

   The catch: `UpdateBodyAnimation()` moves these every frame, so the batcher must call
   `UpdateInstanceTransform(idx, worldXform, /*bWorldSpace*/ true, /*bMarkDirty*/ false)` for
   ~1,200 instances per frame and `MarkRenderStateDirty()` once per ISM at the end. That is a real
   CPU cost (~1,200 transform writes + a render-state update) but it is *far* cheaper than 1,200
   scene proxies each with its own transform update and culling. Batch the writes, mark dirty once,
   and measure with `stat unit` (`Game` vs `Draw` vs `GPU`).

   Keep the existing `USceneComponent` joint tree — it's cheap, it's where the animation maths lives,
   and you only need the resulting world transforms. Add a per-part cached
   `(ISM*, instanceIndex)` handle so the write is a direct index, not a lookup.

3. **Aggressive per-pawn LOD.** The human and the 2–3 nearest pawns get all 72 parts; everyone else
   gets a reduced set (drop the 26 hand parts and the 9 stick parts beyond ~8 m — at that distance a
   thumb segment is sub-pixel). This alone is a ~50% cut and is trivially reversible.

4. **Shadow casting.** `bCastDynamicShadow = true` on all 72 parts is the default in `MakePart`. On
   mobile, set it `false` for everything except a handful of silhouette parts (torso, head, thighs,
   fins), or drop dynamic shadows on pawns entirely in favour of a cheap blob under each swimmer.
   **This roughly halves the pawn draw cost for about an hour of work.**

5. **The long-term answer** is the one already in CLAUDE.md's *Known gaps*: a real skeletal mesh with
   a swim anim set. That's 1–3 draw calls per pawn and GPU skinning. It's also a much bigger
   content job than this port, so: not for TestFlight.

**Order I'd actually do it: (4) → (1) → (3) → (2).** (4) and (1) are hours and buy you room to test;
(3) buys you a playable 12-bot build; (2) is the proper fix.

Note the referee's hidden-glove trick (`SetVisibility(false); SetHiddenInGame(true)` on 14 parts) —
those components still exist and still tick their transforms. Under a batcher, don't allocate
instances for them at all.

### 3.5 The water material

`build_water_material(tex)` in `Scripts/build_level.py` produces `M_Water`: **translucent, two-sided**,
with a `TwoSidedSign` branch for the underwater (TIR) look, a shaped view falloff
(`graze = 1 - pow(|dot(CameraVectorWS, N)|, ViewFalloff)`), an emissive sky gradient, a sun-glitter
`pow()` term, a panned-normal ripple chain (`RippleStrength` 2.5), and **two `DepthFade` nodes** —
one short, one long (`MurkDistance` 900) folded in as `opacity += (1-opacity) * murk`.

Problems on Metal mobile, in order of severity:

1. **Full-screen translucent overdraw.** Whenever the camera is under the surface the plane covers the
   entire viewport. On a tile-based deferred GPU this is the classic frame killer. Epic: translucent
   materials "should only be used in places where they cover a small part of the screen", and overdraw
   can "double or more" total GPU time.
2. **`DepthFade` needs scene depth in a translucent pass.** It works on mobile but forces a depth
   resolve and is not free. Two of them is two reads.
3. **Instruction count.** The reflection vector, two `pow()`s, the normalize chain and the two-sided
   branch add up. Mobile wants few instructions and ≤5 texture samplers.
4. **`screen_space_reflections=True` on the material is a no-op on mobile** — SSR isn't in the mobile
   forward path. Harmless, but don't expect it to do anything.

**Proposed fix — an `M_Water_Mobile` variant**, selected by a `USE_MOBILE_WATER` flag in
`build_water_material`:
- Drop one `DepthFade` (keep the long murk one, or replace both with a vertex-interpolated
  distance-to-camera approximation, which is a vertex-shader op instead of a depth read).
- Keep the emissive sky gradient and the two-sided branch — they're cheap and they carry the look.
- Drop the sun-glitter `pow(…, GlitterSharpness)` on the low scalability bucket.
- Halve the ripple normal sample count.
- Consider `Unlit` shading with the sky/TIR gradient doing all the work. The surface is already
  mostly emissive by construction; this could be a very large win for very little visual loss.
- Mark it **not two-sided** and instead spawn two single-sided plane meshes if the two-sided cost
  shows up in profiling.

Also: the `graze` maths "assumes the plane is flat, horizontal and unrotated" per CLAUDE.md. That
assumption holds on mobile too — no change needed, just don't add wave displacement later without
a real `TransformVector`.

### 3.6 Post-process

`ConfigureCameraPostProcess` (`SnorkelerCharacter.cpp:1701`) puts, on **both** cameras:
- the `PP_Underwater` weighted blendable (a soft ref, so it cooks),
- `ColorSaturation = (0.85, 0.95, 1.05, 1)`,
- `SceneFringeIntensity = 1.5`,
- `VignetteIntensity = 0.55` (third person) / `FpvVignette` 0.6 (mask view).

Mobile status:
- **Blendable location is already right.** `set_blendable_location(mat, want_after_tonemap=True)` in
  `build_level.py` puts `PP_Underwater` *After Tonemapping* — the cheapest slot and the one that
  works on mobile without a scene-colour resolve. This was a lucky/good call.
- **Colour grading and vignette** ride the mobile tonemapper's combined LUT. Supported, near-free.
- **`SceneFringeIntensity` (chromatic aberration)** is a tonemapper feature requiring `r.MobileHDR=1`.
  It's a per-pixel extra sample; measure it, and be willing to set it to 0 on the low bucket.
- **Everything the mobile preset disables** (Bloom, Separate Translucency, Motion Blur, AO,
  Auto Exposure under Scalable) — this project doesn't lean on any of them, except auto-exposure via
  `ExtendDefaultLuminanceRange`. Test the outdoor pool's exposure with auto-exposure off; you may need
  a fixed manual exposure for mobile.
- `PostProcessBlendWeight` is driven per-frame by `UnderwaterBlendForCamera`. Weight 0 should cost
  nothing; verify the blendable is actually skipped at weight 0 on device rather than being
  evaluated and lerped.

### 3.7 HUD

`ASnorkelerHUD::DrawHUD` is pure `Canvas` (no UMG), which works fine on iOS. Two problems:

1. **Inconsistent scaling.** `SnorkelerHUD.cpp:113` computes
   `UiScale = clamp(min(ClipX/1280, ClipY/720), 0.5, 4)` and passes it **only** to
   `DrawBreathIndicator`. The scoreboard (`ScoreScale`), the skill-profile caption
   (`TextScale * 0.55`), the goal banner (`GoalScale`) and the `FLICK` marker (`FlickScale`) use
   their raw values. On an iPhone 15 Pro in landscape (2556×1179) `UiScale` works out to ~1.64 —
   so the breath bar scales and nothing else does, and the scoreboard renders at ~60% of its
   intended relative size. **Fix: hoist `UiScale` to the top of `DrawHUD` and multiply every scale
   by it.** Half a day, and it improves the desktop build too.

2. **No safe-area handling.** `ScoreTopMargin` is an absolute pixel offset from the top; the breath
   bar is anchored bottom-left. On a notched/Dynamic Island phone in landscape, the score runs under
   the island and the breath bar sits in the home-indicator strip. Use
   `FDisplayMetrics::GetDisplayMetrics().TitleSafePaddingSize` (or
   `FCoreDelegates::OnSafeFrameChangedEvent` / `r.DebugSafeZone.TitleRatio`) and inset the whole HUD.

3. `GEngine->GetLargeFont()` is a bitmap engine font. It'll look coarse at 3× density. Not a blocker
   for TestFlight; a real release wants a proper font asset or UMG.

### 3.8 Input — the second big piece of work

Current state: `BuildInputAssets()` (`SnorkelerCharacter.cpp:1249`) constructs **7 Enhanced Input
actions at runtime** (no .uassets): `IA_Move` (Axis2D), `IA_Look` (Axis2D), `IA_Descend` (Bool),
`IA_Ascend` (Bool), `IA_Sprint` (Bool), `IA_ToggleView` (Bool), `IA_Stick` (Bool). Keys mapped:
WASD + `Mouse2D` + `SpaceBar` + `LeftControl` + `LeftShift` + `Tab` + `LeftMouseButton`, plus
`Gamepad_Left2D` / `Gamepad_Right2D` / face buttons / `Gamepad_LeftShoulder` /
`Gamepad_RightThumbstick` / `Gamepad_RightTrigger`.

**There is no touch input at all.** Zero `EKeys::Touch*` in the source;
`bAlwaysShowTouchInterface=False` and no `DefaultTouchInterface` in `DefaultInput.ini`.

Three semantics make this harder than a stock twin-stick port:
- **Descend and Ascend are *held*, not toggled** (`SetDescendHeld`/`SetAscendHeld`), and releasing
  both means "hover, drift slowly up". A touch scheme must support sustained holds.
- **`IA_Stick` is press/hold/release with a 0.5 s threshold** — short = bump 61 cm, long = flick
  122 cm on a 25 cm arc. This maps beautifully to a single touch button.
- **Sprint is held** (`Input_SprintStart`/`End`), which is a third simultaneous finger you don't have.

#### Options for the plumbing

- **(a) `DefaultTouchInterface` asset** (`/Engine/MobileResources/HUD/DefaultVirtualJoysticks`) —
  the legacy path. It drives *legacy axis mappings*, not Enhanced Input, so you'd need a shim.
  Cheapest to see something on screen, worst fit for this codebase.
- **(b) Custom on-screen controls + `InjectInputVectorForAction`** — build a small Slate/UMG overlay
  and call `UEnhancedInputLocalPlayerSubsystem::InjectInputVectorForAction`. **This is the right
  answer here**, and the pattern is already proven in this project: `claude_recorder.py` drives the
  human pawn with exactly this call (and CLAUDE.md already records the gotcha that
  `inject_input_for_action` does *not* fire `Started`, while `inject_input_vector_for_action` does —
  which matters for the `IA_Stick` press/hold/release chain).
- **(c) Map `EKeys::Touch1..4` directly in the IMC** — works for taps, poor for a virtual stick
  (no thumb-tracking, no deadzone, no visual).

Go with **(b)**, built in C++ in `BuildInputAssets`-adjacent code so it stays asset-free and diffable,
consistent with the house style.

#### Proposed control scheme (landscape)

| Control | Placement | Action | Notes |
|---|---|---|---|
| **Swim / strafe** | Left thumb, floating virtual stick in the lower-left quadrant | `IA_Move` (Axis2D) | Floating origin (stick appears where the thumb lands) beats a fixed one for a game where you're also looking around. Radial deadzone 0.15. |
| **Look** | Right half of the screen, free drag | `IA_Look` (Axis2D) | Feed the per-frame touch delta, scaled. The mouse sensitivity of 0.07 in `DefaultInput.ini` will not translate — expose a new `TouchLookSensitivity` and start around 0.25 deg per point, tunable in-game. |
| **Dive** | Right edge, lower button | `IA_Descend` (hold) | Must support a sustained hold. |
| **Rise** | Right edge, upper button, stacked above Dive | `IA_Ascend` (hold) | The two stacked buttons read naturally as a vertical axis. **Alternative I'd prototype:** a single vertical-only mini-stick — but that needs a new `IA_Vertical` (Axis1D) and small changes to `Input_Descend*`/`Input_Ascend*` to accept an axis instead of a bool. |
| **Sprint** | **No button** — auto-sprint | `IA_Sprint` | Fire `Input_SprintStart` when the move stick exceeds 0.85 magnitude, `Input_SprintEnd` below 0.75 (hysteresis). Draw a "SPRINT" pip on the HUD so it's legible. A fourth simultaneous finger is not realistic on a phone. |
| **Stick (bump / flick / steal)** | Large right-thumb button, above Dive/Rise, nearest the thumb's rest position | `IA_Stick` | Maps 1:1 to the existing press/hold-0.5 s/release semantics. The existing `FLICK` HUD marker already tells the player when the flick is primed — keep it, make it bigger. |
| **Toggle first/third person** | Small icon, top-right, inside the safe area | `IA_ToggleView` | Low-frequency; a small button is fine. Or a two-finger tap. |

Peak simultaneous touches: left stick + look drag + one right-hand button = **3**; occasionally 4
(stick button while diving). iOS handles up to 11, so no hardware issue — but it *is* crowded on a
6.1" phone. **The iPad is the better target for this control scheme**, which is worth knowing before
you build it.

Two smaller things:
- Set `bUseMouseForTouch=False` (already correct) and consider `bEnableGestureRecognizer=True` if you
  want a pinch for camera distance.
- Keep the gamepad mappings. iOS supports MFi/Xbox/PS controllers natively and they already work
  through the existing IMC with zero changes — **a gamepad-connected iPad is your fastest path to a
  playable device build while the touch UI is still being written.** Use that for the first milestone.

### 3.9 Orientation, resolution, misc

- **Landscape only.** `Supports Landscape Left Orientation` + `Supports Landscape Right Orientation`
  on, `Supports Portrait Orientation` and `Supports Upside Down Orientation` off. Third-person action
  in portrait would be miserable.
- **`r.MobileContentScaleFactor`.** Defaults to native. On a 3× iPhone that's 2556×1179 ≈ 3.0 Mpx of
  full-screen translucent water. **Start at `2.0`** and consider dynamic resolution
  (`r.DynamicRes.OperationMode=1` with a floor around 60%).
- **Texture streaming pool.** `r.Streaming.PoolSize` needs an iOS value — the desktop default is far
  too generous. With 7 source textures this project will be fine at 256–512 MB, but set it explicitly
  and watch for "Texture streaming pool over budget" spam.
- **Frame Rate Lock.** `IOSRuntimeSettings` exposes `Frame Rate Lock` (None / 20 / 30 / 60) and
  `Enable Dynamic Max FPS`. Lock 30 for the first builds; unlock once you know where you are.
- **Save data: only the Ref Desk's.** No `USaveGame` anywhere; the Ref Desk writes `Saved/RefDesk`
  (Documents, visible in the Files app). Fine for TestFlight. Before a real release
  you want at minimum: touch sensitivity, invert-Y, control-layout side (left/right handed), and
  probably a match-settings persistence (`OpponentBotCount`, formation).
- **`SimHarness`** stays inert on device (`FParse::Value(FCommandLine::Get(), TEXT("SimSpec="), …)`
  fails, `SimHarness.cpp:767`). It does write to `Saved/` via `FFileHelper` when active, which on iOS
  would be the sandboxed Documents dir — never reached. Optionally wrap the whole subsystem in
  `#if !UE_BUILD_SHIPPING` to drop `Json`/`JsonUtilities` from the shipping link.
- **`AssetRegistry` at runtime.** `ResolveBodyAssets()` (`SnorkelerCharacter.cpp:1166`) falls back to
  `FindAssetByName` for `SKM_Manny` / `ABP_Manny`. In a cooked build the asset registry only knows
  cooked assets, and **`UAnimBlueprint` objects are not cooked at all** — only
  `UAnimBlueprintGeneratedClass`. The code already handles this (it tries the generated class
  second), so the branch degrades correctly to the procedural body, which is the intended path
  anyway. If you *do* want the mannequin on device, add `/Game/Characters/Mannequins` to
  **Directories to Always Cook**.

---

## 4. The build pipeline, in order

### 4.1 Project Settings → Platforms → iOS

Set these before anything else. They land in `Config/DefaultEngine.ini` (or better,
`Config/IOS/IOSEngine.ini`) under `[/Script/IOSRuntimeSettings.IOSRuntimeSettings]`.

**Bundle Information**
- `Bundle Identifier` → **`com.underwaterhockey.underwaterhockey`**
  (set explicitly; the default would be built from `CompanyName` and `ProjectName=PoolSnorkeler`). It must match
  the App ID you register in the Apple Developer portal, exactly, forever.
- `Bundle Display Name` → `Underwater Hockey` (this is the home-screen label; ≤12 chars ideally)
- `Bundle Name` → `PoolSnorkeler`
- `Version Info` → `0.1.0`

**Orientation**
- `Supports Landscape Left Orientation` ✓, `Supports Landscape Right Orientation` ✓
- `Supports Portrait Orientation` ✗, `Supports Upside Down Orientation` ✗
- `Preferred Landscape Orientation` → Landscape Left

**OS Info**
- `Minimum iOS Version` → the highest the UI offers; UE 5.8's floor is iOS 17.

**Devices**
- `Supports IPhone` ✓, `Supports IPad` ✓

**Build**
- Metal rendering support on; A8 device support off (not supported by UE 5.8 anyway)
- `Generate dSYM` on for the TestFlight builds so crash reports symbolicate
- If using Remote Build from Windows: `Remote Server Name`, `Remote User Name`,
  and click **Generate SSH Key** (which runs a PuTTY/ssh-keygen flow and drops the key where UBT
  expects it). Enable **Remote Login** on the Mac first.

**Power Usage**
- `Frame Rate Lock` → 30 FPS initially
- `Enable Dynamic Max FPS` → off until you're stable

**Xcode Projects**
- `Use Automatic Code Signing` ✓ if you've added your Apple ID in Xcode → Settings → Accounts. This is
  Epic's preferred path in 5.3+ and saves a lot of certificate wrangling.

### 4.2 Signing (on the Mac)

1. Xcode → **Settings → Accounts → Add (+)** → your Apple Developer account.
2. developer.apple.com → **Certificates, Identifiers & Profiles → Identifiers → Register an App ID**
   → **App IDs** → **App** → Description `Underwater Hockey`, Bundle ID **`com.underwaterhockey.underwaterhockey`**
   (explicit, not wildcard — TestFlight requires application identifiers in the provisioning profile).
3. **Certificates → Create a Certificate:**
   - `iOS App Development` — for on-device testing
   - `iOS Distribution (App Store and Ad Hoc)` — **required for TestFlight**
   Download both, double-click to install into the login keychain.
4. **Profiles → Generate a Profile:**
   - `iOS App Development` (pick the App ID, the dev certificate, and your registered device UDIDs)
   - `App Store Connect` / distribution profile (pick the App ID and the distribution certificate) —
     **this is the one TestFlight needs**
   Download both; drag onto Xcode, or import via **Project Settings → Platforms → iOS → Mobile
   Provision → Import Provision / Import Certificate**.
5. Back in the editor, the iOS settings page shows the discovered profile and certificate. They turn
   **green** when valid. If they don't, nothing downstream will work — stop and fix it here.
6. Optional, for source control: put the certs in a `Provisioning/` folder at the project root, which
   UE 5.3+ picks up.

### 4.3 Cook, package, deploy

**On the Mac (recommended for the port):**

```bash
# Development build to a connected device — the fast iteration loop
"/Users/Shared/Epic Games/UE_5.8/Engine/Build/BatchFiles/RunUAT.sh" BuildCookRun \
  -project="$HOME/dev/PoolSnorkeler/PoolSnorkeler.uproject" \
  -platform=IOS -clientconfig=Development \
  -build -cook -stage -package -deploy \
  -map=/Game/Pool/Maps/PoolLevel \
  -utf8output -nop4

# Shipping .ipa for TestFlight
"/Users/Shared/Epic Games/UE_5.8/Engine/Build/BatchFiles/RunUAT.sh" BuildCookRun \
  -project="$HOME/dev/PoolSnorkeler/PoolSnorkeler.uproject" \
  -platform=IOS -clientconfig=Shipping \
  -build -cook -stage -package -archive \
  -archivedirectory="$HOME/dev/PoolSnorkeler/Archive" \
  -distribution \
  -map=/Game/Pool/Maps/PoolLevel \
  -utf8output -nop4
```

**From Windows via Remote Build** (same UAT invocation, `RunUAT.bat`, with the iOS Build settings
from §4.1 filled in). The compile and signing happen on the Mac over SSH; the `.ipa` comes back to
`Binaries/IOS/` on the PC. You still need the Mac to upload.

**In the editor:** **Platforms → iOS → Package Project** (archive to disk), or
**Platforms → Quick Launch Current Level** with the device connected for a one-shot deploy.

**Which configuration to ship to TestFlight:**
- **Development** while you're iterating. The console works (`AddBot Black 700`, `SetFormation`,
  `ResetMatch`, `stat unit`, `stat rhi`), and `bShowConsoleOnFourFingerTap=True` in `DefaultInput.ini`
  gets you to it with four fingers on the device. This is enormously valuable for tuning bot counts
  and reading perf on real hardware. Larger binary, slower, but that's the point.
- **Shipping** once you're tuning the final performance picture. Console and `Exec` commands are
  compiled out — you lose `AddBot`/`SetFormation`/`ResetMatch` entirely, so bake the bot counts into
  `OpponentBotCount` / `TeammateBotCount` / `RefereeCount` defaults first.
- **Test** configuration is the middle ground (Shipping-like perf, stats retained) and is arguably the
  right one for a perf-focused TestFlight round.

`-distribution` + a distribution provisioning profile is **required** for anything going to
App Store Connect.

### 4.4 App Store Connect + TestFlight

1. **appstoreconnect.apple.com → My Apps → + → New App.** Platform iOS, name (must be unique across
   the store), primary language, the Bundle ID you registered, an SKU (anything, e.g. `POOLSNORK001`).
2. **Upload the .ipa** — from the Mac:
   - **Transporter.app** (free, Mac App Store): drag the `.ipa`, Deliver. Simplest.
   - or `xcrun altool --upload-app -f PoolSnorkeler.ipa -t ios -u <apple-id> -p <app-specific-password>`
   - or `xcrun notarytool` / the App Store Connect API with an API key for automation.
   All macOS-only. There is no supported Windows uploader.
3. **Wait for processing** (typically 5–30 minutes). The build appears under **TestFlight → iOS Builds**.
4. **Export compliance.** You will be asked whether the app uses non-exempt encryption. This project
   uses none — no HTTPS calls, no crypto (and by then you'll have denied the MCP plugin that opened a
   socket). Answer accordingly, and set it permanently by adding to the iOS
   **Additional Plist Data**: `<key>ITSAppUsesNonExemptEncryption</key><false/>` so you're never
   asked again per-build.
5. **Internal testing** — up to **100 App Store Connect users** with access to your content. **No
   Beta App Review required.** This is what you want. Create a group, add the testers (they need
   App Store Connect accounts on your team), enable the build.
6. **External testing** (if you go past the internal 100) — up to **10,000 testers**, invited by email
   or public link, but the **first build for an external group goes to Beta App Review** (usually
   24–48 h; only the first build needs it). You also need a description, test instructions, and a
   contact email.
7. **Builds expire after 90 days.**
8. Testers install the **TestFlight** app and redeem the invite.

---

## 5. Performance budget and test plan

### Targets

| Tier | Devices | Target | Frame budget |
|---|---|---|---|
| **Floor** | iPhone SE (3rd gen, A15), iPhone 12 / 12 mini (A14), iPad 9th gen (A13) | **30 fps** | 33.3 ms |
| **Mid** | iPhone 13/14 (A15/A16), iPad Air (M1) | **60 fps** at reduced scale | 16.6 ms |
| **High** | iPhone 15 Pro+ (A17 Pro / A18 / A19), iPad Pro (M-series) | **60 fps** at full quality | 16.6 ms |

Pick the **iPhone 12 as the floor** — it is the oldest device with meaningful install base that
comfortably clears UE 5.8's iOS 17 requirement, and it's a fair proxy for "an old phone a tester
actually has".

### Budget (per view, 30 fps floor)

| Metric | Epic's guidance | This project's estimate | Target after fixes |
|---|---|---|---|
| Draw calls | **≤700**, "<500 on lower-end" | **~1,140 pawns + ~100 world ≈ 1,250** | **≤350** |
| Triangles | **≤500k** | ~259k pawns + pool/court | **≤120k** |
| Frame time (Game) | — | unknown — 16 pawns each ticking `UpdateMeshPose → UpdateBodyAnimation → UpdateGear → UpdateFirstPersonCamera → UpdateCamera`, plus 15 AI controllers ticking a decision tree | **≤12 ms** |
| Frame time (Draw) | — | this is where the 1,200 components hurt | **≤8 ms** |
| Frame time (GPU) | — | dominated by the translucent water plane | **≤20 ms** |
| Texture memory | — | 7 source textures — trivial | set `r.Streaming.PoolSize` to 384 MB |
| Total app memory | iOS will jetsam a game around 1.5–2 GB on older devices | should be comfortable | **≤1.2 GB** |

### What to measure, and how

On device, in a **Development** build, four-finger tap for the console:

- **`stat unit`** — the one number that matters. Read `Frame`, `Game`, `Draw`, `GPU`, `RHIT`.
  If `Draw` dominates, it's draw calls (§3.4). If `GPU` dominates, it's the water material and
  overdraw (§3.5). If `Game` dominates, it's 16 pawns' worth of `Tick` and AI.
- **`stat rhi`** — draw call count and primitive count. This is the direct read on §3.4.
- **`stat scenerendering`** — pass-by-pass breakdown; watch `Translucency`.
- **`stat memory`**, **`memreport -full`**, **`ListTextures`**.
- **`showflag.PostProcessing 0`** — the standard A/B for what post-process is costing you
  (Epic notes defaults can cost "60 milliseconds or more" on some devices).
- **`r.Mobile.ShowTranslucentOverdraw 1`** (or the desktop shader-complexity view in the
  Mobile Preview) to see exactly how bad the water plane is.
- **Xcode Instruments** (Game Performance / Metal System Trace) and the **Metal frame debugger**
  once you're on the Mac. This is where you'll find out whether `DepthFade` is forcing a resolve.
- Watch device **thermals**: a phone that hits 60 fps for 90 seconds and then drops to 30 is a
  different (and more common) failure than one that never hits 60. Test 10-minute sessions.

### Test matrix

| Scenario | Bots | Refs | Purpose |
|---|---|---|---|
| Baseline | 1 opponent (the default `OpponentBotCount=1`) | 0 | Does it run at all. First device build. |
| Nominal | 3v3 | 3 | The realistic shipping config. |
| Stress | 6v6 (12 bots) | 3 | The 16-pawn worst case. Prove §3.4. |
| Underwater-static | any | any | Camera parked under the surface, looking up — worst case for the translucent plane. |
| Underwater-crowd | 6v6 | 3 | All 16 pawns in frame near the puck, camera underwater. The true worst case. |
| Goal restart | 6v6 | 3 | The `GoalSignal → PuckReturn → Ready` sequence; all pawns moving to walls. |

Use `AddBot Black 700` / `SetFormation both 2-2-2` / `ResetMatch` from the on-device console to walk
the matrix without rebuilding — another reason to ship Development first.

---

## 6. Effort estimate

Days are *working* days for one experienced developer who has done an iOS ship before. Add 30–50% if
this is your first UE mobile port.

| # | Workstream | Days | Depends on |
|---|---|---|---|
| **A** | Accounts + hardware: Apple Developer enrolment, Mac acquisition/setup, Xcode 26.1.1, UE 5.8.2 iOS target platform, certificates, App ID, provisioning profiles | **1–3** | — (enrolment latency is calendar time, not work time) |
| **B** | First build on device: plugin `TargetAllowList` edits, `Config/IOS/IOSEngine.ini`, bundle ID, packaging settings, cook the level, fight signing, deploy 1 bot, **no touch — gamepad on iPad** | **2–4** | A |
| **C** | Renderer port: Lumen/Nanite/VSM/DFAO off, mobile shading path choice, `M_Water_Mobile` variant, post-process verification, content scale factor, scalability buckets, device profiles | **3–5** | B |
| **D** | **Draw-call fix**: shadow flags (h) → low-poly sphere (0.5 d) → per-pawn LOD (1.5 d) → ISM/HISM batcher with per-frame `UpdateInstanceTransform` (4–7 d) | **5–10** | B |
| **E** | **Touch input + HUD**: on-screen control overlay, `InjectInputVectorForAction` plumbing, hold semantics for dive/rise, auto-sprint, touch look sensitivity + invert, HUD `UiScale` unification, safe-area insets | **4–6** | B |
| **F** | Performance tuning: run the test matrix on 3 devices, iterate, thermals, memory, frame-rate lock decision | **3–5** | C, D, E |
| **G** | TestFlight pipeline: App Store Connect record, first upload, export compliance plist, internal tester group, install-and-play verification | **1–2** | F (or B, for an early smoke build) |
| **H** | Buffer: signing failures, cook failures, an Xcode/UE version mismatch, the one bug that only happens on device | **3–5** | — |
| | **Total** | **22–38 days** (≈ **5–8 weeks**) | |

**Critical path: A → B → D → F → G.** D (draw calls) is the long pole, because nothing about the
12-bot experience is testable until it's done, and F can't conclude without it.

**E (touch) is off the critical path if and only if you accept a gamepad-only first TestFlight
round.** That is a legitimate shortcut: an iPad + a controller gets real testers playing weeks
earlier, and the touch scheme benefits from feedback on the actual game rather than being designed
in a vacuum. I'd take it.

### Recommended order, with gates

1. **A, then B.** Gate 1: *the app launches on a physical device with 1 bot.* Do not proceed until
   this works — everything downstream is unverifiable without it. Expect this to take longer than
   it should; it always does.
2. **D steps (4) and (1)** — shadow flags and the low-poly sphere. Two hours, big win, buys headroom
   for everything else.
3. **C.** Gate 2: *it looks approximately right underwater on device.* The water material is the
   thing most likely to look wrong, so find out early.
4. **E**, or a gamepad shortcut. Gate 3: *a person who isn't you can play it.*
5. **G, early and once.** Push a Development build to internal TestFlight as soon as Gate 3 passes,
   even at 3v3 and 24 fps. The upload/processing/export-compliance dance has its own failure modes
   and you want to hit them while you still have weeks of slack.
6. **D step (2)** — the ISM batcher. Gate 4: *12 bots + 3 referees at 30 fps on the floor device.*
7. **F**, then a Shipping/Test TestFlight round.

---

## 7. Risks and unknowns

**Highest risk first.**

1. **The translucent water plane is an unknown quantity on a tiler.** I can reason about it but I
   cannot predict it. A full-screen two-sided translucent material with two `DepthFade` reads could
   plausibly cost anywhere from 4 ms to 25 ms on an A14. If it lands at the top of that range, the
   mitigation is an unlit/simplified variant, and if *that* isn't enough, the underwater look has to
   be rebuilt around the post-process rather than the surface. **Test this on day one of workstream C
   — it's the single measurement most likely to change the plan.**

2. **The ISM batcher fights the animation system.** The whole procedural body exists to be animated
   per-frame by `UpdateBodyAnimation`. Moving 1,200 instances per frame trades GPU draw calls for CPU
   transform writes, and on a phone CPU that may not be the win it looks like. Mitigation: measure
   `stat unit`'s `Game` before and after on a real device, and be ready to fall back to per-pawn LOD
   (§3.4 option 3) plus a smaller bot count as the shipping config. **It is entirely possible the
   right answer is "6v6 doesn't ship on mobile; 3v3 does".**

3. **CLAUDE.md records that the water material has never been seen in PIE through `PP_Underwater`.**
   "none of the new surface was checked in PIE, so the underwater views have never been seen *through*
   `PP_Underwater`". You will be debugging an unverified look on the hardest platform. **Verify it on
   desktop first** — that is a cheap de-risking step that should happen before any iOS work.

4. **Remote Build from Windows is historically fragile.** SSH key generation, rsync path quirks,
   keychain access from a non-interactive session, Xcode version drift. Budgeting 2–4 days for
   workstream B assumes it works on the second or third try. If you go Mac-primary (topology B) this
   risk mostly disappears.

5. **Xcode / UE version coupling.** UE 5.8 names **Xcode 26.1.1** specifically. Apple pushes Xcode
   updates that break UE toolchains regularly (the forums are full of 5.5/5.6 vs Xcode 15/16
   breakage). Pin Xcode, turn off auto-update on the Mac, and keep the installer. Also note the
   documented 5.8 caveat: selecting iOS SDK 15/16 requires disabling Metal Shader Stripping
   (`r.Shaders.Symbols=1`) to avoid a corrupted-library assertion under the Xcode 26 metal-strip
   toolchain.

6. **Touch ergonomics for this specific game are unproven.** Swim + look + dive/rise + a
   press/hold/release stick action is a lot of simultaneous intent for two thumbs. The scheme in §3.8
   is my best guess; it may need two or three iterations with real testers. The honest risk is that
   **the game is good on iPad and cramped on iPhone.** Find out early.

7. **Console-less Shipping builds.** `AddBot`, `SetFormation`, `ResetMatch` are `UFUNCTION(Exec)` and
   vanish in Shipping. If you ship Shipping to TestFlight without first adding an in-game way to
   change bot count/formation, testers get exactly one configuration. Either ship Development/Test,
   or add a minimal settings screen (which is also where the touch-sensitivity slider wants to live).

8. **Unknowns I could not resolve from the docs:**
   - Whether UE 5.8's mobile path does anything useful with `DepthFade` in translucency on Metal, or
     forces a full depth resolve. Epic's mobile optimisation pages don't address it.
   - Exact triangle counts for `/Engine/BasicShapes/Cylinder` and `Sphere` — my ~190 and ~960 are
     estimates. Measure them; the sphere number drives §3.4 item 1.
   - Whether `PostProcessBlendWeight = 0` fully skips the blendable on mobile or still evaluates it.
   - Whether mobile **forward** or mobile **deferred** (`r.Mobile.ShadingPath`) is better here.
     Deferred handles many dynamic lights but forbids MSAA and has a GBuffer bandwidth cost; this
     level has essentially *one* light (the sun) plus a sky, which argues strongly for **forward**.
     Forward also gives "best variety and quality of anti-aliasing options". Try forward first.
   - `r.MobileHDR` is required for the post-process chain and rules out MSAA regardless, so the
     AA question likely resolves to TAA/none either way.

9. **Apple review.** Internal TestFlight needs no review, so this only bites if you go external. The
   things that would catch you: an app that opens a listening socket (fixed by denying the MCP
   plugins), missing export-compliance answers, and a build with no visible way to play. None are
   hard, all are avoidable.

10. **Scope creep into a real skeletal mesh.** The moment you start batching primitives, the "just
    import a rig and a swim anim set" option starts looking attractive. It is the right long-term
    answer and it is *not* a TestFlight-scoped task. Resist it; note it; do it after.

---

## Sources

- [iOS, iPadOS, and tvOS Development Requirements for Unreal Engine (UE 5.8)](https://dev.epicgames.com/documentation/en-us/unreal-engine/ios-ipados-and-tvos-development-requirements-for-unreal-engine) — Xcode 26.1.1, macOS Sequoia 15.x, iOS 17 minimum, A8 devices unsupported, the SDK 15/16 Metal Shader Stripping caveat
- [Creating Remote Builds of Unreal Engine Projects for iOS (UE 5.8)](https://dev.epicgames.com/documentation/en-us/unreal-engine/creating-remote-builds-of-unreal-engine-projects-for-ios) — Remote Server Name / Remote User Name / Generate SSH Key, Remote Login, iTunes on Windows, certificates in the Mac System Keychain
- [Setting up iOS, tvOS, and iPadOS Provisioning Profiles and Signing Certificates (UE 5.8)](https://dev.epicgames.com/documentation/en-us/unreal-engine/setting-up-ios-tvos-and-ipados-provisioning-profiles-and-signing-certificates-for-unreal-engine-projects) — $99/yr, App ID format, development vs distribution certificates, the Windows/Blueprint-only vs C++ distinction, `Provisioning/` folder
- [iOS Settings in the Unreal Engine Project Settings](https://dev.epicgames.com/documentation/en-us/unreal-engine/ios-settings-in-the-unreal-engine-project-settings) — Bundle Information, Orientation, OS Info, Devices, Build, Power Usage field names
- [iOS, iPadOS, tvOS Quick Start Guide (UE 5.8)](https://dev.epicgames.com/documentation/unreal-engine/ios-ipados-tvos-quick-start-guide-for-unreal-engine) — bundle identifier format, Use Automatic Code Signing, Quick Launch / Package Project
- [Packaging iOS Projects in Unreal Engine](https://dev.epicgames.com/documentation/en-us/unreal-engine/packaging-ios-projects-in-unreal-engine) — packaging workflow
- [Performance Guidelines for Mobile Devices (UE 5.8)](https://dev.epicgames.com/documentation/unreal-engine/performance-guidelines-for-mobile-devices-in-unreal-engine) — ≤700 draw calls, ≤500k triangles, 5 texture samplers, translucency guidance, post-process cost
- [Optimization and Development Best Practices for Mobile Projects (UE 5.8)](https://dev.epicgames.com/documentation/en-us/unreal-engine/optimization-and-development-best-practices-for-mobile-projects-in-unreal-engine) — "roughly 700 on a Galaxy Tab S6, and less than 500 on lower-end hardware", `Stat RHI`, translucency/overdraw
- [Mobile Rendering and Shading Modes (UE 5.8)](https://dev.epicgames.com/documentation/unreal-engine/mobile-rendering-and-shading-modes-for-unreal-engine) — `r.Mobile.ShadingPath`, forward vs deferred, MSAA unsupported in deferred, translucency always forward
- [Setting Up an Unreal Engine Project for Mobile Platforms (UE 5.8)](https://dev.epicgames.com/documentation/en-us/unreal-engine/setting-up-an-unreal-engine-project-for-mobile-platforms) — Target Hardware Mobile/Scalable and what it disables
- [Nanite Virtualized Geometry](https://dev.epicgames.com/documentation/en-us/unreal-engine/nanite-virtualized-geometry-in-unreal-engine) — "current console and desktop platforms … DirectX 12 with Shader Model 6 (SM6)"
- [Lumen Global Illumination and Reflections](https://dev.epicgames.com/documentation/en-us/unreal-engine/lumen-global-illumination-and-reflections-in-unreal-engine) — "designed for next-generation consoles"
- [Input (Mobile Touch Interface)](https://dev.epicgames.com/documentation/en-us/unreal-engine/input?application_version=4.27) — `Default Touch Interface`, `DefaultVirtualJoysticks`, `LeftVirtualJoystickOnly`, `Always Show Touch Interface`
- [TestFlight overview — App Store Connect Help](https://www.developer.apple.com/help/app-store-connect/test-a-beta-version/testflight-overview) — 100 internal testers, 10,000 external, 90-day build expiry, Beta App Review on the first external build, export compliance, application identifiers in the provisioning profile
- [TestFlight — Apple Developer](https://developer.apple.com/testflight/)
