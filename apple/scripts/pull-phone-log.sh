#!/bin/sh
# Pulls the Clarus speech extension's developer log from a connected iPhone over USB.
#
#   apple/scripts/pull-phone-log.sh [OUTPUT_FILE] [UDID]
#
# The extension writes to the App Group log when allowed; on a sideloaded free-Apple-ID
# build iOS may deny that write, and the extension falls back to its own
# Library/Caches/clarus-developer.log. This script reads that container with afcclient
# (brew install libimobiledevice ideviceinstaller), plus the startup status file and
# the old pre-logging log if present. The app's own App Group log can still be viewed
# and shared from the app.
set -eu

OUT=${1:-"$PWD/clarus-phone-log.txt"}
UDID=${2:-}
if [ -z "$UDID" ]; then
    command -v idevice_id >/dev/null 2>&1 || { echo "pull-phone-log.sh: install libimobiledevice" >&2; exit 1; }
    UDID=$(idevice_id -l 2>/dev/null | head -1)
fi
[ -n "$UDID" ] || { echo "pull-phone-log.sh: no iPhone connected (unlock and trust the computer)" >&2; exit 1; }
command -v afcclient >/dev/null 2>&1 || { echo "pull-phone-log.sh: install libimobiledevice" >&2; exit 1; }
command -v ideviceinstaller >/dev/null 2>&1 || { echo "pull-phone-log.sh: install ideviceinstaller" >&2; exit 1; }

APP_ID=$(ideviceinstaller -u "$UDID" list --user 2>/dev/null |
         sed -n 's/^"\(com\.clarus\.app[^"]*\)".*/\1/p' | head -1)
[ -n "$APP_ID" ] || { echo "pull-phone-log.sh: Clarus is not installed on the phone" >&2; exit 1; }
EXT_ID="$APP_ID.voice"

TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT
for f in Library/Caches/clarus-developer.log Library/Caches/clarus-extension-status.txt tmp/clarus-voice.log; do
    mkdir -p "$TMP/$(dirname "$f")"
    afcclient -u "$UDID" --container "$EXT_ID" get "$f" "$TMP/$f" >/dev/null 2>&1 || true
done

{
    echo "=== Clarus phone log, pulled $(date -u +%Y-%m-%dT%H:%M:%SZ) ==="
    echo "device=$UDID app=$APP_ID extension=$EXT_ID"
    for f in Library/Caches/clarus-extension-status.txt Library/Caches/clarus-developer.log tmp/clarus-voice.log; do
        if [ -s "$TMP/$f" ]; then
            echo
            echo "===== $f ====="
            cat "$TMP/$f"
        fi
    done
} > "$OUT"
echo "wrote $OUT ($(wc -c < "$OUT" | tr -d ' ') bytes)"
