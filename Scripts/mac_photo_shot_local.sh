#!/usr/bin/env bash
#
# mac_photo_shot_local.sh - take one store-screenshot shot in the game running ON THE MAC (no iOS
# build, no install): the same PhotoMode trigger file and auto script as mac_photo_shot.sh, with
# the desktop renderer (optionally the mobile feature-level preview) at the store resolution.
#
#   ./Scripts/mac_photo_shot_local.sh dive              # -> Store/raw/mac/photo_dive_N.png
#   FEATURE=es31 ./Scripts/mac_photo_shot_local.sh dive # mobile (ES3.1) shading preview
#   ./Scripts/mac_photo_shot_local.sh all               # every shot in turn
#
# Frames differ from the phone's (lighting path, sky), so use this loop for framing and timing and
# confirm the final set on the device (docs/app_store_assets.md 10).
set -euo pipefail
# Metal shaders are compiled with Xcode's toolchain; when xcode-select points at the Command Line
# Tools the game stops with "Xcode Not Found" (a dialog, or under -unattended an exit).
if [[ -z "${DEVELOPER_DIR:-}" && -d /Applications/Xcode.app/Contents/Developer ]]; then
    export DEVELOPER_DIR=/Applications/Xcode.app/Contents/Developer
fi
SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(cd -- "$SCRIPT_DIR/.." && pwd)"
UE_ROOT="${UE_ROOT:-/Users/Shared/Epic Games/UE_5.8}"
EDITOR="$UE_ROOT/Engine/Binaries/Mac/UnrealEditor-Cmd"
PROJECT="$ROOT/PoolSnorkeler.uproject"
MAP="${MAP:-/Game/Pool/Maps/PoolLevel}"
OUT="${OUT:-$ROOT/Store/raw/mac}"
RESX="${RESX:-2868}"; RESY="${RESY:-1320}"
TIMEOUT="${TIMEOUT:-900}"
FEATURE="${FEATURE:-}"
LOG="${LOG:-$ROOT/Saved/Logs/photo_local.log}"
mkdir -p "$OUT" "$ROOT/Saved" "$ROOT/Saved/Logs"

one_shot() {
    local shot="$1"
    printf '%s auto\n' "$shot" > "$ROOT/Saved/photoshot.txt"
    rm -f "$ROOT/Saved/Screenshots/MacEditor/photo_${shot}_"*.png 2>/dev/null || true
    local extra=()
    [[ "$FEATURE" == "es31" ]] && extra+=(-FeatureLevelES31)
    echo "=== $shot (${RESX}x${RESY}${FEATURE:+ $FEATURE})"
    "$EDITOR" "$PROJECT" "$MAP" -game -windowed -ResX="$RESX" -ResY="$RESY" -ForceRes -nosplash -unattended -log \
        -abslog="$LOG" -ExecCmds="snorkeler.TouchControls 1" ${extra[@]+"${extra[@]}"} >/dev/null 2>&1 &
    local pid=$!
    local t=0 shots=0 last=0 quiet=0
    while (( t < TIMEOUT )); do
        if grep -q "\[Photo\] auto $shot done" "$LOG" 2>/dev/null; then sleep 4; break; fi
        if ! kill -0 "$pid" 2>/dev/null; then echo "game exited early"; break; fi
        # No "done" line (older builds) - stop once captures have stopped arriving for a while.
        shots=$(grep -c 'Tracing Screenshot "photo_' "$LOG" 2>/dev/null || true)
        if (( shots > 0 && shots == last )); then quiet=$((quiet+2)); else quiet=0; fi
        last=$shots
        (( quiet >= 16 )) && break
        sleep 2; t=$((t+2))
    done
    kill "$pid" 2>/dev/null || true; sleep 1; kill -9 "$pid" 2>/dev/null || true
    cp "$ROOT/Saved/Screenshots/MacEditor/photo_${shot}_"*.png "$OUT/" 2>/dev/null || echo "no captures for $shot"
    cp "$LOG" "$OUT/photo_${shot}.log" 2>/dev/null || true
    grep -E '\[Photo\]|\[Venue\]|puck handed' "$LOG" | tail -8 | cut -c1-150
}

case "${1:-}" in
    "") echo "usage: $0 <shot>|all"; exit 1 ;;
    all) for s in dive mask flick flick2 six goal venues player setup; do one_shot "$s"; done ;;
    *) one_shot "$1" ;;
esac
ls "$OUT"/photo_*.png 2>/dev/null | sed 's#.*/##' | tr '\n' ' '; echo
