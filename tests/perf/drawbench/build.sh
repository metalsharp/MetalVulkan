#!/bin/bash
# Build the draw cost benchmark against the MoltenVK under test.
#   tests/perf/drawbench/build.sh <out-dir>
# Run it:  DYLD_LIBRARY_PATH=<dir with libMoltenVK.dylib> <out-dir>/drawbench <out-dir> [draws] [frames]
set -e
HERE="$(cd "$(dirname "$0")" && pwd)"
WS="$(cd "$HERE/../../.." && pwd)"
OUT="${1:?usage: build.sh <out-dir>}"
MVK="${MVK:-$WS/artifacts/mvk-new}"
HEADERS="${VK_HEADERS:-$WS/sources/MoltenVK/External/Vulkan-Headers/include}"
mkdir -p "$OUT"
clang -O2 -g -I"$HEADERS" "$HERE/drawbench.c" -L"$MVK" -lMoltenVK -Wl,-rpath,"$MVK" -o "$OUT/drawbench"
for stage in vert frag; do
    glslangValidator -V --target-env vulkan1.3 "$HERE/drawbench.$stage" -o "$OUT/drawbench_$stage.spv" >/dev/null
done
ls "$OUT"/drawbench*
