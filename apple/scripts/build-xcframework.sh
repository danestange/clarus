#!/bin/sh
# Builds apple/build/Clarus.xcframework: the Clarus static library for
#   macos-arm64_x86_64          (macOS 13 and later)
#   ios-arm64                   (iOS 16 and later, device)
#   ios-arm64_x86_64-simulator  (iOS 16 and later, simulator)
#
# The Xcode project (apple/project.yml) links this. It needs Zig 0.17.1 (set
# ZIG if it is not on PATH) and an SDK with the C library's headers: the macOS
# SDK from the command line tools builds every slice, including the iOS ones
# (Clarus uses only standard C and pthreads, which are the same on both), and
# Xcode's iOS SDK works too when it is installed.
set -eu

HERE=$(cd "$(dirname "$0")/.." && pwd)
ROOT=$(cd "$HERE/.." && pwd)
ZIG=${ZIG:-zig}
LANGS=${LANGS:-"enus engb eses esus dede frfr frca itit plpl fifi ptbr jajp kokr zhcn zhtw"}
SDK=$(xcrun --show-sdk-path)
INC="$SDK/usr/include"
WORK="$HERE/build/xcf-work"
OUT="$HERE/build/Clarus.xcframework"
HEADERS="$ROOT/include/clarus.h"

rm -rf "$WORK" "$OUT"
mkdir -p "$WORK"

# build_slice NAME TARGET [libc-include dir]
build_slice() {
    name=$1
    target=$2
    inc=${3:-}
    mkdir -p "$WORK/$name"
    if [ -n "$inc" ]; then
        (cd "$ROOT" && "$ZIG" build static -Doptimize=ReleaseFast -Dtarget="$target" \
            -Dlangs="$LANGS" -Dlibc-include="$inc")
    else
        (cd "$ROOT" && "$ZIG" build static -Doptimize=ReleaseFast -Dtarget="$target" -Dlangs="$LANGS")
    fi
    cp "$ROOT/zig-out/lib/libclarus-static.a" "$WORK/$name/libclarus.a"
}

echo "==> macOS arm64 and x86_64"
build_slice macos-arm64 aarch64-macos.13.0
build_slice macos-x86_64 x86_64-macos.13.0
mkdir -p "$WORK/macos-arm64_x86_64"
lipo -create "$WORK/macos-arm64/libclarus.a" "$WORK/macos-x86_64/libclarus.a" \
    -output "$WORK/macos-arm64_x86_64/libclarus.a"

echo "==> iOS arm64"
build_slice ios-arm64 aarch64-ios.16.0 "$INC"

echo "==> iOS simulator arm64 and x86_64"
build_slice ios-sim-arm64 aarch64-ios.16.0-simulator "$INC"
build_slice ios-sim-x86_64 x86_64-ios.16.0-simulator "$INC"
mkdir -p "$WORK/ios-arm64_x86_64-simulator"
lipo -create "$WORK/ios-sim-arm64/libclarus.a" "$WORK/ios-sim-x86_64/libclarus.a" \
    -output "$WORK/ios-arm64_x86_64-simulator/libclarus.a"

echo "==> assembling Clarus.xcframework"
for id in macos-arm64_x86_64 ios-arm64 ios-arm64_x86_64-simulator; do
    mkdir -p "$OUT/$id/Headers"
    cp "$WORK/$id/libclarus.a" "$OUT/$id/libclarus.a"
    cp "$HEADERS" "$OUT/$id/Headers/clarus.h"
done

cat > "$OUT/Info.plist" <<'PLIST'
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
	<key>AvailableLibraries</key>
	<array>
		<dict>
			<key>BinaryPath</key><string>libclarus.a</string>
			<key>HeadersPath</key><string>Headers</string>
			<key>LibraryIdentifier</key><string>macos-arm64_x86_64</string>
			<key>LibraryPath</key><string>libclarus.a</string>
			<key>SupportedArchitectures</key><array><string>arm64</string><string>x86_64</string></array>
			<key>SupportedPlatform</key><string>macos</string>
		</dict>
		<dict>
			<key>BinaryPath</key><string>libclarus.a</string>
			<key>HeadersPath</key><string>Headers</string>
			<key>LibraryIdentifier</key><string>ios-arm64</string>
			<key>LibraryPath</key><string>libclarus.a</string>
			<key>SupportedArchitectures</key><array><string>arm64</string></array>
			<key>SupportedPlatform</key><string>ios</string>
		</dict>
		<dict>
			<key>BinaryPath</key><string>libclarus.a</string>
			<key>HeadersPath</key><string>Headers</string>
			<key>LibraryIdentifier</key><string>ios-arm64_x86_64-simulator</string>
			<key>LibraryPath</key><string>libclarus.a</string>
			<key>SupportedArchitectures</key><array><string>arm64</string><string>x86_64</string></array>
			<key>SupportedPlatform</key><string>ios</string>
			<key>SupportedPlatformVariant</key><string>simulator</string>
		</dict>
	</array>
	<key>CFBundlePackageType</key><string>XFWK</string>
	<key>XCFrameworkFormatVersion</key><string>1.0</string>
</dict>
</plist>
PLIST

plutil -lint "$OUT/Info.plist" >/dev/null
echo "done: $OUT"
ls -l "$OUT"/*/libclarus.a
