#!/bin/bash
# Builds MetalVulkan's Wine module (shim/): metalvulkan.dll for x86_64 and i386, and metalvulkan.so for x86_64 and
# arm64 Wines. It lets Wines other than MetalSharp's (CrossOver, Gcenx's, Sikarugir, Whisky) run MetalVulkan's
# Direct3D on MetalVulkan's MoltenVK without a launcher: see shim/unix/metalvulkan_unix.c.
#
#   scripts/build-shim.sh [OUTDIR]     (default: artifacts/build/metalvulkan-shim)
#
# OUTDIR gets metalvulkan.dll in x86_64-windows/, i386-windows/ and aarch64-windows/ (ARM64X: native ARM64 programs and
# x86_64 ones, which an arm64 Wine runs as ARM64EC, such as CrossOver 27's arm64 bottles), and metalvulkan.so in
# x86_64-unix/ and aarch64-unix/, laid out as Wine's lib/wine. The DLLs carry Wine's builtin marker, which makes Wine
# load their unix library.
set -euo pipefail
WS="$(cd "$(dirname "$0")/.." && pwd)"
OUT="${1:-$WS/artifacts/build/metalvulkan-shim}"
LLVM_MINGW="${LLVM_MINGW:-$WS/toolchain/llvm-mingw}"
SRC="$WS/shim"

mkdir -p "$OUT"/{x86_64-windows,i386-windows,aarch64-windows,x86_64-unix,aarch64-unix}
for target in x86_64:x86_64-windows i686:i386-windows; do
    "$LLVM_MINGW/bin/${target%%:*}-w64-mingw32-clang" -O2 -Wall -shared -municode -o "$OUT/${target##*:}/metalvulkan.dll" \
        "$SRC/pe/metalvulkan.c" "$SRC/pe/metalvulkan.def" -lntdll -Wl,--kill-at
done
"$LLVM_MINGW/bin/arm64ec-w64-mingw32-clang" -marm64x -O2 -Wall -shared -municode \
    -o "$OUT/aarch64-windows/metalvulkan.dll" "$SRC/pe/metalvulkan.c" "$SRC/pe/metalvulkan.def" -lntdll
# Wine loads metalvulkan.so for a builtin metalvulkan.dll only: the marker at offset 64 that winebuild --builtin writes
python3 -I - "$OUT"/{x86_64,i386,aarch64}-windows/metalvulkan.dll <<'PY'
import sys
for path in sys.argv[1:]:
    with open(path, "r+b") as f:
        f.seek(64)
        f.write(b"Wine builtin DLL".ljust(32, b"\0"))
PY
for arch in x86_64:x86_64-unix arm64:aarch64-unix; do
    /usr/bin/clang -O2 -Wall -arch "${arch%%:*}" -mmacosx-version-min=11.0 -dynamiclib -fvisibility=hidden \
        -install_name @rpath/metalvulkan.so -o "$OUT/${arch##*:}/metalvulkan.so" "$SRC"/unix/{metalvulkan_unix,wine_vulkan}.c
    codesign -f -s "${METALVULKAN_SIGN_IDENTITY:--}" "$OUT/${arch##*:}/metalvulkan.so" 2>/dev/null
done
echo "built MetalVulkan's Wine module into $OUT"
