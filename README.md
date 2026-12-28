<p align="center">
  <img src="docs/images/icon.png" width="120" alt="Underwater Hockey app icon: a white hockey stick and a black puck on a blue tile">
</p>

# Underwater Hockey

Realistic Olympic-pool snorkeling in Unreal Engine 5.8. Third person or first person (Tab); swim on the
surface or dive under it.

<p align="center">
  <img src="docs/images/six.jpg" alt="A full 6 v 6 underwater hockey match on the pool floor, seen from a diving player's mask">
</p>

| | |
|---|---|
| <img src="docs/images/dive.jpg" alt="Diving down to the puck on the pool floor"> | <img src="docs/images/mask.jpg" alt="First-person view out of the mask, chasing an opponent"> |
| <img src="docs/images/flick.jpg" alt="Flicking the puck past a defender"> | <img src="docs/images/goal.jpg" alt="Goal banner after White scores"> |
| <img src="docs/images/venues.jpg" alt="Snorkeller at the surface of an outdoor beach pool"> | <img src="docs/images/player.jpg" alt="Player screen: body, stick hand, position and this game's skills"> |
| <img src="docs/images/setup.jpg" alt="Game menu: free swim, 1 v 1, 3 v 3, 6 v 6, camera rig and coach"> | |

Screenshots are the App Store set in `Store/out/` ([how they are made](docs/app_store_assets.md)).

## Controls
| Input | Action |
|---|---|
| W A S D | Move (relative to camera; underwater, forward follows where you look) |
| Mouse | Look / orbit camera |
| Space | Jump (on deck) · **hold** to dive and keep descending (in the water) |
| Left Ctrl | **Hold** to rise (in the water) |
| Release both | Hover, with a slow drift up |
| Shift | Sprint / fast swim |
| **Left mouse** — near an opponent's puck | **Steal** it: if the other player is carrying a puck within 12 in (30.5 cm) of your blade tip, the press takes possession there and then (and does not bump). They cannot grab it back for 1 s |
| **Left mouse** — click | **Bump** the puck 48 in (122 cm) (122 cm): it slides flat along the stick's push direction and stops |
| **Left mouse** — hold 0.5 s, release | **Flick** the puck 4 ft (122 cm): it stands on edge and flies a low arc (25 cm apex), lands and skids in. `FLICK` shows under the crosshair once it is primed |
| Tab | Toggle **first person** (view out of the mask) / third person |
| Swim into the pool edge | Climb out onto the deck |

Both stick actions need the puck on your stick and you on the bottom; otherwise the swing is a
no-op. The gamepad equivalent is the **right trigger**. After a bump or a flick the puck is loose
for the length of its slide/arc and cannot be picked up again for 0.25 s once it stops.

Underwater hockey: you play for **WHITE**, defending the west goal (X ≈ 1250) and attacking the
east one. Swim to the pool floor, push the puck with the stick, bump or flick it, and put it into
the far trough. One **BLACK** opponent (dark cap and suit, red glove) is played by the AI: it
starts against the east wall, chases the puck, dives onto it, steals it off your stick when it can
get close enough, and runs it at your goal.
The scoreboard is at the top of the screen; after a goal the puck goes back to the centre spot and
you are put back against your own end wall at the surface. `ResetMatch` in the console zeroes it.

## Bots and skills

Every swimmer — you included — is dealt a random **skill profile** at the start of the match: how
fast they cruise and sprint, how far their bump and flick carry, how far they can reach, how big
their lungs are and how quickly they get their breath back (bots also get a reaction window). Yours
is printed under the scoreboard (`YOU: swim 152  sprint x1.60  flick 122  bump 118  lungs 25 s`) and
every profile is written to the log at spawn, so you can see what the match dealt everybody. Set
`SkillSeed` on the game mode to replay the same line-up, or turn `bRandomizeSkills` off for the old
identical-swimmers tuning.

The number of AI players is `OpponentBotCount` / `TeammateBotCount` on the game mode (1 opponent and
no teammates by default). They line up along their own end wall, spread across it, and go back to
their own spot after a goal. You can also add and remove them live from the console:

| Command | Effect |
|---|---|
| `AddBot Black 700` | One more Black bot against the east wall at Y 700, with a fresh random profile |
| `AddBot White` | A White teammate at the default restart spot (Y 1375) |
| `AddBot B` | Same as `AddBot Black` — the team is matched case-insensitively on its first letter |
| `RemoveBots` | Destroy every bot and its controller |
| `SetFormation Black 2-3-1` | Put a side into a different shape — `3-3` (default), `2-3-1`, `3-2-1`, `3-1-2` or `2-2-2`. `SetFormation both 2-2-2` sets them together; every bot on that side re-deals its position (LF / CF / RF / LW / C / RW / LB / CB / RB / FB) immediately, and if you are on that team you take the first one. See `docs/ai_tactics.md`. |

Bots on the same side are told apart by their caps: the first wears the plain team colour and the
rest are stepped toward grey (dark grey for Black, light grey for White).

## Ref Desk (officiating a real match)

The app doubles as a deck official's tool for real underwater-hockey games: **REF** (top-left on the
phone's touch overlay) or `RefDesk` in the console opens the **Ref Desk**. It covers the game clock
with CMAS stop time, score with cap numbers, a penalty box with countdowns (time starts at IN BOX
and runs with the game clock), team and referee time-outs, penalty shots, half time, overtime and
sudden death, undo and corrections, fixtures, teams, rosters, standings, and a match report you can
copy or save to the Files app. Each important event (half time, a served penalty, the last minute,
a time-out ending) gets its own haptic pattern, a screen flash and a banner. A match survives the
app being closed: the clock catches up when it reopens. EXIT TO GAME returns to the pool. Full
description, rules basis and screens: `docs/tournament_manager.md`.

## Breath

You only have as much air as you took down with you. The bar bottom-left is your breath: it drains
while the snorkel is under water and refills in about 4 seconds once you are breathing again. How
fast it drains depends on how hard you are working — a still player on the bottom lasts about 25 s,
an easy cruise about 20 s, and a full sprint bottoms out around 11 s (the `effort x1.6` readout next
to the bar is the multiplier you are paying). The bar runs cyan → amber → red and starts pulsing
under a quarter; at zero you are out of air, `SURFACE!` flashes and the swimmer starts drifting up
on their own until they have half a lungful back. Every snorkeler carries the same model, so the AI
has to come up for air on exactly the same terms you do.

## First run
1. Double-click `setup.bat` (needs UE 5.8 + VS 2022 with the C++ game workload). It compiles, builds the level, and opens the editor.
2. Press Play.

Manual route: open `PoolSnorkeler.uproject`, accept the rebuild prompt, then Output Log ▸ Python ▸ `py "<project>/Scripts/build_level.py"`, open `/Game/Pool/Maps/PoolLevel`, Play.

## Windows installer
Double-click `Scripts/win_build_windows.bat` on a PC with UE 5.8 and Inno Setup. It packages the game and builds `Underwater-Hockey-Setup-<version>.exe`. Details: `docs/windows_release.md`.

## Regenerating source assets
`python Scripts/gen_assets.py` (needs numpy + Pillow) rewrites `RawAssets/`; re-run `build_level.py` afterwards.

See `CLAUDE.md` for architecture notes.

## Contributing

Underwater Hockey is open to contributions from players, coaches, referees, artists and developers,
including people working with coding agents. Start with [CONTRIBUTING.md](CONTRIBUTING.md); agents
follow [AGENTS.md](AGENTS.md). Where the project is going is in [ROADMAP.md](ROADMAP.md), and how
decisions are made is in [GOVERNANCE.md](GOVERNANCE.md). Everyone follows the
[Code of Conduct](CODE_OF_CONDUCT.md). Report security problems privately ([SECURITY.md](SECURITY.md)).

## License

Underwater Hockey is licensed under the [Apache License 2.0](LICENSE). Unreal Engine is not part of
this repository and is licensed separately by Epic Games under the Unreal Engine EULA. Required notices are in [NOTICE](NOTICE).

