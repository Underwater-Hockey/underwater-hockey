# iOS rendering budget — what changed on `ios-render`

Companion to `docs/ios_testflight.md` §3.4 (the procedural body), §3.5 (the water material),
§3.6 (post-process) and §5 (the budget). That document is the spec; this one is the record of
what was actually built against it, with the exact numbers.

Everything here is **presentation only**. No gameplay path reads any of it, nothing is moved,
detached or destroyed, and the headless sim (`-nullrhi -game`) is explicitly excluded. The Windows
build's look is unchanged except for two things listed under *What Windows will notice*.

> **Update: the primitive body is gone.** Section 0 below replaces the 48 flesh and hand primitives
> with one skinned mesh and a head. Sections 1 to 8 are the original record of the primitive rig and
> still describe the kit (mask, snorkel, cap, fins, pusher), the shadow switch and the detail tiers;
> where their per-pawn numbers disagree with section 0, section 0 is current.

---

## 0. Skinned body (replaces the primitive flesh and hands)

### 0.1 What it is and why

The swimmers now wear skin: `ASnorkelerCharacter` no longer builds `PrimitiveBody` (22 cylinders,
spheres and boxes) or `HandMeshes` (26 boxes); the referee no longer builds a 5-box vest or a
14-box open hand. Instead:

* **`SkinnedBody`**, one `UProceduralMeshComponent` on `BodyRoot`, holds a generated body
  (`Source/PoolSnorkeler/SnorkelerBodyMesh.*`): torso and neck as one surface, arms from the
  deltoid to the palm, legs from inside the pelvis to the heel, feet, thumbs and four fingers per
  hand, the glove's padding. It is **skinned on the CPU every tick** to the existing joint
  components, so `UpdateBodyAnimation`, `UpdateSignalPose`, the glove plant, the stick reach and the
  head look drive it exactly as they drove the primitives. Sections (= material slots = draw calls):
  0 skin, 1 suit (jammers), 2 glove, 3 referee shirt (empty on players).
* **`HeadSkin`**, a static generated head on `HeadGear`, is its own component only so the mask view
  can `SetOwnerNoSee` it while the arms and hands stay visible.

Skinning model: every ring of a loft maps to a palette entry (joint, blend). Rings round a knee,
elbow, wrist, the neck and the thigh roots take a *partial rotation of their joint about the joint
centre*; everything else is rigid to one joint. That is what keeps a bent knee round and the 90 deg
wrist pronation from pinching (a linear blend of two skinning matrices shrinks a ring to 71 % at
90 deg). Shoulders and hips, which swing up to 180 deg, are buried ball joints instead.

Alternatives considered and rejected:

| Option | Why not |
|---|---|
| Keep primitives, smooth them (capsules / low-poly spheres) | Still reads as separate shapes with visible joints; does not meet "skin and bodies". Still 48+ draws. |
| One `UProceduralMeshComponent` per rigid segment | Seams at every joint and ~20 components = ~20 draws for the body alone. |
| Import a skinned character (Mixamo / MetaHuman / the template Manny) | Needs authored `.uasset`s; Manny exists only in the template and has no swim set; the procedural joint tree would have to be retargeted onto a skeleton. Against "procedural C++ over assets". |
| Build a `USkeletalMesh` at runtime and drive a `UPoseableMeshComponent` (GPU skinning) | The best end state for cost, but it means hand-filling `FSkeletalMeshLODRenderData`, skin weight buffers and a reference skeleton through engine internals that change between versions, with no way to look at the result here. Recorded as the upgrade path. |
| `UDynamicMeshComponent` (GeometryFramework) | Heavier runtime (full `FDynamicMesh3`) for no visual gain over PMC. |

### 0.2 Per-pawn counts (printed by `tests/test_body_mesh.py`; low-poly kit shapes)

| Pawn, in the water | Components | Draws tier 0 | tier 1 | tier 2 | Tris tier 0 | tier 1 | tier 2 |
|---|---:|---:|---:|---:|---:|---:|---:|
| **Before**, player (primitives) | 72 | 72 | 37 | 33 | 3,792 | - | - |
| **Before**, referee | 91 built | 68 | 39 | 35 | - | - | - |
| Skinned, first version | 26 | 28 | 15 | 15 | 5,260 | 2,788 | 1,388 |
| **Now**, player | **26** | **28** | **15** | **15** | **13,268** | **4,724** | **3,252** |
| **Now**, player within 3.3 m (close-up mesh) | 26 | 28 | - | - | 41,248 | - | - |

Breakdown of the player's tier 0: body mesh 7,000 tris / 3,620 vertices in 3 sections, head
2,640 tris / 1,326 vertices, kit 3,628 tris (mask 896, cap 476, strap 184, snorkel 492, ear guards 120, fins
1,080, pusher 380). Close-up: body 23,844 / 12,108 verts, head 13,776 / 6,894. (The rows above "Now" count
the kit as primitives, before the fins, mask and pusher became generated meshes, so they read low.)
Tier 1: body 2,032 / 1,070 verts (radial 12 / 8, mitten hands, no fingers or glove
padding), head 288, visible kit 2,404 (mask frame, cap, fins). Tier 2: body 768 / 424 verts (radial 8 / 6, coarsest rings),
head 80, kit 2,404. On the deck the stick and fins are hidden: 13 draws at tier 0.

Draw calls, the binding constraint, are what they were for the first skinned version. Triangles buy the
anatomy: 16 pawns all at tier 0 with four of them inside close-up range is ~325,000 triangles against
Epic's 500k. The game's own follow camera (165-210 cm boom) always has the player's swimmer in close-up
range, so the normal case is one close-up mesh plus whoever they are tackling.

### 0.3 Draw budget, recomputed (base pass, same assumptions as section 4)

| Config | Spread | Pawn base pass | Pawn shadows (human only) | World | **Total** |
|---|---|---:|---:|---:|---:|
| Stress 12 bots + human + 3 refs, primitive rig, shadows off | all tier 0 | 1,140 | 72 | 110 | ~1,320 |
| **Stress, skinned** | all tier 0 | 13 x 28 + 3 x 20 = 424 | 28 | 110 | **~560** |
| **Stress, skinned** | 3 near, 7 mid, 6 far | ~275 | 28 | 110 | **~410** |
| **Nominal 3v3 + 3 refs, skinned** | all tier 0 | 6 x 28 + 3 x 20 = 228 | 28 | 110 | **~370** |

The 16-pawn stress config now clears the <= 700 per-view budget even in a full scrum, which the
primitive rig never did.

### 0.4 CPU cost

Per skinned pass: 18 joint transforms, ~130 palette matrices (~200 close-up), then one 3x4 transform per vertex for
position and normal (3,620 vertices at tier 0, 12,108 close-up), then `UpdateMeshSection` per section, which copies
the vertices into the component's buffer and into a render-thread update (in-place buffer write,
no proxy rebuild; bounds refreshed). Throttles: every tick at tier 0, at most 30 Hz at tier 1 and
15 Hz at tier 2, 4 Hz while the body has not been rendered for 0.25 s (`BoundsScale` 1.25 absorbs
the lag), and nothing at all under `-nullrhi` (`RebuildSkinnedBody` never builds a mesh there). The
bind meshes are generated once per (tier, close-up, referee, suit style, body type, stick hand, build),
up to ~15 ms each on a desktop core for the close-up ones, at the pawn's BeginPlay, and shared by every pawn; a tier
change re-creates that pawn's sections from the cache. **Not measured on device.** Estimate for a
16-pawn scrum all at tier 0: ~58,000 vertices a frame, plus ~8,500 more for each pawn in close-up range, which is about
twice the first version's cost and several milliseconds of game + render thread at worst; a normal spread is a fraction of that. Measure with `stat ProceduralMesh`
(`STAT_ProcMesh_UpdateSectionGT` / `..RT`) next to `stat unit`. If a phone
cannot afford it, set `CloseUpMeshDistance` 0 first and then bring `DetailTier1Distance` in.

If it ever shows up, the next step is the GPU-skinned route from 0.1, not a cruder body.

### 0.5 What to check on the phone

* `snorkeler.PawnDetail 0 / 1 / 2` with `stat rhi`: a player pawn should cost 28 / 15 / 15.
* The joints: knees in the flutter kick, the stick elbow and wrist, the glove plant on the tile, the
  neck when the head lifts prone, the shoulder when the stick reaches and when a referee signals.
* The head under the kit: cap edge on the forehead, ear guards on the ears, nose inside the mask, the
  mouth at the snorkel's mouthpiece. In the mask view no part of the head should show.
* Hands: the right fist closes round the pusher handle; the referee's right hand is open.
* Skin tones vary across bots; the human uses `SkinColor`.

---

### 0.6 Anatomy: how the close-up look is made

The ring tables only give a limb its girth. Everything finer is added when the bind mesh is generated:

* **Resampling.** Tier 0 and the close-up mesh sample the same tables through a monotone cubic at their
  own spacing, so one table describes every level. Tiers 1 and 2 use the rows as they are.
* **Brushes** (`SnkTorsoBrushes`, `SnkArmBrushes`, `SnkLegBrushes`): capsule strokes
  that push the surface along its normal: muscles, collarbones, spine, kneecaps. Cloth shows
  them weaker than skin, a female or stocky body softer.
* **Welded normals.** Where two lofts intersect (thigh and pelvis, arm and chest, finger and palm) the
  normals near the join are turned toward each other, so it shades as one skin.
* **Soft shoulders.** Torso skin within 15 cm of a shoulder takes up to 30 % of the arm's rotation
  (`PartialRotation`, which also keeps an overhead arm turning the forward way round).
* **Hems** carry a 1.6 mm cloth step and can follow a curve (neckline, leg line).
* **Vertex colours** for `M_Skin`: R flush (lips, knuckles, elbows, knees), G openness (darker in folds),
  B where a beard grows (scaled by the `Stubble` parameter), A shine (128 neutral). The `M_Skin` asset
  has to be rebuilt with `Scripts/build_level.py` for these to show; an older asset ignores them.
* **Builds** (`ESnkBuild`): athletic, lean or stocky by name for bots and referees (`bVaryBuild`).
  Joints, hands and feet never change, so kit, reach and play are identical.

`python3 tests/body_mesh/render.py` draws all of this without Unreal.

### 0.7 The face

`SnorkelerHeadMesh.cpp` does not loft the head. It describes it as a solid, a smooth blend of ellipsoids and
capsules with sockets, nostrils and creases taken out, and casts one ray per grid point onto it from around
the head's centre. What makes that hold a face on a phone's budget:

* **The grid is packed** toward the front, and there toward the eyes and mouth (`SnkSpread`): ~2 mm steps
  close up, ~5 mm at tier 0, centimetres at the back of the skull.
* **Edges are snapped.** A grid point next to the edge of an eyelid, or to the line between the lips, is
  moved onto it, so those edges are clean at any density. Points inside the opening sink behind the eyeball.
* **Eyeballs** are small spheres with their pole at the pupil. Each vertex stores its angle off the gaze axis
  in UV0.y and `M_Skin` draws pupil, iris and white from it per pixel, so 10 to 24 sides are enough.
* **Hair** (brows, lashes, scalp) is UV0.x, coloured by `HairColor`. The skinned body has no UVs and reads 0.
* **Four faces per sex** (`SnkGetFace`) by name; the kit fits all of them (`tests/body_mesh/checks.inl`, which
  also checks that nothing on the head or kit stands between the lens and the pupil).
* **Cost**: still one draw, never skinned, so only the triangles count. Up to ~17 ms each on a desktop core to
  generate, at BeginPlay, cached per (tier, close-up, sex, bare, face): up to eight faces in a match.
* **The lenses are translucent now** (`M_MaskGlass`), two small quads of overdraw per tier 0 pawn. **Not
  measured on device.** If it matters, clear `MaskGlassMaterial` for the old opaque glass.

`M_Skin` and `M_MaskGlass` have to be built with `Scripts/build_level.py` (`setup.bat` does). With an older
`M_Skin` the eyes and brows come out skin-coloured.

## 1. The starting point

`ASnorkelerCharacter::BuildBody()` builds **72 `UStaticMeshComponent`s** per pawn, on a tree of
20 `USceneComponent` joints:

| Group | Count | Meshes |
|---|---:|---|
| `PrimitiveBody` (flesh + suit) | 22 | 13 Cyl, 7 Sphere, 2 Cube |
| `HandMeshes` (both hands) | 26 | 24 Cube, 2 Sphere — L 12 (bare), R 14 (gloved + pad + knuckle bar) |
| `GearMeshes` (mask, lens, strap, snorkel ×3, cap, 2 ear guards) | 9 | 2 Cube, 5 Cyl, 2 Sphere |
| `FinMeshes` (2 pockets + 4 blade segments) | 6 | 2 Cyl, 4 Cube |
| `StickMeshes` (handle, butt, 2 grooves, guard, 4 blade boxes) | 9 | 6 Cube, 2 Cyl, 1 Sphere |
| **total** | **72** | **38 Cube, 22 Cylinder, 12 Sphere** |

`ASnorkelerCharacterReferee.cpp` adds 5 vest boxes and a 14-part open right hand, and hides the
14 `GloveR_*` fist parts and all 9 stick parts with `bHiddenInGame` — so a referee **builds** 91 and
**draws** 68.

Worst case in `docs/ios_testflight.md` §5 is 16 pawns (12 bots + the human + 3 referees):

```
13 player pawns x 72 =  936
 3 referees     x 68 =  204
                       ----
base pass              1,140 draws
+ shadow depth (every part had bCastDynamicShadow = true)
                       ~2,280 draws from pawns alone
```

Against Epic's **≤700 draws per view**.

---

## 2. What changed

### 2.1 Shadows — the single biggest win, and free

* New `bCastBodyShadows` UPROPERTY (`Render|Mobile`), default **true**.
* `BeginPlay` forces it **false** on `bAiPawn` and `bReferee` pawns on iOS/Android and when running
  at `ERHIFeatureLevel::ES3_1` or lower (desktop SM5/SM6 keeps bot and referee shadows on so
  swimmers anchor visually to the pool tiles), then calls `ApplyBodyShadowSettings()`, which pushes
  `SetCastShadow()` over `SkinnedBody`, `HeadSkin`, `GearMeshes`, `FinMeshes` and `StickMeshes`
  (skipping thin `CapEar*`, `MaskStrap` and `Mask` parts).
* It runs **after** `ApplyRefereeKit()`, so the referee kit is covered too.
* The **puck keeps its shadow** — it is one small mesh and its shadow is the contact cue that tells
  you the puck is on the tile. `APuckActor` is untouched.

On mobile / ES3.1, in the 16-pawn worst case that removes shadow-depth passes for all 15 AI and
referee pawns.

`MakePart` also now sets `bReceivesDecals = false` and `SetCanEverAffectNavigation(false)` on every
part (and `RefMakePart` does the same for the referee kit). Both are free; the first keeps 72
primitives per pawn out of the decal pass, the second keeps them out of the nav system's per-actor
component walk.

### 2.2 Low-poly primitives

`/Engine/BasicShapes/Sphere` is a 32×32 UV sphere at roughly **960 triangles**, and a pawn carries
twelve of them — about 71 % of its triangle count (`ios_testflight.md` §3.4).

`Scripts/build_level.py` now generates two replacements into **`/Game/Pool/Meshes`**, at exactly the
same 100 cm size and the same pivot as the engine shapes, so **every scale value already in the C++
stays valid**:

| Asset | Shape | Verts | Tris | Replaces |
|---|---|---:|---:|---|
| `SM_SphereLow` | UV sphere, 12 θ × 8 φ, radius 50, centred | 117 | **168** | Sphere (~960) |
| `SM_CylinderLow` | capped cylinder, 16 segments, 100 × 100, centred | 66 | **60** | Cylinder (~190) |

Both were checked offline: all triangles non-degenerate and wound outward, bounds exactly
±50 in X/Y/Z.

The generator tries three routes and takes the first that works (`_build_low_poly_shape`):

1. **GeometryScript** — `unreal.GeometryScript_Primitives.append_sphere_lat_long` /
   `append_cylinder` onto a `unreal.DynamicMesh`, then
   `unreal.GeometryScript_AssetUtils.copy_mesh_to_static_mesh`. Preferred: it owns the winding and
   the tangents. Needs the **GeometryScripting plugin**, which this `.uproject` does *not* currently
   enable — so in practice route 2 is what runs today. (Enabling it is a `.uproject` edit, owned by
   another workstream.)
2. **MeshDescription** — `unreal.StaticMesh.create_static_mesh_description()`, `create_vertex` /
   `create_vertex_instance` / `create_triangle`, then `build_from_static_mesh_descriptions`. Pure
   Python, no plugin. **We** own the winding here: the arrays are counter-clockwise-from-outside and
   are reversed on the way in, because MeshDescription wants clockwise-from-the-front. If a shape
   ever renders inside-out, flip `LOWPOLY_MESH_DESC_CLOCKWISE` at the top of the script and re-run.
3. **OBJ** — writes `RawAssets/SM_*.obj` from the same arrays and imports it with
   `unreal.AssetImportTask` + `FbxImportUI`. OBJ is right-handed and CCW and the importer does the
   flip, so no winding decision of ours is involved.

Every route is inside a `try/except`; if all three fail the stage logs a warning and does nothing
else.

In C++, `SphereMeshPath` / `CylinderMeshPath` are `TSoftObjectPtr<UStaticMesh>` UPROPERTYs
(`Render|Mobile`) defaulting to `/Game/Pool/Meshes/SM_SphereLow.SM_SphereLow` and
`…/SM_CylinderLow.SM_CylinderLow`. `ResolveBodyShapes()` runs first thing in `BeginPlay` and swaps
any part still carrying the engine sphere/cylinder. **Missing asset → nothing happens and the
engine shapes stay**, per the project's "every asset is a soft ref with a graceful fallback" rule.
The swap is done at `BeginPlay` rather than in the constructor on purpose: the meshes are project
content that may not exist when the CDO is built, and a constructor-time load failure is not
recoverable.

`ApplyRefereeKit` also prefers `SphereMeshPath` for the open hand's thenar pad, so the referee is
not left carrying the one remaining 960-triangle sphere on the pawn.

Triangles per player pawn:

```
before   38x12 + 22x190 + 12x960  =   456 +  4,180 + 11,520  =  16,156
after    38x12 + 22x 60 + 12x168  =   456 +  1,320 +  2,016  =   3,792     (-76%)
16 pawns                            ~258,500  ->  ~60,700
```

### 2.3 Distance detail tiers

A per-pawn tier, re-measured every **0.25 s** (`DetailLodInterval`), never per tick:

| Tier | Distance from the viewer | Dropped (on top of the previous tier) |
|---|---|---|
| 0 | < 800 cm (`DetailTier1Distance`) | nothing |
| 1 | 800–2000 cm | both hands' 20 finger/thumb segments, glove pad + knuckle bar, stick grooves ×2 + guard + blades 1–3, mask lens, mask strap, all 3 snorkel pieces, both cap ear guards — **35 parts** |
| 2 | > 2000 cm (`DetailTier2Distance`) | the 2 palms and 2 thenar pads — the hands go entirely — **4 more** |

Lower arms, shins, fins, the mask body, the cap, the stick handle/butt/blade0 and the whole torso
stay at every tier: they are the silhouette.

**Exact visible static-mesh-component counts per pawn**

| | tier 0 | tier 1 | tier 2 |
|---|---:|---:|---:|
| player pawn, in the water | **72** | **37** | **33** |
| player pawn, on the deck (stick + fins stowed) | 57 | 28 | 24 |
| referee, in the water (68 of its 91 parts ever draw) | **68** | **39** | **35** |

How the tiers are built and applied:

* The grouping is done **once, at build time**, into `DetailTier1Parts` / `DetailTier2Parts`
  (`TArray<TObjectPtr<UStaticMeshComponent>>`), right where each part is created in `BuildBody` and
  in `ApplyRefereeKit`. The switch is then just a loop.
* `SetDetailTier()` is the **only** writer of those parts' visibility and early-outs when the tier
  is unchanged, so the steady state costs one integer compare.
* Re-showing is conditional, because other rules already hide some of these parts: the pusher is
  stowed on the deck, the hands and flesh go away behind a real mannequin, and a referee's fist and
  pusher are pinned by `bHiddenInGame` (which `SetVisibility` cannot undo anyway).
* Conversely, `UpdateGear()` (every tick) and `ApplyGearMaterials()` (on `SetTeam`) both rewrite
  visibility, so both now ask `IsHiddenByDetailTier()` before re-showing anything. Without that the
  per-tick stick loop would undo the LOD on the next frame.
* **Only `SetVisibility(false)` is ever used** — never `SetActive(false)`, never a detach, never a
  destroy. `StickBladeTip` and `SnorkelTop` keep their transforms at every tier, so
  `GetStickPoint()`, the pick-up/steal radii and `UBreathComponent::GetSnorkelTopWorldZ()` are
  bit-identical. (`SnorkelTop` is both a visual mesh and the component the breath system reads;
  hiding it changes nothing it measures.)
* `DetailTierHysteresis` (120 cm) keeps a pawn hovering on a threshold from flickering parts in and
  out every quarter second.

**Headless safety.** `UpdateDetailLod` returns immediately when
`IsRunningDedicatedServer() || !FApp::CanEverRender()`. The second half is the one that matters:
a `-nullrhi -game` sim run *does* have a local player and a camera manager, so a "no viewer" test
alone would not catch it. With no camera manager at all (a bot spawned before the controller) the
pawn falls back to tier 0. Either way the sim sees exactly the rig it has always seen.

**The cvar.** `snorkeler.PawnDetail`:

```
-1   automatic, by distance from the local viewer   (default)
 0   force full detail on every pawn
 1   force tier 1
 2   force tier 2
```

It is read at the same 0.25 s cadence, so a change takes effect within a quarter second.

### 2.4 Materials

**`M_Plastic`** (the base under every body MID, and under most of the pool) is four constants into
Base Colour / Roughness / Metallic / Specular on the default lit shading model — already as cheap as
a lit material gets, no texture, no sampler. The only thing it was missing was
`bUsedWithInstancedStaticMeshes`.

`finish(mat, instanced=True)` now sets that flag by default, so **every** material the pool's 25 ISM
components use (tile, deck, grate, plastic, metal, court line, goal) carries it. A material without
it renders as the default checker on an ISM in a cooked mobile build. `PP_Underwater` and `M_Water`
pass `instanced=False` — neither is ever instanced, and each usage flag is another shader
permutation to compile and ship.

**`M_Water`**'s front face has two graphs behind `mobile_switch()` helpers (emissive, base colour
and opacity each switch):

* **desktop**: fresnel + clarity — Schlick `F` on the rippled facet, `T = exp(-(SceneDepth -
  PixelDepth) / ClarityDistance)`, opacity `1 - (1-F) T`, sky and sun glitter weighted by `F`
  (see `build_water_material`).
* **ES3.1**: the older cheap front face, unchanged — the shaped view falloff for opacity, the
  emissive sky gradient weighted by `graze`, **no sun glitter** (`dot` + `saturate` + `pow(…, 300)`
  + 3 multiplies), and **no second scene-depth read**: a depth read inside a translucent pass forces
  a depth resolve on a tile-based deferred GPU, and this plane fills the whole viewport whenever the
  camera is under the surface. The **short** base-colour `DepthFade(250)` stays — it is what makes
  the shallow/deep tint, and one read is affordable.

**`M_CausticLight`** (the sun's light function, pool caustics on desktop) is a constant 1 on ES3.1,
and `PP_Underwater` keeps its screen-space caustics there instead (on desktop that term is switched
off, since the light function already put them in the scene colour).

It also now sets `used_with_static_lighting = False` (the plane never takes part in a lightmap bake
over a fully dynamic scene, and the flag is a whole extra permutation). `blend_mode` is unchanged at
`BLEND_TRANSLUCENT`.

`mobile_switch()` tries `MaterialExpressionFeatureLevelSwitch` first, probing its input pin names
(`Default` then `ES3_1` / `ES31` / `ES3.1` / `Inputs` — the Python connector's names for an array
input have moved between versions), and falls back to `MaterialExpressionQualitySwitch` with the
cheap branch on `Low` and `Medium`. The desktop pin is always wired first, so a half-wired switch
can never black out a branch. **If neither can be wired from Python it logs exactly which two
connections to make by hand** and returns the desktop expression unchanged — the material still
builds, it just does not get the mobile saving. Manual recipe, if you see that warning:

> Open `M_Water`, drop a **FeatureLevelSwitch**, plug the node named in the warning into `Default`
> and the other named node into `ES3_1`, and plug the switch into the pin the `Default` node was
> feeding (Emissive Colour for the glitter switch, the Opacity lerp's `A` for the murk switch).
> Same for `PP_Underwater`'s up-facing mask.

**`PP_Underwater`** — what is and is not legal on mobile:

* **Blendable location.** Already **After Tonemapping**, which is one of only two locations the
  mobile renderer accepts (the other is Before Tonemapping). Unchanged.
* **`SceneTexture: PostProcessInput0`** — supported. Unchanged.
* **`SceneDepth`** (the fog factor) — supported on mobile, *provided* `r.MobileHDR=1`, which the
  After-Tonemapping blendable already requires. The mobile renderer resolves depth into a separate
  target (`SceneDepthAux` on Metal/tiled GPUs); it is not free, but it is one read and it works.
  There is no cvar to switch on — `r.Mobile.SceneDepthAux` controls *how* depth is made available,
  not whether post-process may sample it. Unchanged, but **measure it** in the Metal frame debugger:
  this is the most likely place a depth resolve shows up.
* **`SceneTexture: WorldNormal`** — **not available on mobile.** It is a GBuffer lookup and the
  mobile forward path has no GBuffer, so on ES3.1 the up-facing caustics mask would read back black
  and the caustics would disappear entirely. This is now wrapped in a `mobile_switch()` whose ES3.1
  branch is a constant 1: the below-water world-position mask still confines the caustics under the
  surface, they just also land on walls instead of only on up-facing floor. Cheaper, and the
  alternative was no caustics at all.
* `WorldPosition` in a post-process material is reconstructed from scene depth, so it rides on the
  same depth read and is fine.

---

## 3. The world (unchanged, but counted)

* **Basin fittings** (`AOlympicPoolActor`, `bPoolFittings`: main-drain grates, return inlets,
  underwater lights) are **4** instanced components on top of the pool's 25 counted next: 4 draws,
  about 6,800 triangles, no collision and no shadows.
* **`AOlympicPoolActor`** builds the whole pool from **25 `UInstancedStaticMeshComponent`s** — ~25
  draw calls for floor, walls, coping, grates, deck, lane markings, ropes, blocks, flags, touchpads
  and ladders. This is already the right shape; leave it alone.
* **Lane ropes** (`AOlympicPoolActor::BuildLaneRopes`, off by default via `bLaneRopes = false`) now use
  the runtime-generated procedural ribbed disc float (`UwhLaneFloatMesh.*`: 368 tris LOD 0 with 16-sided slim hub,
  3 thin circular discs with open gaps and 8 radial vanes; 28 tris 8-sided cylinder LOD 1; engine cylinder fallback).
  With the defaults (`LaneCount` 10 → 9 ropes, `LaneRopeFloatDiameter` 12 cm, `LaneRopeFloatLength`
  10 cm, court gap X 1250–3750):

  ```
  floats per rope  floor(5000/10) = 500, minus 250 skipped over the court  =   250
  x 9 ropes                                                                = 2,250 float instances
  + 18 cable segments + 18 hooks                                           = 2,286 instances (6 active ISMs)
  ```

  Down from **972,288 triangles** with the 512-tri engine cylinder to **846,432 triangles** at LOD 0
  and **81,432 triangles** at LOD 1, with the exact same draw calls (and 0 draw calls / 0 triangles
  when `bLaneRopes = false`).
* **`build_uwh_court`** makes **78 `StaticMeshActor`s** (boundary and centre lines, goal and penalty
  arcs, corner arcs, spots, two goal troughs) — 78 draw calls, all `NoCollision` cubes and cylinders
  in two materials. Fine for now; the obvious fix is two ISM components on one actor, which would
  take 78 draws to 2. Deferred.
* Water plane 1 (translucent, full-screen overdraw under water — the GPU item, not the draw-call
  item), ground / sky / sun / clouds / fog ≈ 5, puck 1.

**World total ≈ 110 draws.**

---

## 4. Expected draw counts

Base-pass draws from pawns, by how the pawns happen to be spread. "Nominal" is the realistic
shipping config from `ios_testflight.md` §5 (3v3 + 3 referees); "stress" is the 16-pawn worst case.

| Config | Spread | Pawn base pass | Pawn shadows | World | **Total** |
|---|---|---:|---:|---:|---:|
| Stress 12 bots + 3 refs, **today** | any | 1,140 | ~1,140 | 110 | **~2,390** |
| Stress, after, full-court scrum (everything inside 8 m) | all tier 0 | 1,140 | 72 | 110 | ~1,320 |
| Stress, after, typical spread (3 near, 7 mid, 6 far) | mixed | ~690 | 72 | 110 | **~870** |
| **Nominal 3v3 + 3 refs, after** (3 near, 3 mid, 3 far) | mixed | ~440 | 72 | 110 | **~620** |
| Nominal, after, worst spread | all tier 0 | 684 | 72 | 110 | ~870 |

So: **the nominal config clears the ≤700 budget, the 16-pawn stress config does not** — it lands at
roughly 870 in a normal spread and 1,320 in a scrum where every pawn is inside 8 m of the camera.
That was expected: `ios_testflight.md` §3.4 always said the batcher (item 5 below) is the real fix
and that shadows + low-poly + LOD are what buy you room to test. The triangle budget, meanwhile, is
no longer a concern at all: ~61k from 16 pawns against Epic's ≤500k.

---

## 5. The remaining big item — an ISM batcher (deferred)

`ios_testflight.md` §3.4 item 2, still the proper fix and still not done. Every pawn part is one of
three meshes (Cube, `SM_SphereLow`, `SM_CylinderLow`) with one of a small set of MIDs built in
`ApplyGearMaterials` (black, lens, orange, fin yellow, skin, suit, glove, cap tint per bot, stick).
A world-level batcher actor holding one ISM per (mesh, material) pair **across all pawns** collapses
~1,150 components to roughly **30–40 draw calls**.

The cost is that `UpdateBodyAnimation` moves these every frame, so the batcher must call
`UpdateInstanceTransform(idx, worldXform, /*bWorldSpace*/ true, /*bMarkDirty*/ false)` for ~1,150
instances per frame and `MarkRenderStateDirty()` once per ISM at the end. Keep the
`USceneComponent` joint tree — it is cheap and it is where the animation maths lives — and cache a
`(ISM*, instanceIndex)` handle on each part so the write is a direct index.

Two things this change makes easier for whoever does it:

* the tier arrays already say which parts may be skipped at distance — under a batcher, **do not
  allocate instances** for them rather than hiding them;
* the referee's `bHiddenInGame` parts (14 fist + 9 stick) should get no instance at all.

---

## 6. How to verify

In the editor, in PIE, or in a Development build on device (four-finger tap for the console):

```
stat rhi                      draw-call and primitive counts - the direct read on all of the above
stat scenerendering           pass-by-pass; watch Translucency (the water plane) and ShadowDepth
stat unit                     Frame / Game / Draw / GPU - if Draw dominates it is still draw calls
ShowFlag.Bounds 1             every drawn primitive's bounds: the fastest way to see a tier switch
snorkeler.PawnDetail 0        pin every pawn to full detail
snorkeler.PawnDetail 1        pin to tier 1   -> stat rhi should drop by ~35 draws per pawn
snorkeler.PawnDetail 2        pin to tier 2   -> another ~4 per pawn
snorkeler.PawnDetail -1       back to automatic
r.Mobile.ShowTranslucentOverdraw 1    how bad the water plane is
showflag.PostProcessing 0     the standard A/B for what post-process costs
```

Recipe for a clean before/after:

1. `AddBot Black 700` ×6 and `AddBot White` ×5, `AddReferee` ×3 → the 16-pawn stress config.
2. Park the camera underwater near the puck (`ios_testflight.md` §5, "Underwater-crowd").
3. `snorkeler.PawnDetail 0` then `stat rhi` → the tier-0 number.
4. `snorkeler.PawnDetail 1`, then `2` → the per-tier deltas should match the table in §2.3.
5. Set `bCastBodyShadows` true on a bot in the details panel while PIE runs (it is `EditAnywhere`)
   and re-read `stat rhi` — the delta is that pawn's shadow-pass cost.

Sanity checks that the LOD has not broken gameplay:

* pick up, carry, bump, flick and steal a puck with `snorkeler.PawnDetail 2` forced — the blade tip
  is still where it was, because only meshes were hidden;
* watch the breath bar at tier 2 — `SnorkelTop` is hidden but still measured;
* run a headless batch (`import claude_sim as S; S.batch(...)`) and `S.compare` it against a
  pre-change batch — the LOD is compiled out of that path by `FApp::CanEverRender()`, so the
  metrics should be within the usual seed noise.

---

## 7. What Windows will notice

Two things, both deliberate:

1. **AI and referee pawns no longer cast dynamic shadows.** 15 of the 16 swimmers lose their
   shadows; the human keeps theirs. Underwater, with the sun overhead and the pool floor 3 m down,
   those shadows were faint. Set `bCastBodyShadows` back to true on a bot in the details panel to
   compare, or delete the `if (bAiPawn || bReferee)` line in `BeginPlay` to restore the old
   behaviour everywhere.
2. **Distant pawns lose small detail.** Past 8 m their fingers, glove padding, mask lens and strap,
   snorkel and ear guards go; past 20 m so do the hands. At 8 m a finger segment is a couple of
   pixels. `bDistanceDetailLod = false` (or `snorkeler.PawnDetail 0`) restores the old behaviour.

Everything else is invisible on Windows: the low-poly sphere at the scale these render (a 13 cm
shoulder ball) is indistinguishable, the `M_Water` and `PP_Underwater` mobile branches only exist on
ES3.1, and `bReceivesDecals` / `SetCanEverAffectNavigation` change nothing the project uses.

---

## 8. APIs used here that could not be verified by compiling

This branch cannot build. The following were checked against the 5.5/5.6/5.8 Python and C++ docs but
not compiled or run:

| API | Risk | Mitigation in the code |
|---|---|---|
| `unreal.GeometryScript_Primitives.append_sphere_lat_long` / `append_cylinder`, `GeometryScript_AssetUtils.copy_mesh_to_static_mesh` | Signatures verified against the 5.5 Python docs; the **GeometryScripting plugin is not enabled in this `.uproject`**, so this route will simply raise | `try/except` → falls through to MeshDescription |
| `unreal.MeshDescriptionBase.set_vertex_instance_normal` | Documented on some versions, absent from the 5.x page for `StaticMeshDescription` | wrapped in its own `try/except`; normals are recomputed at build time if it is missing |
| `unreal.StaticMesh` created via `AssetTools.create_asset(..., unreal.StaticMesh, None)` (no factory) | Epic's own procedural-mesh snippet does this, but a `None` factory is unusual | whole route is in a `try/except` → falls through to OBJ |
| MeshDescription triangle **winding** | UE wants clockwise-from-the-front; asserted, not observed | `LOWPOLY_MESH_DESC_CLOCKWISE` toggle at the top of `build_level.py`, documented in §2.2 |
| `MaterialExpressionFeatureLevelSwitch` input pin names from Python (`ES3_1` …) | The Python connector addresses array inputs by name and those names have moved | probes 4 spellings, falls back to `QualitySwitch`, then to "desktop graph unchanged + a warning naming the two manual connections" |
| `used_with_instanced_static_meshes`, `used_with_static_lighting` property names | Standard `UMaterial` UPROPERTY names | set through `set_props()`, which probes and warns instead of aborting |
| OBJ import through `AssetImportTask` + `FbxImportUI` in 5.8 (Interchange may own OBJ now) | The options object may be rejected | options are set in a `try/except`; the task still runs with importer defaults |
| `/Engine/BasicShapes/Cylinder` triangle count (~190) | Taken from `ios_testflight.md` §3.4, which says "measure these, don't trust my numbers" | only affects the estimates in §2.2 / §3, not any code path |
