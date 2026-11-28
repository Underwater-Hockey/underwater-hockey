# Underwater Hockey on the Mac — build, install, TestFlight

The ordered checklist for getting Underwater Hockey onto an iPhone and then into TestFlight.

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

**Download the Metal toolchain.** Xcode 26 no longer ships the `metal` shader compiler; without
it the cook dies in `ShaderCompilerEditor.cpp` with "cannot execute tool 'metal' due to missing
Metal Toolchain". One-off, ~690 MB, no sudo:

```bash
xcodebuild -downloadComponent MetalToolchain
xcrun metal --version        # confirm it runs
```

Xcode 26.4 works with UE 5.8.2 (its `Apple_SDK.json` allows 15.2 to 27.9); 26.1.1 is only the
version Epic tested. `mac_build_ios.sh` uses `/Applications/Xcode.app` by itself when
`xcode-select` still points at the Command Line Tools, so the `sudo xcode-select -s` step is
optional.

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

`ios-deploy` (`brew install ios-deploy`) is optional and no longer the preferred path: the install
step uses `xcrun devicectl` (Xcode 15+) and only falls back to ios-deploy when devicectl cannot see a
paired iPhone. ios-deploy's lockdown transport is USB-only and does not work with a network-paired
phone at all.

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

   **Also set it in `[/Script/MacTargetPlatform.XcodeProjectSettings]`** (same file, just above).
   UE 5.8 only builds Apple targets through "modern Xcode", and that path reads `CodeSigningTeam`,
   `CodeSigningPrefix` and `BundleIdentifier` from that section; `IOSTeamID` alone leaves
   `DEVELOPMENT_TEAM` empty in the generated xcconfig. Both are filled in for team `X34Z46H22Q`.

   The generated project lands at `Intermediate/ProjectFilesIOS/PoolSnorkeler (IOS).xcodeproj`
   (not a workspace in the repo root) on an installed engine.

4. Confirm **Signing & Capabilities shows no red text.** If it does, stop and fix it here —
   nothing downstream works until this page is clean.

Do **not** use Xcode's Run button for iteration. It skips the cook and launches an app with no
content. Build with `mac_build_ios.sh`.

### 6. Register the App ID

developer.apple.com → **Certificates, Identifiers & Profiles → Identifiers → "+" → App IDs → App**:

- Description: `Underwater Hockey`
- Bundle ID: **explicit**, `com.underwaterhockey.underwaterhockey`

It must match `BundleIdentifier` in `Config/DefaultEngine.ini` exactly, and it can never change
afterwards. Explicit, not wildcard — TestFlight requires an application identifier in the
provisioning profile.

With automatic signing, that is all the portal work you need for a development build. For the
TestFlight upload you additionally need an **iOS Distribution (App Store and Ad Hoc)** certificate
and an **App Store** provisioning profile for this App ID; Xcode will create both for you the first
time you upload, or you can create them in the portal and double-click to install.

### 7. Prepare the iPhone

1. Connect it by cable, unlock it, tap **Trust This Computer**. (After the first pairing you can
   tick **Connect via network** in Xcode ▸ Window ▸ Devices and Simulators and work wirelessly —
   `install` handles both; see Part 2.)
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
./Scripts/mac_build_ios.sh dev        # Development .app into Archive/IOS
./Scripts/mac_build_ios.sh install    # onto the paired iPhone, by cable or over the network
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
- **Output: a signed `Archive/IOS/PoolSnorkeler.app`, ~440 MB**, not an `.ipa`. A `-distribution`
  build on the Mac makes an `.xcarchive` instead (see Part 3); `install` takes the `.app` as-is.

### Wireless install

`install` picks the phone out of `xcrun devicectl list devices --json-output` and runs

```bash
xcrun devicectl device install app --device <identifier> Archive/IOS/PoolSnorkeler.app
```

which works over the network as well as by cable — a network-paired phone reports
`transportType: localNetwork`, and the whole ~440 MB `.app` goes over Wi-Fi. Two things to know:

- `tunnelState` usually reads `disconnected` when the phone is asleep. That is not a failure; the
  install command re-acquires the tunnel itself, which is why the script retries once before giving
  up. Unlock the phone and keep it on the same network as the Mac.
- ios-deploy cannot do this. It is only used when devicectl finds no paired iPhone, and then only
  over USB.

Measured on an M2 (8 GB) with Xcode 26.4: the first full run was ~17 min (C++ 1 min, cook with
~3,200 cold Metal shaders 15 min); a rerun with a warm DDC was **3 min 12 s** end to end.

Three first-build failures that are fixed in the repo, in case they come back:

- *`Binaries/Mac/PoolSnorkelerEditor.target` not found* at COOK: the cook runs the project's Mac
  editor build. `mac_build_ios.sh` no longer passes `-nocompileeditor`, so UAT builds it.
- *Cook failed, exit code 25* with only `GameFeatureData` errors in the summary: BuildCookRun fails
  on any cook error even when the cook succeeded. `Config/DefaultGame.ini` now carries the
  `[/Script/Engine.AssetManagerSettings]` rule that silences it.
- *`loop will run at most once` (`-Wunreachable-code-loop-increment`)*: Apple clang errors on a
  `for` over an iterator that always breaks/returns on the first pass; MSVC does not. Use
  `if (TActorIterator<T> It(World); It)` instead.

If you want to watch progress, UAT is verbose by default; the shader count ticking down is the
"XX Shaders remaining" line.

### On the phone

Launch **Underwater Hockey** from the home screen. It is landscape only, iPhone only.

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

## Part 3 — TestFlight and the App Store

The app is published as **Underwater Hockey** (`BundleDisplayName`), bundle id
`com.underwaterhockey.underwaterhockey`, version `VersionInfo` in `Config/DefaultEngine.ini`. Store
listing text, age-rating and privacy answers and review notes are drafted in
[`app_store_listing.md`](app_store_listing.md).

### 1. What is already configured for a store build

- **Shipping** is what `dist` builds. The console and `UFUNCTION(Exec)` commands are compiled out,
  and nothing is lost for players: game setup (Free swim / 1v1 / 3v3 / 6v6), venues and the camera
  are all in the in-game menu. `AddBot` / `SetFormation` tweaking remains a Development-build tool.
  `snorkeler.TouchDebug` (the magenta touch crosshairs) defaults to 0 in every build.
- `bGeneratedSYMFile=True`: the dSYM goes into the archive so crash reports symbolicate.
- `bEnableAdvertisingIdentifier=False`, `bEnableStoreKitSupport=False`: no AdSupport or StoreKit.
- `AvfMedia` and `AudioCapture` plugins disabled: no camera / microphone APIs are linked, so no
  purpose strings are needed (ITMS-90683).
- App icon set and launch screen: `Build/IOS/Resources/Assets.xcassets` and
  `Build/IOS/Resources/Graphics/LaunchScreenIOS.png` (placeholders; the 1024 px icon must stay
  opaque). The generated Xcode project prefers these over the engine's Unreal defaults.
- Export compliance: `bUsesNonExemptEncryption=False`, which UE writes into Info.plist as
  `ITSAppUsesNonExemptEncryption = false`. Accurate: no network calls, no cryptography.
- Privacy manifest: UE always bundles `Engine/Build/IOS/Resources/UEMetadata/PrivacyInfo.xcprivacy`
  (required-reason APIs plus Epic's optional analytics / crash data types). A project manifest would
  be added next to it, not merged, so none is added. The App Privacy answer is **Data Not Collected**.

### 2. Signing: the Apple Distribution certificate

`security find-identity -v -p codesigning` must list an **Apple Distribution** identity (a
Development one is not enough). Create it once: **Xcode → Settings → Accounts → (the team) → Manage
Certificates → "+" → Apple Distribution**. This needs the Account Holder or Admin role. Automatic
signing then makes the App Store provisioning profile during the build.

### 3. Build the archive

```bash
./Scripts/mac_build_ios.sh dist
```

Shipping + `-distribution`, written straight to
`Archive/IOS/PoolSnorkeler-<version>-<date>.xcarchive` (an `-archivedirectory` ending in
`.xcarchive` with no `-archive` flag makes UE 5.8 put it there instead of
`~/Library/Developer/Xcode/Archives`). The script:

- seeds the build number (CFBundleVersion) from minutes since 2026-01-01 UTC, because App Store
  Connect rejects a build number that is not higher than the last upload and UE's own counter file
  (`Build/IOS/<checkout>.PackageVersionCounter`) restarts in every new checkout;
- prints an **archive check**: display name, bundle id, version (build), minimum iOS, export
  compliance, release entitlements (a `get-task-allow` = true warning means a Development signature),
  the dSYM, missing purpose strings, and the app size.

Bump `VersionInfo` (1.0.0 → 1.0.1 …) for each App Store release; TestFlight builds of the same
version only need the build number to grow, which the script handles.

### 4. Upload

```bash
./Scripts/mac_build_ios.sh upload            # newest archive
./Scripts/mac_build_ios.sh upload <path>.xcarchive
```

Runs `RunUAT ExportAppleBuild -Plist=ExportOptions_UploadAppStore` (`xcodebuild -exportArchive
... -allowProvisioningUpdates`) as the Apple ID signed in to **Xcode → Settings → Accounts**
(Account Holder, Admin or App Manager). No app-specific password is needed.

The plist is the project's own `Build/Xcode/ExportOptions_UploadAppStore.plist`, not the engine's
`ExportOptions_UploadTestFlight`: that one sets `testFlightInternalTestingOnly`, which uploads every
build as **TestFlight internal only**. Such a build installs from TestFlight but is greyed out in
the App Store version's **Add Build** picker and can never be submitted for review. Ours turns it
off (and `manageAppVersionAndBuildNumber` off, so the seeded build number is kept). The version in
App Store Connect must also match `VersionInfo` exactly (`1.0.0`, not `1.0`).

Alternative: **Xcode → Window → Organizer**, pick the archive (File → Import if it is not listed) →
**Distribute App → TestFlight & App Store**. Transporter needs an exported `.ipa` and is not needed.

### 5. Processing and export compliance

Processing takes 5–30 minutes, after which the build appears under **TestFlight → iOS Builds**. You
should not be asked the export-compliance question (see §1); if you are, answer "no".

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

### "No profiles for 'com.underwaterhockey.underwaterhockey' were found"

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
