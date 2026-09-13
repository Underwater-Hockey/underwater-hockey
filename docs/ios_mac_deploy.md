# PoolSnorkeler on the Mac — build, install, TestFlight

The ordered checklist for getting PoolSnorkeler onto an iPhone and then into TestFlight.

This is the **procedure**. The **analysis** — why a Mac is unavoidable, what the port actually
costs, the draw-call and touch-input work that is still outstanding, the performance budget — is in
[`ios_testflight.md`](ios_testflight.md) and is not repeated here. Read that first if you have not.

Everything that could be prepared in advance has been. The config is committed, the build scripts
are written. On the Mac you should only have to **sign, build, install, upload**.

---

## What is already done (and where it lives)

| File | What it carries |
|---|---|
| `PoolSnorkeler.uproject` | Water disabled; PythonScriptPlugin, EditorScriptingUtilities, ModelContextProtocol, AllToolsets, ToolsetRegistry all `TargetAllowList: ["Editor"]` so none of them cook into the .ipa |
| `Config/DefaultEngine.ini` | `[/Script/IOSRuntimeSettings.IOSRuntimeSettings]` — bundle id, iPhone-only, landscape-only, Metal, signing, frame-rate lock, Info.plist additions. **The one blank you must fill in is `IOSTeamID`.** |
| `Config/DefaultGame.ini` | `[/Script/UnrealEd.ProjectPackagingSettings]` — Development, pak + IoStore, shared shader library, cook `PoolLevel` only, never cook `Content/Python` |
| `Config/IOS/IOSEngine.ini` | iOS-only renderer overrides: Lumen/Nanite/VSM/distance-fields/volumetric-fog off, mobile forward, `r.MobileHDR=True`, streaming pool |
| `Config/IOS/IOSInput.ini` | No engine virtual joysticks, four-finger-tap console on |
| `Config/IOS/IOSDeviceProfiles.ini` | iPhone scalability: `sg.*` groups, `r.MobileContentScaleFactor=2.0` |
| `Scripts/mac_build_ios.sh` | `devices` / `dev` / `install` / `run` / `dist` / `clean` |
| `Scripts/mac_open_xcode.sh` | Generates the Xcode workspace, for signing setup only |

Nothing under `Config/IOS/` can affect the Windows editor — that is the whole point of the
directory. The three shared files (`.uproject`, `DefaultEngine.ini`, `DefaultGame.ini`) were edited
to keep every existing Windows/editor setting intact; see the last section for the two places where
a Windows *packaged* build (not the editor) behaves differently now.

---

## Part 1 — Mac setup (once)

### 1. Xcode

UE 5.8 names **Xcode 26.1.1** specifically. Install Xcode 26.x from the Mac App Store, then:

```bash
sudo xcode-select -s /Applications/Xcode.app/Contents/Developer
xcodebuild -runFirstLaunch
xcodebuild -version          # confirm 26.x
```

Launch Xcode once by hand to accept the licence.

**Turn off automatic updates for Xcode.** Apple ships Xcode updates that break UE toolchains on a
regular cadence; UE 5.8 is pinned to 26.1.1 for a reason. Keep the installer.

### 2. Unreal Engine 5.8 with iOS support

Epic Games Launcher → Library → **UE 5.8.2** → the dropdown next to Launch → **Options** →
tick **Target Platforms → iOS** → Apply.

Without this the engine has no iOS toolchain at all and `mac_build_ios.sh` will fail inside UAT
with a missing-platform error.

The scripts default to `/Users/Shared/Epic Games/UE_5.8`, which is where the launcher installs it.
If you put it elsewhere, export `UE_ROOT` once in your shell profile:

```bash
echo 'export UE_ROOT="/Volumes/Work/UE_5.8"' >> ~/.zshrc
```

### 3. Clone the repo (Git LFS)

```bash
brew install git-lfs        # if you do not have it
git lfs install
git clone <your remote> ~/dev/PoolSnorkeler
cd ~/dev/PoolSnorkeler
git lfs pull
```

`git lfs pull` matters: the `.uasset`/`.umap` files and the raw textures/WAVs are the binary part of
the repo. A clone with LFS pointers instead of real files cooks into a broken build with no
obvious error.

Optional but useful: `brew install ios-deploy` — the install step uses it if present and falls back
to `xcrun devicectl` if not.

### 4. Apple Developer Program

$99/yr, mandatory for TestFlight. Enrol as **Individual** unless you need a company name on the
listing (organisation enrolment needs a D-U-N-S number and can take 1–2 weeks). Individual
enrolment usually clears in 24–48 h.

### 5. Sign in and get the Team ID  ← the one value you must type in

```bash
./Scripts/mac_open_xcode.sh
```

This generates the Xcode workspace and opens it. Then:

1. **Xcode → Settings → Accounts → "+" → Apple ID**, sign in with the enrolled Apple ID.
2. Select the **PoolSnorkeler** target → **Signing & Capabilities**.
   - **Automatically manage signing** ticked.
   - **Team** = your team. The 10-character **Team ID** is shown next to it (also at
     developer.apple.com → Membership details).
3. Edit `Config/DefaultEngine.ini`:

```ini
[/Script/IOSRuntimeSettings.IOSRuntimeSettings]
IOSTeamID=A1B2C3D4E5
```

   It is marked `>>> FILL THIS IN ON THE MAC <<<` in the file. `bAutomaticSigning=True` is already
   set, so Unreal will ask Xcode's machinery for a certificate and profile from that team.

4. Confirm **Signing & Capabilities shows no red text.** If it does, stop and fix it here —
   nothing downstream works until this page is clean.

Do **not** use Xcode's Run button for iteration. It skips the cook and launches an app with no
content. Build with `mac_build_ios.sh`.

### 6. Register the App ID

developer.apple.com → **Certificates, Identifiers & Profiles → Identifiers → "+" → App IDs → App**:

- Description: `PoolSnorkeler`
- Bundle ID: **explicit**, `com.underwaterhockey.poolsnorkeler`

It must match `BundleIdentifier` in `Config/DefaultEngine.ini` exactly, and it can never change
afterwards. Explicit, not wildcard — TestFlight requires an application identifier in the
provisioning profile.

With automatic signing, that is all the portal work you need for a development build. For the
TestFlight upload you additionally need an **iOS Distribution (App Store and Ad Hoc)** certificate
and an **App Store** provisioning profile for this App ID; Xcode will create both for you the first
time you upload, or you can create them in the portal and double-click to install.

### 7. Prepare the iPhone

1. Connect it by cable, unlock it, tap **Trust This Computer**.
2. **Settings → Privacy & Security → Developer Mode → On**, then reboot the phone and confirm.
   (Developer Mode only appears after the phone has been connected to a Mac running Xcode once.)
3. Check the Mac can see it:

```bash
./Scripts/mac_build_ios.sh devices
```

If nothing appears: cable (charge-only cables are extremely common), lock screen, Developer Mode,
or the Trust prompt.

---

## Part 2 — Build and install

```bash
./Scripts/mac_build_ios.sh dev        # Development .ipa into Archive/IOS
./Scripts/mac_build_ios.sh install    # onto the connected iPhone
# or both:
./Scripts/mac_build_ios.sh run
```

### First-run expectations

Budget an afternoon for the first build and do not interpret its duration as a problem.

- **Shader compilation: 30–90 minutes.** Every material has to be compiled to Metal for the mobile
  forward path, from cold, with no DDC. `M_Water` alone is a large translucent two-sided material
  with a `TwoSidedSign` branch, and the mobile permutations for it are not cheap. This happens
  once; the local DDC caches it.
- **Cook: a few minutes.** There are only 21 `.uasset`/`.umap` files and one map.
- **Link and package: a few minutes.** The arm64 engine link is the bulk of it.
- **Later builds: single-digit minutes**, and a C++-only change is faster still.
- **`.ipa` size: roughly 150–300 MB**, dominated by the engine binary, not content.

If you want to watch progress, UAT is verbose by default; the shader count ticking down is the
"XX Shaders remaining" line.

### On the phone

Launch **PoolSnorkeler** from the home screen. It is landscape only, iPhone only.

Expect, with the current source:

- **No touch controls.** They are the outstanding engineering item
  ([`ios_testflight.md`](ios_testflight.md) §3.8) and may be landing in parallel. If they are not in
  your build yet, **pair a gamepad** — iOS supports MFi/Xbox/PlayStation controllers natively and
  they already work through the runtime-built Enhanced Input mappings with zero code changes. This
  is the fastest route to something playable.
- **The HUD renders small.** The score, goal banner and FLICK marker do not scale with resolution
  yet (§3.7), and nothing is inset for the Dynamic Island or home indicator.
- **Performance is unproven.** The pawn draw-call count is well over Epic's mobile budget (§3.4) and
  the full-screen translucent water plane is the single biggest unknown (§7.1). Start with the
  default 1 opponent bot.

### The on-device console

**Tap the screen with four fingers.** `bShowConsoleOnFourFingerTap=True` is set in
`Config/IOS/IOSInput.ini` and `Config/DefaultInput.ini`.

Worth running, in this order:

```
stat unit                        Frame / Game / Draw / GPU — the one measurement that matters
stat rhi                         draw calls and primitives — the direct read on §3.4
stat scenerendering              per-pass; watch Translucency
r.Mobile.ShowTranslucentOverdraw 1     how bad the water plane really is
showflag.PostProcessing 0        A/B for what post-process costs
AddBot Black 700                 add an opponent
SetFormation both 2-2-2
RemoveBots
ResetMatch
```

If `Draw` dominates it is draw calls; if `GPU` dominates it is the water material and overdraw; if
`Game` dominates it is pawn Tick and the AI decision trees.

**All of this exists only in a Development build.** Shipping compiles out the console and every
`UFUNCTION(Exec)`.

---

## Part 3 — TestFlight

### 1. Decide the configuration

- **Development** (default) — console works, testers can be told to run `AddBot`. Bigger and slower.
  This is what to ship while iterating.
- **Test** — Shipping-like performance with stats retained. The right choice for a
  performance-focused round.
- **Shipping** — smallest and fastest, but no console and **no `AddBot` / `SetFormation` /
  `ResetMatch` at all**. Before shipping this, bake the bot counts into the `ASnorkelerGameMode`
  defaults (`OpponentBotCount`, `TeammateBotCount`, `RefereeCount`), or testers get exactly one
  configuration forever.

Whichever you choose, before the build you upload:

```ini
; Config/DefaultEngine.ini
[/Script/IOSRuntimeSettings.IOSRuntimeSettings]
bGeneratedSYMFile=True
```

so TestFlight crash reports symbolicate. Turn it back off for the fast iteration loop.

### 2. Create the App Store Connect record

appstoreconnect.apple.com → **My Apps → "+" → New App**:

- Platform: iOS
- Name: must be unique across the entire App Store
- Primary language, and the **Bundle ID** you registered
- SKU: anything, e.g. `POOLSNORK001`

### 3. Build the distribution .ipa

```bash
./Scripts/mac_build_ios.sh dist
```

Shipping + `-distribution`. This requires the distribution certificate and an App Store
provisioning profile for `com.underwaterhockey.poolsnorkeler`.

### 4. Upload

Pick one:

- **Transporter.app** (free, Mac App Store) — drag the `.ipa` in, click Deliver. Simplest.
- **`xcrun altool`**:

  ```bash
  xcrun altool --upload-app -f Archive/IOS/PoolSnorkeler.ipa -t ios \
      -u <your-apple-id> -p <app-specific-password>
  ```

  Generate the app-specific password at appleid.apple.com → Sign-In and Security.
- **Xcode Organizer** — Window → Organizer → the archive → Distribute App. Only useful if you
  built through Xcode, which you are not.

All three are macOS-only; there is no supported Windows uploader.

### 5. Processing and export compliance

Processing takes 5–30 minutes, after which the build appears under **TestFlight → iOS Builds**.

You should **not** be asked the export-compliance question: the Info.plist already declares
`ITSAppUsesNonExemptEncryption = false` via `AdditionalPlistData` in `Config/DefaultEngine.ini`.
That is accurate — the app makes no network calls and uses no cryptography (the MCP plugins that
opened a local socket are editor-only now). If you are asked anyway, answer "no".

### 6. Internal testers

**TestFlight → Internal Testing → "+"** → create a group → add testers → enable the build.

- Up to **100 internal testers**, each needing an App Store Connect account on your team.
- **No Beta App Review.** This is the path you want.
- **External testing** (up to 10,000, invited by email or public link) sends the *first* build of a
  group to Beta App Review, typically 24–48 h, and needs a description, test instructions and a
  contact email. Only the first build per group is reviewed.
- **Builds expire after 90 days.**

Testers install the **TestFlight** app and redeem the invite.

---

## Troubleshooting

### "Development team not found" / no signing identity

`IOSTeamID` is empty or wrong in `Config/DefaultEngine.ini`. `mac_build_ios.sh` refuses to start a
build with an empty one and tells you where to find it. If it is filled in and still fails:

- Xcode → Settings → Accounts — is the Apple ID still signed in? Tokens expire.
- Is the account actually enrolled in the Developer Program, and has enrolment finished?
- Signing & Capabilities in the generated workspace — is it clean, or red?

### "No profiles for 'com.underwaterhockey.poolsnorkeler' were found"

The App ID is not registered, or is registered with a different string. It must match
`BundleIdentifier` character for character. Check for a typo, and check you created an **explicit**
App ID, not a wildcard.

### The build signs but the app will not install on the phone

- Developer Mode off on the iPhone (Settings → Privacy & Security → Developer Mode), or not
  rebooted after turning it on.
- The device UDID is not in the provisioning profile. With automatic signing, connecting the phone
  to Xcode once and letting it register the device fixes this.
- The phone already has a copy signed with a *different* certificate. Delete the app and reinstall.

### Missing entitlements

Usually a capability enabled in the project that the profile does not grant. This project
deliberately asks for almost nothing: `bEnableRemoteNotificationsSupport=False` (no `aps-environment`
entitlement), no Game Center, no iCloud, no file sharing. If you see an entitlement error, something
was turned back on — check `[/Script/IOSRuntimeSettings.IOSRuntimeSettings]` against what is in git.

### Metal shader compile failures

- **Xcode version drift.** The most likely cause. UE 5.8 wants Xcode 26.1.1. Check
  `xcodebuild -version` and `xcode-select -p`.
- **The documented 5.8 caveat:** selecting iOS SDK 15 or 16 requires disabling Metal shader
  stripping (`r.Shaders.Symbols=1`) or you hit a corrupted-library assertion under the Xcode 26
  metal-strip toolchain. This project targets iOS 17, so it should not apply — but that is the
  error's signature if it does.
- **A stale cook or DDC.** `./Scripts/mac_build_ios.sh clean`, and if you suspect the cook,
  `rm -rf Saved/Cooked/IOS`.
- **A material that will not compile for mobile.** `M_Water` is the candidate: two-sided,
  translucent, with a `TwoSidedSign` branch and two `DepthFade` nodes. If it is the one failing, the
  fix is the `M_Water_Mobile` variant sketched in [`ios_testflight.md`](ios_testflight.md) §3.5, not
  a build flag.

### Memory — the app is killed after a minute or two

iOS jetsams a game somewhere around 1.5–2 GB on older devices. Check in order:

- `r.Streaming.PoolSize` is 384 MB in `Config/IOS/IOSEngine.ini`; `stat memory` and
  `memreport -full` from the console will tell you where it actually went.
- Bot count. Each pawn is ~101 components and ~72 static mesh components
  ([`ios_testflight.md`](ios_testflight.md) §3.4). Drop to 1 opponent and work up.
- `r.MobileContentScaleFactor` — 2.0 in `Config/IOS/IOSDeviceProfiles.ini`. Native 3x on a Pro is
  three megapixels of render target.

### It runs but at 20 fps

Expected, for now, with more than a couple of bots. This is the known work in
[`ios_testflight.md`](ios_testflight.md) §3.4 (draw-call batching) and §3.5 (the water material),
not a configuration problem. Measure with `stat unit` and `stat rhi` and follow the ordering in
§6 of that document: shadow flags → low-poly sphere → per-pawn LOD → the ISM batcher.

### The cook drags in the Python tools, or the editor plugins

They should not — `Content/Python` is in `DirectoriesToNeverCook` and all five editor plugins are
`TargetAllowList: ["Editor"]`. If something slipped through, check `PoolSnorkeler.uproject` against
git and look at the cook log's "Referenced by" chain for the offending asset.

---

## Effect on the Windows build

The Windows **editor** is unaffected: the plugin allow-lists only change what cooks for non-editor
targets, and everything renderer-related is in `Config/IOS/`, which the editor never reads.

Two changes do reach a Windows **packaged** build (not the editor, and not `setup.bat`), both in
`Config/DefaultGame.ini`:

- `+MapsToCook` now names `PoolLevel` explicitly, and `bCookAll=False`. There is only one map, so
  this changes nothing in practice — but if you ever add a second map, add it here too or it will
  not cook.
- `IncludePrerequisites=False` — a Windows packaged build no longer bundles the VC++ redist
  installer. Irrelevant unless you hand the Windows build to someone else's machine; set it back to
  `True` if you do.

A plugin change requires a full rebuild on the PC: `rebuild_full(force_level=false)` from the
ClaudeDevTools toolset, or `setup.bat` with the editor closed (see CLAUDE.md).
