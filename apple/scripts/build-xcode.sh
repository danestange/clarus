#!/bin/sh
# Checks that the Xcode project (project.yml -> Clarus.xcodeproj) builds the
# macOS and iOS apps and the speech extension, without signing. This is what
# proves the Xcode side is sound; it needs Xcode installed (xcodebuild), which
# the command line tools alone do not provide.
#
#   apple/scripts/build-xcode.sh            macOS and iOS
#   apple/scripts/build-xcode.sh mac        macOS only
#   apple/scripts/build-xcode.sh ios        iOS (device) only
#
# Run apple/scripts/build-xcframework.sh first (or let this do it).
set -eu

HERE=$(cd "$(dirname "$0")/.." && pwd)
WHICH=${1:-both}

if ! command -v xcodebuild >/dev/null 2>&1 || ! xcodebuild -version >/dev/null 2>&1; then
    echo "build-xcode.sh: xcodebuild is not available (Xcode is not installed)" >&2
    echo "Install Xcode from the App Store, then run: sudo xcodebuild -license accept" >&2
    exit 1
fi
if [ ! -d "$HERE/build/Clarus.xcframework" ]; then
    "$HERE/scripts/build-xcframework.sh"
fi
command -v xcodegen >/dev/null 2>&1 || { echo "build-xcode.sh: install xcodegen (brew install xcodegen)" >&2; exit 1; }

(cd "$HERE" && xcodegen generate)
DERIVED="$HERE/build/xcode"
mkdir -p "$DERIVED"

# Never pipe xcodebuild straight to tail: in sh the pipeline succeeds when tail does, hiding a
# failed build and leaving an empty .app for the IPA step.
build_scheme() {
    scheme=$1
    dest=$2
    log="$DERIVED/xcodebuild-$scheme.log"
    echo "==> building $scheme (no signing)"
    if ! xcodebuild -project "$HERE/Clarus.xcodeproj" -scheme "$scheme" -configuration Release \
        -destination "$dest" -derivedDataPath "$DERIVED" \
        CODE_SIGNING_ALLOWED=NO build > "$log" 2>&1; then
        grep -E "error:|BUILD FAILED" "$log" | head -20
        tail -20 "$log"
        echo "build-xcode.sh: $scheme failed (full log: $log)" >&2
        exit 1
    fi
    tail -3 "$log"
}

if [ "$WHICH" = "mac" ] || [ "$WHICH" = "both" ]; then
    build_scheme Clarus-macOS 'generic/platform=macOS'
fi
if [ "$WHICH" = "ios" ] || [ "$WHICH" = "both" ]; then
    build_scheme Clarus-iOS 'generic/platform=iOS'
fi
echo "done"
