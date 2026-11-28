# Underwater Hockey - App Store listing draft

Everything App Store Connect asks for that is not in the build. Draft text: review it, and check
every feature claim against the build you submit before pasting it in.

Build facts: bundle id `com.underwaterhockey.underwaterhockey`, version from `VersionInfo` in
`Config/DefaultEngine.ini`, iPhone only, landscape only, minimum iOS 17, no network, no accounts,
no ads, no in-app purchases. Procedure: [`ios_mac_deploy.md`](ios_mac_deploy.md) Part 3.

---

## App information

| Field | Value |
|---|---|
| Name | Underwater Hockey (30 characters max, must be unique on the store) |
| Subtitle | Snorkel, dive and score (30 max) |
| Primary category | Games |
| Game sub-categories | Sports, Simulation |
| Secondary category | Sports (optional) |
| Content rights | Does not contain, show or access third-party content |
| Copyright | 2026 Cody Spraker |
| Age rating | 4+ (see questionnaire below) |
| Price | Free (no paid-apps agreement needed) |

## Promotional text (170 max, editable any time without review)

Grab your stick, fill your lungs and dive. Play underwater hockey on the bottom of a full-size pool
against bots, with real referees and the puck at your fingertips.

## Description (4,000 max)

Underwater hockey is played on the bottom of a swimming pool: two teams of snorkelers push a heavy
puck along the tiles with short sticks and try to score in the other team's goal, all on a single
breath. Underwater Hockey puts you in the water.

SWIM IT FOR REAL
- Float at the surface, duck-dive to the bottom and glide along the tiles. Look where you want to go
  and swim there, in first or third person.
- Every dive is a breath hold. Watch your air, surface to recover, and time your plays.

PLAY THE PUCK
- Carry the puck on the front of your stick, tap to bump it, or hold to power up a flick that lifts
  it over a defender.
- Get your stick close to an opponent's puck and take it off them.

FULL MATCHES
- Free swim, 1 v 1, 3 v 3 or full 6 v 6 teams, with bot teammates and opponents who pass, press,
  swing the play and cover the goal.
- Three water referees signal goals and restart play; the officials' table keeps the score.

YOUR POOL, YOUR PLAYER
- Play indoors, outdoors or at a pool on the beach.
- Choose a male or female player, left- or right-handed, and your preferred position on the team.

Made for iPhone with touch controls: a floating thumbstick, look by dragging, and buttons to dive,
rise and use your stick. Game controllers are supported too.

No accounts, no ads, no in-app purchases, and no internet connection needed.

> Check before submitting: the player options (male / female, handedness, preferred position) and
> the venues must be in the submitted build, and "Game controllers are supported" only if a paired
> controller has been tested with that build. Remove any line that is not true for the build.

## Keywords (100 characters total, comma separated, no spaces needed)

`underwater,hockey,octopush,snorkel,swimming,pool,dive,puck,sports,water,team,freediving`

(The app name and category are indexed already, so they do not need repeating.)

## What's New (version 1.0.0)

First release.

## URLs

| Field | Value |
|---|---|
| Support URL (required) | A page with a contact email, e.g. a GitHub Pages / Notion / simple site page |
| Marketing URL | Optional |
| Privacy Policy URL (required for every app) | A page stating the policy below |

Suggested privacy policy text:

> Underwater Hockey does not collect, store or share any personal data. The game does not use the
> internet, has no accounts, analytics, advertising or tracking, and keeps its settings (venue and
> player options) only on your device. Contact: <your email>.

## App Privacy (App Store Connect → App Privacy)

- Data collection: **"No, we do not collect data from this app."** ("Data Not Collected")
- Tracking: none.

Why this is accurate: the Shipping build makes no network calls, bundles no analytics, crash
reporter or ad SDK (`bEnableAdvertisingIdentifier=False`, crash reporter excluded in
`Config/DefaultGame.ini`), and settings are saved only locally in GameUserSettings.ini. The engine's
bundled privacy manifest lists data types Epic's optional online services *may* collect; none of
those services are used here.

## Age rating questionnaire

Answer **None / No** to every content question: no cartoon or realistic violence, no mature or
suggestive themes, no horror, no profanity, no alcohol, tobacco or drugs, no simulated gambling, no
medical content, no user-generated content, no unrestricted web access, no messaging or chat. This
gives **4+**.

## Screenshots

The full plan for making these (icon, launch screen, shot list, compositor, preview video) is
[`app_store_assets.md`](app_store_assets.md).

- Required: **6.9-inch iPhone** set (e.g. iPhone 16 Pro Max / 17 Pro Max): **2868 × 1320 px
  landscape** (or 1320 × 2868 portrait). 1 to 10 images. Larger sets are scaled down for smaller
  devices, so this one set is enough.
- Optional: 6.5-inch (2688 × 1242 landscape).
- No iPad screenshots are needed (the app is iPhone-only).
- Suggested shots: diving from the surface; carrying the puck along the bottom in first person; a
  flick over a defender; a 6 v 6 scrum with referees; the goal signal and scoreboard; the beach and
  indoor venues; the setup menu.
- Capture on the iPhone (side button + volume up) from a Development build after `PhotoMode <shot>`
  in the on-device console (it stages the moment and turns `snorkeler.TouchDebug` off), then compose
  the 6.9-inch set with `python3 Scripts/gen_store_assets.py shots`. There is no iOS Simulator build
  with this engine install, and engine screenshots (`HighResShot`) drop the HUD.

## App Review information

- Sign-in required: **No**.
- Contact: your name, phone and email.
- Notes for the reviewer:

> Underwater Hockey is a single-player sports game; it needs no account and no network connection.
> On launch, choose a game on the menu (FREE SWIM is the quickest way to try the controls). Controls:
> drag on the left half of the screen to swim, drag on the right half to look, DIVE / RISE buttons
> on the right edge to go down and up, and STICK to play the puck (tap to bump, hold and release to
> flick). The MENU button (top left) returns to the menu, where SETTINGS changes the venue and player
> options. In a match, bots play both teams and referees restart play after each goal.

## TestFlight test information (external testers only)

- Beta App Description: the promotional text above.
- Feedback email: your email.
- What to Test: "Try every game mode and venue; report stutter, crashes, controls that feel wrong,
  and anything unclear about diving, breath and the stick."
