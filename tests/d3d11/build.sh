#!/bin/bash
# Build the D3D11 functional tests for x86_64. Put DXVK's d3d11.dll and dxgi.dll and, for the NVAPI test, nvapi64.dll
# beside the program and run it with WINEDLLOVERRIDES="d3d11,dxgi,nvapi64=n" and, for that test, DXVK_CONFIG="dxgi.customVendorId = 10de".
# The staged nvapi64.dll carries Wine's builtin marker, which "n" passes over: take the one in ngx-x86_64-build.
#   LLVM_MINGW=<llvm-mingw> tests/d3d11/build.sh <out-dir>
set -e
HERE="$(cd "$(dirname "$0")" && pwd)"
OUT="${1:?usage: build.sh <out-dir>}"
LLVM_MINGW=${LLVM_MINGW:?set LLVM_MINGW to an llvm-mingw toolchain}
mkdir -p "$OUT"
"$LLVM_MINGW/bin/x86_64-w64-mingw32-clang++" -O1 -g -std=c++17 -Wno-missing-field-initializers "$HERE/d3d11test.cpp" \
    -o "$OUT/d3d11test.exe" -ld3d11 -ldxgi -ld3dcompiler_47 -ldxguid -luuid -static
