#!/bin/bash
# Build MetalSharp's MoltenVK for iOS (arm64 devices) from sources/MoltenVK: the iOS core.
#   scripts/build-moltenvk-ios.sh [--externals]
# --externals builds SPIRV-Cross and SPIRV-Tools for iOS first (once, and after changing External/SPIRV-Cross); the
# macOS libraries stay where they were built (scripts/moltenvk-ext-xcframeworks.sh). Needs an Xcode with the iOS SDK (DEVELOPER_DIR).
# Output: artifacts/mvk-ios/MoltenVK.xcframework (static) and the dynamic framework beside it.
#
# What the iOS core is: the same Vulkan on Metal, built from the same sources. What it leaves out is what iOS has
# not got: Metal's private API (an App Store rule), and the Metal Shader Converter route for DXIL, whose library
# Apple ships for macOS only. SPIR-V goes through SPIRV-Cross, as on the Mac.
set -e
WS="$(cd "$(dirname "$0")/.." && pwd)"
SRC="$WS/sources/MoltenVK"
DD="${TMPDIR:-/tmp}/metalsharp-moltenvk-ios-dd"
OUT="$WS/artifacts/mvk-ios"
cd "$SRC"

if [ "$1" = "--externals" ]; then
    xcodebuild -project ExternalDependencies.xcodeproj -scheme ExternalDependencies-iOS \
        -destination "generic/platform=iOS" -configuration Release \
        -enableAddressSanitizer NO -enableThreadSanitizer NO -enableUndefinedBehaviorSanitizer NO \
        -derivedDataPath "$DD-ext" build
    PROJECT_DIR="." CONFIGURATION=Release SKIP_PACKAGING="" bash -c '
        . ./Scripts/create_ext_lib_xcframeworks.sh
        . ./Scripts/package_ext_libs_finish.sh'
fi
"$WS/scripts/moltenvk-ext-xcframeworks.sh" ios	# this platform's SPIRV-Cross and SPIRV-Tools, whichever was built last

CACHE_KEY=$("$WS/scripts/moltenvk-cache-key.sh" "$SRC")
xcodebuild build -project MoltenVKPackaging.xcodeproj -scheme "MoltenVK Package (iOS only)" \
    -destination "generic/platform=iOS" -configuration Release IPHONEOS_DEPLOYMENT_TARGET=17.0 \
    GCC_PREPROCESSOR_DEFINITIONS="\$(inherited) MVK_PIPELINE_CACHE_SOURCES_HASH=0x${CACHE_KEY}ULL" \
    -derivedDataPath "$DD" $MVK_XCODEBUILD_FLAGS
mkdir -p "$OUT"
rsync -a --delete Package/Release/MoltenVK/static/MoltenVK.xcframework "$OUT/"
if [ -d Package/Release/MoltenVK/dynamic/MoltenVK.xcframework ]; then
    mkdir -p "$OUT/dynamic"
    rsync -a --delete Package/Release/MoltenVK/dynamic/MoltenVK.xcframework "$OUT/dynamic/"
fi
find "$OUT" -name 'libMoltenVK.a' -o -name 'MoltenVK' -type f | while read -r lib; do
    printf '%s  ' "$(lipo -archs "$lib" 2>/dev/null)"; shasum -a 256 "$lib"
done
