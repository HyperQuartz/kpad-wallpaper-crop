#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
PROP_VER="$(sed -n 's/^version=//p' "$ROOT/module/module.prop" | head -n 1 || echo "v0.1.0")"
NO_REBOOT=0

for arg in "$@"; do
  case "$arg" in
    --no-reboot) NO_REBOOT=1 ;;
    *) echo "Unknown option: $arg" >&2; exit 1 ;;
  esac
done

ZIP_NAME="kpad-wallpaper-crop-${PROP_VER}.zip"
LOCAL_ZIP="$ROOT/dist/$ZIP_NAME"
[ -f "$LOCAL_ZIP" ] || { echo "Zip not found: $LOCAL_ZIP (run tools/build.sh first)" >&2; exit 1; }

ADB="${ADB:-adb}"
export MSYS_NO_PATHCONV=1

"$ADB" wait-for-device
REMOTE_ZIP="/data/local/tmp/$ZIP_NAME"
LOCAL_ZIP_HOST="$(cygpath -w "$LOCAL_ZIP" 2>/dev/null || echo "$LOCAL_ZIP")"
"$ADB" push "$LOCAL_ZIP_HOST" "$REMOTE_ZIP"
"$ADB" shell "su -c 'if [ -x /data/adb/ksud ]; then /data/adb/ksud module install \"$REMOTE_ZIP\"; elif command -v ksud >/dev/null 2>&1; then ksud module install \"$REMOTE_ZIP\"; elif command -v magisk >/dev/null 2>&1; then magisk --install-module \"$REMOTE_ZIP\"; else echo \"No ksud/magisk found\" >&2; exit 1; fi; rm -f \"$REMOTE_ZIP\"'"

if [ "$NO_REBOOT" -eq 1 ]; then
  echo "Installed $ZIP_NAME (skipping reboot due to --no-reboot)."
else
  echo "Installed $ZIP_NAME. Rebooting device..."
  "$ADB" reboot
fi
