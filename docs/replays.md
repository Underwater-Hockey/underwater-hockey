# Match & Sim-Harness Replays

Part 1 of [#18](https://github.com/Underwater-Hockey/underwater-hockey/issues/18) (Coaching tools: replays). The scenario editor is Part 2 in a separate PR.

## File format (version 2)

Human matches, bot matches, coach runs, and headless `-SimSpec` runs all share one versioned JSON format (`format_version: 2`).

Header fields come **first** in the file so `ListSavedReplays()` reads only the first 4 KB (`kHeaderPrefixBytes = 4096`) instead of loading and parsing multi-megabyte row arrays:

```json
{
  "format_version": 2,
  "name": "6v6_20260415_183000",
  "date": "2026-04-15T18:30:00Z",
  "mode": "match",
  "setup": "6v6",
  "venue": "outdoor",
  "sample_hz": 10,
  "duration": 1980.0,
  "score": [3, 2],
  "truncated": false,
  "dropped_rows": 0,
  "roster": [ ... ],
  "events": [ ... ],
  "r": [ ... ]
}
```

### Compact rows & 30 Hz puck sub-samples
- Each entry in `roster` stores the swimmer/referee identity and full visual appearance once: `n` (name), `team`, `ai`, `body` (`male`/`female`), `hand` (`left`/`right`), `pos`, `torso` (`bSuitCoversTorso`), `build`, `face`, `stubble`, `scale`, `cap`, `skin`, `hair`, `eye`, `suit`, `glove`, and `fin` RGB triples.
- Each 10 Hz row in `r` is a compact positional array referencing swimmers by integer roster index rather than repeating string keys and names every 100 ms:
  `[t, clock, px, py, pz, pp, pyaw, proll, carrierIdx, motion, scoreW, scoreB, phaseCode, disc, pawns, puckSub?]`
- Each pawn sample is `[rosterIdx, x, y, z, yaw, tilt, swim, breathPct, speed, carry, diveFlags?, animFlags?, reachPct?, sig?, kickPhaseDeg?, bodyRollDeg?]`.
- When the puck is sliding, flying, or moving rapidly between 10 Hz rows, optional `puckSub` entries (`[t, x, y, z, pitch, yaw, roll, motion]`) record up to 30 Hz (`kPuckSubSampleHz = 30.0`) sub-samples so flicks and wall bounces interpolate accurately between rows.
- `ParseReplayJson` still reads **v1** (`rows` object array) and **legacy unversioned v0** sim-harness files as far as their data goes, surfacing a clear missing-data banner in the replay HUD.
- Rotations interpolate along the shortest arc; teleports (`> 350 cm`) and match restarts set `disc = 1` so playback snaps without smearing.

### Full-match capacity, truncation & retention
- The game's longest standard match in `UwhRefCore` is a full CMAS regulation match: **2 × 15 min halves + 3 min half-time = 33 minutes** (1,980 s = 19,800 rows at 10 Hz; knockout overtime adds up to 14 min → 47 min).
- In-memory recording uses compact `FCompactRecordRow` / `FCompactPawnSample` ring buffers:
  - **PC**: `kMaxRecordedRowsPc = 27000` (45.0 minutes at 10 Hz, ~13.3 MB in RAM, well under the 32 MB cap).
  - **Mobile**: `kMaxRecordedRowsMobile = 19800` (33.0 minutes at 10 Hz, ~9.7 MB in RAM, under the 12 MB cap — fits a full 33-minute CMAS regulation match without dropping rows).
- If an open-ended session exceeds the ring limit, oldest rows are dropped, `truncated: true` and `dropped_rows` are written to the header, and the `REPLAYS` list displays a localized `CUT` badge.
- Files live under `Saved/Replays/` with owned prefix `uwh_replay_`. Retention keeps the newest `10` (PC) / `5` (mobile) owned files and never deletes foreign files, paths outside `Saved/Replays/`, or the replay currently being opened.

### Background saving & header-only listing
- `StopAndSaveRecording()` swaps out the compact ring in O(1) on the game thread (`< 1 ms`) and runs JSON serialization + atomic `.tmp` write + retention pruning on `EAsyncExecution::ThreadPool`.
- Pending saves are surfaced immediately in `ListSavedReplays()`, waited on automatically if opened before finishing, and flushed cleanly on world teardown / level change / quit via `FlushPendingSaves()`.
- `ListSavedReplays()` parses only the leading 4 KB header prefix of each file, keeping opening the list with 10 full 33-minute files well under 10 ms.

## Playback, controls & local time
- Playback spawns passive visual swimmers, referees, and puck driven strictly by the recorded roster and interpolated rows, updated in two-pass lockstep (all kinematics + puck first, then skinning so pack separation sees updated neighbours). On replay start, seek, backward step, restart, or discontinuity, `SettlePlaybackAt` pre-rolls time-driven animation silently from up to 1.5 s before the target (skipping GPU mesh uploads until the final frame) so body tilt, swim blend, arms, stick reach, fins, bottom posture, and referee signals are settled in `< 50 ms`. AI, physics, referees, scoring, saved results, statistics, and player profile writes are disabled.
- Uses the existing coach camera and controls (`P` play/pause, `N` step, `R` restart, `X` speed `0.25x`–`2x` undilated from `GAME SPEED`, `C` camera, `G`/`[`/`]` next/prev event, `Esc` leave).
- On touch / mobile layouts, all playback controls are visible and `>= 44 pt` inside the safe area: top-left `MENU`, top-right `BACK` (1-tap leave), bottom timeline scrubber + `EVENT` button above the coach touch row (`RESET`, `PLAY/PAUSE`, `NEXT`, `SPEED`, `CAMERA`).
- Replay dates are stored in UTC ISO-8601 and converted to local time for display in the `REPLAYS` list.
