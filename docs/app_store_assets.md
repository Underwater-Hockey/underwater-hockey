# App Store assets - plan for the first release

What has to exist, in what shape, before "Underwater Hockey" 1.0.0 can be submitted, and how each
piece gets made so that it is reproducible from this repo like everything else in it. Listing text,
privacy answers and review notes are already drafted in [`app_store_listing.md`](app_store_listing.md);
the build and upload procedure is [`ios_mac_deploy.md`](ios_mac_deploy.md) Part 3. This document is
the plan for the **visual** assets: icon, launch screen, screenshots, the optional app preview video,
and the tooling that produces them. Section 10 records what has been built and what is left.

Specs were checked against Apple's App Store Connect reference pages on 2026-09-16 (screenshot
specifications, app preview specifications, HIG app icons). Re-check them the week of submission;
Apple moves the required display class about once a year.

---

## 0. Where we stand

| Asset | State today | Verdict |
|---|---|---|
| App icon | `Build/IOS/Resources/Assets.xcassets/AppIcon.appiconset` (1024 / 167 / 152 / 120, opaque) and the same four under `Graphics/`. A puck and a generic hooked stick over a blue gradient with caustic streaks. Made by hand once; no generator, no source file. | Placeholder. Readable at 1024, mushy at 60 px (the streaks become noise, the stick reads as a "J"). Does not match the in-game MK1 pusher. No dark / tinted variants. |
| Launch screen | `Build/IOS/Resources/Graphics/LaunchScreenIOS.png`, 2048 x 2048: the icon artwork centred in a small square on the gradient. | Placeholder. On a landscape phone this shows a small square with a hard edge in the middle of the screen. |
| Screenshots | None captured. `app_store_listing.md` lists sizes and a shot idea list. | Missing. **Required** for submission. |
| App preview video | None. | Optional. Worth doing: the game is motion and sound, and a still cannot show the dive. |
| Metadata | Drafted in `app_store_listing.md` (English only). | Draft. Needs the feature-claim check against the submitted build, and can be localised (section 6). |

Constraints that shape the plan:

- **The only capture device is an iPhone 16 Pro** (6.3-inch, 2622 x 1206 landscape). Apple's required
  set is the **6.9-inch class**, which is 2868 x 1320 / 2796 x 1290 / 2736 x 1260 landscape.
  Everything else is scaled down from it. There is no iOS Simulator build with this engine install
  (the launcher UE 5.8 lacks the simulator PLCrashReporter library), so there is no simulator route to
  a native 6.9-inch capture either.
- **`HighResShot` does not include the HUD**, on any platform. The touch overlay, AIR gauge, score
  plate and banners are all `AHUD` canvas, so any capture that should show the game as it is played
  has to be a real screen capture (iOS side button + volume up, or a screen recording), not an engine
  screenshot.
- **Screenshots must be the real app** (guideline 2.3.3): device frames, captions and backgrounds
  are fine; retouched or invented UI is not. So the Mac desktop build, which renders with the desktop
  renderer, is not a source for store screenshots. It is fine as a source for the icon and for
  feature art that is not presented as a screen.
- **`snorkeler.TouchDebug` is off by default in every build** (it used to be on in Development and
  showed magenta crosshairs and a readout). Captures come from a Development build (it has the
  console commands that stage a shot) or from the TestFlight build of the same source.
- Everything in this repo is generated from source. The assets should be too: one CPython script,
  Pillow + numpy (already installed on the Mac) and ffmpeg (installed), no Photoshop files.

---

## 1. Deliverables

| # | Deliverable | Spec | Priority |
|---|---|---|---|
| A | App icon master | 1024 x 1024 PNG, sRGB, **no alpha**, square corners (iOS masks it). Plus iOS 18 **dark** and **tinted** variants. Launcher sizes 120 / 152 / 167 regenerated from the master. | Required |
| B | Launch screen | `LaunchScreenIOS.png`, designed for a landscape phone: a flat field in the home menu's plate colour with the icon mark centred, no text (a launch screen is not localised). | Required |
| C | Store screenshots | **6.9-inch set, 2868 x 1320 landscape, 6 to 8 images** (Apple allows 1 to 10), PNG or JPEG, no alpha. Optional 6.3-inch set from the native captures. | Required |
| D | App preview | 1 video (up to 3 allowed), **1920 x 886 landscape**, 15 to 30 s, 30 fps, H.264 10 to 12 Mbps, stereo AAC 256 kbps 44.1 / 48 kHz, .mp4 / .mov, under 500 MB, poster frame at a chosen time. Captured on device. | Recommended |
| E | Generator script | `Scripts/gen_store_assets.py`: icon + variants + launch screen from vector source; screenshot compositor from raw device captures + a captions table; preview encoder from a device screen recording. | Required (it is how A to D are made) |
| F | Localised captions and metadata | Captions for C in the game's ten languages; App Store metadata in the same languages. | Phase 2 (after English is approved) |

---

## 2. App icon

### 2.1 Design brief

Keep the concept (it is distinctive: a puck and a pusher are underwater hockey and nothing else)
and fix what does not survive small sizes.

- **One silhouette, two colours.** Puck in matte black with a single specular, pusher in the
  White team's kit white, on a deep-water blue. Drop the caustic streaks; at 60 px they are noise.
  If the water needs life, use a single soft light shaft from the top-left, low contrast.
- **The real pusher.** Draw the stick from the MK1 outline in `SnorkelerStickMesh.cpp` (the same
  station tables the mesh is lofted from), seen from above: straight handle, the step, the bowed
  blade, the upturned hook. The generator can parse those tables the way `coach_convert.py` parses
  `UwhPlaybook.cpp`, so the icon and the in-game stick stay the same object.
- **Composition.** The puck sits in the crook of the hook, exactly the carry position
  (`StickAnchorOffset` on the concave side), stick diagonal from bottom-left to top-right, the
  pair filling ~70 % of the frame. That is the game's one gesture: puck on the stick.
- **Blue.** Keep the current gradient family (top #1A8CC8 to bottom #0B2A5C or thereabouts) so the
  store page, launch screen and home menu read as one palette; sample the exact values from the
  menu's `UiPlateColor` and the underwater post-process tint so the icon and the app agree.
- **No text.** The name is under the icon on the Home Screen.

### 2.2 Variants (iOS 18+)

- **Light** (default): as above.
- **Dark**: same marks on a darker, flatter navy; the system does not darken automatically.
- **Tinted**: a greyscale version of the marks on transparent-to-the-system background. Apple asks
  for this as a grey alpha image; check the exact rule in the HIG when building it (this is the one
  icon file where alpha is expected).

Asset catalog: move `AppIcon.appiconset/Contents.json` to the single **universal 1024 "ios"
platform** entry (Xcode 14+ format), with the dark and tinted entries under `appearances`. Xcode
then derives every size. **Verify on the first `mac_build_ios.sh dev` after the change**: the
generated Xcode project must still compile the catalog (`assetutil --info` on the .app's
`Assets.car`, and look at the Home Screen in light, dark and tinted modes). If UE 5.8's project
generator rejects the new format, fall back to the current per-size catalog and drop the variants
for 1.0.0 (they are not required).

Keep the `Graphics/Icon*.png` copies in sync from the same master; UE's `UEDeployIOS` still reads
them on some paths.

iOS 26 "Icon Composer" `.icon` bundles (layered Liquid Glass icons) are **out of scope** for 1.0.0:
a flat 1024 gets the system's glass treatment automatically, and UE 5.8's generated project has
not been checked with an `.icon` source.

### 2.3 Acceptance

- Reads at **60 px** on a light and a dark wallpaper (the generator writes a contact sheet of
  1024 / 180 / 120 / 60 / 40 on both backgrounds for review).
- No alpha in the 1024 (the `dist` archive check already fails an icon with alpha; add the same
  check to the generator).
- On the device Home Screen in all three appearances, next to Apple's own icons, it is not the
  busiest thing on the page.

---

## 3. Launch screen

UE's default iOS storyboard shows `LaunchScreenIOS.png` on the launch view. Design it as a flat
field, not a picture:

- Background: the home menu's plate navy (`UiPlateColor`), solid. The first frame the player sees
  after launch is the home menu on a dimmed pool, so a flat navy is the closest match that still
  works at every aspect ratio.
- Centre: the icon's puck-on-stick mark at about 20 % of the short edge, no text.
- 2048 x 2048 as now (the storyboard letterboxes / crops it; a square with the mark centred survives
  any crop).

**Check on device**: how the storyboard actually fits the image (fill or fit) and whether a hard
edge shows. If it fits (small square in the middle, like today), the fix is to let the generator
write the image with the same navy as the storyboard background so the edge disappears; the
storyboard background colour lives in UE's launch screen template and can be matched, not edited.

---

## 4. Screenshots

### 4.1 Shot list (English captions; 6.9-inch landscape, in store order)

Order matters: the first two are what shows in search results. Lead with motion and the puck, not
the menu.

| # | Working title | Caption (headline, under 30 characters) | Scene recipe (Development build, on-device console) |
|---|---|---|---|
| 1 | The dive | Dive for the puck | Free swim, outdoor. Third person, camera just under the surface looking down at the swimmer mid duck-dive, puck visible on the tile below. `GameSpeed 0.25` to catch the frame. |
| 2 | Mask view | See it from the mask | First person (VIEW), on the bottom, puck on the stick, an opponent in front. 1 v 1. |
| 3 | The flick | Tap to bump, hold to flick | 3 v 3. Puck at the apex of a flick over a lying defender, FLICK power pill visible. Slow motion x0.25, capture on the apex frame. |
| 4 | Six a side | Full 6 v 6 matches | 6 v 6, third person from behind the human, a scrum near the goal, referee visible, score plate showing a score. |
| 5 | The goal | Referees signal every goal | Goal signal phase: referee at the surface with both arms up, GOAL banner, scoreboard on the table in frame. Free swim scores instantly, so use 1 v 1 and score once. |
| 6 | Venues | Indoor, outdoor or beach | Beach venue, surface view along the pool: palms, parasols, sea. Or a 3-up composite of the three venues in one frame (allowed: it is still the real app). |
| 7 | Your player | Play as you | PLAYER settings page (body, hand, position) with the skills strip. Menu shots are the weakest for conversion, so this stays late. |
| 8 | Setup | Free swim to 6 v 6 | Home menu with the four game tiles and the wordmark. Optional. |

Camera and HUD rules for every shot: TouchDebug off, touch overlay **on** (the reviewer and the
buyer should see how it is played; overlays showing input are explicitly allowed), no console
open, no banners other than the one the shot is about, English language unless it is a localised
set, `GameSpeed` back to x1 before the score caption is in frame (the caption says SLOW MOTION
otherwise; shot 3 crops it out or is taken at x1 with several attempts).

Getting each moment reliably needs a little dev-only help; see 5.2.

### 4.2 Capture

1. Build and install a Development build (`./Scripts/mac_build_ios.sh run`).
2. In the on-device console: `snorkeler.TouchDebug 0`, then the recipe for the shot
   (`PlayMode`, `Venue`, `AddBot`, `GameSpeed`, `Language`).
3. Capture with side button + volume up. iOS writes a **2622 x 1206** PNG (Display P3).
4. AirDrop or Image Capture the PNGs to the Mac into `Store/raw/<shot>.png` (one folder, named by
   the shot list; several takes per shot as `<shot>_a.png`, `<shot>_b.png`).
5. For the app preview, use Control Centre screen recording instead (section 5.3).

### 4.3 Compositing to 2868 x 1320

The native capture is the wrong size for the required class, so every store image is composed.
Two layouts, pick one for the whole set so the page reads as a series:

- **Full-bleed** (recommended for a 3D game): the capture scaled up 9.4 % with Lanczos to fill
  2868 x 1320, the headline in the wordmark's face (the engine Roboto Bold the HUD uses, so it
  matches the game) top-left on a translucent navy plate like the HUD's own plates. The mild
  upscale is invisible on a rendered frame. Shows the most game; the HUD stays at real proportions.
- **Framed**: navy background, headline band across the top (~260 px), the capture under it inside
  a rounded phone silhouette drawn by the generator (no Apple device art: Apple's marketing
  guidelines restrict use of their product images; a neutral rounded rectangle is safe). Cleaner,
  smaller game.

Either way: convert P3 to sRGB, strip alpha, write PNG, and assert the final size. The same script
writes the optional 6.3-inch set straight from the raw captures (no compositing, no caption) so the
listing on a 16 Pro shows a pixel-exact image.

Captions live in `Store/captions.json` keyed by shot and language, so a localised set is a
re-run, not a redesign (section 6).

---

## 5. Tooling

### 5.1 `Scripts/gen_store_assets.py` (plain CPython, Pillow + numpy, ffmpeg via subprocess)

```
python3 Scripts/gen_store_assets.py icon        # 1024 master + dark + tinted + 120/152/167, both catalog folders, contact sheet
python3 Scripts/gen_store_assets.py launch      # LaunchScreenIOS.png
python3 Scripts/gen_store_assets.py shots [--lang en] [--layout bleed|framed]   # Store/raw -> Store/out/<lang>/6.9/*.png (+ 6.3)
python3 Scripts/gen_store_assets.py preview Store/raw/preview.mov [--poster 5]  # -> Store/out/preview_1920x886.mp4
python3 Scripts/gen_store_assets.py check       # sizes, alpha, colour space, count per set, caption length
```

Design notes:

- Vector drawing at 4x with supersampled downscale (Pillow has no antialiasing of its own).
- The pusher outline is `_STICK_TRACE` in the script: traced (sub-pixel, lightly smoothed) from a
  side render of the pusher picked on 2026-09-17 and scaled to 35 cm, with the flat face and the
  thickness band under it as separate edges. The in-game mesh (`SnorkelerStickMesh.cpp`) was
  retabled from the same trace (flat face only), so the icon and the stick in the water still match;
  change both together.
- The Roboto face: copy from the engine (`Engine/Content/Slate/Fonts/Roboto-Bold.ttf`) at run
  time via `UE_ROOT`, with a fallback to the system font, so captions match the HUD.
- `check` is also run by `mac_build_ios.sh dist` before archiving (extend the archive check).
- Output folders: `Store/raw/` (device captures, committed: eight PNGs is a few tens of MB, well
  under what git handles), `Store/out/` (generated, committed so the exact submitted files are in
  history), `Build/IOS/Resources/` (icon + launch, already tracked).

### 5.2 Small in-game helpers (Development only, no Shipping impact)

- **`PhotoMode <shot>`** exec on the game mode: stages a moment from the shot list using the
  existing pieces (`StartSetup`, `Venue`, `SetFormation`, `SimScenarioLibrary.setup_scenario`
  for the flick-over-defender and goal-signal moments, `GameSpeed`), so a take is repeatable and
  the flick apex or the goal signal is not a matter of luck. Same shape as `claude_tests`'
  scenario setups, exposed as a console command.
- **`snorkeler.HudHide`** cvar (default 0): hides the whole canvas HUD for clean art captures
  (feature art, the preview's title frames), never used for store screenshots.
- Both compiled out of Shipping with the rest of the exec commands, so the store build is
  untouched.

### 5.3 App preview

Storyboard, 25 s, one continuous take if it can be had, otherwise three cuts:

| Time | Beat | Source |
|---|---|---|
| 0 to 6 s | Surface, duck-dive, the mask view floods and clears | Free swim, first person |
| 6 to 14 s | Carry along the bottom, an opponent closes, flick over them | 3 v 3, third person, x1 speed |
| 14 to 20 s | Goal, referee's arms up, the scoreboard | same match |
| 20 to 25 s | Beach venue reveal from the surface, cut to the home menu with the wordmark | Venue beach, then MENU |

- Record with iOS screen recording (Control Centre), microphone off. The game's own procedural
  water audio is the soundtrack: surfacing rush, dive roar, fin whoosh. No music.
- Encode: `ffmpeg -i preview.mov -vf scale=1920:886:flags=lanczos,fps=30 -c:v libx264 -profile:v high -level 4.0 -b:v 11M -pix_fmt yuv420p -c:a aac -b:a 256k -ar 48000 -ac 2 preview_1920x886.mp4`
  (the native 2622 x 1206 is 2.174:1; 1920 x 886 is 2.167:1, a 0.3 % squeeze, invisible; crop 8 px
  instead if being strict). The script wraps this, trims to 15 to 30 s, and writes the poster frame
  time into a note for App Store Connect.
- Apple previews must be captured on device; text overlays are allowed but keep them to two
  (opening beat name, closing wordmark), drawn by the script, not in the game.

---

## 6. Localisation (phase 2)

The game ships in ten languages, so the store page can too, and App Store Connect indexes
keywords per locale. After the English page is approved:

- Captions: add the nine other languages to `Store/captions.json` (short, under 30 characters,
  capitals written in as the game's table does; Turkish and German nouns are the usual traps).
  Re-run `shots --lang xx` for each. Only the menu shots (7, 8) need re-capturing in that language;
  the HUD shots carry almost no text and can be reused.
- Metadata: translate name (keep "Underwater Hockey" as the name everywhere; the subtitle,
  promotional text, description and keywords are what change). The game's wordmark table in
  `SnorkelerLocalization.cpp` already has the sport's name in each language for the subtitle.
- Priority order by where the sport is played: fr, es, nl, pt-BR, de, it, tr, ja, zh-Hans.

---

## 7. Review checklist before upload

- [ ] Icon 1024 opaque, square, sRGB; reads at 60 px; dark and tinted variants present or
      deliberately dropped; Home Screen checked on device in all three appearances.
- [ ] Launch screen checked on device: no hard edge, no text, matches the first frame.
- [ ] 6 to 8 screenshots at exactly 2868 x 1320, no alpha, sRGB, taken from the same source as the
      submitted build (or one that is visually identical), TouchDebug off, no console, no dev text,
      captions spelled and inside the safe margin (nothing in the outer 5 %).
- [ ] The first two screenshots show play, not the menu.
- [ ] Every feature claimed by a caption is in the submitted build (same rule as the description).
- [ ] Preview: 1920 x 886, 15 to 30 s, 30 fps, H.264 + AAC stereo, under 500 MB, plays in Safari,
      poster frame chosen.
- [ ] `gen_store_assets.py check` passes; outputs committed under `Store/out/`.
- [ ] Preview the whole page in App Store Connect's device preview before submitting for review.

---

## 8. Order of work and effort

| Step | What | Depends on | Effort |
|---|---|---|---|
| 1 | `gen_store_assets.py icon` + `launch`, new catalog format, contact sheet | nothing | half a day |
| 2 | Dev build with the new icon and launch screen; check on device (Home Screen x3 appearances, launch) | 1, a Mac with the iOS toolchain | 1 h plus build time |
| 3 | `PhotoMode` + `snorkeler.HudHide` helpers | nothing | 2 h |
| 4 | Capture session on the phone: eight shots, several takes each, plus the preview recording | 2, 3 | 2 h |
| 5 | `shots` compositor + `captions.json` (English), `check` | 4 | half a day |
| 6 | `preview` encoder, poster frame | 4 | 1 h |
| 7 | Review pass on the Mac at 100 % and on the phone at store size; retakes | 5, 6 | 1 h |
| 8 | Upload with the 1.0.0 archive; App Store Connect page preview | 7, `dist` | 1 h |
| 9 | Localised captions and metadata | 8 approved | 1 day |

Steps 1, 3 and 5 are pure Mac / Python work that can be done in any session; 2, 4 and 7 need the
phone in hand.

---

## 9. Open questions to settle before step 1

- **Layout**: full-bleed or framed (4.3)? The plan recommends full-bleed.
- **Icon mark**: puck-in-the-hook (recommended) or a mask-and-snorkel head? The stick reads as
  "hockey", the mask reads as "snorkel"; the sport is the former.
- **Preview**: ship 1.0.0 with a preview, or add it in 1.0.1 once the screenshots are approved? A
  preview goes through review with the build, so a rejected clip delays the release.
- **A 6.9-inch device**: borrowing a Pro Max for one afternoon gives native 2868 x 1320 captures and
  a 1920 x 886 recording with no scaling at all. Not required, nice to have.

---

## 10. Status (2026-09-16) and decisions

Decisions on the open questions in section 9: **full-bleed** layout; the **puck-in-the-hook** mark;
the preview ships in **1.0.1** (the `preview` command is ready); **no Pro Max needed**: the captures
are taken in-engine at 2868 x 1320 on the 16 Pro (see "hands-free capture" below).

### Built

- **`Scripts/gen_store_assets.py`** (section 5.1): `icon`, `launch`, `shots`, `preview`, `check`,
  `all`. The icon is drawn from the traced `_STICK_TRACE` pusher outline; light,
  dark and tinted variants; launcher sizes; `Store/out/icon_contact.png` is the legibility sheet.
  `shots` takes the frame named per shot in **`Store/picks.json`** (a path under `Store/raw/`),
  composes 2868 x 1320 with the caption from `Store/captions.json` (`anchor` bl / tl / tr / br /
  bc / tc / ml, `scale`, `offset`, per-shot `layout`), converts P3 to sRGB and drops alpha.
- **`Build/IOS/Resources`** regenerated; the catalog carries universal light / dark / tinted 1024
  entries plus the legacy per-size ones. Verified in the built app with `assetutil`: the
  `Assets.car` holds the dark (`UIAppearanceDark`) and tinted (`ISAppearanceTintable`) icons.
- **`Store/captions.json`**: eight shots, ten languages; only English reviewed.
- **Hands-free capture** (the loop that made every screenshot without touching the phone):
  `PhotoMode <shot> auto scale=3.28` (or the same text in `<Saved>/photoshot.txt` at launch)
  stages the shot, runs a per-shot script (dive, flick, bump, captures at real-time offsets) and
  takes HUD-inclusive engine screenshots into `Saved/Screenshots/<Platform>/photo_<shot>_<n>.png`;
  `scale=3.28` sets `r.MobileContentScaleFactor` so the 16 Pro renders exactly **2868 x 1320**.
  During a photo session the HUD skips the SLOW MOTION caption, the signal caption and the PLAY!
  banner, the engine's on-screen messages are off, the touch crosshairs are off, and the human is
  held off auto-pilot. **`Scripts/mac_photo_shot.sh <shot>`** drives it on the paired iPhone over
  Wi-Fi with `devicectl` (trigger file into the app container, relaunch, pull
  `Saved/Screenshots/IOS`, keep the log); **`Scripts/mac_photo_shot_local.sh <shot>`** runs the
  same in the game on the Mac (no build / install loop; desktop renderer, so lighting and sky differ
  from the phone, and it runs at a few fps at this resolution, so it is for framing, not timing).
- **Sky on phones**: the mobile renderer draws the SkyAtmosphere only through a sky mesh with an
  IsSky material, so the first phone captures had a black sky. The level carries that mesh:
  `Scripts/build_level.py` builds `M_SkySphere` (unlit, IsSky, emissive = the atmosphere's view
  luminance) and puts it on a dome round the pool. `ASnorkelerVenue::BeginPlay` uses that dome when
  the world runs the mobile renderer and only spawns one of its own (same material) for a level
  without it. It used to add a second, larger dome with the engine's `SkyAtmosphere_MaterialSkyDome`,
  whose emissive is multiplied by a parameter that defaults to black: under the mobile renderer that
  dome hid the level's and the outdoor and beach sky came out near black overhead (seen in a desktop
  `-featureleveles31` run; no capture from a phone with that dome exists in the repo). The first
  fix of all was `BP_Sky_Sphere` (2026-09-16), in the same commit as the store captures in
  `Store/raw/` (their sky has its painted clouds). Desktop draws the atmosphere itself and is
  unchanged. The volumetric clouds are a desktop feature, so under the mobile renderer `M_SkySphere`
  draws its own flat cloud layer from the generated `T_Clouds` map (`_SKY_CLOUD_HLSL` in
  `Scripts/build_level.py`); the sky light captures the dome, so those clouds also whiten the
  ambient light a little, in every venue.
- **`mac_build_ios.sh dist`** runs `gen_store_assets.py check --build` before archiving.
- **Signing note**: automatic signing now uses the wildcard development profile (App ID prefix
  `Z59P7WSAM2`); the Store profile carries `X34Z46H22Q`. A dev install over a build with the other
  prefix is refused, so the old app was uninstalled once. Check the next `upload`'s exported
  entitlements show the `X34Z46H22Q` prefix.

### The English set

`Store/out/en/6.9/01..08` is composed from device captures (`Store/raw/device`, build 8 of the
day) and passes `check`: dive (head-down from the surface), mask (first person, opponent ahead),
flick (mask view: the puck in the air above the oncoming opponent; from any third-person angle
the 8 cm puck read too small), six (the
kickoff scrum on the human), goal (mask view, GOAL banner, 1:0), venues (beach at the surface with
the new sky), player, setup.

### App Store Connect (2026-09-16, evening)

Filled through Claude in Chrome: promotional text, description, keywords, copyright, review notes,
contact name / email, manual release; App Information (subtitle, Games > Sports / Simulation,
secondary Sports, content rights, age rating 4+); App Privacy published as Data Not Collected with
the policy URL; the eight 6.9-inch screenshots uploaded in order through the Media Manager (the
version page itself only shows the 6.5-inch slot). Support URL `https://underwater-hockey.vercel.app/support`,
marketing URL the page root. Left for Cody: the review contact **phone number** (the version page
will not save without it), **pricing and availability**, and a **new build** (the five builds
listed are older than today's sky fix and legal rows; `mac_build_ios.sh dist` then `upload`).

### Still to do

1. Review `Store/out/en/6.9` at full size; swap picks in `Store/picks.json` and re-run `shots`.
2. Home Screen icon in the three appearances and the launch screen on the phone (a human look).
3. `dist` + upload with these files; phase 2 languages after approval.

### Mac housekeeping learned the hard way

A worktree iOS build needs ~5 GB free. **Xcode re-copies the phone's symbol cache
(~6 GB into `~/Library/Developer/Xcode/iOS DeviceSupport/<device>/.tmp`) whenever the phone
reconnects after that folder was cleared**, which filled the disk three times during this work;
quit Xcode during a capture session, or clear that `.tmp` between runs. `devicectl` also keeps an
install-delta cache (~1.3 GB) under `~/Library/Containers/com.apple.CoreDevice.CoreDeviceService`.
The Mac game needs `DEVELOPER_DIR` pointed at Xcode for Metal shaders and `-unattended`, or it
stops on a dialog.
