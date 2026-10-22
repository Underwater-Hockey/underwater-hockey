# Ref Desk: tournament manager and officiating mode

A mode of the app for the people who run a real match from the pool deck: the chief referee and the
timekeeper / scorekeeper. It keeps the game clock, the score, the penalty box, team and referee
time-outs, penalty shots, half time and extra time, and tells the deck when something needs doing
with a haptic pattern, a screen flash and a banner. Around the match it keeps the tournament:
teams and rosters, the fixture list, standings, and a match report per game.

It lives in the same app as the game because the app is already on the ref's phone (iPhone,
landscape). It is a separate game mode, so none of the swimming simulation runs while it is up,
and the 3D world is switched off to save the battery.


To see every screen, run `python3 tests/ref_desk_render/render.py`. It renders 30 PNGs from the real
desk code against an engine stub into `Saved/RefDeskRender/` (see "Seeing the screens without an
engine"). They show layout and state. Fonts are approximated, and they are not captures from the
engine. They are not checked in, because images in this repo go through Git LFS. File names below
refer to that output.

---

## 1. What the referee needs (the plan)

The requirements come from the CMAS rules (section 2) and from what a deck official actually does
during a game day.

| Need | Why | Where it is met |
|---|---|---|
| A game clock that is never wrong | Stop time at the end, running time otherwise; clock disputes decide games | Integer-millisecond engine, wall-clock based, survives the app being closed (section 4) |
| Stop / start in one tap | The chief referee's buzzer follows the water refs' signals | One big buzzer button: START / STOP / PLAY / START 2ND HALF / START SHOT. Space bar on a laptop |
| Score with cap numbers | The score sheet records who scored | GOAL, then a cap pad (NO CAP if unknown, fixable later) |
| Penalty box with countdowns | 1, 2 and 5 minute time penalties; time starts when the player is in the box; the timekeeper tells the chief ref when the player may return | Per-team box list: TAP WHEN IN BOX, a countdown that runs with the game clock, a 10 s heads-up, then RETURN - TAP with a strong haptic and a persistent pulse |
| Cautions, ejections, penalty goals, penalty shots | Every sanction goes on the sheet | One penalty sheet: infringement chip plus CAUTION / 1 / 2 / 5 MIN / EJECTION / PENALTY GOAL / PENALTY SHOT |
| Team strength at a glance | Refs must know a team is short | "5 IN WATER" in amber on the team panel |
| Team time-outs | Count per half, 60 s with a warning, none in overtime | TIME-OUT per team, greyed when not allowed, countdown and warning |
| Referee time-out | Injury or equipment: the clock stops, open-ended | REF TIME-OUT, counts up, ends on the buzzer |
| Penalty shot timing | Possession within 5 s, a shot clock, must be played even after the buzzer | Setup, then START SHOT, a possession and shot countdown, SHOT GOAL / DEFENDED; can be awarded after the buzzer |
| Half time and extra time | Breaks, changing ends, overtime and sudden death in knockout games | Automatic period flow. Break countdown, "teams to the walls" warning, ends swap on screen |
| The goal restart | CMAS 15.1.6: restart within 30 s of a goal | Restart timer after each goal, with an alert at 30 s |
| Mistakes are fixable | Wrong cap, wrong team, a goal disallowed after review, a mis-tap | UNDO (any action, confirmed), VOID and CAP # in the log, CLOCK +/- (all logged) |
| It must not die mid-match | Phones lock, apps get killed, batteries run low | Autosave after every action, resume with the clock caught up, screen lock disabled, 3D off |
| Feedback that works poolside | Ref eyes are on the water and hands are wet | Haptic patterns per event, a full-screen tint plus a thick border flash, big banners, 48 to 144 px targets, high contrast, seven-segment digits |
| A tournament around the match | Fixtures, teams, standings, reports | Home screen, teams and rosters, fixtures, standings, report copy and files |
| Paperwork | The report has to be signed and handed in | Match report (text + CSV): score by period, goals, sanctions, time-outs, shots, notes, officials, signature lines. Copied to the clipboard or saved to the Files app |

---

## 2. Rules basis

Sources: CMAS International Rules for Underwater Hockey, 10th and 11th editions (and the BOA 11.4a
UK adaptation), as quoted by federation sites and the CMAS archive. The current edition, **v13 (Feb
2025)**, could not be fetched from this environment (the PDF hosts are outside the network
policy). Its published change list says it clarified the advantage rule and the **time-out period
rules**, so every number below is a setting, not a constant. Check the defaults against v13 and the
tournament's own rules before a championship.

| Rule | Value used (default) | Setting |
|---|---|---|
| Two halves of 15 min, half time 3 min | 15:00 / 3:00 | `HalfMs`, `HalfTimeMs` |
| Clock stops for every break "excepting a goal" in the last 2 min of the 2nd half, the last 2 min of the 2nd overtime period, and throughout sudden death; running time otherwise | Stop time in the last 2:00 | `Clock` (running / last minutes / always), `StopTimeWindowMs`, `GoalStopsClock` |
| Teams change ends at half time | Ends swap at half time and at overtime half time | automatic; SWAP ENDS by hand |
| Time-outs only in the two normal periods, none in overtime or sudden death; one 60 s time-out per team per half (Australian federation) | 1 x 1:00 per half, warning at 0:15 left | `TimeoutsPerHalf`, `TimeoutMs`, `TimeoutWarningMs`, `TimeoutsInOvertime` |
| Knockout tie: two 5 min overtime periods, then sudden death | 3:00 break, 2 x 5:00 with 1:00 between, 1:00 break, sudden death | `OvertimeEnabled`, `OvertimeBreakMs`, `OvertimeHalfMs`, `OvertimeHalfTimeMs`, `SuddenDeathEnabled`, `SuddenDeathBreakMs` |
| Time penalties of 1, 2 or 5 minutes; "the actual time penalty period does not start until the infringing player is in the penalty box"; the timekeeper indicates when the player may re-enter | Pending until IN BOX, runs with the game clock, RETURN to release | `PenaltyStartsOnAward`, `PenaltyReturnWarningMs` |
| Collective infringement: the captain designates a player within 5 s or serves it | NO CAP records a team penalty; CAP # fixes it later | none |
| Penalty shot: an attacker must take possession within 5 seconds or it is defended; once awarded "it must be played, even if the match clock has expired" | 5 s possession, 30 s shot clock, playable after the buzzer, clock stopped during it | `PenaltyShotPossessionMs`, `PenaltyShotMs` (0 = no limit) |
| Restart "when the scoring team is ready or thirty (30) seconds after a goal" (15.1.6) | Restart timer, alert at 0:30 | `GoalRestartMs` |
| Six players in the water | 6 | `PlayersInWater` |
| Ejection: whether the team plays short | Not short (tournament decision) | `EjectionLeavesTeamShort` |

**Not confirmed by a source reachable here:** the 30 s penalty-shot clock (the 5 s possession rule
is confirmed), the per-half time-out count (CMAS text found says only "not in overtime"), whether
penalty time runs during stoppages in running time (the engine runs it exactly when the game clock
runs, the ice-hockey convention), and the exact overtime break lengths. All four are settings.

Presets (`UwhRef::PresetRules`): **CMAS championship** (above), **Club tournament** (2 x 10, half
time 2, stop time in the last minute, sudden death after a 1 min break for knockout ties, no
overtime periods), **Scrimmage** (2 x 10 running time, no time-outs, no extra time). The RULES
screen edits the tournament's own rules on top of a preset. A match keeps the rules it started
with.

---

## 3. The screens

All screens are canvas-drawn by `AUwhRefDeskHUD` (no UMG, no textures, no new .uasset). The layout
is a 1280 x 720 reference frame fitted inside the device's safe area (Dynamic Island and home
indicator), so it is the same on a phone and a laptop.

**Home (tournament).** Tournament name (tap to rename), a MATCH IN PROGRESS bar that returns to the
running game, the fixture list (time, label, status; tap a scheduled one to start it, a live one to
return, a final one to read its report; EDIT and DEL), and QUICK MATCH, ADD FIXTURE, TEAMS,
STANDINGS, RULES, HAPTICS and FLASH toggles, EXIT TO GAME. (`02_home.png`)


**Setup.** White and black caps (cycle through registered teams, or the plain cap colour; + NEW
TEAM), label, knockout yes/no, rules (tournament or a preset, with a summary), which end White starts
at plus a COIN TOSS, and the officials (chief ref, timekeeper, water refs) for the report. ADD
FIXTURE and EDIT use the same screen with a time field. (`03_setup.png`)


**Live (the console).** The two team panels sit where the teams are as the deck faces the pool, and
swap at half time. Each panel shows the name in the cap colour, the score in seven-segment digits,
players in the water, time-outs left, the penalty box (up to three entries, most urgent first),
and GOAL / PENALTY / TIME-OUT. The centre shows the period (red STOP TIME inside the window), the
clock (green running, amber stopped, cyan in a break, pulsing red in the last 10 s or when a break
is over), the status line, the one sub-timer that matters (time-out, referee time-out, shot clock
with possession, goal restart, or time since play stopped), the buzzer, REF TIME-OUT, CLOCK +/-,
NOTE and REPORT. The bottom strip carries the banner, or the last two things recorded.
(`04` to `15`, `20` to `22`)


**Sheets** (modal cards; the screen behind cannot be tapped):
- **Cap pad**: 0 to 99, OK, NO CAP, CANCEL. It shows the roster name and any previous sanctions
  for that cap.
- **Penalty**: optional infringement chip, then the sanction. PENALTY GOAL and PENALTY SHOT go to the
  *other* team, so the ref always starts from the team that fouled.
- **Menu**: end period now, swap ends, forfeit (either side), abandon, file and close, haptics and
  flash toggles, tournament home, add note.
- **Clock**: plus or minus 1:00, 0:10 and 0:01 on the displayed time.
- **Confirm**: for undo (it says what and how long ago), end period, forfeit, abandon, delete.
- **Keyboard**: on-screen keyboard for names and notes. The canvas has no system keyboard.


**Log**: newest first, key events or everything, CAP # and VOID per row. **Report**: paged text,
COPY TO CLIPBOARD, SAVE .TXT + .CSV. **Teams / Roster**: add, rename, delete; name caps 1 to 15.
**Standings**: P W D L GF GA GD PTS. Only finished games between registered teams count, and
abandoned ones do not. **Rules**: preset plus 16 settings.

### Getting in and out
- Phone: the **REF** button top-left of the game's touch overlay.
- Console: `RefDesk` (in the game), `ExitRefDesk` (in the desk); or `open PoolLevel?game=RefDesk`.
- The desk's EXIT TO GAME reopens the level with the normal match.

---

## 4. Feedback

Every alert from the engine maps to one haptic pattern (iOS Taptic Engine through
`FPlatformMisc::PrepareMobileHaptics`), one banner colour and, for events that change what the deck
does next, a full-screen tint plus a thick flashing border at the edge of the glass. Colour follows
the event, not the team, because a black-cap flash on a dark screen would be invisible.

| Event | Haptic | Visual |
|---|---|---|
| Button tap | selection tick | button lightens while held |
| Play / stop, in box, back in, possession check | light | small banner |
| Goal | success + heavy | green flash, banner with the score |
| Penalty awarded | warning | amber flash, banner (with "sanction 2 for this player") |
| Penalty back in 10 s | medium x2 | cyan banner, entry turns amber |
| **Penalty served** | success + heavy x2 | cyan flash, entry pulses RETURN - TAP, banner held 8 s |
| 1 minute left | heavy x2 | amber flash |
| Stop time starts, goal restart overdue, time-out 15 s left | warning + medium | banner |
| Last 10 s of a period | light tick per second (medium for the last 3) | clock pulses red |
| **End of a period / break over / shot clock expired** | heavy x3 + warning | red flash, banner held 10 s, buzzer pulses |
| 30 s left in a break | warning + heavy | amber flash, "teams to the walls" |
| Time-out / referee time-out | medium x2 | violet flash |
| Time-out over | heavy x3 | violet flash, banner held |
| Full time | success x3 | green flash, result in the clock area |
| Refused action | error | red banner saying why |

A critical banner is not replaced by routine ones until the ref acts. A resume or a catch-up after
the app was in the background raises one warning instead of replaying every buzz that was missed.
Haptics and flashes can each be turned off (home screen, match menu).

---

## 5. How it is built

```
UwhRefCore.h/.cpp      plain C++17 rules engine - no engine headers, unit tested in the container
UwhRefDesk.h/.cpp      app model: tournament + current match, persistence, alerts -> feedback, UI state
UwhRefDeskPlayerController   touch / mouse -> taps, ticks the desk, plays haptics, world rendering off
UwhRefDeskHUD          every screen, immediate-mode canvas UI, seven-segment digits
UwhRefDeskGameMode     the mode: controller + HUD + spectator, screen lock off, open / exit helpers
```

- **Integer milliseconds and exact thresholds.** `Match::AdvanceTo` steps the clocks from one
  threshold to the next (period end, 1 minute, each countdown second, stop-time window entry,
  penalty expiry and warning, time-out end and warning, shot possession and expiry, goal restart,
  break warning and end). The state is the same whether it advances in 16 ms frames or in one
  20-minute jump. That is unit-tested.
- **Event sourcing.** A match is its setup plus the accepted commands, each stamped with wall time.
  The save file (`Saved/RefDesk/matches/<id>.uwhref`, plain text) is that list. Resume = replay +
  catch up to now. Undo = drop the last command + replay.
- **Wall clock, not frame time.** The engine is driven by UTC milliseconds, never allowed to go
  backwards, so time dilation, frame hitches, backgrounding or a killed app cannot lose game time.
  A phone that was off for five minutes comes back five minutes later in the match.
- **Files.** `Saved/RefDesk/tournament.uwhref`, `matches/`, `reports/<id>.txt|.csv`. On iOS that is
  the app's Documents folder, now exposed in the Files app (`bSupportsFilesApp`,
  `bSupportsITunesFileSharing` in `Config/DefaultEngine.ini`). Unverified: UE routes iOS writes to
  `Documents/` only when the build defines `FILESHARING_ENABLED` (set from
  `bSupportsITunesFileSharing`), so it takes a full iOS rebuild, and it exposes the rest of `Saved/`
  (logs, crash reports) too. Check on a device that `Saved/RefDesk` shows up in Files.
- **Battery.** `UGameViewportClient::bDisableWorldRendering` while the desk is up. If the HUD stops
  being drawn within a second of switching the world off, the controller puts it back and stops
  trying for the session. `ControlScreensaver(Disable)` keeps the phone awake.

---

## 6. Testing

- `python3 tests/test_ref_core.py` compiles `UwhRefCore.cpp` with every compiler on the box using
  `-Wall -Wextra -Wshadow -Wconversion -Werror` and runs 266 checks. They cover a full regulation
  match, the stop-time window (including the clock stopping by itself at 2:00 while play is
  already stopped), all three clock policies, penalties across half time and through time-outs,
  time-out limits, penalty shots during play and after the buzzer, knockout overtime and sudden
  death, late goals that decide or reopen a match, corrections, undo, the save format,
  resume-after-kill, the report and CSV, the tournament table, and frame-rate independence. It is
  also clean under ASan, UBSan and `_GLIBCXX_DEBUG`.
- **Seeing the screens without an engine**: `python3 tests/ref_desk_render/render.py` builds the real
  desk, controller and HUD code against `tests/ref_desk_render/UEStub.h` and drives a scripted match
  through real taps. It writes 30 PNGs (iPhone 15 landscape with safe-area insets) to
  `Saved/RefDeskRender/`. Use it to check layout after any HUD change.
- **Not verified here (no engine in the container):** the Unreal build itself, UHT, and on-device
  behaviour of haptics, the screen-lock override, world-rendering-off and Files-app export. To
  verify, run `setup.bat` / `setup.sh`, then `RefDesk` in PIE, then an iPhone build
  (`Scripts/mac_build_ios.sh`).

## 7. Next steps

- Link the desk to the simulated match (bots react to its clock, the penalty box and half time)
  so the game itself plays to these rules.
- Sound: an optional buzzer or beep for the timekeeper (needs a generated WAV asset).
- Share sheet on iOS (AirDrop the report directly) instead of Files plus the clipboard.
- A second device as a scoreboard or a water-ref wrist display (needs networking; the app has none).
- Re-check the defaults in section 2 against the v13 rulebook.
