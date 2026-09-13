#!/usr/bin/env bash
#
# mac_build_ios.sh - build, package and install PoolSnorkeler for iPhone, on a Mac.
#
#   ./Scripts/mac_build_ios.sh devices     list connected iPhones and their identifiers
#   ./Scripts/mac_build_ios.sh dev         Development .ipa (default) - the iteration build
#   ./Scripts/mac_build_ios.sh install     install the newest .ipa onto the connected iPhone
#   ./Scripts/mac_build_ios.sh run         dev, then install
#   ./Scripts/mac_build_ios.sh dist        Shipping + -distribution .ipa for TestFlight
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
BUNDLE_ID="${BUNDLE_ID:-com.underwaterhockey.poolsnorkeler}"

# Extra flags appended to every BuildCookRun, e.g. EXTRA_UAT="-verbose".
EXTRA_UAT="${EXTRA_UAT:-}"

# ---------------------------------------------------------------------------- helpers

say()  { printf '\n=== %s\n' "$*"; }
info() { printf '    %s\n' "$*"; }
die()  { printf '\nERROR: %s\n\n' "$*" >&2; exit 1; }

RUNUAT="$UE_ROOT/Engine/Build/BatchFiles/RunUAT.sh"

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

# Locate the newest .ipa produced by a build.
newest_ipa() {
    local found
    found="$(find "$ARCHIVE_DIR" "$PROJECT_ROOT/Binaries/IOS" -name '*.ipa' -type f 2>/dev/null \
             | xargs -I{} stat -f '%m %N' {} 2>/dev/null | sort -rn | head -1 | cut -d' ' -f2- || true)"
    printf '%s' "$found"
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
    #   -nocompileeditor  do not rebuild the editor; this is a game-only build
    #   -nop4 -utf8output  no Perforce, readable log
    "$RUNUAT" BuildCookRun \
        -project="$PROJECT" \
        -platform=IOS \
        -clientconfig="$clientconfig" \
        -build -cook -stage -package -archive \
        -archivedirectory="$ARCHIVE_DIR" \
        -pak -iostore \
        -map="$MAP" \
        -nocompileeditor \
        -nop4 -utf8output \
        "$@" ${EXTRA_UAT:+$EXTRA_UAT}

    local ipa
    ipa="$(newest_ipa)"
    say "Build finished"
    if [[ -n "$ipa" ]]; then
        info "ipa: $ipa"
        info "size: $(du -h "$ipa" | cut -f1)"
    else
        info "No .ipa found under $ARCHIVE_DIR - check the UAT log above."
    fi
}

cmd_dev() {
    preflight_build
    run_buildcookrun "$CONFIG"
    info ""
    info "Next: ./Scripts/mac_build_ios.sh install"
}

cmd_dist() {
    preflight_build
    say "Distribution build for TestFlight"
    info "This uses the Shipping configuration and -distribution, which requires a"
    info "distribution certificate and an App Store provisioning profile for $BUNDLE_ID."
    info ""
    info "Remember that Shipping compiles OUT the console and every UFUNCTION(Exec):"
    info "AddBot, SetFormation, ResetMatch and ToggleCameraView are gone, and the"
    info "four-finger-tap console does nothing. Bake OpponentBotCount / TeammateBotCount /"
    info "RefereeCount into the game-mode defaults first (docs/ios_testflight.md item 17)."
    info ""
    info "Turn bGeneratedSYMFile=True on in Config/DefaultEngine.ini for this build so that"
    info "TestFlight crash reports symbolicate."
    info ""
    run_buildcookrun Shipping -distribution
    info ""
    info "Next: upload the .ipa - Transporter.app, or"
    info "  xcrun altool --upload-app -f <ipa> -t ios -u <apple-id> -p <app-specific-password>"
    info "See docs/ios_mac_deploy.md, the TestFlight section."
}

cmd_install() {
    preflight_common
    local ipa
    ipa="$(newest_ipa)"
    [[ -n "$ipa" ]] || die "No .ipa found under $ARCHIVE_DIR or $PROJECT_ROOT/Binaries/IOS.
    Build one first:  $0 dev"

    say "Installing $(basename "$ipa")"

    if command -v ios-deploy >/dev/null 2>&1; then
        info "Using ios-deploy."
        ios-deploy --bundle "$ipa" --no-wifi || die "ios-deploy failed.
    Usual causes: phone locked, this Mac not trusted, Developer Mode off on the phone, or the
    provisioning profile does not list this device's UDID. Run '$0 devices' first."
        say "Installed. Launch PoolSnorkeler from the home screen."
        return
    fi

    command -v xcrun >/dev/null 2>&1 || die "Neither ios-deploy nor xcrun is available. Install Xcode."

    info "ios-deploy not found; using xcrun devicectl (Xcode 15+)."
    info "Detecting the connected device..."
    local udid
    udid="$(xcrun devicectl list devices 2>/dev/null | awk '/connected/ {print $(NF-1)}' | head -1 || true)"
    [[ -n "$udid" ]] || die "Could not identify a connected device.
    Run '$0 devices' to see what Xcode can see, then install by hand:
        xcrun devicectl device install app --device <identifier> \"$ipa\""

    info "Device: $udid"
    xcrun devicectl device install app --device "$udid" "$ipa" || die "Install failed.
    Run '$0 devices' and check the troubleshooting section of docs/ios_mac_deploy.md."
    say "Installed. Launch PoolSnorkeler from the home screen."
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
