#!/bin/sh
# Tests of the Clarus Apple support code (apple/Tests/main.swift): SSML
# rewriting, speech rate, rendering, word marks, dictionary, shared stores.
# Needs Zig 0.17.1 (set ZIG if it is not on PATH) and the command line tools.
set -eu

HERE=$(cd "$(dirname "$0")/.." && pwd)
ROOT=$(cd "$HERE/.." && pwd)
ZIG=${ZIG:-zig}
MINVER=${MINVER:-13.0}
ARCH=${ARCH:-$(uname -m)}
case "$ARCH" in
    arm64) DEF_TARGET=aarch64-macos.$MINVER ;;
    *)     DEF_TARGET=$ARCH-macos.$MINVER ;;
esac
TARGET=${TARGET:-$DEF_TARGET}
SDK=$(xcrun --sdk macosx --show-sdk-path)
BUILD="$HERE/build"
OUT="$BUILD/clarus-apple-tests"

# The macOS static library the tests and the app link.
(cd "$ROOT" && "$ZIG" build static -Doptimize=ReleaseFast -Dtarget="$TARGET")

mkdir -p "$BUILD"
swiftc -O -target "$ARCH-apple-macos$MINVER" -sdk "$SDK" -module-name ClarusAppleTests \
  -Xcc -I"$ROOT/include" -import-objc-header "$HERE/Sources/ClarusKit/ClarusBridging.h" \
  "$HERE/Sources/ClarusKit/ClarusSynthesizer.swift" \
  "$HERE/Sources/ClarusKit/ClarusSettings.swift" \
  "$HERE/Sources/ClarusKit/ClarusSharedKeychain.swift" \
  "$HERE/Sources/ClarusKit/ClarusDictionary.swift" \
  "$HERE/Sources/ClarusKit/SpeechRate.swift" \
  "$HERE/Sources/ClarusKit/RateMemory.swift" \
  "$HERE/Sources/ClarusKit/ClarusLog.swift" \
  "$HERE/Sources/ClarusKit/SSMLRewrite.swift" \
  "$HERE/Sources/ClarusKit/WordMarkers.swift" \
  "$HERE/Tests/main.swift" \
  -framework AVFoundation -framework Foundation -framework Security \
  -L "$ROOT/zig-out/lib" -lclarus-static \
  -o "$OUT"

"$OUT"
