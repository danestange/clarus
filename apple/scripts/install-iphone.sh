#!/bin/sh
# Builds Clarus for iPhone with your Apple ID team and installs it on the
# connected iPhone (or iPad), then launches it once.
#
#   apple/scripts/install-iphone.sh <TEAM_ID> [DEVICE_ID]
#
# Needs: Xcode installed and signed in with your Apple ID (Settings ->
# Accounts), the iPhone connected and trusted with Developer Mode on (iOS 16+),
# xcodegen, and apple/build/Clarus.xcframework (build-xcframework.sh makes it).
#
# TEAM_ID is the Apple developer team (Xcode -> Settings -> Accounts, or the
# Apple Development certificate's OU). With a free Apple ID the app works for
# 7 days and App Groups is not available: the voices work, but settings and
# dictionary sharing between app and extension fall back to defaults. With a
# paid team App Groups works; if signing complains about group.com.clarus.app,
# create that App Group at developer.apple.com (or Xcode does it with
# automatic signing).
set -eu

HERE=$(cd "$(dirname "$0")/.." && pwd)
TEAM=${1:-}
DEVICE=${2:-}
if [ -z "$TEAM" ]; then
    echo "usage: apple/scripts/install-iphone.sh <TEAM_ID> [DEVICE_ID]" >&2
    exit 2
fi
command -v xcodebuild >/dev/null 2>&1 || { echo "install-iphone.sh: Xcode is not installed" >&2; exit 1; }
command -v xcodegen >/dev/null 2>&1 || { echo "install-iphone.sh: install xcodegen (brew install xcodegen)" >&2; exit 1; }
[ -d "$HERE/build/Clarus.xcframework" ] || "$HERE/scripts/build-xcframework.sh"

(cd "$HERE" && xcodegen generate)
DERIVED="$HERE/build/xcode"
mkdir -p "$DERIVED"

echo "==> building Clarus-iOS for device (team $TEAM)"
xcodebuild -project "$HERE/Clarus.xcodeproj" -scheme Clarus-iOS -configuration Release \
    -destination 'generic/platform=iOS' -derivedDataPath "$DERIVED" \
    DEVELOPMENT_TEAM="$TEAM" -allowProvisioningUpdates build | tail -3

APP="$DERIVED/Build/Products/Release-iphoneos/Clarus.app"
[ -d "$APP" ] || { echo "install-iphone.sh: no app at $APP" >&2; exit 1; }

if [ -z "$DEVICE" ]; then
    DEVICE=$(xcrun devicectl list devices 2>/dev/null |
             awk '/iPhone|iPad/ && /available/ {print $3; exit}')
fi
if [ -z "$DEVICE" ]; then
    echo "install-iphone.sh: no iPhone/iPad found by devicectl; connect and unlock it, or pass its id" >&2
    xcrun devicectl list devices 2>/dev/null || true
    exit 1
fi

echo "==> installing on $DEVICE"
xcrun devicectl device install app --device "$DEVICE" "$APP"
echo "==> launching once so the voices register"
xcrun devicectl device process launch --device "$DEVICE" com.clarus.app || true
echo "Open Settings -> Accessibility -> VoiceOver -> Speech -> Voice and pick a Clarus voice."
