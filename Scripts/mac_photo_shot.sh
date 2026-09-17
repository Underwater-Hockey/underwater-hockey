#!/usr/bin/env bash
#
# mac_photo_shot.sh - take one store-screenshot shot on the paired iPhone from the Mac, hands-free.
#
#   ./Scripts/mac_photo_shot.sh dive            # stage + auto script + captures, pulled to Store/raw/device/
#   ./Scripts/mac_photo_shot.sh flick 3.28      # with r.MobileContentScaleFactor 3.28 (2868 x 1320 on a 16 Pro)
#   ./Scripts/mac_photo_shot.sh pull            # only pull Saved/Screenshots/IOS off the phone
#   ./Scripts/mac_photo_shot.sh log             # pull the game log and print the [Photo] lines
#
# Needs a Development build installed (mac_build_ios.sh dev + install), the phone unlocked and
# paired (Wi-Fi is fine). The app's PhotoMode reads <Saved>/photoshot.txt at launch
# (docs/app_store_assets.md 5.2 / 10).
set -euo pipefail
export DEVELOPER_DIR="${DEVELOPER_DIR:-/Applications/Xcode.app/Contents/Developer}"
DEVICE="${DEVICE:-1CF08ACD-78FE-5A51-94A6-F93725B4196E}"
BUNDLE="${BUNDLE:-com.underwaterhockey.underwaterhockey}"
SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
OUT="${OUT:-$SCRIPT_DIR/../Store/raw/device}"
WAIT="${WAIT:-28}"
SAVED="Documents/PoolSnorkeler/Saved"
dc() { xcrun devicectl device "$@" 2>&1 | grep -v 'provisioning paramter' || true; }

cmd="${1:-}"; scale="${2:-3.28}"
mkdir -p "$OUT"
case "$cmd" in
  pull)
    dc copy from --device "$DEVICE" --domain-type appDataContainer --domain-identifier "$BUNDLE" \
       --source "$SAVED/Screenshots/IOS" --destination "$OUT" | tail -2
    ls -la "$OUT"/IOS 2>/dev/null || true ;;
  log)
    dc copy from --device "$DEVICE" --domain-type appDataContainer --domain-identifier "$BUNDLE" \
       --source "$SAVED/Logs/PoolSnorkeler.log" --destination "$OUT/PoolSnorkeler.log" | tail -1
    grep -E '\[Photo\]|PhotoMode|Screenshot' "$OUT/PoolSnorkeler.log" | tail -30 ;;
  "")
    echo "usage: $0 <shot>|pull|log [scale]"; exit 1 ;;
  *)
    tmp="$(mktemp -d)"; printf '%s auto scale=%s\n' "$cmd" "$scale" > "$tmp/photoshot.txt"
    dc copy to --device "$DEVICE" --domain-type appDataContainer --domain-identifier "$BUNDLE" \
       --source "$tmp/photoshot.txt" --destination "$SAVED/photoshot.txt" | tail -1
    dc process launch --terminate-existing --device "$DEVICE" "$BUNDLE" | tail -1
    echo "waiting ${WAIT}s for the shot script ..."; sleep "$WAIT"
    "$0" pull
    "$0" log > /dev/null 2>&1 && cp "$OUT/PoolSnorkeler.log" "$OUT/photo_$cmd.log" || true ;;
esac
