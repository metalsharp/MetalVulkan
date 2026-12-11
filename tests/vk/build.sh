#!/bin/bash
# Build the native MoltenVK GPU tests.
#   tests/vk/build.sh <out-dir>
# VK_HEADERS overrides the Vulkan headers (default: MoltenVK's own, from scripts/build-moltenvk.sh --externals).
# Run one with the MoltenVK under test:
#   DYLD_LIBRARY_PATH=<dir with libMoltenVK.dylib> <out-dir>/robust <out-dir>/robust.spv
set -e
HERE="$(cd "$(dirname "$0")" && pwd)"
WS="$(cd "$HERE/../.." && pwd)"
OUT="${1:?usage: build.sh <out-dir>}"
MVK="${MVK:-$WS/artifacts/mvk-new}"
HEADERS="${VK_HEADERS:-$WS/sources/MoltenVK/External/Vulkan-Headers/include}"
mkdir -p "$OUT"
for src in "$HERE"/*.c; do
    name="$(basename "$src" .c)"
    # A test may name more to link with on a "// LDFLAGS:" line.
    ldflags="$(sed -n 's|^// LDFLAGS: *||p' "$src" | head -1)"
    clang -O1 -g -I"$HEADERS" "$src" -L"$MVK" -lMoltenVK -Wl,-rpath,"$MVK" $ldflags -o "$OUT/$name"
done
for shader in "$HERE"/*.comp "$HERE"/*.vert "$HERE"/*.geom "$HERE"/*.tesc "$HERE"/*.tese "$HERE"/*.task "$HERE"/*.mesh "$HERE"/*.frag \
              "$HERE"/*.rgen "$HERE"/*.rchit "$HERE"/*.rahit "$HERE"/*.rmiss "$HERE"/*.rint "$HERE"/*.rcall; do
    [ -e "$shader" ] || continue
    glslangValidator -V --target-env vulkan1.3 "$shader" -o "$OUT/$(basename "$shader" | tr . _).spv" >/dev/null
done
for shader in "$HERE"/*.spvasm; do
    [ -e "$shader" ] || continue
    # A spirv-as older than a shader's extension can't assemble it; the test then checks what it can without it.
    spirv-as --target-env vulkan1.3 "$shader" -o "$OUT/$(basename "$shader" | tr . _).spv" 2>/dev/null ||
        echo "skipped $(basename "$shader"): this spirv-as can't assemble it" >&2
done
ls "$OUT"
