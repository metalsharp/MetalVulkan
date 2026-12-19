#!/bin/bash
# Build MetalSharp's MoltenVK for iOS (arm64 devices) from sources/MoltenVK: the iOS core.
#   scripts/build-moltenvk-ios.sh [--simulator] [--externals]
# --simulator builds for the iOS Simulator on Apple silicon instead, into artifacts/mvk-ios-sim: the build to try
# an app with before it goes on a device.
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
DEST="generic/platform=iOS"
EXT=ios
if [ "$1" = "--simulator" ]; then
    shift
    DD="$DD-sim"
    OUT="$WS/artifacts/mvk-ios-sim"
    DEST="generic/platform=iOS Simulator"
    EXT=iossim
fi
cd "$SRC"

if [ "$1" = "--externals" ]; then
    xcodebuild -project ExternalDependencies.xcodeproj -scheme ExternalDependencies-iOS \
        -destination "$DEST" -configuration Release ARCHS=arm64 ONLY_ACTIVE_ARCH=NO \
        -enableAddressSanitizer NO -enableThreadSanitizer NO -enableUndefinedBehaviorSanitizer NO \
        -derivedDataPath "$DD-ext" build
    PROJECT_DIR="." CONFIGURATION=Release SKIP_PACKAGING="" bash -c '
        . ./Scripts/create_ext_lib_xcframeworks.sh
        . ./Scripts/package_ext_libs_finish.sh'
fi
FX=()
if [ "$EXT" = iossim ]; then
    # The Simulator has no MetalFX. MoltenVK links it weakly and asks each of its classes whether the device is
    # supported, so all it needs here is the device SDK's headers and a name to link against: in the Simulator the
    # classes are nil, and the upscalers are reported as not there.
    mkdir -p "$DD-fx/MetalFX.framework"
    SDKFX="$(xcrun -sdk iphoneos --show-sdk-path)/System/Library/Frameworks/MetalFX.framework"
    ln -sfn "$SDKFX/Headers" "$DD-fx/MetalFX.framework/Headers"
    ln -sfn "$SDKFX/Modules" "$DD-fx/MetalFX.framework/Modules"
    cat > "$DD-fx/MetalFX.framework/MetalFX.tbd" <<'TBD'
--- !tapi-tbd
tbd-version:     4
targets:         [ arm64-ios-simulator ]
install-name:    '/System/Library/Frameworks/MetalFX.framework/MetalFX'
exports:
  - targets:         [ arm64-ios-simulator ]
    objc-classes:    [ MTLFXSpatialScalerDescriptor, MTLFXTemporalScalerDescriptor,
                       MTLFXTemporalDenoisedScalerDescriptor, MTLFXFrameInterpolatorDescriptor ]
...
TBD
    # MetalFX's headers name two Metal 4 protocols, which the Simulator's Metal has not got.
    printf '#ifdef __OBJC__\n@protocol MTL4Compiler;\n@protocol MTL4CommandBuffer;\n#endif\n' > "$DD-fx/metal4-names.h"
    FX=("FRAMEWORK_SEARCH_PATHS=\$(inherited) $DD-fx" "OTHER_CFLAGS=\$(inherited) -include $DD-fx/metal4-names.h")
fi
"$WS/scripts/moltenvk-ext-xcframeworks.sh" $EXT	# this platform's SPIRV-Cross and SPIRV-Tools, whichever was built last

CACHE_KEY=$("$WS/scripts/moltenvk-cache-key.sh" "$SRC")
xcodebuild build -project MoltenVKPackaging.xcodeproj -scheme "MoltenVK Package (iOS only)" \
    -destination "$DEST" -configuration Release ARCHS=arm64 ONLY_ACTIVE_ARCH=NO IPHONEOS_DEPLOYMENT_TARGET=17.0 \
    GCC_PREPROCESSOR_DEFINITIONS="\$(inherited) MVK_PIPELINE_CACHE_SOURCES_HASH=0x${CACHE_KEY}ULL" \
    "${FX[@]}" -derivedDataPath "$DD" $MVK_XCODEBUILD_FLAGS
mkdir -p "$OUT"
rsync -a --delete Package/Release/MoltenVK/static/MoltenVK.xcframework "$OUT/"
if [ -d Package/Release/MoltenVK/dynamic/MoltenVK.xcframework ]; then
    mkdir -p "$OUT/dynamic"
    rsync -a --delete Package/Release/MoltenVK/dynamic/MoltenVK.xcframework "$OUT/dynamic/"
fi
find "$OUT" -name 'libMoltenVK.a' -o -name 'MoltenVK' -type f | while read -r lib; do
    printf '%s  ' "$(lipo -archs "$lib" 2>/dev/null)"; shasum -a 256 "$lib"
done
