# Roadmap

Where PoolSnorkeler is going. This is a direction, not a promise. Each item links its issue: comment
there before you start. For anything not listed, open a `proposal` issue first ([GOVERNANCE.md](GOVERNANCE.md)).

## Goals

- **The most faithful underwater hockey game there is.** Real CMAS rules, real kit, real tactics,
  and a feel that players of the sport recognise.
- **A training and teaching tool.** Coaches and new players should be able to use it to learn
  formations, wall play, breath management and refereeing signals.
- **Runs on phones.** iOS and Android with touch controls are first-class targets, not ports.
- **Open and reproducible.** Everything procedural and diffable, so anyone can rebuild the game
  from source and change it.

## Now

- Ship the first mobile releases: Google Play (#6), TestFlight (#10).
- Real-device performance and rendering checks on iPhone and Android (#11).
- The Ref Desk tournament manager for running real matches from the pool deck (#7).

## Next

- **Animation.** Replace the procedural primitive body with a skinned mesh and a swim animation set
  (see "Known gaps" in `CLAUDE.md`) (#12).
- **Puck physics.** Deflections, puck against player collision, pass interception and spin. Today
  bump and flick are scripted slides and arcs (#13).
- **Effects.** Bubbles and splashes with Niagara (#14), better caustics in bright sun (#15).
- **Water surface.** Check the `M_Water` surface through `PP_Underwater` in play; the underwater
  views have never been seen through it (#16).
- **Pool dressing.** A proper lane-rope float mesh (#17).
- **Coaching tools.** Scenario editor and replays built on the headless sim harness (#18).

## Later

- Local multiplayer, split screen or shared screen (#19).
- Online multiplayer (#20). This needs a proposal: the game is single-player by design today.
- More venues and pool sizes (#21).

## How the AI is improved

AI work is measured, not eyeballed: repeated headless batches with `claude_sim`, compared with
`S.compare` (see `docs/sim_harness.md` and `docs/ai_tactics.md`). A tactics PR should show the
before and after metrics.
