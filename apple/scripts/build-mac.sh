#!/bin/sh
# Builds Clarus.app for macOS with its speech-voice extension, without Xcode:
# Zig builds the Clarus static library, swiftc builds the Swift targets, and
# the bundle is assembled and signed here.
#
#   apple/scripts/build-mac.sh            build into apple/build/Clarus.app
#   apple/scripts/build-mac.sh --install  also copy it to /Applications and open it once
#
# Set ZIG to a Zig 0.17.1 binary if it is not on PATH.
# Set IDENTITY to a signing identity ("Apple Development: ..." or "Developer
# ID Application: ...") to sign with it; the default is an ad-hoc signature.
# Set TEAM to your Apple Team ID when you use your own signing identity and
# your own App Group (see ClarusSettings.swift).
set -eu

HERE=$(cd "$(dirname "$0")/.." && pwd)
ROOT=$(cd "$HERE/.." && pwd)
ZIG=${ZIG:-zig}
IDENTITY=${IDENTITY:--}
TEAM=${TEAM:-88Z55GZ4J2}
LANGS=${LANGS:-"enus engb eses esus dede frfr frca itit plpl fifi ptbr jajp kokr zhcn zhtw"}
TARGET=${TARGET:-aarch64-macos.13.0}
ARCH=${ARCH:-arm64}
MINVER=${MINVER:-13.0}
SDK=$(xcrun --sdk macosx --show-sdk-path)
BUILD="$HERE/build"
APP="$BUILD/Clarus.app"
PLUG="$APP/Contents/PlugIns/ClarusVoice.appex"
GROUP="$TEAM.group.com.clarus.app"

echo "==> Clarus library ($TARGET)"
(cd "$ROOT" && "$ZIG" build -Doptimize=ReleaseFast -Dtarget="$TARGET" -Dlangs="$LANGS")

mkdir -p "$APP/Contents/MacOS" "$APP/Contents/Resources" "$PLUG/Contents/MacOS"

SWIFTFLAGS="-O -whole-module-optimization -target $ARCH-apple-macos$MINVER -sdk $SDK -application-extension"
CFLAGS="-Xcc -I$ROOT/include -import-objc-header $HERE/Sources/ClarusKit/ClarusBridging.h"
KIT="$HERE/Sources/ClarusKit/ClarusSynthesizer.swift $HERE/Sources/ClarusKit/ClarusSettings.swift $HERE/Sources/ClarusKit/ClarusDictionary.swift $HERE/Sources/ClarusKit/SpeechRate.swift $HERE/Sources/ClarusKit/RateMemory.swift $HERE/Sources/ClarusKit/SSMLRewrite.swift $HERE/Sources/ClarusKit/WordMarkers.swift"

echo "==> ClarusVoice.appex"
swiftc $SWIFTFLAGS $CFLAGS \
  -module-name ClarusVoice \
  $KIT \
  "$HERE/Sources/Voice/AudioUnitFactory.swift" \
  "$HERE/Sources/Voice/RenderStream.swift" \
  "$HERE/Sources/Voice/ClarusAudioUnit.swift" \
  -framework AVFoundation -framework CoreMedia -framework Foundation \
  -L "$ROOT/zig-out/lib" -lclarus-static \
  -Xlinker -e -Xlinker _NSExtensionMain \
  -o "$PLUG/Contents/MacOS/ClarusVoice"

cp "$HERE/Sources/Voice/Info-macOS.plist" "$PLUG/Contents/Info.plist"

echo "==> Clarus.app"
swiftc $SWIFTFLAGS $CFLAGS \
  -module-name Clarus -parse-as-library \
  $KIT \
  "$HERE/Sources/App/ClarusApp.swift" \
  "$HERE/Sources/App/ContentView.swift" \
  "$HERE/Sources/App/DictionaryView.swift" \
  "$HERE/Sources/App/AboutView.swift" \
  -framework SwiftUI -framework AVFoundation -framework Foundation \
  -L "$ROOT/zig-out/lib" -lclarus-static \
  -o "$APP/Contents/MacOS/Clarus"

cp "$HERE/Sources/App/Info-macOS.plist" "$APP/Contents/Info.plist"

# The MIT licence and the third-party notices, shown in the app's About tab.
cp "$ROOT/LICENSE" "$APP/Contents/Resources/LICENSE"
cp "$ROOT/NOTICE" "$APP/Contents/Resources/NOTICE"

echo "==> icon"
ICONSET="$BUILD/AppIcon.iconset"
ICON1024="$HERE/Sources/App/Assets.xcassets/AppIcon.appiconset/icon_1024.png"
rm -rf "$ICONSET"
mkdir -p "$ICONSET"
for spec in "16 icon_16x16" "32 icon_16x16@2x" "32 icon_32x32" "64 icon_32x32@2x" \
            "128 icon_128x128" "256 icon_128x128@2x" "256 icon_256x256" "512 icon_256x256@2x" \
            "512 icon_512x512" "1024 icon_512x512@2x"; do
    sz=${spec%% *}
    name=${spec#* }
    sips -z "$sz" "$sz" "$ICON1024" --out "$ICONSET/$name.png" >/dev/null
done
iconutil -c icns "$ICONSET" -o "$APP/Contents/Resources/AppIcon.icns"

echo "==> entitlements (App Group $GROUP)"
cat > "$BUILD/voice.entitlements" <<ENT
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><dict>
  <key>com.apple.security.app-sandbox</key><true/>
  <key>com.apple.security.application-groups</key><array>
    <string>$GROUP</string>
  </array>
</dict></plist>
ENT
cat > "$BUILD/app.entitlements" <<ENT
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><dict>
  <key>com.apple.security.application-groups</key><array>
    <string>$GROUP</string>
  </array>
</dict></plist>
ENT

echo "==> codesign ($IDENTITY)"
if [ "$IDENTITY" = "-" ]; then
  codesign --force --sign - --entitlements "$BUILD/voice.entitlements" "$PLUG"
  codesign --force --sign - --entitlements "$BUILD/app.entitlements" "$APP"
else
  codesign --force --sign "$IDENTITY" --entitlements "$BUILD/voice.entitlements" "$PLUG"
  codesign --force --sign "$IDENTITY" --entitlements "$BUILD/app.entitlements" "$APP"
fi

codesign --verify --deep --strict "$APP" && echo "signature OK"

if [ "${1:-}" = "--install" ]; then
  echo "==> install to /Applications"
  rm -rf /Applications/Clarus.app
  cp -R "$APP" /Applications/Clarus.app
  open -g /Applications/Clarus.app
  sleep 2
  echo "==> voices registered:"
  pluginkit -m -p com.apple.AudioUnit 2>/dev/null | grep -i clarus || echo "  (extension not registered yet)"
fi
echo "done: $APP"
