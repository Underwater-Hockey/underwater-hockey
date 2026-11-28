#!/usr/bin/env bash
# ============================================================
#  Underwater Hockey setup for Linux / macOS: compile -> build level -> open editor
#  The Linux/macOS counterpart of setup.bat, which stays the Windows entry point.
#  Safe to re-run.
#
#    ./setup.sh                 compile, build the level if missing, open the editor
#    ./setup.sh --rebuild       also delete Content/Pool first, forcing a level rebuild
#    ./setup.sh --auto          never prompt (unattended; used by tooling)
#    ./setup.sh --no-open       stop after the level build, leave the editor closed (CI)
#
#  The engine is found via $UE_ENGINE_DIR (pointing at either the UE root or its Engine/
#  subdirectory); failing that the conventional install paths are probed.
# ============================================================
set -uo pipefail

PROJ_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
UPROJECT="$PROJ_DIR/PoolSnorkeler.uproject"
RESULT="$PROJ_DIR/Saved/setup_result.txt"
BUILDLOG="$PROJ_DIR/Saved/setup_build.log"

AUTO=0
FORCE_LEVEL=0
OPEN_EDITOR=1
for a in "$@"; do
  case "$a" in
    --auto|/auto)       AUTO=1 ;;
    --rebuild|/rebuild) FORCE_LEVEL=1 ;;
    --no-open)          OPEN_EDITOR=0 ;;
    -h|--help)          sed -n '2,14p' "${BASH_SOURCE[0]}"; exit 0 ;;
    *) echo "[warn] unknown argument: $a" ;;
  esac
done

mkdir -p "$PROJ_DIR/Saved"
echo "RUNNING $(date)" > "$RESULT"

fail() {           # fail [--keep-result] <message...> - record it the way setup.bat does, then stop
  local keep=0
  if [ "${1:-}" = "--keep-result" ]; then keep=1; shift; fi
  echo "[ERROR] $*"
  # --keep-result leaves a RESULT the caller already wrote, so the error lines
  # rebuild_full polls for in Saved/setup_result.txt are not clobbered here.
  [ "$keep" = "1" ] || echo "FAIL $*" > "$RESULT"
  [ "$AUTO" = "0" ] && [ -t 0 ] && { printf 'Press Enter to close. '; read -r _; }
  exit 1
}

case "$(uname -s)" in
  Darwin) PLAT=Mac ;;
  Linux)  PLAT=Linux ;;
  *)      fail "unsupported host $(uname -s) - use setup.bat on Windows" ;;
esac

# On a Mac UnrealBuildTool needs the full Xcode SDK, and it looks where xcode-select
# points. A machine whose active developer directory is the Command Line Tools fails
# the SDK check ("Sdk: not found. Required version 15.2.0") even with Xcode installed.
# Pointing DEVELOPER_DIR at Xcode.app for this process fixes that without sudo.
if [ "$PLAT" = "Mac" ] && [ -z "${DEVELOPER_DIR:-}" ]; then
  case "$(xcode-select -p 2>/dev/null)" in
    *CommandLineTools*)
      if [ -d "/Applications/Xcode.app/Contents/Developer" ]; then
        export DEVELOPER_DIR="/Applications/Xcode.app/Contents/Developer"
        echo "[..] xcode-select points at the Command Line Tools; using $DEVELOPER_DIR"
      fi ;;
  esac
fi

# ---- 0. Locate the engine ----------------------------------------------------
# Accept either the UE root or the Engine/ directory in UE_ENGINE_DIR, since
# claude_sim.py's UE_ENGINE_DIR means the latter and installers show the former.
CANDIDATES=()
if [ -n "${UE_ENGINE_DIR:-}" ]; then
  CANDIDATES+=("${UE_ENGINE_DIR%/}" "${UE_ENGINE_DIR%/}/..")
fi
if [ "$PLAT" = "Mac" ]; then
  CANDIDATES+=("/Users/Shared/Epic Games/UE_5.8")
else
  CANDIDATES+=("/opt/UnrealEngine" "$HOME/UnrealEngine" "$HOME/UnrealEngine-5.8")
fi

UE=""
for c in "${CANDIDATES[@]}"; do
  [ -n "$c" ] || continue
  if [ -x "$c/Engine/Binaries/$PLAT/UnrealEditor" ]; then
    UE="$(cd "$c" && pwd)"
    break
  fi
done
[ -n "$UE" ] || fail "UE 5.8 not found. Set UE_ENGINE_DIR to your engine (tried: ${CANDIDATES[*]})."
echo "[OK] Unreal Engine: $UE"

EDITOR_BIN="$UE/Engine/Binaries/$PLAT/UnrealEditor"
BUILD_SH="$UE/Engine/Build/BatchFiles/$PLAT/Build.sh"
[ -x "$BUILD_SH" ] || fail "UBT launcher missing or not executable: $BUILD_SH"

# ---- 0a. A running editor blocks the build (it holds the module open) --------
while pgrep -x UnrealEditor >/dev/null 2>&1; do
  if [ "$AUTO" = "1" ]; then
    echo "[..] waiting for the Unreal Editor to exit ..."
    sleep 3
    continue
  fi
  echo "[!!] An Unreal Editor process is running. Close it (File > Exit)."
  echo "     Press Enter once it is closed, or type K then Enter to force-close it."
  read -r ANS || ANS=""
  if [ "$ANS" = "K" ] || [ "$ANS" = "k" ]; then
    pkill -x UnrealEditor 2>/dev/null || true
    sleep 3
  fi
done

# ---- 0b. Host C++ toolchain --------------------------------------------------
# UE ships its own clang for Linux cross/native builds, so a missing system clang
# is a warning rather than the hard stop setup.bat makes of a missing VS 2022.
if [ "$PLAT" = "Mac" ]; then
  xcode-select -p >/dev/null 2>&1 || fail "Xcode command line tools not found. Run: xcode-select --install"
  echo "[OK] Xcode tools: $(xcode-select -p)"
elif command -v clang++ >/dev/null 2>&1; then
  echo "[OK] clang++: $(command -v clang++)"
else
  echo "[warn] no system clang++ found; relying on the engine's bundled toolchain."
fi

# ---- 1. Third Person mannequin (optional; a primitive body is used if absent)
if [ ! -d "$PROJ_DIR/Content/Characters/Mannequins" ]; then
  MANNY="$(find "$UE/Templates" -name SKM_Manny.uasset -print -quit 2>/dev/null || true)"
  if [ -n "$MANNY" ]; then
    # <...>/Content/Characters/Mannequins/Meshes/SKM_Manny.uasset -> the Characters dir
    CHARS="$(cd "$(dirname "$MANNY")/../.." && pwd)"
    echo "[..] Copying template mannequin from $CHARS ..."
    mkdir -p "$PROJ_DIR/Content/Characters"
    cp -R "$CHARS/." "$PROJ_DIR/Content/Characters/"
  else
    echo "[warn] SKM_Manny.uasset not found under $UE/Templates - primitive stand-in body will be used."
  fi
fi

# ---- 2. Generate project files + compile the editor target -------------------
echo "[..] Generating project files ..."
"$BUILD_SH" -projectfiles -project="$UPROJECT" -game -engine -progress || \
  echo "[warn] project file generation returned non-zero; continuing to the compile."

echo "[..] Compiling PoolSnorkelerEditor (Development, $PLAT) - first build takes 3-10 min ..."
"$BUILD_SH" PoolSnorkelerEditor "$PLAT" Development -Project="$UPROJECT" -WaitMutex > "$BUILDLOG" 2>&1
BUILD_RC=$?
cat "$BUILDLOG"
if [ "$BUILD_RC" != "0" ]; then
  echo "FAIL compile rc=$BUILD_RC" > "$RESULT"
  grep -E "error (C|LNK)|\): error|fatal error|Error:" "$BUILDLOG" >> "$RESULT" || true
  fail --keep-result "Compile failed (rc=$BUILD_RC). See $BUILDLOG for the first error line."
fi
echo "[OK] Compiled."

# ---- 3. Build the level (headless editor run of Scripts/build_level.py) ------
[ "$FORCE_LEVEL" = "1" ] && rm -rf "$PROJ_DIR/Content/Pool"
if [ ! -f "$PROJ_DIR/Content/Pool/Maps/PoolLevel.umap" ]; then
  echo "[..] Building PoolLevel via Python - 1-3 min ..."
  "$UE/Engine/Binaries/$PLAT/UnrealEditor-Cmd" "$UPROJECT" \
    -ExecutePythonScript="$PROJ_DIR/Scripts/build_level.py" -unattended -nosplash -nullrhi || true
  if [ ! -f "$PROJ_DIR/Content/Pool/Maps/PoolLevel.umap" ]; then
    echo "[warn] PoolLevel.umap was not produced. Open the editor and run in Output Log (Python):"
    echo "       py \"$PROJ_DIR/Scripts/build_level.py\""
  else
    echo "[OK] PoolLevel built."
  fi
else
  echo "[OK] PoolLevel already exists - skipping level build. Delete Content/Pool to force a rebuild."
fi

# ---- 4. Open the editor ------------------------------------------------------
echo "OK $(date)" > "$RESULT"
if [ "$OPEN_EDITOR" = "1" ]; then
  echo "[..] Opening the editor. Press Play once it loads."
  "$EDITOR_BIN" "$UPROJECT" &
else
  echo "[OK] Done (--no-open: editor not launched)."
fi
