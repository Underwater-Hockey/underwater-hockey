#!/usr/bin/env bash
# Linux/macOS counterpart of rebuild_and_relaunch.bat.
# Launched (detached) from inside the editor by ClaudeDevTools.rebuild_full().
# Waits for the editor to exit, then runs setup.sh unattended (compile + relaunch).
set -uo pipefail

PROJ_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
mkdir -p "$PROJ_DIR/Saved"
echo "WAITING_FOR_EDITOR_EXIT $(date)" > "$PROJ_DIR/Saved/setup_result.txt"

while pgrep -x UnrealEditor >/dev/null 2>&1; do
  sleep 2
done
sleep 2

exec "$PROJ_DIR/setup.sh" --auto "$@"
