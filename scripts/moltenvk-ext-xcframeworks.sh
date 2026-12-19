#!/bin/bash
# Puts MoltenVK's external libraries (SPIRV-Cross, SPIRV-Tools) for one platform where MoltenVK links them:
#   scripts/moltenvk-ext-xcframeworks.sh macos|ios|iossim
# The libraries are those built by scripts/build-moltenvk.sh --externals (macOS) and
# scripts/build-moltenvk-ios.sh --externals (iOS), which stay in Xcode's derived data. MoltenVK's own packaging keeps
# only the platform built last, which leaves the other platform's next build without its libraries, so each build
# script calls this for its platform first. (If a build still says "no library for this platform was found", Xcode
# has kept the plan of a build that failed that way: delete Build/Intermediates.noindex/XCBuildData in its derived data.)
set -e
WS="$(cd "$(dirname "$0")/.." && pwd)"
DEST="$WS/sources/MoltenVK/External/build/Release"
T="${TMPDIR:-/tmp}"
case "$1" in
    macos) dir="$T/metalsharp-moltenvk-dd-ext/Build/Products/Release" ;;
    ios) dir="$T/metalsharp-moltenvk-ios-dd-ext/Build/Products/Release-iphoneos" ;;
    iossim) dir="$T/metalsharp-moltenvk-ios-dd-sim-ext/Build/Products/Release-iphonesimulator" ;;
    *) echo "usage: $0 macos|ios|iossim"; exit 1 ;;
esac
mkdir -p "$DEST"
for lib in SPIRVCross SPIRVTools; do
    if [ ! -f "$dir/lib$lib.a" ]; then
        # Not built by these scripts on this machine: what is there stays (a first build needs --externals).
        echo "no $1 lib$lib.a in $dir; leaving $DEST/$lib.xcframework as it is"
        continue
    fi
    rm -rf "$DEST/$lib.xcframework"
    xcodebuild -quiet -create-xcframework -output "$DEST/$lib.xcframework" -library "$dir/lib$lib.a" >/dev/null
done
ln -sfn Release "$WS/sources/MoltenVK/External/build/Latest"
