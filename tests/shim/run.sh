#!/bin/bash
# Checks metalvulkan.so, the unix side of MetalVulkan's Wine module, without a Wine: what it sets for each graphics
# backend, and the Vulkan that CrossOver's and WineCX's win32u gets from it. Needs a Mac with an Apple GPU, and
# Rosetta 2 for the x86_64 one. (tests/install/run.sh checks an install in a real Wine.)
#   tests/shim/run.sh [out-dir]      MVK=<dir with a universal libMoltenVK.dylib> (default artifacts/mvk-new)
#                                    VK_HEADERS=<Vulkan headers> (default: MoltenVK's own, as tests/vk/build.sh)
#                                    ARCHS="arm64 x86_64"
set -u
HERE="$(cd "$(dirname "$0")" && pwd)"
WS="$(cd "$HERE/../.." && pwd)"
OUT="${1:-$WS/artifacts/build/shim-tests}"
MVK="${MVK:-$WS/artifacts/mvk-new}"
HEADERS="${VK_HEADERS:-$WS/sources/MoltenVK/External/Vulkan-Headers/include}"
unset VK_DRIVER_FILES VK_ICD_FILENAMES CX_LIBVULKAN CX_ACTIVE_GRAPHICS_BACKEND METALVULKAN METALVULKAN_CX_GRAPHICS_BACKEND
export MVK_CONFIG_LOG_LEVEL=1
failed=0

run() {    # run <name> <command...>: prints the output of a failed run only
    local name="$1" out rc; shift
    out="$("$@" 2>&1)"; rc=$?
    if [ $rc -eq 0 ]; then echo "PASS $name"; else echo "FAIL $name (exit $rc)"; printf '%s\n' "$out" | sed 's/^/     /'; failed=1; fi
}

for arch in ${ARCHS:-arm64 x86_64}; do
    dir="$OUT/$arch"
    rm -rf "$dir"
    mkdir -p "$dir/good/metalvulkan" "$dir/broken/metalvulkan"
    clang -arch "$arch" -O1 -Wall -I"$HEADERS" "$HERE/winevulkan.c" -o "$dir/winevulkan" || exit 2
    for lib in good broken; do    # as scripts/build-shim.sh builds it
        clang -arch "$arch" -O2 -Wall -mmacosx-version-min=11.0 -dynamiclib -fvisibility=hidden \
            -install_name @rpath/metalvulkan.so "$WS"/shim/unix/*.c -o "$dir/$lib/metalvulkan.so" || exit 2
    done
    cp "$MVK/libMoltenVK.dylib" "$MVK/MoltenVK_icd.json" "$dir/good/metalvulkan/" || exit 2
    cp "$MVK/MoltenVK_icd.json" "$dir/broken/metalvulkan/" && echo "no library" > "$dir/broken/metalvulkan/libMoltenVK.dylib"
    run "$arch backend unset (WineCX)"  "$dir/winevulkan" "$dir/good/metalvulkan.so"
    run "$arch backend d3dmetal"        env CX_ACTIVE_GRAPHICS_BACKEND=d3dmetal "$dir/winevulkan" "$dir/good/metalvulkan.so"
    run "$arch backend wined3d"         env CX_ACTIVE_GRAPHICS_BACKEND=wined3d "$dir/winevulkan" "$dir/good/metalvulkan.so"
    run "$arch no usable MoltenVK"      "$dir/winevulkan" "$dir/broken/metalvulkan.so" broken
done
exit $failed
