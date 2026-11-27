# Referees' table, scoreboard and table officials

Code: `Source/PoolSnorkeler/SnorkelerRefTable.h/.cpp` (`ASnorkelerRefTable`,
`ASnorkelerTableOfficialController`), spawned by one delimited block at the top of
`ASnorkelerGameMode::BeginPlay`. Presentation only: nothing in the match logic reads it.

## Spawn

`ASnorkelerGameMode::BeginPlay`, right after `Super::BeginPlay()` and before the setup-menu early
return, so the table exists in the menu, free swim, 1v1, 3v3 and 6v6, in every venue:

* only when `FApp::CanEverRender()`: the headless `-nullrhi` sim batches never spawn it;
* the class is found by name (`/Script/PoolSnorkeler.SnorkelerRefTable`), so the game mode needs no
  include; it is spawned at the origin and places itself;
* skipped if one is already in the level (so a hand-placed table wins).

## Placement

| | |
|---|---|
| Table centre (`DeckSpot`) | X 2500 (court centre line), Y -270, Z = deck height (trace, fallback 0) |
| Faces | +Y, toward the pool (the in-water Side referee covers the NORTH sideline, so the table is on the south one) |
| Footprint | table X 2340..2660, Y -230..-310; officials at X 2375 / 2625, Y -365 (capsule to Y -403) |
| Height | table top Z 76, board Z 76..191, officials' heads ~180 |
| Clear box it must stay inside | X 2150..2850, Y -450..-80, Z 0..300 (kept clear in every venue) |

Pool shell near Y 0 (from `AOlympicPoolActor::BuildShell`): inner wall face Y 0, wall and coping
Y 0..-34 (coping lip Z 0..4), gutter grate Y -34..-59, deck from Y -59 outward (top Z 0). The table's
front edge is 171 cm clear of the grate, so it stands on the deck, and it sits past the 120 cm
reach of the climb-out probes (plus the 38 cm walking capsule), so climbing out at the centre line
still lands on the deck in front of it.

Collision: both instanced parts are `BlockAll` with **`ECC_Camera` ignored**. A player on the deck
cannot walk through the table, but the spring-arm probe never sees it, so the third-person boom does
not collapse when swimming along the south wall or climbing out beside the table. Text is
`NoCollision`.

## Table and scoreboard (actor-local cm, +Y toward the pool)

* **Light parts** (one `UInstancedStaticMeshComponent`, M_Plastic tint 0.82 grey): table top
  320 x 80 x 4 at Z 72..76; the Black team panel 84 x 1.2 x 80 on the right half of the board face,
  Z 108..188.
* **Dark parts** (one ISM, near black): four 6 x 6 x 72 legs, a 314 x 3 x 46 front skirt facing the
  pool, the board base 196 x 34 x 4 on the table top, the board housing 188 x 14 x 111 (Z 80..191,
  front face at +15). The dark left half is the White team panel and the band under both panels is the
  status strip.
* **Text** (`UTextRenderComponent`, engine `RobotoDistanceField` font and `DefaultTextMaterialOpaque`,
  both set by the engine component's constructor, 2.5 cm proud of the housing, yawed 90 so it faces
  +Y and reads left to right along +X, i.e. White on the left seen from the water):

| Component | Where (X, Z) | World size | Colour | Content |
|---|---|---:|---|---|
| `WhiteLabelText` | -46, 178 | 18 | white | `WHITE` |
| `WhiteScoreText` | -46, 138 | 64 | white on dark | `ScoreWhite` |
| `BlackLabelText` | +46, 178 | 18 | black on light | `BLACK` |
| `BlackScoreText` | +46, 138 | 64 | black on light | `ScoreBlack` |
| `StatusText` | 0, 94 | 20 | amber | status line, below |

Digits are ~45 cm tall: about 20 px at 20 m and 40 px at 10 m on a landscape iPhone at FOV 90.

Status line, from the game mode:

| State | Text |
|---|---|
| `IsAwaitingSetup()` (setup menu up) | `CHOOSE A GAME` |
| `IsFreeSwim()` | `FREE SWIM` |
| `GoalSignal` / `PuckReturn` | `GOAL WHITE` / `GOAL BLACK` (`LastGoalText`) |
| `Ready` | `READY` |
| `Playing`, within `BuzzerFlashSeconds` (3 s) of `LastBuzzerTime` | `PLAY!` |
| `Playing` | `PLAY  1v1` / `PLAY  3v3` / `PLAY  6v6` |
| no `ASnorkelerGameMode` | `UNDERWATER HOCKEY` |

**Update:** the actor ticks every `RefreshInterval` (0.2 s), reads `ScoreWhite` / `ScoreBlack` and the
state above, and calls `SetText` only when a string differs from what is shown (a `SetText` rebuilds
the text mesh), so a static board costs a string compare five times a second.

## Table officials

Two `ASnorkelerCharacter` pawns (`Table-1`, `Table-2`), spawned by the table 0.5 s after its
BeginPlay (a venue may still be adding its deck), standing on the deck behind the table either side of
the board, facing the pool.

* **Flags before `FinishSpawning`:** `bAiPawn` (no ambience, post-process, boom or FPV; body shadows
  off) and `bSpectator` (skipped by `GetTeamPlayers`, so rosters, formations, threat scans, the
  referees' player avoidance and the sim sampler never see them; `UpdateAutoPilot` ignores them).
  **Not** `bReferee`, so they are never in `Referees`, never chosen as goal referee and never get the
  water-referee kit logic.
* **Standing:** placed at deck Z + capsule half-height + 2 cm (deck Z from a WorldStatic/WorldDynamic
  trace that ignores the table), `MOVE_Walking`, no movement input. They are outside the water's XY
  box, so the swim entry, the puck pick-up band and steals can never involve them. If no deck is found
  after 10 tries (5 s) they are stood at the table's Z with movement disabled rather than falling.
* **Brain:** `ASnorkelerTableOfficialController` (an `AAIController`, not an
  `ASnorkelerAIController`) overrides `UpdateControlRotation` to aim the control rotation at the puck
  (interp 2.6 / 3.4 per second, so the two heads do not move in lockstep) and never calls
  `FaceRotation`. The pawn's head look follows it within +/-70 yaw, +/-45 pitch; the body keeps facing
  the pool.
* **Look:** an orange shirt and shorts plus orange gloves. `bSuitCoversTorso` is set through
  reflection before `FinishSpawning`, which moves the torso into the body's Suit section. The Suit and
  Glove slots of the `SkinnedBody` component are then tinted `OfficialShirtColor` (1.0, 0.42, 0.0),
  the same orange as the water referees' vest. Mask, lens, strap, the snorkel pieces and the cap with
  its ear guards are `SetHiddenInGame(true)`. The pusher and fins are already stowed on the deck.
  Skin tone varies by actor name like the bots'.
* **Why they stand:** there is no seated pose, and a sit would mean editing the character's
  animation code. They stand behind the table, clear of the board, so a viewer in the water sees both
  of them.

### Gaps in the character's public API (worked around, not edited)

* No public tint hook for a non-referee shirt. The referee shirt section (`Top`) is only built with
  `bReferee`, and the `SkinnedBody` pointer is protected. Worked around by setting `bSuitCoversTorso`
  through reflection, finding the `SkinnedBody` component by name and setting its material slots. A
  public `SetShirtColor(FLinearColor)` / `bTableOfficial` build option would be cleaner (and would let
  the shorts stay dark).
* No public way to hide the swim kit (`GearMeshes` is protected). Worked around by component name
  prefix (`Mask*`, `Snorkel*`, `Cap*`).
* `SetDetailTier` and `bCastBodyShadows` are protected. Shadows are already off for any `bAiPawn`.
  The tier is pinned by writing `DetailTier1Distance = 0` through reflection, so the officials drop to
  tier 1 (coarser body, mitten hands, 30 Hz skinning) on their first LOD update and to tier 2 past
  20 m.

## Render budget (iPhone)

| What | Base-pass draws | Shadow-depth draws |
|---|---:|---:|
| Table + board: 2 ISMs (light, dark), instanced | 2 | 2 |
| Scoreboard text: 5 `UTextRenderComponent`s | 5 | 0 (`CastShadow` off) |
| Each official: `SkinnedBody` skin + suit + glove sections, `HeadSkin` (kit hidden, `Top` empty) | 4 x 2 = 8 | 0 (`bAiPawn`) |
| **Total** | **15** | **2** |

That is under a quarter of one bot in the water at tier 0 (28 draws). Triangles: 36 for the table
cubes, a few hundred for the text quads, and about 2,250 per official at tier 1. CPU: two extra pawn
ticks (pose, animation, 30 Hz CPU skinning at tier 1), two trivial controllers and a 5 Hz scoreboard
poll. Nothing is spawned under `-nullrhi`.

## Not verified (no editor or device view here)

Compiled for iOS only; never seen rendered. On the phone, check:

1. **Placement:** from the centre spot at the surface, looking south (-Y), the table sits on the deck
   past the gutter at the centre line, not floating and not sunk into the deck. The two officials
   stand on the deck behind it, clear of the board, facing the pool.
2. **Reading direction:** `WHITE` is on the LEFT and `BLACK` on the right, and the text is not
   mirrored. If it is mirrored or faces away, the TextRender yaw in `SnkRefTableMakeText` needs 90 -> -90.
3. **Legibility** at 10 m and 20 m. `DefaultTextMaterialOpaque` is a lit material: in a dim indoor
   venue the white digits may read grey. If so, raise the ISM light colour, or give the text an unlit
   material that gets cooked.
4. **Live update:** the score changes on a goal; the status line goes
   `CHOOSE A GAME` -> `READY` -> `PLAY!` -> `PLAY  3v3` -> `GOAL WHITE` -> `READY`; free swim shows
   `FREE SWIM`.
5. **Officials' look:** orange top and shorts, orange hands, no mask, snorkel or cap. Heads turn to
   follow the puck.
6. **Camera:** swim along the south wall near X 2500 and climb out there. The boom should not snap in
   because of the table, and climbing out should still land on the deck.
7. **Budget:** `stat rhi` in 6v6 should rise by about 15 draws with the table in view.
