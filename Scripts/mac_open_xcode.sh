#!/usr/bin/env bash
#
# mac_open_xcode.sh - generate the Xcode workspace for Underwater Hockey (project PoolSnorkeler) and open it.
#
# You need this for exactly one thing: signing. Unreal drives the whole build from
# Scripts/mac_build_ios.sh, but the Apple ID, the certificate and the provisioning profile live
# in Xcode, and the "Signing & Capabilities" tab is where you see whether they are actually valid.
#
#   ./Scripts/mac_open_xcode.sh            generate project files and open the workspace
#   ./Scripts/mac_open_xcode.sh --no-open  generate only
#
# Full procedure: docs/ios_mac_deploy.md

set -euo pipefail

UE_ROOT="${UE_ROOT:-/Users/Shared/Epic Games/UE_5.8}"

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
PROJECT_ROOT="${PROJECT_ROOT:-$(cd -- "$SCRIPT_DIR/.." && pwd)}"
PROJECT="${PROJECT:-$PROJECT_ROOT/PoolSnorkeler.uproject}"

say()  { printf '\n=== %s\n' "$*"; }
info() { printf '    %s\n' "$*"; }
die()  { printf '\nERROR: %s\n\n' "$*" >&2; exit 1; }

OPEN=1
[[ "${1:-}" == "--no-open" ]] && OPEN=0

[[ "$(uname -s)" == "Darwin" ]] || die "macOS only."
[[ -d "$UE_ROOT" ]] || die "UE_ROOT not found: $UE_ROOT
    Install UE 5.8 from the Epic Games Launcher, or export UE_ROOT to point at it."
[[ -f "$PROJECT" ]] || die "Project not found: $PROJECT"

# Use Xcode.app when xcode-select still points at the Command Line Tools (no sudo needed).
if [[ -z "${DEVELOPER_DIR:-}" && "$(xcode-select -p 2>/dev/null)" == *CommandLineTools* \
      && -d /Applications/Xcode.app/Contents/Developer ]]; then
    export DEVELOPER_DIR=/Applications/Xcode.app/Contents/Developer
fi

command -v xcodebuild >/dev/null 2>&1 || die "xcodebuild not found.
    Install Xcode, launch it once to accept the licence, then:
        sudo xcode-select -s /Applications/Xcode.app/Contents/Developer
        xcodebuild -runFirstLaunch"

GPF="$UE_ROOT/Engine/Build/BatchFiles/Mac/GenerateProjectFiles.sh"
BUILD_SH="$UE_ROOT/Engine/Build/BatchFiles/Mac/Build.sh"

say "Generating Xcode project files (IOS)"
info "engine : $UE_ROOT"
info "project: $PROJECT"

if [[ -x "$GPF" ]]; then
    "$GPF" -project="$PROJECT" -game -engine -platforms=IOS
elif [[ -x "$BUILD_SH" ]]; then
    info "GenerateProjectFiles.sh not present; falling back to Build.sh -projectfiles"
    "$BUILD_SH" -projectfiles -project="$PROJECT" -game -engine -platforms=IOS
else
    die "Neither GenerateProjectFiles.sh nor Build.sh found under $UE_ROOT/Engine/Build/BatchFiles/Mac.
    Check that this is a full engine install, not just the launcher."
fi

WORKSPACE="$(find "$PROJECT_ROOT" -maxdepth 1 -name '*.xcworkspace' -print -quit || true)"
[[ -n "$WORKSPACE" ]] || WORKSPACE="$(find "$PROJECT_ROOT" -maxdepth 1 -name '*.xcodeproj' -print -quit || true)"
# UE 5.8 on an installed engine writes the per-platform projects under Intermediate/ProjectFiles<Platform>/.
[[ -n "$WORKSPACE" ]] || WORKSPACE="$(find "$PROJECT_ROOT/Intermediate" -maxdepth 2 -name 'PoolSnorkeler (IOS).xcodeproj' -print -quit 2>/dev/null || true)"
[[ -n "$WORKSPACE" ]] || die "Project files were generated but no .xcworkspace/.xcodeproj appeared in $PROJECT_ROOT.
    Check the GenerateProjectFiles output above."

say "Generated: $(basename "$WORKSPACE")"
cat <<'NOTES'

    What to do in Xcode (once, per machine):

    1. Xcode > Settings > Accounts > "+" > Apple ID. Sign in with the Apple ID that is
       enrolled in the Apple Developer Program.
    2. Select the PoolSnorkeler target > Signing & Capabilities.
       - "Automatically manage signing" ticked
       - Team = your team. Note the 10-character Team ID next to it.
    3. Put that Team ID into Config/DefaultEngine.ini:
           [/Script/IOSRuntimeSettings.IOSRuntimeSettings]
           IOSTeamID=A1B2C3D4E5
       Unreal signs the build itself from that value; Xcode is only how you obtain and
       validate the certificate.
    4. Confirm there is no red text in Signing & Capabilities. If there is, fix it HERE.
       Nothing downstream will work until this page is clean.
    5. Close Xcode and build with:  ./Scripts/mac_build_ios.sh dev

    Do NOT build from Xcode's Run button for normal iteration - it bypasses the cook, so the
    app launches with no content. Use mac_build_ios.sh.

NOTES

if [[ "$OPEN" == "1" ]]; then
    say "Opening $(basename "$WORKSPACE")"
    open "$WORKSPACE"
fi
