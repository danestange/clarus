#!/bin/sh
# Builds Clarus.app for macOS with its speech-voice extension, without Xcode:
# Zig builds the Clarus static library, swiftc builds the Swift targets, and
# the bundle is assembled and signed here.
#
#   apple/scripts/build-mac.sh              build into apple/build/Clarus.app (this Mac's arch)
#   apple/scripts/build-mac.sh --universal  arm64 + x86_64 in one app (for sharing)
#   apple/scripts/build-mac.sh --zip        also write a shareable zip in dist/
#   apple/scripts/build-mac.sh --install    also copy it to /Applications and open it once
#
# Flags may be combined. A shared app is signed ad hoc (or with IDENTITY) and is
# not notarized: the friend opens it once with right-click > Open, or System
# Settings > Privacy & Security > Open Anyway (the zip's READ ME says so).
# A notarized build needs a paid Apple Developer account: set IDENTITY to a
# "Developer ID Application: ..." certificate and run `xcrun notarytool submit`
# on the zip, then `xcrun stapler staple Clarus.app`.
#
# Set ZIG to a Zig 0.17.1 binary if it is not on PATH. Set IDENTITY to a
# signing identity ("Apple Development: ..."); the default is ad-hoc.
# Set TEAM to your Apple Team ID when it differs from the default App Group.
set -eu

HERE=$(cd "$(dirname "$0")/.." && pwd)
ROOT=$(cd "$HERE/.." && pwd)
ZIG=${ZIG:-zig}
USER_IDENTITY=${IDENTITY-}
TEAM=${TEAM:-88Z55GZ4J2}
IDENTITY=${USER_IDENTITY:--}
LANGS=${LANGS:-"enus engb eses esus dede frfr frca itit plpl fifi ptbr jajp kokr zhcn zhtw"}
MINVER=${MINVER:-13.0}
SDK=$(xcrun --sdk macosx --show-sdk-path)
BUILD="$HERE/build"
APP="$BUILD/Clarus.app"
PLUG="$APP/Contents/PlugIns/ClarusVoice.appex"
GROUP="$TEAM.group.com.clarus.app"
VERSION=0.1

ARCHS=$(uname -m)
[ "$ARCHS" = x86_64 ] || ARCHS=arm64
INSTALL=0
ZIP=0
for arg in "$@"; do
    case "$arg" in
        --universal) ARCHS="arm64 x86_64" ;;
        --install) INSTALL=1 ;;
        --zip) ZIP=1 ;;
        *) echo "usage: build-mac.sh [--universal] [--zip] [--install]" >&2; exit 2 ;;
    esac
done

zarch() {
    if [ "$1" = arm64 ]; then echo aarch64; else echo "$1"; fi
}

# An "Apple Development" signing identity of this team, if one is in the keychain.
# macOS lets only a team-signed app write the App Group container, so the copy
# installed here is signed with it; the shareable zip stays ad hoc signed.
team_identity() {
    security find-identity -v -p codesigning 2>/dev/null \
        | sed -n 's/.*"\(Apple Development: .*\)"/\1/p' \
        | while IFS= read -r name; do
            if security find-certificate -c "$name" -p 2>/dev/null \
                | openssl x509 -noout -subject 2>/dev/null | grep -q "OU=$TEAM\b"; then
                echo "$name"
                break
            fi
        done
}

SWIFTTOOLS="-O -whole-module-optimization -sdk $SDK -application-extension"
CFLAGS="-Xcc -I$ROOT/include -import-objc-header $HERE/Sources/ClarusKit/ClarusBridging.h"
KIT="$HERE/Sources/ClarusKit/ClarusSynthesizer.swift $HERE/Sources/ClarusKit/ClarusSettings.swift $HERE/Sources/ClarusKit/ClarusSharedKeychain.swift $HERE/Sources/ClarusKit/ClarusDictionary.swift $HERE/Sources/ClarusKit/SpeechRate.swift $HERE/Sources/ClarusKit/RateMemory.swift $HERE/Sources/ClarusKit/ClarusLog.swift $HERE/Sources/ClarusKit/SSMLRewrite.swift $HERE/Sources/ClarusKit/WordMarkers.swift"

rm -rf "$APP"
mkdir -p "$APP/Contents/MacOS" "$APP/Contents/Resources" "$PLUG/Contents/MacOS"

for arch in $ARCHS; do
    B="$BUILD/$arch"
    rm -rf "$B"
    mkdir -p "$B"

    echo "==> Clarus library ($arch)"
    (cd "$ROOT" && "$ZIG" build static -Doptimize=ReleaseFast -Dtarget="$(zarch "$arch")-macos.$MINVER" -Dlangs="$LANGS")
    cp "$ROOT/zig-out/lib/libclarus-static.a" "$B/libclarus-static.a"

    echo "==> ClarusVoice.appex ($arch)"
    swiftc $SWIFTTOOLS -target "$arch-apple-macos$MINVER" $CFLAGS \
      -module-name ClarusVoice \
      $KIT \
      "$HERE/Sources/Voice/AudioUnitFactory.swift" \
      "$HERE/Sources/Voice/RenderStream.swift" \
      "$HERE/Sources/Voice/ClarusAudioUnit.swift" \
      -framework AVFoundation -framework CoreMedia -framework Foundation -framework Security \
      -L "$B" -lclarus-static \
      -Xlinker -e -Xlinker _NSExtensionMain \
      -o "$B/ClarusVoice"

    echo "==> Clarus.app ($arch)"
    swiftc $SWIFTTOOLS -target "$arch-apple-macos$MINVER" $CFLAGS \
      -module-name Clarus -parse-as-library \
      $KIT \
      "$HERE/Sources/App/ClarusApp.swift" \
      "$HERE/Sources/App/ContentView.swift" \
      "$HERE/Sources/App/DictionaryView.swift" \
      "$HERE/Sources/App/AboutView.swift" \
      "$HERE/Sources/App/DeveloperLogView.swift" \
      -framework SwiftUI -framework AVFoundation -framework Foundation -framework Security \
      -L "$B" -lclarus-static \
      -o "$B/Clarus"
done

echo "==> assembling Clarus.app ($ARCHS)"
if [ "$(echo $ARCHS | wc -w | tr -d ' ')" = "1" ]; then
    cp "$BUILD/$ARCHS/Clarus" "$APP/Contents/MacOS/Clarus"
    cp "$BUILD/$ARCHS/ClarusVoice" "$PLUG/Contents/MacOS/ClarusVoice"
else
    lipo -create $(for a in $ARCHS; do echo "$BUILD/$a/Clarus"; done) \
        -output "$APP/Contents/MacOS/Clarus"
    lipo -create $(for a in $ARCHS; do echo "$BUILD/$a/ClarusVoice"; done) \
        -output "$PLUG/Contents/MacOS/ClarusVoice"
fi

cp "$HERE/Sources/Voice/Info-macOS.plist" "$PLUG/Contents/Info.plist"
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

sign_app() {
    codesign --force --sign "$1" --entitlements "$BUILD/voice.entitlements" "$PLUG"
    codesign --force --sign "$1" --entitlements "$BUILD/app.entitlements" "$APP"
    codesign --verify --deep --strict "$APP" && echo "signature OK"
}

echo "==> codesign ($IDENTITY)"
sign_app "$IDENTITY"

if [ "$ZIP" = 1 ]; then
    echo "==> shareable zip"
    SHARE="$BUILD/Clarus for macOS"
    rm -rf "$SHARE"
    mkdir -p "$SHARE"
    cat > "$SHARE/READ ME.txt" <<'TXT'
Clarus for macOS - a speech synthesizer that becomes a system voice.

1. Drag Clarus.app into your Applications folder (not run it from
   Downloads: macOS only picks the voices up from an installed app).
2. First launch: right-click (or Control-click) Clarus.app and choose Open,
   then Open in the dialog. On macOS 15 and later you may instead open
   System Settings, Privacy & Security, scroll down and click "Open Anyway".
   (This build is not notarized by Apple, so Gatekeeper asks once.)
3. Click Speak to hear a voice, then open VoiceOver Utility, Speech, Voice
   (or System Settings, Accessibility, Spoken Content, System voice) and
   choose a voice whose name starts with Clarus. 15 languages, 120 voices.
4. The app's Dictionary tab teaches Clarus new words; settings in the Speak
   tab apply to VoiceOver too.

Requires macOS 13 or later. This build: arm64 + x86_64 universal.
Contains the Clarus engine under the MIT licence (see the app's About tab
for the licence and third-party notices).
TXT
    cp -R "$APP" "$SHARE/Clarus.app"
    mkdir -p "$ROOT/dist"
    ZIPFILE="$ROOT/dist/clarus-${VERSION}-mac-$(echo $ARCHS | tr ' ' '-').zip"
    rm -f "$ZIPFILE"
    (cd "$SHARE" && ditto -c -k --keepParent . "$ZIPFILE")
    echo "zip: $ZIPFILE"
fi

if [ "$INSTALL" = 1 ]; then
  if [ -z "$USER_IDENTITY" ]; then
    DEV=$(team_identity || true)
    if [ -n "$DEV" ]; then
      echo "==> signing the installed app for the App Group ($DEV)"
      IDENTITY="$DEV"
      sign_app "$IDENTITY"
    else
      echo "==> no Apple Development identity for team $TEAM: settings will not save in the App Group"
    fi
  fi
  echo "==> install to /Applications"
  rm -rf /Applications/Clarus.app
  cp -R "$APP" /Applications/Clarus.app
  open -g /Applications/Clarus.app
  sleep 2
  echo "==> voices registered:"
  pluginkit -m -p com.apple.AudioUnit 2>/dev/null | grep -i clarus || echo "  (extension not registered yet)"
fi
echo "done: $APP"
