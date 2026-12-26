#!/bin/bash
# Installs MetalVulkan (Direct3D 12 to 3 on MetalVulkan's MoltenVK) into a Wine prefix or a CrossOver bottle, for a
# Wine that is not MetalSharp's: CrossOver (and CrossOver 27 Preview's arm64 bottles), Gcenx's Wine (Homebrew's
# wine@devel, wine-stable, wine@staging), Sikarugir and other wrappers, Whisky, or a Wine you built.
#
#   install-metalvulkan.sh --bottle NAME [--crossover APP]
#   install-metalvulkan.sh [--wine WINE] [--prefix DIR]
#   ... [--release TAG | --packages DIR] [--uninstall]
#
#   --bottle NAME     a CrossOver bottle, by name or path
#   --crossover APP   CrossOver.app or CrossOver Preview (default: the one in /Applications, ~/Applications or
#                     Spotlight that runs the bottle's kind of Wine, preferring the bottle's CrossOver version)
#   --wine WINE       the Wine: its .app (Wine Devel.app, a Sikarugir wrapper), its bin/wine, or its folder
#                     (default: $WINE, else wine on the PATH)
#   --prefix DIR      the Wine prefix (default: $WINEPREFIX; a wrapper's own prefix; else ~/.wine)
#   --release TAG     the release to download (default: the latest)
#   --packages DIR    use packages already downloaded there (.tar.zst or extracted) instead of downloading
#   --uninstall       put back what the install replaced, and remove its overrides and files
#
# Afterwards, start programs as you always do: no launcher or environment is needed. What goes where:
#
#   the prefix's system32 and syswow64: VKD3D-Proton's d3d12.dll and d3d12core.dll; DXVK's dxgi.dll, d3d11.dll,
#     d3d10core.dll, d3d9.dll, d3d8.dll and d7vk's ddraw.dll (64- and 32-bit), with native DLL overrides; the Wine's
#     own ddraw.dll as ddraw_.dll, which d7vk hands DirectDraw to; and metalvulkan.dll
#   MetalVulkan's Wine module: metalvulkan.dll (a Wine builtin) and metalvulkan.so, with MetalVulkan's MoltenVK
#     beside it. DXVK loads it as it starts, and it points the Wine's Vulkan at that MoltenVK, with ray
#     tracing on (feature level 12_2). It goes into the Wine's lib/wine, or for CrossOver into
#     ~/Library/Application Support/MetalVulkan/lib/wine, which the bottle's DllPath names, so CrossOver.app is left
#     as it is. A CrossOver whose launcher ignores DllPath (CrossOver 27 Preview) gets it in its own lib/wine instead;
#     METALVULKAN_INTO_APP=1 does that without asking the bottle's Wine.
#
# An x86_64 Wine (Rosetta 2) gets the x86_64 packages. An arm64 Wine (a CrossOver 27 arm64 bottle) gets the ARM64X
# ones: one DLL for native ARM64 programs and x86_64 ones, which that Wine runs as ARM64EC. Which it is comes from the
# prefix's own ntdll.dll.
#
# Settings: MoltenVK's (MVK_CONFIG_*), METALSHARP_MSC and METALVULKAN=0 (Wine's own Vulkan) are read from the
# prefix's Windows environment, e.g. wine reg add 'HKCU\Environment' /v METALVULKAN /d 0, or a bottle's
# environment variables in CrossOver.
set -euo pipefail

REPO="metalsharp/MetalVulkan"
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
BOTTLE=""
CX_APP=""
WINE_ARG="${WINE:-}"
PREFIX="${WINEPREFIX:-}"
TAG=""
PACKAGES=""
UNINSTALL=0

usage() { sed -n '6,18p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//'; exit "${1:-0}"; }
die() { echo "error: $*" >&2; exit 1; }
while [ $# -gt 0 ]; do
    case "$1" in
        --bottle) BOTTLE="$2"; shift 2 ;;
        --crossover) CX_APP="$2"; shift 2 ;;
        --wine) WINE_ARG="$2"; shift 2 ;;
        --prefix) PREFIX="$2"; shift 2 ;;
        --release) TAG="$2"; shift 2 ;;
        --packages) PACKAGES="$2"; shift 2 ;;
        --uninstall) UNINSTALL=1; shift ;;
        -h|--help) usage 0 ;;
        *) echo "unknown option $1" >&2; usage 1 ;;
    esac
done

# The COFF machine of a PE file: 8664 x86_64, 014c i386, aa64 arm64 (ARM64 and ARM64X)
pe_machine() { python3 -I -c 'import struct,sys
d=open(sys.argv[1],"rb").read(4096); o=struct.unpack_from("<I",d,60)[0]; print("%04x"%struct.unpack_from("<H",d,o+4)[0])' "$1"; }
prefix_arch() {   # prefix_arch <prefix>: x86_64 or arm64, from its own ntdll.dll
    case "$(pe_machine "$1/drive_c/windows/system32/ntdll.dll" 2>/dev/null || true)" in
        8664) echo x86_64 ;;
        aa64) echo arm64 ;;
        014c) die "$1 is a 32-bit prefix (win32): MetalVulkan needs a 64-bit (win64 or WoW64) one" ;;
        *) die "$1 holds no ntdll.dll in drive_c/windows/system32: it is not a Wine prefix" ;;
    esac
}
unix_dir() { [ "$1" = arm64 ] && echo aarch64-unix || echo x86_64-unix; }

# --- Which Wine, which prefix, and which kind of Wine -------------------------------------------------------------
if [ -n "$BOTTLE" ]; then
    MODE=crossover
    case "$BOTTLE" in */*) ;; *) BOTTLE="$HOME/Library/Application Support/CrossOver/Bottles/$BOTTLE" ;; esac
    [ -f "$BOTTLE/cxbottle.conf" ] || die "not a CrossOver bottle: $BOTTLE"
    PREFIX="$(cd "$BOTTLE" && pwd)"
    ARCH="$(prefix_arch "$PREFIX")"
    if [ -z "$CX_APP" ]; then
        # CrossOver and CrossOver Preview: every app that runs the bottle's kind of Wine, the one of the bottle's
        # CrossOver version first. CrossOver 27 Preview's arm64 build carries an x86_64 Wine too.
        want="$(sed -n 's/^"Version" *= *"\([0-9]*\)\..*/\1/p' "$PREFIX/cxbottle.conf" | head -1)"
        first=""
        while IFS= read -r app; do
            [ -n "$app" ] && [ -x "$app/Contents/SharedSupport/CrossOver/bin/wine" ] || continue
            [ -e "$app/Contents/SharedSupport/CrossOver/lib/wine/$(unix_dir "$ARCH")/ntdll.so" ] || continue
            version="$(defaults read "$app/Contents/Info" CFBundleShortVersionString 2>/dev/null || true)"
            [ -n "$first" ] || first="$app"
            [ -n "$want" ] && [ "${version%%.*}" = "$want" ] && { CX_APP="$app"; break; }
        done < <({ ls -d /Applications/CrossOver*.app "$HOME"/Applications/CrossOver*.app 2>/dev/null
                   mdfind "kMDItemCFBundleIdentifier == 'com.codeweavers.CrossOver*'" 2>/dev/null; } | awk '!seen[$0]++')
        CX_APP="${CX_APP:-$first}"
        [ -n "$CX_APP" ] || die "no CrossOver with an $ARCH Wine found for this bottle: pass --crossover /path/to/CrossOver.app"
        echo "using $CX_APP"
    fi
    WINE_ROOT="${CX_APP%/}/Contents/SharedSupport/CrossOver"
    [ -x "$WINE_ROOT/bin/wine" ] || die "not CrossOver: $CX_APP"
    run_wine() { "$WINE_ROOT/bin/wine" --bottle "$PREFIX" --wait-children "$@"; }
    MODULE_LIB="${METALVULKAN_HOME:-$HOME/Library/Application Support/MetalVulkan}/lib/wine"
else
    MODE=wine
    [ -n "$WINE_ARG" ] || WINE_ARG="$(command -v wine 2>/dev/null || command -v wine64 2>/dev/null || true)"
    [ -n "$WINE_ARG" ] || die "no Wine found: pass --wine (the Wine's .app, its bin/wine, or its folder)"
    WINE_ARG="${WINE_ARG%/}"
    case "$WINE_ARG" in *CrossOver*.app*) die "for CrossOver, pass --bottle NAME" ;; esac
    WRAPPER_PREFIX=""
    if [ -d "$WINE_ARG" ]; then
        WINE_ROOT=""
        for root in "$WINE_ARG" "$WINE_ARG/Contents/Resources/wine" "$WINE_ARG/Contents/SharedSupport/wine" \
                    "$WINE_ARG/Contents/Resources"; do
            [ -d "$root/lib/wine" ] && { [ -x "$root/bin/wine" ] || [ -x "$root/bin/wine64" ]; } && { WINE_ROOT="$root"; break; }
        done
        [ -n "$WINE_ROOT" ] || die "no Wine (bin/wine and lib/wine) in $WINE_ARG"
        # A Sikarugir (Wineskin, Kegworks) wrapper keeps its prefix inside it
        [ -d "$WINE_ARG/Contents/SharedSupport/prefix/drive_c" ] && WRAPPER_PREFIX="$WINE_ARG/Contents/SharedSupport/prefix"
    else
        bin="$(python3 -I -c 'import os,sys; print(os.path.realpath(sys.argv[1]))' "$WINE_ARG")"
        WINE_ROOT="$(cd "$(dirname "$bin")/.." && pwd)"
        [ -d "$WINE_ROOT/lib/wine" ] || die "no lib/wine beside $WINE_ARG"
    fi
    WINE_BIN="$WINE_ROOT/bin/wine"
    [ -x "$WINE_BIN" ] || WINE_BIN="$WINE_ROOT/bin/wine64"
    [ -n "$PREFIX" ] || PREFIX="${WRAPPER_PREFIX:-$HOME/.wine}"
    case "$WINE_ROOT" in *MetalSharp*) die "this is MetalSharp Wine, which runs MetalVulkan itself (GRAPHICS_BACKEND=vkd3d)" ;; esac
    run_wine() { WINEPREFIX="$PREFIX" "$WINE_BIN" "$@"; }
    MODULE_LIB="$WINE_ROOT/lib/wine"
    if [ ! -d "$PREFIX/drive_c/windows/system32" ]; then
        echo "creating the prefix $PREFIX"
        run_wine wineboot -i >/dev/null 2>&1 || true
    fi
    ARCH="$(prefix_arch "$PREFIX")"
fi
export WINEDEBUG=-all
WINE_LIB="$WINE_ROOT/lib/wine"
UNIX_DIR="$(unix_dir "$ARCH")"
# The Wine's own directory of 64-bit DLLs, and the packages' directories of the DLLs for this kind of Wine. The ARM64X
# DXVK package keeps its DLLs in x86_64-windows, where MetalSharp Wine's lane loads them from.
case "$ARCH" in
    x86_64) WIN_DIR=x86_64-windows; VKD3D_PKG='vkd3d-proton-*-x86_64'; VKD3D_DIR=x86_64-windows
            DXVK_PKG='dxvk-*-x86_64'; DXVK_DIR=x86_64-windows ;;
    arm64)  WIN_DIR=aarch64-windows; VKD3D_PKG='vkd3d-proton-*-arm64'; VKD3D_DIR=aarch64-windows
            DXVK_PKG='dxvk-*-arm64x'; DXVK_DIR=x86_64-windows ;;
esac
[ -e "$WINE_LIB/$UNIX_DIR/ntdll.so" ] || die "$PREFIX is a prefix of an $ARCH Wine, which $WINE_ROOT doesn't have"
[ -d "$WINE_LIB/i386-windows" ] || echo "note: this Wine has no 32-bit (i386) DLLs, so 32-bit programs are left out"
echo "$PREFIX: a prefix of an $ARCH Wine"

SYS32="$PREFIX/drive_c/windows/system32"
SYSWOW64="$PREFIX/drive_c/windows/syswow64"
HOME_DIR="$PREFIX/metalvulkan"
BACKUP="$HOME_DIR/backup"

# What each Windows directory gets
DLLS64=(d3d12 d3d12core dxgi d3d11 d3d10core d3d9 d3d8 ddraw)
DLLS32=(dxgi d3d11 d3d10core d3d9 d3d8 ddraw)
OVERRIDES=(d3d12 d3d12core dxgi d3d11 d3d10core d3d9 d3d8 ddraw)

overrides() {   # overrides add|delete
    local dll
    for dll in "${OVERRIDES[@]}"; do
        if [ "$1" = add ]; then
            run_wine reg add 'HKEY_CURRENT_USER\Software\Wine\DllOverrides' /v "$dll" /d native /f >/dev/null
        else
            run_wine reg delete 'HKEY_CURRENT_USER\Software\Wine\DllOverrides' /v "$dll" /f >/dev/null 2>&1 || true
        fi
    done
}

# CrossOver's wine script makes WINEDLLPATH from the bottle's [Wine] DllPath, or, unset, from CrossOver's own
# lib/wine/<arch>-windows. A lib/wine entry lets Wine pick metalvulkan.dll of the program's architecture and find
# metalvulkan.so in <arch>-unix beside it.
dllpath() {   # dllpath add|delete
    local conf="$PREFIX/cxbottle.conf"
    # shellcheck disable=SC2016 # CrossOver expands ${CX_ROOT}
    local default='${CX_ROOT}/lib/wine/'"$WIN_DIR"':${CX_ROOT}/lib/wine/i386-windows:${CX_ROOT}/lib/wine'
    awk -v entry="$MODULE_LIB" -v default="$default" -v op="$1" '
        function emit() { if (!done && op == "add") print "\"DllPath\" = \"" default ":" entry "\""; done = 1 }
        /^\[/ { if (wine) emit(); wine = ($0 == "[Wine]"); seen = seen || wine }
        wine && /^"DllPath"[ \t]*=/ {
            if (op == "add") {
                if (!index($0, ":" entry "\"") && !index($0, ":" entry ":")) sub(/"[ \t]*$/, ":" entry "\"")
            } else {
                gsub(":" entry, "")
                # the DllPath an install wrote where the bottle had none goes again
                if ($0 == "\"DllPath\" = \"" default "\"") { done = 1; next }
            }
            print; done = 1; next
        }
        { print }
        END { if (wine) emit(); else if (!seen && op == "add") { print ""; print "[Wine]"; emit() } }
    ' "$conf" > "$conf.metalvulkan"
    # a [Wine] section left empty goes too, with the blank line before it
    awk '
        /^\[/ { flush(); if ($0 == "[Wine]") { held = $0; next } }
        held != "" && /^[ \t]*$/ { blanks++; next }
        held != "" { flush() }
        /^[ \t]*$/ { pending++; next }
        { while (pending) { print ""; pending-- } print }
        function flush() {
            if (held != "") { while (pending) { print ""; pending-- } print held; while (blanks) { print ""; blanks-- } held = "" }
        }
        END { if (held == "") while (pending) { print ""; pending-- } }
    ' "$conf.metalvulkan" > "$conf.metalvulkan2"
    mv "$conf.metalvulkan2" "$conf"
    rm -f "$conf.metalvulkan"
}

if [ "$UNINSTALL" = 1 ]; then
    [ -d "$HOME_DIR" ] || die "MetalVulkan is not installed in $PREFIX"
    for dll in "${DLLS64[@]}" metalvulkan ddraw_; do
        if [ -f "$BACKUP/system32/$dll.dll" ]; then mv -f "$BACKUP/system32/$dll.dll" "$SYS32/$dll.dll"; else rm -f "$SYS32/$dll.dll"; fi
    done
    for dll in "${DLLS32[@]}" metalvulkan ddraw_; do
        [ -d "$SYSWOW64" ] || break
        if [ -f "$BACKUP/syswow64/$dll.dll" ]; then mv -f "$BACKUP/syswow64/$dll.dll" "$SYSWOW64/$dll.dll"; else rm -f "$SYSWOW64/$dll.dll"; fi
    done
    overrides delete
    [ "$MODE" = crossover ] && dllpath delete
    run_wine wineboot -u >/dev/null 2>&1 || true   # puts Wine's builtin DLLs back where none were kept
    in_app="$(cat "$HOME_DIR/into-app" 2>/dev/null || true)"
    rm -rf "$HOME_DIR"
    echo "removed MetalVulkan from $PREFIX"
    echo "MetalVulkan's Wine module stays in ${in_app:-$MODULE_LIB} for other prefixes (it does nothing where"
    echo "MetalVulkan isn't installed); delete metalvulkan.dll, metalvulkan.so and metalvulkan/ there to remove it."
    exit 0
fi

# --- The packages: beside this script, in --packages, or downloaded ----------------------------------------------
WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT
# Released together, the packages are extracted side by side, with this script in metalvulkan-wine-<tag>/
for d in "$SCRIPT_DIR"/../$VKD3D_PKG; do
    [ -z "$PACKAGES" ] && [ -d "$d" ] && PACKAGES="$(cd "$SCRIPT_DIR/.." && pwd)"
done
if [ -z "$PACKAGES" ]; then
    command -v curl >/dev/null || die "curl is needed to download the release"
    if [ -z "$TAG" ]; then
        TAG="$(curl -fsSL "https://api.github.com/repos/$REPO/releases/latest" | sed -n 's/.*"tag_name": *"\([^"]*\)".*/\1/p' | head -1)"
        [ -n "$TAG" ] || die "can't find the latest release of $REPO"
    fi
    PACKAGES="$WORK/download"
    mkdir -p "$PACKAGES"
    for name in "${VKD3D_PKG/\*/$TAG}" "${DXVK_PKG/\*/$TAG}" "dxvk-$TAG-i386" "moltenvk-$TAG-universal" \
                "metalvulkan-wine-$TAG"; do
        echo "downloading $name.tar.zst"
        curl -fL --progress-bar -o "$PACKAGES/$name.tar.zst" \
            "https://github.com/$REPO/releases/download/$TAG/$name.tar.zst" || die "can't download $name.tar.zst"
    done
fi
[ -d "$PACKAGES" ] || die "no such directory: $PACKAGES"
untar_zst() {   # untar_zst <.tar.zst> <dir>
    # macOS's tar has no zstd of its own: it runs zstd and stops reading at the archive's end, so zstd can fail
    # writing the padding after it. Decompressing to a file first avoids that.
    command -v zstd >/dev/null || die "zstd is needed to extract $(basename "$1"): brew install zstd"
    zstd -dqf "$1" -o "$WORK/package.tar" || die "can't decompress $1"
    tar -xf "$WORK/package.tar" -C "$2" || die "can't extract $1"
    rm -f "$WORK/package.tar"
}
mkdir -p "$WORK/unpacked"
for f in "$PACKAGES"/*.tar.zst; do [ ! -e "$f" ] || untar_zst "$f" "$WORK/unpacked"; done
pkg() {   # pkg <name glob> <file in it>: the package directory, extracted or from its .tar.zst
    local d
    for d in "$PACKAGES"/$1 "$WORK/unpacked"/$1; do [ -e "$d/$2" ] && { echo "$d"; return 0; }; done
    echo "no $1 package (with $2) in $PACKAGES" >&2
    return 1
}
VKD3D="$(pkg "$VKD3D_PKG" "$VKD3D_DIR/d3d12core.dll")" || exit 1
DXVK64="$(pkg "$DXVK_PKG" "$DXVK_DIR/dxgi.dll")" || exit 1
DXVK32="$(pkg 'dxvk-*-i386' i386-windows/dxgi.dll)" || exit 1
MVK="$(pkg 'moltenvk-*-universal' libMoltenVK.dylib)" || exit 1
MODULE="$(pkg 'metalvulkan-wine-*' "lib/wine/$UNIX_DIR/metalvulkan.so")" || exit 1
[ -f "$MODULE/lib/wine/$WIN_DIR/metalvulkan.dll" ] || die "$MODULE has no $WIN_DIR/metalvulkan.dll"
for root in "$VKD3D" "$DXVK64" "$DXVK32" "$MVK" "$MODULE"; do
    [ -f "$root/SHA256SUMS" ] || die "$root has no SHA256SUMS"
    (cd "$root" && shasum -a 256 -c --quiet SHA256SUMS) || die "checksums of $root don't match"
done

# --- MetalVulkan's Wine module and MoltenVK ----------------------------------------------------------------------
install_module() {   # install_module <lib/wine directory>
    local lib="$1" f
    mkdir -p "$lib/$WIN_DIR" "$lib/i386-windows" "$lib/$UNIX_DIR/metalvulkan" &&
    cp -f "$MODULE/lib/wine/$WIN_DIR/metalvulkan.dll" "$lib/$WIN_DIR/" &&
    cp -f "$MODULE/lib/wine/i386-windows/metalvulkan.dll" "$lib/i386-windows/" &&
    cp -f "$MODULE/lib/wine/$UNIX_DIR/metalvulkan.so" "$lib/$UNIX_DIR/" &&
    cp -f "$MVK/libMoltenVK.dylib" "$MVK/MoltenVK_icd.json" "$lib/$UNIX_DIR/metalvulkan/" || return 1
    for f in libmetalirconverter.dylib libdxbcconverter.dylib; do
        [ ! -f "$MVK/$f" ] || cp -f "$MVK/$f" "$lib/$UNIX_DIR/metalvulkan/" || return 1
    done
    # A library a release signed keeps its signature; others are signed ad hoc, which Wine's loader accepts.
    for f in "$lib/$UNIX_DIR/metalvulkan.so" "$lib/$UNIX_DIR/metalvulkan"/*.dylib; do
        codesign --verify "$f" 2>/dev/null || codesign -f -s - "$f" 2>/dev/null || { echo "can't sign $f"; return 1; }
    done
}
app_management() {
    echo "If macOS said \"Operation not permitted\", allow your terminal under System Settings > Privacy & Security >"
    echo "App Management, then run this again."
}
install_module "$MODULE_LIB" 2>"$WORK/err" || { cat "$WORK/err" >&2; app_management >&2; die "can't write into $MODULE_LIB"; }
echo "installed MetalVulkan's Wine module and MoltenVK into $MODULE_LIB"

# --- The prefix -----------------------------------------------------------------------------------------------------
# A reinstall keeps the first install's backups: what the prefix had before MetalVulkan, which may be nothing
REINSTALL=0
[ -f "$HOME_DIR/README" ] && REINSTALL=1
mkdir -p "$BACKUP/system32" "$BACKUP/syswow64"
put() {   # put <source> <windows dir> <backup dir>
    local name; name="$(basename "$1")"
    [ -f "$1" ] || die "$1 is missing"
    if [ "$REINSTALL" = 0 ] && [ -f "$2/$name" ] && [ ! -f "$3/$name" ]; then cp -p "$2/$name" "$3/$name"; fi
    cp -f "$1" "$2/$name"
}
for dll in "${DLLS64[@]}"; do
    case "$dll" in d3d12|d3d12core) src="$VKD3D/$VKD3D_DIR" ;; *) src="$DXVK64/$DXVK_DIR" ;; esac
    put "$src/$dll.dll" "$SYS32" "$BACKUP/system32"
done
# d7vk hands DirectDraw to the Wine's own ddraw, which it loads as ddraw_.dll
put_wine_ddraw() {   # put_wine_ddraw <wine dir> <windows dir> <backup dir>
    [ -f "$WINE_LIB/$1/ddraw.dll" ] || die "no $1/ddraw.dll in $WINE_LIB"
    cp -f "$WINE_LIB/$1/ddraw.dll" "$WORK/ddraw_.dll"
    put "$WORK/ddraw_.dll" "$2" "$3"
}
put_wine_ddraw "$WIN_DIR" "$SYS32" "$BACKUP/system32"
# The module's DLL is in the prefix too: CrossOver's loader finds a builtin through DllPath only for a DLL it has
# found in the bottle.
put "$MODULE/lib/wine/$WIN_DIR/metalvulkan.dll" "$SYS32" "$BACKUP/system32"
if [ -d "$SYSWOW64" ] && [ -d "$WINE_LIB/i386-windows" ]; then
    for dll in "${DLLS32[@]}"; do put "$DXVK32/i386-windows/$dll.dll" "$SYSWOW64" "$BACKUP/syswow64"; done
    put_wine_ddraw i386-windows "$SYSWOW64" "$BACKUP/syswow64"
    put "$MODULE/lib/wine/i386-windows/metalvulkan.dll" "$SYSWOW64" "$BACKUP/syswow64"
fi
overrides add
cat > "$HOME_DIR/README" <<EOF
MetalVulkan $(cat "$MODULE/VERSION" 2>/dev/null || echo "${TAG:-}") ($ARCH) is installed in this prefix.
The Wine: $WINE_ROOT
MetalVulkan's Wine module and MoltenVK: $MODULE_LIB
Replaced DLLs: backup/ (put back by install-metalvulkan.sh --uninstall)
EOF

# --- CrossOver: the bottle's DllPath, or CrossOver's own lib/wine ---------------------------------------------------
if [ "$MODE" = crossover ]; then
    dllpath add
    into_app="${METALVULKAN_INTO_APP:-}"
    if [ -z "$into_app" ]; then
        # The launcher hands Wine its DLL directories as WINEDLLPATH (unix paths), which Wine lists again as
        # WINEDLLDIR<n> (DOS paths, the home folder being a drive of its own). Some CrossOver launchers (CrossOver 27
        # Preview) ignore the bottle's DllPath and give CrossOver's own directories only.
        # shellcheck disable=SC1003 # tr gets a backslash
        dirs="$(run_wine cmd /c set WINEDLL 2>/dev/null | tr -d '\r' | tr '\\' '/' | grep -i '^WINEDLL\(PATH\|DIR[0-9]*\)=' || true)"
        if [ -z "$dirs" ]; then
            echo "Could not ask the bottle's Wine for its DLL directories. If games say \"metalvulkan.so is not loaded\""
            echo "or run on CrossOver's own Direct3D, run this again with METALVULKAN_INTO_APP=1."
        elif printf '%s\n' "$dirs" | grep -qiF -e "$MODULE_LIB" -e ":${MODULE_LIB#"$HOME"}"; then
            echo "CrossOver's Wine finds the module in $MODULE_LIB"
        else
            echo "This CrossOver ignores the bottle's [Wine] DllPath, so the module goes into CrossOver itself."
            into_app=1
        fi
    fi
    if [ "$into_app" = 1 ]; then
        if install_module "$WINE_LIB" 2>"$WORK/err"; then
            echo "$WINE_LIB" > "$HOME_DIR/into-app"
            echo "installed MetalVulkan's Wine module and MoltenVK into $WINE_LIB"
            echo "This changes the CrossOver app: updating CrossOver removes the module, so run this again after an update."
        else
            cat "$WORK/err" >&2
            app_management >&2
            echo "Or copy these by hand:" >&2
            echo "  $MODULE_LIB/$WIN_DIR/metalvulkan.dll -> $WINE_LIB/$WIN_DIR/" >&2
            echo "  $MODULE_LIB/i386-windows/metalvulkan.dll -> $WINE_LIB/i386-windows/" >&2
            echo "  $MODULE_LIB/$UNIX_DIR/metalvulkan.so and metalvulkan/ -> $WINE_LIB/$UNIX_DIR/" >&2
            die "can't write into $WINE_LIB"
        fi
    fi
fi

echo "installed MetalVulkan ($ARCH) into $PREFIX"
if [ "$MODE" = crossover ]; then
    echo "run programs from CrossOver as usual"
else
    echo "run programs as usual, e.g. WINEPREFIX=\"$PREFIX\" \"$WINE_BIN\" program.exe"
fi
