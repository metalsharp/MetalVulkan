#!/bin/bash
# Checks metalvulkan.so (shim/unix) without a Wine: whether a process's Vulkan runs on MetalVulkan's MoltenVK, both when
# the module is loaded before Wine opens Vulkan and after. A small library stands in for Wine's win32u.so (win32u.c).
#   tests/shim/run.sh [out-dir]
# MVK         dir with MetalVulkan's libMoltenVK.dylib (default: artifacts/mvk-new)
# WINE_MVK    dir with the libMoltenVK.dylib that stands in for the Wine's own (default: a copy of MVK's)
# VK_HEADERS  the Vulkan headers (default: MoltenVK's own)
# ARCHS       default: arm64. x86_64 runs under Rosetta 2
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
WS="$(cd "$HERE/../.." && pwd)"
OUT="${1:-$WS/artifacts/build/shim-tests}"
MVK="${MVK:-$WS/artifacts/mvk-new}"
WINE_MVK="${WINE_MVK:-$MVK}"
HEADERS="${VK_HEADERS:-$WS/sources/MoltenVK/External/Vulkan-Headers/include}"
rm -rf "$OUT/wine" "$OUT/module"
mkdir -p "$OUT/wine" "$OUT/module/metalvulkan"
OUT="$(cd "$OUT" && pwd -P)"
cp "$WINE_MVK/libMoltenVK.dylib" "$OUT/wine/"
cp "$WINE_MVK/libMoltenVK.dylib" "$OUT/wine/libvulkan.1.dylib"
cp "$MVK/libMoltenVK.dylib" "$OUT/module/metalvulkan/"
cp "$WS/MoltenVK_icd.json" "$OUT/module/metalvulkan/"
failed=0
for arch in ${ARCHS:-arm64}; do
    flags=(-arch "$arch" -O1 -g -Wall -I"$HEADERS")
    clang "${flags[@]}" -dynamiclib -install_name @rpath/win32u.so -o "$OUT/win32u.so" "$HERE/win32u.c"
    clang "${flags[@]}" -dynamiclib -fvisibility=hidden -o "$OUT/module/metalvulkan.so" "$WS/shim/unix/metalvulkan_unix.c"
    clang "${flags[@]}" -o "$OUT/openorder" "$HERE/openorder.c" "$OUT/win32u.so" -Wl,-rpath,"$OUT"
    for name in first late loaded older-wine loader; do
        wine="$OUT/wine/libMoltenVK.dylib"
        [ "$name" = loader ] && wine="$OUT/wine/libvulkan.1.dylib"
        rc=0
        # The test's own Vulkan settings only: the module sets them
        out="$(env -u VK_DRIVER_FILES -u VK_ICD_FILENAMES -u CX_LIBVULKAN -u METALVULKAN MVK_CONFIG_LOG_LEVEL=1 \
            "$OUT/openorder" "$name" "$OUT/module/metalvulkan.so" "$wine" "$OUT/module/metalvulkan/libMoltenVK.dylib" 2>"$OUT/$name.log")" || rc=$?
        printf '%s\n' "$out" | sed "s|$OUT/||g; s/^/$arch /"
        [ $rc = 0 ] || { echo "$arch FAIL $name (exit $rc), stderr in $OUT/$name.log"; failed=1; }
    done
done
exit $failed
