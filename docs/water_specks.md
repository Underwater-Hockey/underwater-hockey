# Specks in the water

Pool water is never perfectly empty. Even a well-filtered competition pool carries a little fine
matter (lint, skin flakes, the odd bubble too small to rise quickly), and a diver sees it as a few pale
specks that hang almost still and slide past as they swim. That sliding is most of what tells the eye
it is moving through water rather than flying over a tiled floor. `ASnorkelerWaterSpecks` adds it.

It is meant to be barely noticeable. In a still picture you have to look for it; in motion it reads as
depth. If it ever reads as snow or murk, lower `SpeckCount` or the sizes.

## What is drawn

- One `UInstancedStaticMeshComponent` of the engine cube, squashed into crumbs 0.18 to 0.45 cm long
  (`SizeMin`, `SizeMax`), in a pale `M_Plastic` instance (fallback: the engine's basic shape material;
  with no mesh there are simply no specks). No collision, no overlap events, no shadow, no navigation,
  no distance-field or indirect lighting, no decals, no ray tracing. Nothing in gameplay reads it.
- `SpeckCount` 180 specks on desktop and `MobileCountScale` 0.6 of that (108) on iOS, Android and the
  ES3.1 renderer, in a `FieldSize` 500 cm box that follows the camera.
- Only an underwater camera sees them: with the lens above the surface or outside the pool the
  component is hidden and the update is skipped. From the deck they would be far below one pixel.

## Where each speck is

`SnorkelerWaterSpecksMath.h` (plain C++, no engine types, tested by `tests/test_water_specks.py`):

- Every speck has a fixed home in the box, a slow drift shared by the whole pool (`DriftSpeed` 1 cm/s)
  and its own wander of a few centimetres over 7 to 16 s (`WanderAmplitude`).
- The box repeats across the pool, and each speck is drawn at the repeat nearest the camera. So a
  speck stays where it is in the world while the camera swims past, and is replaced by its next repeat
  only at the edge of the box.
- It is faded out (shrunk to nothing) before that edge, so nothing pops; within `NearFadeStart` 25 cm
  of the lens, so nothing ever fills the view (full size from `NearFadeEnd` 70 cm); and over the last
  20 cm toward a pool wall. Height is spread between the floor and the surface and never wraps.
- Nothing is stored per speck and nothing is random at run time: a position is a pure function of
  (index, camera, time).

The actor ticks in `TG_PostUpdateWork`, after the camera manager, and also while the game is paused
(the pause menu shows the pool). `USnorkelerWaterSpecksSubsystem` spawns it at world begin-play in a
match world that can render; nothing is created under `-nullrhi`, in the Ref Desk or in editor worlds.

## Controls

- `snorkeler.WaterSpecks 0` turns them off (default 1). `bSpecks` on the actor does the same.
- `snorkeler.WaterSpecksLog 1` logs the speck count and the game-thread cost of an update every 2 s.
- Tunables are `EditAnywhere` under `Specks` on the actor.

## Cost

Measured on the development PC (editor build, `-game -RenderOffScreen`, 1600 x 900), not on a phone:

| | Desktop (SM6) | ES3.1 preview |
| --- | --- | --- |
| Specks | 180 | 108 |
| Draw calls | +1 | +1 |
| Triangles | 2,160 | 1,296 |
| Game-thread update | 28 to 34 microseconds | 16 to 23 microseconds |
| Frame time, specks on minus off | inside run-to-run noise | +0.03 ms, inside noise |

The frame-time row is six alternating 150-frame blocks of each setting from a fixed underwater
camera; the block-to-block spread (about 0.3 ms in the ES3.1 run) is larger than the difference.
The instances are moved with `BatchUpdateInstancesTransforms` without marking the render state dirty,
so only the instance buffer is sent each frame; with the render state marked dirty (a full scene-proxy
rebuild every frame) the same ES3.1 test cost +0.11 ms.

Not measured: a real phone. The numbers above are a desktop GPU running the mobile renderer.
