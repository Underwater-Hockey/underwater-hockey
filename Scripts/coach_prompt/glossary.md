# Underwater hockey: the coach's language

Written from the public coaching material catalogued in `tests/coach_eval/sources.json` (the
Atlantis UWH wiki's formation, teamwork and technique pages; the WUHA coaching manual; the SECONN
beginners' guide; Willamette's zone rules; Grissom's strategy notes; CMAS Rules of Play v11). It is
here so that a coach's shorthand maps onto the vocabulary above without you inventing anything.

## The pitch and the shape

* **Thirds / zones.** The pool divides into a **defensive third** (u 0 to ~0.33), a **centre third**
  (~0.33 to ~0.66) and an **offensive third** (~0.66 to 1). The rule of thumb: in the defensive third
  take the puck to the nearest **wall** and out; in the centre third look to **swing** it across when
  the wall is stacked; in the offensive third work a **wide front** so the defence cannot cover both
  sides of the goal.
* **Strong side / weak side.** The strong side is the wall the puck is nearest; the weak side is the
  open water on the other side. A swing goes strong to weak. In this play format you write the
  actual side (`v` near 0 or near 1), not "strong": the frame is the coach's whiteboard, not the
  bot's internal idiom. The landmarks `strong_wall` / `weak_wall` exist for rules that should follow
  the puck rather than a fixed wall.
* **Forwards** (`LF`, `CF`, `RF`) attack and press; **wings** (`LW`, `RW`) work the walls and are the
  usual swing receivers; the **centre** (`C`) links play and supports the carrier; **backs**
  (`LB`, `CB`, `RB`) stay goal-side, cycle behind each other and clear to the corner; the **full
  back** (`FB`) is the last one home.
* **Down / up.** Only a swimmer on the bottom can play the puck. A team keeps two or three players
  down at any moment and rotates the rest to the surface to breathe: "who is down" is a real tactical
  variable, and `setup.players[POS].down` stages it.

## Formations

| Name | Shape | What it is for |
|---|---|---|
| **3-3** | three forwards, three backs | The default. Simple pairs up and down each side, strong on the walls, easy to teach; the backs cycle behind one another. |
| **2-3-1** | two forwards, three midfield (LW, C, RW), one full back | Width plus a spare defender. The forward pair presses together, the wings work the walls, the FB sweeps. Good against a wall-heavy attack. |
| **3-2-1** | three forwards, two wings, one full back | Attacking: numbers in the offensive third, one player permanently home. |
| **3-1-2** | three forwards, a centre, two backs | A front-loaded push with a linking centre; used when chasing a goal. |
| **2-2-2** | pairs: forwards, wings, backs | Open-water shape. Each pair stays within a few metres, one of each pair in and one out, zig-zag cycling so somebody is always fresh. |

A **Tier 1** instruction ("play our 3-3 with the backs a metre deeper") is a `formation_override`:
per-position rows of `[ahead, side]` centimetres against the built-in slot table, for the three
situations *loose puck* / *we carry* / *they carry*. No phases at all.

## Set pieces and restarts (CMAS)

* **Strike** (the kick-off at the start of a period and after a goal): both teams on their own wall,
  everybody touching it, puck on the centre spot; on the buzzer the striker goes for the puck. The
  usual options for whoever gets there first are a **flick forward and to one side** into a running
  forward, a **slide back** to a back, or a **curl** away from the first challenge. Whoever is second
  to the puck blocks the middle.
* **Equal puck**: play stops, both teams surface on their own side of the line level with the puck,
  and on the signal everybody may submerge. It is a small strike.
* **Advantage puck**: the offending team must stay 3 m from the puck; the team with the advantage has
  a few seconds to take possession before the defence may close. A coach stages it as "we start on
  the puck, they start 3 m off".
* **Disadvantage puck**: the same picture from the other side - retreat, set the shape, do not chase.
* **Penalty shot**: two attackers on the surface behind the puck, one defender on the goal line; it
  ends in a goal or the puck leaving the area.

## Moving the puck

* **Bump** (a short push, ~1.5 m here) and **flick** (a lofted pass, ~3 m here, standing the puck on
  edge). `pass_to` picks with `kind`; `dump` is getting rid of it under pressure.
* **Pass, not carry.** A carried puck can always be tackled; a moved puck cannot. Coaches say "move
  it early" for exactly this reason.
* **Wall play.** The wall is a wall of the attacker's own: a carrier can only be approached from one
  side there. Drive along it (`carry_to` with `style: "wall"`), and when the defence stacks it,
  either **flick between the defender and the wall** or **swing it off the wall**. Sitting on the
  wall with two defenders on you is the classic stall.
* **Curl.** Turning tightly back on yourself, keeping your body between the puck and the tackler, to
  come out facing a different way. In this format a curl is expressed as `carry_to` with
  `style: "shield"` toward a point behind or across, never as a technique.
* **Swing.** A pass across the pool from the stacked side to the open one.
  A **lateral swing** goes square across to a receiver level with the puck; a **deep swing** goes
  back and across to somebody deeper, which is safer and slower. A swing is what you do when the wall
  drive is contained; the receiver should already be waiting off the far wall, not starting a swim.
* **Cycle.** Players rotating through the same job so somebody is always on the bottom with air: the
  backs cycle behind each other in defence, pairs cycle in the 2-2-2.
* **Advantage of the second player.** Almost every coaching pattern is two players: a carrier and a
  supporting option two to four metres away, at an angle, so that a tackle on the first one loses
  nothing.

## Tackling and defence

* **Press** (close on the carrier and take away an option, without diving in) and **steal** (go for
  the puck itself). `contain` says which side to cut off: `wall` keeps them on the wall,
  `open` cuts the open water.
* **Contain.** Two defenders where one holds the carrier on the wall and the other takes the passing
  lane. Written here as one bot on `press`/`steal` with `contain`, the other on `hold` / `screen`.
* **Pinch.** Two players closing on one carrier from both sides at once, usually near a wall or a
  corner; the carrier's only out is backwards.
* **Back-pick.** Setting up *behind* the carrier facing back up the pool so that when they curl or
  are forced to turn, they turn straight into you. Expressed as a `hold` on a point behind the
  carrier, or `screen`.
* **Corner.** The corner is a dead end. Defending, force the carrier into it and contain; attacking,
  the standard exit is a **45-degree** carry or pass out of the corner toward the middle, away from
  the wall, rather than along the goal line.
* **Defensive stand / offensive push.** Match their numbers down when defending (forwards come back);
  when pushing, get the extra player down and flick forward early.
* **Attacking the goal**: put a player either side of the goal mouth to seal the escape routes before
  the shot. **Defending the goal**: never leave the goal unattended, clear to the corner and not
  across the front of your own goal.

## Timing in the simulator (write deadlines and triggers from these)

Coach mode runs every bot on one fixed demo profile, whatever the match tuning is:

* **Swimming**: 1.5 m/s cruise on the bottom (1.8 m/s at the surface), x1.6 when sprinting. A 3 m
  run takes ~2 s, the length of a third (8 m) ~5 s. From the wall at a kick-off the striker is on the
  centre spot about **4 s** after the buzzer, and the other side's striker is a fraction of a second
  behind: a strike option has to be taken at once, not set up.
* **The puck**: a flick goes up to **3 m** and spends ~1.1 s in the water then skids 30 cm; a bump
  goes up to **1.5 m** in ~1 s. Nobody can pick a puck up for 0.25 s after it stops. So a pass is
  ~1.5 s from release to collection, plus the receiver's swim.
* **Receiving**: the named receiver runs to the exact spot the pass will stop and waits there with
  the blade on it; our other swimmers may not take a pass meant for somebody else. A LIVE defender
  nearer the spot still wins it, so land passes away from their bodies: a receiver more than ~3 m from
  the passer, or running into the lane the defence is swimming down, loses the puck.
* **`threat`** is the distance from the puck to the nearest opposing **blade**, which rides about a
  metre ahead of that swimmer's body: a defender staged 4 m away is already a threat of ~2.8 m. A
  trigger like `threat < 240` fires at once in such a picture; stage them further or trigger lower.
* **A goal stops play.** After a goal everybody swims back to their wall, so anything the coach wants
  to see *around* the shot (supporters arriving, a seal of the goal mouth) has to be true BEFORE the
  shot: hold the shot (`wait` while carrying near the goal) until that condition holds.
* **Bodies**: our scripted swimmers steer round other swimmers; passive and static opponents never
  tackle and steer round us. A live opponent's body still blocks.
* **A shot is a release like any other**: `shoot` raises `event.pass_sent`, so a "never pass early"
  check has to stop (`until`) before the shot, or it will fail on the shot itself. Carrying the puck
  into the trough also scores, and the puck sits a few centimetres outside `u` 0..1 when it is in a
  trough, so "goal-side" checks need a margin.
* **Winning the puck is worth 0.7 s**: a fresh carrier cannot be tackled for that long (coach mode
  only), which is what makes a coached first touch - a slide back, a curl, a square pass - possible at
  a strike where both strikers arrive within a fifth of a second of each other. After that the nearest
  blade inside 61 cm takes it.
* **Breathing while scripted**: a `surface` verb (or `depth: "surface"`) means the play owns that
  swimmer's depth and the tree's own top-up rule stays out of it; give every `hold` the play wants on
  the tile `depth: "bottom"` so a low-breath bot does not drift off station under `breath: real`.
* **Staging the other side**: `setup.opponent_skills` ({"CF": {"SwimSpeed": 120}}) slows or speeds one
  of THEIR positions on top of the demo profile. Use it when the lesson is our pattern and a 50/50
  race would otherwise decide the demo - say so in `assumptions`. It is staging, not cheating: the
  alternative is a play that only works half the time.
* **Consistency.** A play is checked on several seeds and on both the fixed simulator step and a
  jittered phone frame clock, and only counts when it meets every expectation on every run. Leave
  margin: a `by` deadline 30-50 % later than the nominal time, and phase timeouts that do not cut off
  a carry that is merely slow.

## What the simulator cannot show

Say so in `assumptions` rather than writing an expectation about it:

* No interception physics: a pass is a kinematic slide or arc, so it is never blocked in flight, and
  a flick never "clears" a defender's stick because nothing is in its way.
* No body contact, no shielding with the body, no gloving, no flipped-stick technique; a curl is
  approximated by the `shield` carry style and a `hold`.
* The puck does not deflect off players or other pucks.
* Breath, depth, steering, wall clamps and the stuck watchdog are the AI's; a play cannot override
  the breathing rule (except with `setup.breath: "off"`), and a swimmer that runs out of air will
  surface in the middle of your pattern - which is worth showing when it is the coach's point.
