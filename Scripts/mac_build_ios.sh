#!/usr/bin/env bash
#
# mac_build_ios.sh - build, package and install Underwater Hockey for iPhone, on a Mac.
#
#   ./Scripts/mac_build_ios.sh devices     list connected iPhones and their identifiers
#   ./Scripts/mac_build_ios.sh dev         Development build (default) - a signed .app, the iteration build
#   ./Scripts/mac_build_ios.sh install     install the newest build onto the paired iPhone (cable or wireless)
#   ./Scripts/mac_build_ios.sh run         dev, then install
#   ./Scripts/mac_build_ios.sh dist        Shipping + -distribution .xcarchive for TestFlight / App Store
#   ./Scripts/mac_build_ios.sh upload [x]  export + upload the newest (or given) .xcarchive to App Store Connect
#   ./Scripts/mac_build_ios.sh clean       delete Intermediate/Build/IOS, Saved/StagedBuilds, Archive
#
# Everything is configurable from the block below, or by exporting the same names first:
#   UE_ROOT=/Volumes/Work/UE_5.8 ./Scripts/mac_build_ios.sh dev
#
# Full procedure, prerequisites and troubleshooting: docs/ios_mac_deploy.md
# Why the project is configured the way it is:       docs/ios_testflight.md

set -euo pipefail

# ---------------------------------------------------------------------------- config

# Where the Epic Games Launcher installed UE 5.8. This is the default location; if you
# installed elsewhere, export UE_ROOT or edit this line.
UE_ROOT="${UE_ROOT:-/Users/Shared/Epic Games/UE_5.8}"

# The .uproject. Defaults to the repo this script lives in, so it works from any cwd.
SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
PROJECT_ROOT="${PROJECT_ROOT:-$(cd -- "$SCRIPT_DIR/.." && pwd)}"
PROJECT="${PROJECT:-$PROJECT_ROOT/PoolSnorkeler.uproject}"

# Build configuration for the "dev" command. Development keeps the console and every
# UFUNCTION(Exec) - AddBot, SetFormation, ResetMatch, stat unit - which is the point of the
# early device builds. Test is the middle ground; Shipping is what "dist" uses.
CONFIG="${CONFIG:-Development}"

# Where the .ipa lands.
ARCHIVE_DIR="${ARCHIVE_DIR:-$PROJECT_ROOT/Archive/IOS}"

# The only map in the project.
MAP="${MAP:-/Game/Pool/Maps/PoolLevel}"

# Must match BundleIdentifier in Config/DefaultEngine.ini and the App ID in the developer portal.
BUNDLE_ID="${BUNDLE_ID:-com.underwaterhockey.underwaterhockey}"

# Extra flags appended to every BuildCookRun, e.g. EXTRA_UAT="-verbose".
EXTRA_UAT="${EXTRA_UAT:-}"

# ---------------------------------------------------------------------------- helpers

say()  { printf '\n=== %s\n' "$*"; }
info() { printf '    %s\n' "$*"; }
die()  { printf '\nERROR: %s\n\n' "$*" >&2; exit 1; }

RUNUAT="$UE_ROOT/Engine/Build/BatchFiles/RunUAT.sh"

# If the active developer dir is the Command Line Tools (xcode-select was never pointed at
# Xcode), use Xcode.app for this process instead of requiring `sudo xcode-select -s`.
# xcodebuild, xcrun and `xcode-select -p` (which UBT reads) all honour DEVELOPER_DIR.
if [[ -z "${DEVELOPER_DIR:-}" && "$(xcode-select -p 2>/dev/null)" == *CommandLineTools* \
      && -d /Applications/Xcode.app/Contents/Developer ]]; then
    export DEVELOPER_DIR=/Applications/Xcode.app/Contents/Developer
fi

preflight_common() {
    [[ "$(uname -s)" == "Darwin" ]] || die "This script only runs on macOS. Building and signing iOS requires a Mac (docs/ios_testflight.md section 2)."
    [[ -d "$UE_ROOT" ]] || die "UE_ROOT not found: $UE_ROOT
    Install Unreal Engine 5.8 from the Epic Games Launcher, or export UE_ROOT to point at it:
        UE_ROOT=/path/to/UE_5.8 $0 $*"
    [[ -f "$RUNUAT" ]] || die "RunUAT.sh not found: $RUNUAT
    UE_ROOT looks wrong - it should be the folder containing Engine/, e.g. '/Users/Shared/Epic Games/UE_5.8'."
    [[ -f "$PROJECT" ]] || die "Project not found: $PROJECT
    Export PROJECT=/path/to/PoolSnorkeler.uproject, or run this script from inside the repo."
}

preflight_build() {
    preflight_common "$@"

    command -v xcodebuild >/dev/null 2>&1 || die "xcodebuild not found.
    Install Xcode from the App Store, launch it once to accept the licence, then run:
        sudo xcode-select -s /Applications/Xcode.app/Contents/Developer
        xcodebuild -runFirstLaunch"

    local xcode_ver
    xcode_ver="$(xcodebuild -version 2>/dev/null | head -1 || true)"
    info "Using $xcode_ver"
    info "Using engine at $UE_ROOT"

    # The single most common first failure: automatic signing with no team.
    local ini="$PROJECT_ROOT/Config/DefaultEngine.ini"
    if [[ -f "$ini" ]] && grep -q '^IOSTeamID=$' "$ini"; then
        die "IOSTeamID is empty in Config/DefaultEngine.ini.
    Automatic signing cannot pick a certificate without your Apple Developer Team ID and the
    build will fail with 'Development team not found'.

    Find your 10-character Team ID in Xcode > Settings > Accounts > (your account) > Team,
    or at developer.apple.com > Membership details. Then edit Config/DefaultEngine.ini:

        [/Script/IOSRuntimeSettings.IOSRuntimeSettings]
        IOSTeamID=A1B2C3D4E5

    See docs/ios_mac_deploy.md, step 5."
    fi

    mkdir -p "$ARCHIVE_DIR"
}

# Locate the newest .ipa or .app produced by a build. UE 5.8 (modern Xcode) archives a signed
# PoolSnorkeler.app for Development builds and only makes an .ipa with -distribution; both
# `xcrun devicectl device install app` and ios-deploy accept either.
newest_ipa() {
    local found
    found="$(find "$ARCHIVE_DIR" "$PROJECT_ROOT/Binaries/IOS" -maxdepth 1 \
                  \( -name '*.ipa' -type f -o -name '*.app' -type d \) 2>/dev/null \
             | xargs -I{} stat -f '%m %N' {} 2>/dev/null | sort -rn | head -1 | cut -d' ' -f2- || true)"
    printf '%s' "$found"
}

# Pick the iPhone to install onto and print "<identifier>|<transportType>". devicectl's table
# is not parseable (the State column reads "available (paired)"), so read the JSON: the first
# iPhone whose tunnel is not "unavailable". transportType is "wired" or "localNetwork"; a
# network-paired phone is fine for devicectl and impossible for ios-deploy. tunnelState is
# routinely "disconnected" on a sleeping phone, which is why it is not a rejection here.
select_device() {
    local devjson out
    devjson="$(mktemp -t devicectl)"
    xcrun devicectl list devices --json-output "$devjson" >/dev/null 2>&1 || true
    out="$(/usr/bin/python3 - "$devjson" <<'PY' 2>/dev/null || true
import json, sys
for d in json.load(open(sys.argv[1]))["result"]["devices"]:
    conn = d.get("connectionProperties", {})
    if d.get("hardwareProperties", {}).get("deviceType") == "iPhone" \
       and conn.get("tunnelState") != "unavailable":
        print("%s|%s" % (d["identifier"], conn.get("transportType", "")))
        break
PY
)"
    rm -f "$devjson"
    printf '%s' "$out"
}

# ---------------------------------------------------------------------------- commands

cmd_devices() {
    preflight_common
    say "Connected devices"
    if command -v xcrun >/dev/null 2>&1 && xcrun devicectl list devices >/dev/null 2>&1; then
        info "xcrun devicectl (Xcode 15+):"
        xcrun devicectl list devices
    else
        info "devicectl unavailable - is Xcode installed and selected?"
    fi
    if command -v ios-deploy >/dev/null 2>&1; then
        printf '\n'
        info "ios-deploy:"
        ios-deploy -c || true
    else
        printf '\n'
        info "ios-deploy is not installed (optional). To add it:  brew install ios-deploy"
    fi
    printf '\n'
    info "If the phone does not appear:"
    info "  - unlock it and tap Trust on the 'Trust This Computer?' prompt"
    info "  - iPhone: Settings > Privacy & Security > Developer Mode > On, then reboot"
    info "  - try a different cable; charge-only cables are common"
}

cmd_projectfiles() {
    preflight_common
    say "Generating Xcode project files for IOS"
    "$UE_ROOT/Engine/Build/BatchFiles/Mac/GenerateProjectFiles.sh" \
        -project="$PROJECT" -game -engine -platforms=IOS
    info "Done. See Scripts/mac_open_xcode.sh to open the workspace for signing setup."
}

# $1 = clientconfig, rest = extra flags
run_buildcookrun() {
    local clientconfig="$1"; shift
    say "BuildCookRun: IOS / $clientconfig"
    info "project : $PROJECT"
    info "map     : $MAP"
    info "archive : $ARCHIVE_DIR"
    info ""
    info "First run on a clean machine takes a long time: the engine has to compile the iOS"
    info "Metal shaders for every material and cook the level. Expect 30-90 minutes. Later"
    info "builds reuse the DDC and the cook and take single-digit minutes."
    info ""

    # Flag notes (UE 5.8):
    #   -build        compile the arm64 game binary
    #   -cook         cook content for IOS
    #   -stage        lay out the staged build
    #   -package      make the .ipa (signs it)
    #   -archive      copy the result to -archivedirectory
    #   -pak -iostore matches UsePakFile/bUseIoStore in Config/DefaultGame.ini
    #   (no -nocompileeditor: the cook runs the project's Mac editor binary, and on a fresh Mac
    #    Binaries/Mac/PoolSnorkelerEditor.target does not exist until UAT builds it)
    #   -nop4 -utf8output  no Perforce, readable log
    "$RUNUAT" BuildCookRun \
        -project="$PROJECT" \
        -platform=IOS \
        -clientconfig="$clientconfig" \
        -build -cook -stage -package -archive \
        -archivedirectory="$ARCHIVE_DIR" \
        -pak -iostore \
        -map="$MAP" \
        -nop4 -utf8output \
        "$@" ${EXTRA_UAT:+$EXTRA_UAT}

    local ipa
    ipa="$(newest_ipa)"
    say "Build finished"
    if [[ -n "$ipa" ]]; then
        info "app: $ipa"
        info "size: $(du -sh "$ipa" | cut -f1)"
    else
        info "No .ipa or .app found under $ARCHIVE_DIR - check the UAT log above."
    fi
}

cmd_dev() {
    preflight_build
    run_buildcookrun "$CONFIG"
    info ""
    info "Next: ./Scripts/mac_build_ios.sh install"
}

# App Store Connect only accepts a build whose CFBundleVersion is higher than every earlier upload of
# the same version. UE 5.8 writes it as <engine CL>.<counter> from Build/IOS/<checkout dir>.PackageVersionCounter
# and adds 1 to the counter's second field after each build (Engine/Build/BatchFiles/Mac/
# UpdateVersionAfterBuild.sh). That file is per checkout and not committed, so a fresh clone or a
# second worktree would start again at .0.1 and be rejected. Seed it from the clock instead: minutes
# since 2026-01-01 UTC only ever grows, whichever checkout builds.
seed_build_number() {
    local counter epoch minutes
    counter="$PROJECT_ROOT/Build/IOS/$(basename "$PROJECT_ROOT").PackageVersionCounter"
    epoch="$(date -u -j -f '%Y-%m-%d %H:%M:%S' '2026-01-01 00:00:00' +%s)"
    minutes=$(( ( $(date -u +%s) - epoch ) / 60 ))
    mkdir -p "$(dirname "$counter")"
    # The post-build step adds 1 before it writes the xcconfig the archive reads.
    echo "1.$((minutes - 1))" > "$counter"
    info "build number (CFBundleVersion): <engine CL>.1.$minutes"
}

newest_xcarchive() {
    find "$ARCHIVE_DIR" -maxdepth 1 -name '*.xcarchive' -type d 2>/dev/null \
        | while IFS= read -r d; do stat -f '%m %N' "$d"; done | sort -rn | head -1 | cut -d' ' -f2-
}

# Print what App Store Connect will see, and flag the things that get a build rejected.
verify_archive() {
    local xc="$1" app plist exe ents
    app="$(find "$xc/Products/Applications" -maxdepth 1 -name '*.app' -type d 2>/dev/null | head -1)"
    [[ -n "$app" ]] || { info "WARNING: no .app inside $xc/Products/Applications"; return; }
    plist="$app/Info.plist"
    exe="$app/$(/usr/libexec/PlistBuddy -c 'Print :CFBundleExecutable' "$plist" 2>/dev/null)"
    say "Archive check"
    info "archive      : $xc"
    info "name         : $(/usr/libexec/PlistBuddy -c 'Print :CFBundleDisplayName' "$plist" 2>/dev/null)"
    info "bundle id    : $(/usr/libexec/PlistBuddy -c 'Print :CFBundleIdentifier' "$plist" 2>/dev/null)"
    info "version      : $(/usr/libexec/PlistBuddy -c 'Print :CFBundleShortVersionString' "$plist" 2>/dev/null) ($(/usr/libexec/PlistBuddy -c 'Print :CFBundleVersion' "$plist" 2>/dev/null))"
    info "minimum iOS  : $(/usr/libexec/PlistBuddy -c 'Print :MinimumOSVersion' "$plist" 2>/dev/null)"
    info "encryption   : ITSAppUsesNonExemptEncryption=$(/usr/libexec/PlistBuddy -c 'Print :ITSAppUsesNonExemptEncryption' "$plist" 2>/dev/null)"
    ents="$(codesign -d --entitlements - --xml "$app" 2>/dev/null | plutil -convert xml1 -o - - 2>/dev/null || true)"
    if echo "$ents" | grep -A1 'get-task-allow' | grep -q '<true/>'; then
        info "signature    : development (expected: automatic signing archives with Apple Development; 'upload' re-signs with Apple Distribution + the App Store profile)"
    else
        info "signature    : release entitlements (no get-task-allow)"
    fi
    if [[ -d "$xc/dSYMs" ]] && ls "$xc/dSYMs" | grep -q .; then
        info "dSYM         : $(ls "$xc/dSYMs" | head -1)"
    else
        info "WARNING: no dSYM in the archive - crash reports will not symbolicate (bGeneratedSYMFile)"
    fi
    if [[ -f "$exe" ]] && nm -u "$exe" 2>/dev/null | grep -q 'AVCaptureDevice'; then
        if ! /usr/libexec/PlistBuddy -c 'Print :NSCameraUsageDescription' "$plist" >/dev/null 2>&1; then
            info "WARNING: camera APIs are linked but NSCameraUsageDescription is missing (ITMS-90683)"
        fi
    fi
    info "app size     : $(du -sh "$app" | cut -f1)"
}

cmd_dist() {
    preflight_build
    # The icon set and launch screen go into the archive: refuse to build with a broken one
    # (Scripts/gen_store_assets.py check --build; regenerate with `icon` / `launch`).
    if command -v python3 >/dev/null 2>&1; then
        python3 "$SCRIPT_DIR/gen_store_assets.py" check --build \
            || die "App icon / launch screen check failed - run: python3 Scripts/gen_store_assets.py icon  (then: launch)"
    fi
    local version xcarchive
    version="$(grep -m1 '^VersionInfo=' "$PROJECT_ROOT/Config/DefaultEngine.ini" | cut -d= -f2 | tr -d '[:space:]')"
    xcarchive="$ARCHIVE_DIR/PoolSnorkeler-${version:-0}-$(date +%Y%m%d-%H%M).xcarchive"
    say "Distribution build (Shipping) for TestFlight / the App Store"
    info "archive : $xcarchive"
    info ""
    info "Automatic signing makes the Apple Distribution certificate and App Store profile for"
    info "$BUNDLE_ID, provided the Apple ID in Xcode > Settings > Accounts has the Account Holder"
    info "or Admin role on the team."
    info "Shipping compiles out the console: game setup, venues and the camera all live in the"
    info "in-game menu, so nothing is lost for players; AddBot / SetFormation tweaks are dev-only."
    seed_build_number
    info ""

    # -distribution + an -archivedirectory ending in .xcarchive and NO -archive: UE 5.8 then builds
    # the .xcarchive straight to that path (ApplePlatform.Automation.cs, "archivedirectory specifies a
    # .xcarchive extension") instead of dropping it in ~/Library/Developer/Xcode/Archives.
    "$RUNUAT" BuildCookRun \
        -project="$PROJECT" \
        -platform=IOS \
        -clientconfig=Shipping \
        -build -cook -stage -package -distribution \
        -archivedirectory="$xcarchive" \
        -pak -iostore \
        -map="$MAP" \
        -nop4 -utf8output \
        ${EXTRA_UAT:+$EXTRA_UAT}

    [[ -d "$xcarchive" ]] || die "No .xcarchive at $xcarchive - check the UAT log above.
    If it built but landed elsewhere, look in ~/Library/Developer/Xcode/Archives."
    verify_archive "$xcarchive"
    info ""
    info "Next: ./Scripts/mac_build_ios.sh upload   (or Xcode > Window > Organizer > Distribute App)"
}

cmd_upload() {
    preflight_common
    local xc="${1:-}"
    [[ -n "$xc" ]] || xc="$(newest_xcarchive)"
    [[ -n "$xc" && -d "$xc" ]] || die "No .xcarchive found under $ARCHIVE_DIR. Build one first:  $0 dist"
    # AutomationTool resolves -XcArchive against its own working directory (the engine), not ours.
    xc="$(cd "$xc" && pwd -P)"
    verify_archive "$xc"
    say "Uploading $(basename "$xc") to App Store Connect (TestFlight)"
    info "Signs in as the Apple ID in Xcode > Settings > Accounts (Account Holder, Admin or App Manager)."
    "$RUNUAT" ExportAppleBuild \
        -project="$PROJECT" \
        -XcArchive="$xc" \
        -Plist=ExportOptions_UploadAppStore \
        -nop4 -utf8output
    say "Uploaded."
    info "App Store Connect processes the build (usually 5-30 minutes), emails you, and then it"
    info "appears under TestFlight. Internal testers can install it from the TestFlight app straight away."
}

cmd_install() {
    preflight_common
    local ipa
    ipa="$(newest_ipa)"
    [[ -n "$ipa" ]] || die "No .ipa or .app found under $ARCHIVE_DIR or $PROJECT_ROOT/Binaries/IOS.
    Build one first:  $0 dev"

    say "Installing $(basename "$ipa")"

    # devicectl first: it is the only one of the two that can install over the network, and on a
    # network-paired phone (Settings > General > AirPlay & Handoff, or "Connect via network" in
    # Xcode > Devices) it is the only one that works at all - ios-deploy's lockdown transport
    # needs USB. ios-deploy stays as the fallback for an older Xcode without devicectl.
    local dev="" udid="" transport=""
    if command -v xcrun >/dev/null 2>&1 && xcrun devicectl list devices >/dev/null 2>&1; then
        dev="$(select_device)"
        udid="${dev%%|*}"
        transport="${dev##*|}"
    fi

    if [[ -n "$udid" ]]; then
        info "Using xcrun devicectl (Xcode 15+)."
        info "Device: $udid (${transport:-unknown} transport)"
        # tunnelState often reads "disconnected" while the phone is asleep or the network tunnel has
        # timed out; the install itself re-acquires the tunnel, so a first failure is worth one retry.
        if ! xcrun devicectl device install app --device "$udid" "$ipa"; then
            info "First attempt failed - re-acquiring the tunnel and retrying once."
            info "Unlock the phone and keep it on the same network as this Mac."
            xcrun devicectl device install app --device "$udid" "$ipa" || die "Install failed.
    Run '$0 devices' and check the troubleshooting section of docs/ios_mac_deploy.md."
        fi
        say "Installed. Launch Underwater Hockey from the home screen."
        info "Four fingers on the screen opens the console in a Development build."
        return
    fi

    command -v ios-deploy >/dev/null 2>&1 || die "devicectl could not identify a paired iPhone and ios-deploy is not installed.
    Run '$0 devices' to see what Xcode can see, then install by hand:
        xcrun devicectl device install app --device <identifier> \"$ipa\""

    info "devicectl found no paired iPhone; falling back to ios-deploy (USB only)."
    ios-deploy --bundle "$ipa" --no-wifi || die "ios-deploy failed.
    Usual causes: phone locked, this Mac not trusted, Developer Mode off on the phone, the phone is
    paired over the network rather than by cable (ios-deploy cannot install that way - use Xcode 15+
    so this script can use devicectl), or the provisioning profile does not list this device's UDID.
    Run '$0 devices' first."
    say "Installed. Launch Underwater Hockey from the home screen."
    info "Four fingers on the screen opens the console in a Development build."
}

cmd_run() {
    cmd_dev
    cmd_install
}

cmd_clean() {
    preflight_common
    say "Cleaning iOS build output"
    for d in "$PROJECT_ROOT/Intermediate/Build/IOS" \
             "$PROJECT_ROOT/Saved/StagedBuilds/IOS" \
             "$PROJECT_ROOT/Binaries/IOS" \
             "$ARCHIVE_DIR"; do
        if [[ -d "$d" ]]; then
            info "rm -rf $d"
            rm -rf "$d"
        fi
    done
    info "Cooked content under Saved/Cooked/IOS is left alone (it is the slow part to rebuild)."
    info "Delete it too if you suspect a stale cook:  rm -rf \"$PROJECT_ROOT/Saved/Cooked/IOS\""
}

# ---------------------------------------------------------------------------- dispatch

case "${1:-dev}" in
    devices)              cmd_devices ;;
    projectfiles|xcode)   cmd_projectfiles ;;
    dev|build)            cmd_dev ;;
    dist|shipping)        cmd_dist ;;
    upload|testflight)    cmd_upload "${2:-}" ;;
    install|deploy)       cmd_install ;;
    run)                  cmd_run ;;
    clean)                cmd_clean ;;
    -h|--help|help)
        sed -n '2,17p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//'
        ;;
    *)
        die "Unknown command '$1'. Try: $0 --help"
        ;;
esac
