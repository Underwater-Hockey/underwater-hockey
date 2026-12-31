# Venues: indoor, outdoor and beach pools

The home menu has a **SETTINGS** page with a **VENUE** choice: INDOOR POOL, OUTDOOR POOL or BEACH
POOL. Choosing a venue applies it straight away (no level reload) and remembers it across app
launches. The default is OUTDOOR POOL.

Code: `Source/PoolSnorkeler/SnorkelerVenue.h/.cpp` (`ASnorkelerVenue`, `EUwhVenue`), plus the menu
in `SnorkelerPlayerController.*` and `SnorkelerHUD.*`.

## 1. Why the venues are runtime dressing and not maps

There is one level, `/Game/Pool/Maps/PoolLevel`. `Scripts/build_level.py` builds it inside the
Windows editor, and no editor is available on the Mac side. So a venue is **C++ dressing layered
onto that one level at runtime**:

* The pool, water, UWH court, kerbs, goals and PlayerStart are the same in every venue.
* The venue actor adds instanced static meshes of the engine's Cube / Cylinder, tinted with
  `UMaterialInstanceDynamic`s over `M_Plastic` (`Color` / `Roughness`). It also uses `M_Deck` and
  `M_Metal` as they are.
* It finds the level's own lights, fog, clouds, grass and water at runtime (`TActorIterator`, by
  component class, never by actor name) and adjusts them.

No new .uassets. Every material is a soft path with `BasicShapeMaterial` as the fallback. Every
asset used is already referenced by PoolLevel, so the cook ships it without a
`DirectoriesToAlwaysCook` entry.

## 2. The three venues

Coordinates in cm. The pool interior is X 0..5000, Y 0..2500; the deck ring's outer edge is
X -630..5630, Y -630..3130 at Z 0; the grass sits at Z -20.

### INDOOR POOL: a covered hall

| Part | Geometry | Material |
|---|---|---|
| Floor | the deck ring continued out to the walls, top Z 0 | `M_Deck` |
| Walls | hall interior X -1600..6600, Y -1500..4300, 40 cm thick; tiled band Z 0..220, wall 220..650, glazing 650..950, wall 950..1150 | wall / tile band / glass tints |
| Roof | slab Z 1150..1190, with two frosted roof-light strips along the pool (Y 250..750, 1750..2250) | wall / glass tints |
| Steel | mullions every 6 m, trusses every 8.2 m at Z 1060..1150, purlins along the roof-light edges | `M_Metal` |
| Light fittings | 21 slim boxes hung at Z 980..1000 in three rows over the pool | white tint |
| Stand | 6 stepped tiers on the north side, X 400..4600, Y 3330..4300, up to Z 360 | seat blue |
| Banners | club banners (170 x 300) every 9 m along the south wall and at both ends of the north wall, above the tiled band, with a white stripe | banner red / blue / white |

Lighting (all tunables under `Venue|Indoor`):
* Sun intensity x0.45, cool white.
* Sky light x0.8, warm tint.
* Fog density x0.5, starting at 15 m, warm grey.
* Clouds hidden, grass hidden.
* The water's emissive "sky" reflection is retinted to a grey ceiling, and its glitter drops to 1.2.

**Why there are no lamps:** the dressing casts no shadows, and the roof in particular does not
shadow the hall. The sun then stands in for daylight through the glazing plus the fittings. Two
reasons for this design:
* The iOS config renders **no dynamic point lights at all** (`r.MobileNumDynamicPointLights=0`).
* A roof that shadowed the hall would leave its lighting to one mobile shadow cascade.

### THE POOL DECK: the kit every pool has (all three venues)

`BuildDeck`, built with whichever venue is chosen first and shown in every venue. Placed round what
already stands on the deck (flag posts at X 500 / 4500, ladders at X 1000 / 4000, starting blocks on
both end decks, the referees' table box and the chief referee's station at X ~2950 on the south
side). Nothing has collision or casts a shadow.

| Part | Where | Geometry |
|---|---|---|
| Lifeguard chair | north deck, X 2500, Y 2840, facing the pool | 4 splayed legs, rails, seat 175 cm up, backrest with a red band, rear ladder, rescue tube |
| Team benches | north deck behind the sub boxes, centred X 2000 / 3000, Y 2900 | 5.6 m, three wood slats + two back slats on steel legs |
| Pace clocks | west end deck (-430, 2780) facing +X, east end deck (5430, -280) facing -X | post, dark body, white dial, 12 ticks, minute hand, red sweep hand |
| Lane-rope reels | east end deck, X 5360, Y 560 / 1940, axle along Y | flanges, three wound ropes in blue / white / red (the ropes are off over the UWH court), A-frame legs, wheels |
| Kickboard rack | west end deck (-420, 330) | steel frame, two shelves of blue / yellow boards, slightly skewed |
| Lifebuoys | posts at X 1500 / 3650 south and 1450 / 3550 north | ring of 12 segments, orange / white in pairs, facing the water |
| Bins | the four deck corners | green cylinder + dark lid |
| Deck markings | along both long sides (south Y -175, north Y 2675) | TextRender painted flat: NO DIVING alternating with 3.0 M, read standing on the deck facing the water (`DeckMarkingColor`) |

### OUTDOOR POOL: the level's own look, plus a fenced lawn

`BuildOutdoor` adds, on the grass (none of it touches the saved level's lights or planes):

| Part | Geometry |
|---|---|
| Fence | 80 cm off the deck edge, 1.5 m: posts every 2.5 m, top and bottom rails, pickets every 15 cm; a 3 m gate on the west side (Y 1100..1400) |
| Path | deck tiles from the gate to the changing block |
| Changing block | X -3200..-2000, Y 250..2250, 3.3 m: walls, overhanging flat roof, two blue doors and two window bands facing the pool, a CHANGING ROOMS sign (TextRender, hidden in the other venues) |
| Trees | 12 round the lawn: trunk + three overlapping low-poly crowns (`SM_SphereLow`, engine sphere as fallback) |
| Lawn | 4 blue umbrellas with a pair of loungers each, north of the fence |
| Showers | deck corners (-330, 2980) / (5330, 2980): column, arm, rose, button, drain plate |

The level itself is still restored exactly: on the first switch, the venue actor records the original values:
* sun intensity and `FColor`;
* sky light intensity and colour;
* fog density, start distance and colour;
* each cloud's and grass plane's visibility;
* the water plane's material.

Choosing OUTDOOR writes those values back, **exactly**. Light colours are restored as the saved
`FColor` plus `MarkRenderStateDirty`, not through `SetLightColor`, whose sRGB round-trip could be
off by a unit. The water gets its original material back, not a MID.

### BEACH POOL: sand, sea, palms

| Part | Geometry | Material |
|---|---|---|
| Sand | replaces the grass footprint at Z -20 out to ~200 m, plus a shore ramp down to Z -80 between Y -2400 and -3200, then a coarse ring on to 10 km north, west and east | sand tint, rough 1.0 |
| Sea | opaque, glossy plane at Z -60 to the south, emerging at about Y -2930, out to 10 km | deep blue, rough 0.06 |
| White | foam line at the waterline, parasol poles, 10 loungers, lifeguard tower | white tint |
| Palms | 12 palms, each a curved 5-segment cube trunk plus 8 drooping fronds; none in front of the referees' table | trunk / frond tints |
| Canopies | 5 parasols plus the tower roof (flattened engine cylinders) | red tint |
| Showers | two deck showers at the north corners, as outdoors | steel / dark |

The sea lies to the south, behind the referees' side, so the long shot across the pool ends in a
horizon.
* **Opaque on purpose:** a translucent sea would add a second full-screen overdraw layer on top of
  the pool water, which is already the biggest GPU risk (`ios_testflight.md` 7.1).
* **Tiled large planes:** sand and sea are cut into 50 m tiles. Mobile computes fog per vertex, and
  a single 200 m triangle fogs as if all of it were as far away as its corners.
* **To the horizon:** past ~200 m the sand (north, west, east) and the sea (south, plus west / east
  of the near beach) carry on to 10 km in 2.5 km tiles (`HorizonFar`, `HorizonTile`). Wherever the
  ground stops above the horizon, the sky atmosphere draws its own dark planet ground in the gap,
  which read as a dark wall standing on the horizon. The ring's coarse tiles over-fog on iOS, but
  it is only ever a sliver at the horizon, where haze is what it should look like.

Lighting (under `Venue|Beach`):
* Sun x1.15, warm.
* Sky light x1.1.
* Fog density x0.6 (clearer air, so the horizon reads), pale blue.
* The water reflection is more turquoise, and glitter rises to 3.5.

## 3. The reserved deck area

Another team's referees' table and scoreboard will stand on the south deck:
**X 2150..2850, Y -450..-80, Z 0..300** (`ASnorkelerVenue::GetReservedDeckBox`).

* **Enforced in code:** every instance goes through `AddChecked`, which refuses (and logs
  `[Venue] ... would stand in the referees' table area; skipped`) anything whose bounds reach into
  that box, shrunk by 1 cm.
* **Designed clear:** by design nothing comes near it. The indoor south wall is at Y -1500, the
  south floor strip ends at the deck edge (Y -630), and the stand is on the north side. The beach
  palms and tower on the south side are at Y <= -1250.
* **Lit indoors:** no part of the indoor dressing casts a shadow, so the box gets the same sun and
  sky light as the deck. The nearest hanging geometry is the fittings at Z 980.

## 4. Menu and controls

Home page (`ESnorkelerMenuPage::Main`):
* RESUME (once a game runs), then the 2x2 grid FREE SWIM / 1 v 1 / 3 v 3 / 6 v 6.
* A slim **SETTINGS** tile under the grid whose second line names the current venue.

Settings page (`ESnorkelerMenuPage::Settings`):
* Title SETTINGS, subtitle "world details".
* A **VENUE** heading over a row of three tiles; the one in use is highlighted with a "current"
  badge.
* **BACK** pinned to the bottom of the safe area. Later options (a heading and a row each) go
  between the venue row and BACK, and BACK moves down if they ever reach it.

| Input | Home page | Settings page |
|---|---|---|
| Touch / mouse | tap a tile | tap a venue (applies now, stays on the page) or BACK |
| Keys | 1-4 setups, **5 settings** | **1 / 2 / 3** indoor / outdoor / beach, **0** or **BackSpace** back |
| Console | `Venue indoor` / `Venue outdoor` / `Venue beach` (works with the menu closed too) | same |

Every open or close of the menu starts on the home page. The layout is built in viewport pixels by
the controller, which also hit-tests it. The HUD only paints it, subtracting `CanvasOrigin`, exactly
like the rest of the menu.

## 5. Persistence

`GConfig` in **`GGameUserSettingsIni`**:
* section `[/Script/PoolSnorkeler.SnorkelerVenue]`
* key `Venue=Indoor|Outdoor|Beach`
* flushed immediately on every choice, so a force-quit straight afterwards still remembers it.

Where the file lives:
* **iOS:** `IOSPlatformFile` maps writes into the app's own Documents / Library container, never
  `Library/Caches`, so the OS does not purge it and it survives app updates. It is removed with the
  app.
* **Desktop:** `Saved/Config/<Platform>/GameUserSettings.ini` (PIE uses the editor's).

Why this rather than a `USaveGame` slot: it needs no extra UCLASS, and it is the file the engine
already uses for per-user settings.

## 6. Render budget

One `UInstancedStaticMeshComponent` per (mesh, material) pair = one base-pass draw. No part casts a
shadow, so there are **zero added shadow-depth draws**. Parts of the venues not in use are hidden
(`SetVisibility(false)`, collision off) and cost nothing. Each venue is built the first time it is
chosen, and at no other time.

| Venue | Added parts (draws) | Instances | Triangles | Hidden level draws | **Net draws** |
|---|---:|---:|---:|---:|---:|
| Deck (every venue) | 13 ISMs + 8 deck markings | ~190 cubes + ~65 cylinders | ~2,300 + ~12,300 = **~14,600** | 0 | **+21** |
| Outdoor | 13 ISMs + 1 sign | ~1,470 cubes (the fence is ~1,360 of them) + ~30 cylinders + 36 low-poly spheres | ~17,600 + ~5,700 + ~6,000 = **~29,300** | 0 | **+14** |
| Indoor | 10: floor, wall, tile band, glass, steel, fittings, stand, 2 banner colours + stripe | 241 cubes | ~2,900 | 8 grass planes | **-1** |
| Beach | 8: sand, sea, white, trunks, fronds, canopies, shower steel + dark | 451 cubes + 6 cylinders | ~5,400 + ~1,150 = **~6,550** | 8 grass planes | **-2** |

The level itself has 8 grass planes: 4 strips reaching 200 m past the deck and 4 coarse ones on to
10 km (`build_horizon_ground` in `Scripts/build_level.py`), so the outdoor view pays 4 draws more than
it did when the grass stopped at 200 m. Those 4 draws are what keep the edge of the world below the
horizon (section 8).

Indoor breakdown, by instance count: floor 14, wall 52, tile band 16, glass 26, steel 94,
fittings 21, stand 18. Beach: sand 106 (62 near + 44 in the 10 km ring), sea 148 (108 near + 40 ring), white 41, trunks 60, fronds 96, canopies 6. The
engine Cylinder's ~190 triangles is the same unverified figure `ios_rendering.md` uses.

Against the budget in `ios_rendering.md` section 4 (world ~110 draws, <= 700 per view): a few
draws, and a few thousand triangles against a ~61k pawn total and a 500k ceiling. Occlusion culling
still applies per component.

GPU notes:
* Indoors, the clouds are hidden, which saves their cost.
* The beach sea is opaque (no added overdraw).
* All venue materials are the cheapest lit kind (`M_Plastic`: constants only).

## 7. Headless and editor behaviour

* **Render-less processes:** `ASnorkelerVenue::FindOrSpawn` and `ApplySavedVenueOnce` return early
  unless `FApp::CanEverRender()`. A `-nullrhi` process or a sim batch never spawns the actor, never
  touches the level and never reads the ini.
* **Who spawns it:** the player controller, from its own `BeginPlay` (local controllers only).
  `FindOrSpawn` applies the saved venue straight after spawning, because an actor spawned while the
  world is still routing BeginPlay is not guaranteed one of its own. `ApplySavedVenueOnce` guards
  against a second apply.
* **Game mode untouched:** it has no venue code.
* **Collision:** the hall floor, walls, stand, sand and sea block the walking player while their
  venue is shown, so nobody walks out of the hall or falls off the world at the beach. The grass
  planes keep their collision at Z -20 when hidden, underneath floor and sand that are at or above
  that height.

## 8. Tuning and what was not verified

Every colour, intensity scale, fog value and water-reflection value is `EditAnywhere` on
`ASnorkelerVenue` under `Venue|Materials`, `Venue|Indoor` and `Venue|Beach`. There are no
per-venue light rotations: the sun keeps the level's own direction, because changing a stationary
light's mobility at runtime changes the mobile shading path.

Not seen yet (no editor or device view was available when this was written):
* the look of either new venue, including whether the indoor exposure and fog feel right;
* whether the water MID's reflection colours sit well against the new surroundings;
* whether the parasol backrests tilt the intended way (`FQuat` about X, -55 deg);
* the capture log line on device: `[Venue] captured level: sun yes, sky light yes, fog yes,
  1 cloud(s), 8 ground plane(s), water yes` (4 near grass strips plus the 4 `Ground_Far_*` strips to
  10 km). A `NO` or a `0` there means that part of the look will
  not switch.

## Pool sizes (50 m and 25 m)

Players can choose **POOL** (`50 M` or `25 M`) on **GAME SETTINGS** (or via console `Pool 50m|25m`). Both pool sizes work in all five venues (Outdoor, Indoor, Beach, Night, Natatorium) without changing hall, garden, or beach outer boundaries — the deck expands inward to meet the smaller pool cleanly on all four sides, and deck props (referees' table, scoreboard, officials, signal station, benches, lifebuoys, clocks, signs) reposition relative to the active pool edge.

- **50 m Olympic pool (`50m`, default):** `X 0..5000`, `Y 0..2500`, `Z -300..-10` (10 lanes × 2.5 m, 0 m edge margin). Supports both **Standard (`25 × 15 m`)** and **Club (`21 × 12 m`)** courts.
- **25 m Club pool (`25m`):** `X 1250..3750`, `Y 590..2190`, `Z -300..-10` (25 × 16 m: 6 lanes × 2.5 m + 0.5 m edge margins). Keeps the `21 × 12 m` Club court centred at `(2500, 1250)` so the north substitution boxes (`Y 1860..2160`) remain in water and the end kerbs (`X 1406 / 3594`) have 156 cm clearance behind each goal. Standard `25 × 15 m` does not fit; choosing `25 M` locks **COURT** to Club.
- **Depth:** `3.0 m` in both pools (within CMAS Underwater Hockey Rules Vol. 1, Version 13, Feb 2025, Rule 2.1: 2.00–3.65 m) so dives, breath, and play remain directly comparable.
- **Materials:** `MPC_PoolBounds` (`PoolBounds`, `CourtBounds`, `LaneParams`) drives `M_Water` underside TIR reflection, `M_CausticLight` in-pool mask, and `M_Deck` edge wetness at runtime (falling back to 50 m defaults if the collection cannot load).


## Club Pool at Night (`Night`) & University Natatorium (`Natatorium`)

Two additional runtime-dressed venues live in their own source files (`SnorkelerVenueNight.cpp` and `SnorkelerVenueNatatorium.cpp`) as part of `ASnorkelerVenue`, using the same single-level instanced C++ architecture (no level reload, soft paths with `BasicShapeMaterial` fallback for solid parts, exact restoration of OUTDOOR world state). One small additive unlit material (`Content/Pool/Materials/M_SoftGlow.uasset`, built by `build_soft_glow_material` in `Scripts/build_level.py`) provides soft radial light halos and soft-edged rectangular clubhouse windows on both PC and ES3.1; if the asset is missing, the code logs a warning and skips the additive glow quads (no crash; lamp bezels/lenses, masts, and structures still render normally).

- **Enum & tokens:** `EUwhVenue::Night` (`"night"`) and `EUwhVenue::Natatorium` (`"natatorium"`) are appended after `Beach` and before `Count`, keeping saved choices, replays, number keys (`1–3` for the original three venues; `4–9` keep their existing bindings), and menu action IDs (`SnorkelerMenuAction_VenueFirst = 200`, room for 5 venues before 300) unchanged. All five venues are reachable by keyboard (Arrow keys + Enter), gamepad, mouse, touch, and console (`Venue night|natatorium`). Menu tile label is **NIGHT POOL** (and natural equivalents in all 10 languages), tile text lower limits stay readable on phone (`>= 10 pt` label, `>= 9 pt` detail, verified across all 10 languages × 5 venues), and the key hint lists Arrows / Enter alongside `1-3`.
- **Club Pool at Night (`SnorkelerVenueNight.cpp`):**
  - Outdoor club pool after dark: deep night-blue sky via `USkyAtmosphereComponent` tint (plus an `IsSky` mobile sky-dome mesh on ES3.1) and dark blue night fog (`0.42×` density), clouds hidden, original grass hidden (`Snapshot.Ground`) and replaced by darkened `NightGround`, directional light dimmed without rotating the non-Movable light (`0.07×` PC / `0.13×` ES3.1, `bCastShadows = false`, `bAtmosphereSunLight = false`, light function disabled so no sun disc/glitter/shafts or hard daylight shadows), and `USkyLightComponent` configured with a non-black lower hemisphere fill (`SetLowerHemisphereColor`) and tuned intensity (`1.15×` PC / `4.6×` ES3.1) so vertical scenery, officials, scoreboard, dark club fence, and clubhouse stay readable on ES3.1 where dynamic point lights are disabled. On switches to/from `Night` or `Natatorium`, `ASnorkelerVenue::BeginSkyCaptureFlush` temporarily disables real-time sky-capture time-slicing (`r.SkyLight.RealTimeReflectionCapture.TimeSlice = 0` for 2 frames on PC / 4 frames on ES3.1, ticking even while paused on the Settings menu, and holding ES3.1 `Night` sky intensity at `0.35×` while async mobile irradiance readbacks flush) so players see no daylight flash when switching into Night and no dark delay returning to Outdoor.
  - Six deck floodlight masts derived from the active `PoolBox` (3 south, 3 north, aligned to pool edges in both 50 m and 25 m pools) with angled hoods, bright warm-white lamp heads, soft radial floodlight halos (`M_SoftGlow`), and soft warm deck light pools; a west-side clubhouse with dark walls and soft-edged rectangular lit windows (`M_SoftGlow` rect mode); a dark club perimeter fence with posts and rails; trees; and recessed underwater wall lamps (bezel + bright core + soft radial halo via `M_SoftGlow`) along all four active pool walls (reused/rebuilt in place on pool-size change with zero component or MID growth).
  - On PC, ten shadowless point lights (`CastShadows = false`, `SpecularScale = 0`, large `SourceRadius`/`SoftSourceRadius`: 4 underwater + 6 deck lights aligned with the 6 mast positions) are created once and repositioned in place on pool-size switches (no destroy/recreate resource-cleanup hitches). On ES3.1 (`r.MobileNumDynamicPointLights=0`), night ambience and readability come from sky light (with lower-hemisphere fill), weak directional light, `M_SoftGlow` radial/rectangular glows, and water/underwater post-process tuning.
  - Underwater post-process (`ASnorkelerVenue::ApplyUnderwaterPostProcessToWorld` called on swimmer, coach, and belt cameras): disables sun shafts (`ShaftStrength = 0`, `SunGlow = 0`), reduces caustics to weak ripples (`CausticStrength = 0.08`), and applies night `FogUp`/`FogDeep` tints while keeping the puck, lines, goals, and both teams readable.
- **University Natatorium (`SnorkelerVenueNatatorium.cpp`):**
  - Large modern indoor competition hall (`17.8 m` roof `SnkNatRoofZ`, `14.8 m` truss bottom chord vs `10.0 m` in Indoor Pool) with exposed triangular steel roof trusses, a full-length south daylight glass curtain wall with mullions and bright skylight panels, 10-tier raked spectator seating (`Tiers = 10`) on the north side with central stairs/aisles and handrails, a large east end-wall scoreboard (`CORALBAY UNIVERSITY`, made-up proper name kept identical in all 10 languages), west end-wall record boards, and navy-and-gold university banners.
  - Sky light uses a bright daytime lower-hemisphere fill and elevated intensity on ES3.1 (alongside bright ceiling/skylight/window tints) so the ceiling, trusses, and south glass wall read as a bright daytime hall on both PC and ES3.1 without Lumen GI.
  - Coach camera overhead height clamps safely below the Natatorium truss ceiling (`CoachCameraPawn.cpp`).
- **Branch decisions for existing `Indoor`/`Beach` checks:**
  - Clouds hidden: `Indoor`, `Night`, `Natatorium` (shown in `Outdoor`, `Beach`).
  - Original grass (`Snapshot.Ground`) hidden: `Indoor`, `Beach`, `Night` (replaced by `NightGround`), `Natatorium` (shown in `Outdoor`).
  - Sun light function / underwater sun shafts: enabled in `Outdoor`, `Beach`, `Indoor`, `Natatorium`; disabled in `Night` (`ShaftStrength = 0`, `SunGlow = 0`, `CausticStrength = 0.08`).
  - Coach camera roof clamp: `10.0 m` hall in `Indoor`, Natatorium truss ceiling in `Natatorium`, unconstrained outdoors (`Outdoor`, `Beach`, `Night`).
  - Minimal graphics preset scenery hiding (`SnorkelerGraphicsSettings.cpp`): hides `NatatoriumStand*`, `NightTrunks*`, and `NightCrowns*`.
