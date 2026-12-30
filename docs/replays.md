# Match and Simulation Replays

Status: **implemented** (Part 1 of #18). Companion docs: `docs/coach_mode.md` (coach camera,
overlays and controls), `docs/sim_harness.md` (headless run files).

## Goals

- Record live human matches, bot / camera-rig matches and headless sim harness runs in **one**
  versioned JSON format.
- Play any saved replay back in the pool through the existing coach camera and overlays, driving
  the full procedural swimmer body, stick, puck arc/edge-flip and referee hand-signal animations.
- Keep recording **deterministic and cheap** (read-only 10 Hz sampling, fixed memory cap, no RNG
  or actor mutation) and keep playback **strictly read-only** (AI, physics, referees, scoring,
  statistics and player profile are all off during playback).

---

## File format (`format_version: 1`)

Replays are stored as UTF-8 JSON under `Saved/Replays/`. Game-recorded files use the prefix
`uwh_replay_YYYYMMDD_HHMMSS_<setup>.json`.

The schema is a strict superset of the `docs/sim_harness.md` run file so existing sim-harness runs
play back directly and `Content/Python/claude_metrics.py` continues to score v1 replays unchanged.

### Top-level fields

| Field | Type | Description |
|---|---|---|
| `format_version` | int | `1`. Absent / `0` = legacy sim-harness run file. Versions `> 1` are rejected cleanly. |
| `name` | string | Human-readable match or run name. |
| `date` | string | UTC ISO-8601 timestamp (`YYYY-MM-DDTHH:MM:SSZ`). |
| `mode` | string | `"live"`, `"bot"`, `"sim"` or `"coach"`. |
| `setup` | string | `"1v1"`, `"3v3"`, `"6v6"`, `"camera"`, `"free"` or `"sim"`. |
| `venue` | string | `"outdoor"`, `"indoor"` or `"beach"`. |
| `teams` | object | `{"white": "White", "black": "Black"}`. |
| `score` | `[int, int]` | Final `[white, black]` score. |
| `duration` | number | Replay length in seconds. |
| `sample_hz` | number | Sampling rate in Hz (default `10`). |
| `roster` | array | Per-swimmer visual identity recorded once: `{"n", "team", "ai", "body", "hand", "pos", "cap": [r,g,b]}`. |
| `events` | array | Key moments for quick jumping: `{"t", "kind": "goal"\|"foul", "team", "detail"}`. Also auto-derived from `rows` if absent. |
| `rows` | array | Per-sample snapshots ordered by monotonic `t`. |

### Row fields (extensions over `docs/sim_harness.md`)

Every existing `docs/sim_harness.md` row field (`t`, `puck`, `carrier`, `motion`, `score`, `phase`,
`play_phase`, and per-pawn `n`, `team`, `ai`, `x`, `y`, `z`, `swim`, `breath`, `speed`, `carry`,
`state`, `detail`, `pos`, `rule`, `blade`) is preserved unchanged.

Fields added in `format_version: 1` and why playback needs them:

| Scope | Field | Why |
|---|---|---|
| Row | `clock` | Match clock in seconds (separate from wall/recording time `t`). |
| Row | `puck_rot` | `[pitch, yaw, roll]` in degrees — reproduces the flick edge-up attitude, flight tilt, landing wobble and flat settle. |
| Row | `discontinuity` | `1` on teleports / match resets (omitted when `0`) — tells the interpolator to snap instead of smearing across the pool. |
| Pawn | `yaw` | Body facing yaw in degrees — stationary, turning and carrying swimmers face their true direction rather than guessing from velocity. |
| Pawn | `tilt` | `CurrentTilt` in degrees — preserves duck-dive pitch, bottom prone posture and surface treading tilt. |
| Pawn | `dive` | Bitflags (`1` = `bDiving`, `2` = `bSnappedToBottom`, omitted when `0`) — drives dive/surfacing and bottom posture layers. |
| Pawn | `anim` | Bitflags (`1` = stick reach, `2` = flick load, `4` = flick drive, `8` = flick follow, omitted when `0`) — triggers stick reach and flick swing animation at the exact frame. |
| Pawn | `reach` | Stick-reach pulse weight `0..1` (omitted when `0`). |
| Pawn | `sig` | `ESnorkelerSignal` (`1` Ready, `2` Stop, `3` Goal, omitted when `0`) — drives water-referee hand-signal poses. |

### Legacy run files (`format_version` absent / `0`)

Pre-replay `docs/sim_harness.md` run files still load and play. The engine-free reader
(`UwhReplay::ParseReplayJson`) records which fields were absent (`MissingFieldBits`) and infers
reasonable defaults:

- `yaw` inferred from horizontal travel velocity (or team attack direction when stationary);
- `tilt` computed by `UpdateMeshPose` from interpolated velocity;
- `puck_rot` flat at rest / edge-up during `Flying`;
- `sig` inferred for referees from `phase` (`Ready` → Ready, `GoalSignal` → Goal);
- `venue` defaults to `outdoor`;
- `roster` body/handedness/cap falls back to the deterministic name-based mix.

Playback displays a clear notice (`Legacy run file (inferred: ...)`) on the HUD and in the log.

---

## Interpolation & discontinuity handling

`UwhReplay::SampleReplayAt` brackets the playback clock between adjacent rows `A` and `B`:

- Positions `(x, y, z)`, `breath`, `speed`, `tilt` and `reach` interpolate linearly.
- `yaw` and `puck_rot` interpolate along the **shortest angular arc** (`LerpAngleDeg`, handling
  the `±180°` seam cleanly).
- Swimmer 3D velocity is computed from `(B.loc - A.loc) / dt` so `UpdateBodyAnimation` drives the
  flutter kick, surface treading, turn banking and duck-dive layers smoothly.
- If `B.discontinuity` is set, `dt > 1.0 s`, or an actor moves more than `350 cm` in a single step,
  interpolation **snaps** (no smear across teleports or restarts) and zeroes velocity for that step.

---

## Memory budget, retention & security

| Limit | PC | Phones (iOS / Android) |
|---|---|---|
| Max buffered rows in RAM (ring buffer, 10 Hz) | `6000` (10 min) | `3000` (5 min) |
| Max retained game-owned replay files in `Saved/Replays/` | `10` | `5` |

- Retention pruning (`UwhReplay::PlanRetentionPrune`) **only** ever removes files matching
  `uwh_replay_*.json` inside `Saved/Replays/`. Sim-harness runs or other files placed in that
  folder are never pruned automatically.
- Every filename read from disk or passed to load/delete is treated as untrusted data and checked
  with `UwhReplay::IsSafeReplayFilename` (bare `.json` name, no `/`, `\`, `..`, `:`, leading `.`,
  or control characters) so no path can escape `Saved/Replays/`.
- Broken, truncated, oversized or foreign JSON files return a clear error message and never crash
  or tear down an active match.

---

## Controls & UI

Replays reuse the existing coach camera and controls (`docs/coach_mode.md`):

- **Play / Pause:** `P` or touch `PLAY / PAUSE`
- **Step forward (1 frame):** `N` or touch `NEXT`
- **Restart from `t = 0`:** `R` or touch `REPLAY`
- **Speed (`x1 → x0.5 → x0.25 → x2 → x1`):** `X` or touch `SPEED`
- **Camera (`Overhead` / `Follow`, plus `1..4` for Overhead / Follow / Eye / Free):** `C` or touch `CAMERA`
- **Jump to time:** click or drag the bottom timeline scrubber bar (or console `Replay.Seek <seconds>`)
- **Jump to next / previous goal or foul:** `G` / `Shift+G` (or `[` / `]`), tap `EVENT ▶` next to the timeline, or console `Replay.NextEvent` / `Replay.PrevEvent`
- **Leave at any time:** `Esc` / `MENU` → `END GAME` (or start any new game)

Menu entry points:
- **COACH → REPLAYS** lists saved replays with date, setup/teams, score and length; each entry has
  **WATCH** and a two-step **DELETE** confirmation.
- After ending a recorded match, the home menu shows the match score and a **WATCH REPLAY** button
  in the left column when there is vertical space without crowding.
