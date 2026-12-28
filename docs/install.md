# Installing into a Wine prefix

## CrossOver, Gcenx's Wine, Sikarugir, Whisky and other Wines

MetalSharp Wine runs MetalVulkan by itself. Any other Wine gets it from `install-metalvulkan.sh`, which
installs Direct3D 12 down to 3 (DirectDraw) into a Wine prefix or a CrossOver bottle. After that, start programs the
way you always do, from CrossOver, a wrapper app or `wine`: you don't need a launcher or any environment variables.

Download five packages from the latest release and extract them side by side:
`vkd3d-proton-<tag>-x86_64`, `dxvk-<tag>-x86_64`, `dxvk-<tag>-i386`, `moltenvk-<tag>-universal` and
`metalvulkan-wine-<tag>`. For an arm64 bottle of CrossOver 27 Preview (see below), take
`vkd3d-proton-<tag>-arm64` and `dxvk-<tag>-arm64x` instead of the two x86_64 ones. Then run:

```bash
# CrossOver: a bottle, by name
./metalvulkan-wine-<tag>/install-metalvulkan.sh --bottle "My Bottle"
# another Wine: its .app (or its bin/wine), and the prefix
./metalvulkan-wine-<tag>/install-metalvulkan.sh --wine "/Applications/Wine Devel.app" --prefix ~/my-prefix
```

The script is also in this repository (`install/install-metalvulkan.sh`). Run from there, it downloads the release
itself.

| Option | Meaning |
|---|---|
| `--bottle NAME` | a CrossOver bottle, by name or path |
| `--crossover APP` | CrossOver.app or CrossOver Preview (default: one in `/Applications` or `~/Applications`, or found by Spotlight, that runs the bottle's kind of Wine; the bottle's CrossOver version first) |
| `--wine WINE` | the Wine: its `.app` (Gcenx's `Wine Devel.app`, a Sikarugir wrapper), its `bin/wine`, or its folder |
| `--prefix DIR` | the prefix (default: `$WINEPREFIX`; for a wrapper, the prefix inside it; else `~/.wine`) |
| `--release TAG` / `--packages DIR` | the release to download, or packages already downloaded (`.tar.zst` or extracted) |
| `--uninstall` | restore the DLLs the install replaced, and remove its overrides, files and the bottle's `DllPath` entry |

The installer reads the prefix's own `ntdll.dll` to tell what kind of Wine it is. An x86_64 Wine (Gcenx's builds,
CrossOver 26, which run under Rosetta 2) gets the x86_64 packages. An arm64 Wine, such as an arm64 bottle of CrossOver
27 Preview, gets the arm64 ones: ARM64X DLLs, which serve native ARM64 programs and also the x86_64 programs that Wine
runs as ARM64EC. A bottle's `WineArch` setting isn't used, because it doesn't say which kind the bottle is.

### CrossOver 27 Preview

Not tested in CrossOver 27 Preview itself: the support is built from what WineMetalGL's installer learned there, and
was tested on an arm64 Wine of the same layout (see Tested). The differences from CrossOver 26:

- **arm64 bottles.** These are handled as described above. An x86_64 bottle in the Preview is installed the same way
  as in CrossOver 26.
- **The module can end up inside the app.** The Preview's launcher ignores the bottle's `[Wine] DllPath`, so Wine
  can't find the module in `~/Library/Application Support/MetalVulkan`. After the install, the installer asks the
  bottle's Wine which DLL directories it got (`WINEDLLPATH`). If the module's directory isn't among them, the
  installer copies the module and MoltenVK into the app's own `Contents/SharedSupport/CrossOver/lib/wine` as well.
  Updating CrossOver removes those files, so run the installer again after an update.
  `METALVULKAN_INTO_APP=1` forces the copy without asking Wine.
- **The app's name.** If the Preview isn't found under `/Applications` or `~/Applications` or by Spotlight, pass it
  with `--crossover "/path/to/CrossOver Preview.app"`.

To check that a program runs on MetalVulkan, start it from Terminal with the module's report turned on:

```bash
METALVULKAN_DEBUG=1 "/Applications/CrossOver Preview.app/Contents/SharedSupport/CrossOver/bin/wine" \
    --bottle "My Bottle" --wait-children 'C:\path\to\game.exe'
```

`metalvulkan: Vulkan runs on .../metalvulkan/libMoltenVK.dylib` means it worked. If you see nothing from
`metalvulkan`, the module wasn't loaded; run the installer again with `METALVULKAN_INTO_APP=1`.

### What it installs

- **Into the prefix's `system32` and `syswow64`:** VKD3D-Proton's `d3d12.dll` and `d3d12core.dll`, and DXVK's
  `dxgi.dll`, `d3d11.dll`, `d3d10core.dll`, `d3d9.dll`, `d3d8.dll` and d7vk's `ddraw.dll`, 64-bit and 32-bit, with
  `native` DLL overrides. The DLLs they replace are kept in `<prefix>/metalvulkan/backup`.
- **The Wine's own `ddraw.dll`, as `ddraw_.dll`:** d7vk hands DirectDraw to it.
- **MetalVulkan's Wine module and MetalVulkan's MoltenVK:** `metalvulkan.dll` (a Wine builtin, 64- and 32-bit) and
  `metalvulkan.so`, with `libMoltenVK.dylib`, Apple's Metal Shader Converter and the DXBC converter in
  `metalvulkan/` beside it. For CrossOver they go into `~/Library/Application Support/MetalVulkan/lib/wine`, which is
  added to the bottle's `[Wine] DllPath`, so CrossOver.app itself is not changed. The exception is a CrossOver whose
  launcher ignores `DllPath` (CrossOver 27 Preview, above): there the files also go into the app. For other Wines they go into the
  Wine's own `lib/wine`. If macOS answers "Operation not permitted", allow your terminal under System Settings >
  Privacy & Security > App Management.

### How it works without changing Wine

MetalSharp Wine is set up for MetalVulkan's MoltenVK. Other Wines open their own MoltenVK, which can't run
VKD3D-Proton or DXVK 3. Wine opens Vulkan lazily, mostly at a process's first Vulkan or DXGI call. Before that, DXVK
loads `metalvulkan.dll`, and `metalvulkan.so` changes what Wine reads when it opens Vulkan:

- `VK_DRIVER_FILES` points Wines that use the Khronos Vulkan loader (Gcenx's) at MetalVulkan's MoltenVK manifest.
- `CX_LIBVULKAN` gives the `win32u` of CrossOver, and of Wines built from its sources (WineCX, as in Bridgeplay),
  `metalvulkan.so`, which hands out the functions of MetalVulkan's `libMoltenVK.dylib`. They open that library only
  when the process's graphics backend is `wined3d`, so `CX_ACTIVE_GRAPHICS_BACKEND` is set to that, also when it was
  unset. `metalvulkan.so` stands in between because these Wines call `vkGetPhysicalDeviceProperties2` on a Vulkan 1.0
  instance, which has it only as `vkGetPhysicalDeviceProperties2KHR`; 32-bit programs hung there.
- `MVK_CONFIG_ENABLE_EXPERIMENTAL_RAY_TRACING=1` turns on ray tracing, which feature level 12_2 and DXR 1.1 need.

VKD3D-Proton's `d3d12core.dll` imports DXVK's `dxgi.dll`, so Direct3D 12 goes through the same step. Processes that
don't load MetalVulkan's DLLs keep the Wine's own Vulkan.

Wine can also open Vulkan before that: its `win32u` lists the GPUs through it when a process has to read the displays
anew, and a program that loads Direct3D late (Steam) may have come to that. If `win32u` already runs on the Wine's own
`libMoltenVK.dylib`, the module gives it MetalVulkan's instead, for every Vulkan instance made from then on. This works
with Wines that keep their Vulkan driver as Wine 11 and 12 and CrossOver 26 do. macOS may then print that a class
(`MVKBlockObserver`) is in both libraries, which is harmless. In an older Wine, or one that has opened the Khronos
Vulkan loader, the module changes nothing and prints why on stderr; Direct3D then reports that it has no device.

### Settings

`metalvulkan.dll` passes the prefix's Windows environment variables named `MVK_CONFIG_*`, `METALSHARP_*`,
`METALVULKAN*` and `VK_LOADER_*` to the unix side, where MoltenVK reads them. You can set them per prefix:

```bash
wine reg add 'HKCU\Environment' /v METALSHARP_MSC /d 0 /f
```

In CrossOver, set them in the bottle's environment variables instead.

| Variable | Effect |
|---|---|
| `METALVULKAN=0` | leave the Wine's own Vulkan in place |
| `METALVULKAN_DEBUG=1` | print what the module did, on stderr |
| `MVK_CONFIG_ENABLE_EXPERIMENTAL_RAY_TRACING=0` | no ray tracing pipelines: feature level 12_1 |

The switches in [runtime.md](runtime.md) work the same way.

### Tested

On an Apple M6 (macOS 27.2), with this repository's install check (`tests/install`, `make install-test`, then
`tests/install/run.sh`), the programs were started as a user starts them, with no MetalVulkan environment:

| Wine | D3D12 | Rendering checks |
|---|---|---|
| CrossOver 26.3, a win10_64 bottle | FL 12_2, SM 6.8, DXR 1.1 | all pass except, in v9.0, DXVK's D3D11 stream output (see below) |
| Gcenx's Wine 11.23 (Homebrew `gcenx/wine/wine@devel`) | FL 12_2, SM 6.8, DXR 1.1 | the same |
| an arm64 Wine 11.20 (MetalSharp Wine's build, run with no MetalVulkan setup, from a folder the module doesn't treat as MetalSharp Wine), arm64 packages | FL 12_2, SM 6.8, DXR 1.1, from native ARM64 and from x86_64 (ARM64EC) programs | the same, 64-bit; its 32-bit programs couldn't start outside the signed app (no memory below 4 GB) |

The checks were:

- `apichain`, 64- and 32-bit: D3D12, 11 and 10, D3D9, D3D8 (32-bit) and DirectDraw (D3D7) create devices on
  MetalVulkan's DLLs.
- VKD3D-Proton's functional tests (`tests/d3d12`): 7606 checks, no failures.
- DXVK's D3D11 drawing, depth clip, pipeline statistics, stream output, geometry shaders and D3D11On12.
- D3D9 rendering and d7vk's D3D7, 6, 5 and 3 rendering, 64- and 32-bit, with readback.
- Swap chains presenting with D3D11, D3D9 and D3D8.

D3D11 stream output of a vertex shader's outputs failed in v9.0, and the same way with v7.0's DLLs. It had two
causes, both fixed since v9.0: DXVK wrote only the first vertex of each line or triangle, and its stream output
statistics query never finished, because MoltenVK didn't finish a transform feedback query that was reset from the
host. With both fixes the check passes on Gcenx's Wine 11.23; the other two Wines were not run again.

## Packages for MetalSharp Wine and older installs

Each release has three packages. You need one VKD3D-Proton package, for the kind of Wine you run, and the MoltenVK
package.

| Package | For | DLLs |
|---|---|---|
| `vkd3d-proton-<tag>-x86_64.tar.zst` | an x86_64 Wine (on Intel, or under Rosetta 2) | `d3d12`, `d3d12core`, `dxgi`, `d3d11`, `d3d10core`, all x86_64 |
| `vkd3d-proton-<tag>-arm64.tar.zst` | an arm64 Wine that runs x86_64 programs with FEX (MetalSharp Wine) | `d3d12`, `d3d12core` as ARM64X; `dxgi`, `d3d11`, `d3d10core` as x86_64 |
| `moltenvk-<tag>-universal.tar.zst` | both | `libMoltenVK.dylib` (arm64 + x86_64), `MoltenVK_icd.json`, and Apple's Metal Shader Converter library `libmetalirconverter.dylib` |

The arm64 package is the VKD3D-Proton lane MetalSharp Wine runs games with. x86_64 programs load its ARM64X D3D12 DLLs
as ARM64EC code under FEX, and present with DXVK's x86_64 DXGI. It is for x86_64 programs: native arm64 programs in
the prefix can't load the x86_64 DXGI.

### Install

Extract both packages side by side and run the installer from the VKD3D-Proton package:

```bash
tar -xf vkd3d-proton-<tag>-x86_64.tar.zst
tar -xf moltenvk-<tag>-universal.tar.zst
./vkd3d-proton-<tag>-x86_64/install-x86_64-wine.sh --prefix ~/my-prefix --wine /path/to/wine
```

For an arm64 Wine, use the arm64 package and `install-arm64-wine.sh`. The scripts are also in this repository's
`install/` directory. Run from there without packages, they download the latest release, or the one `--release <tag>`
names.

| Option | Meaning |
|---|---|
| `--prefix DIR` | the Wine prefix (default: `$WINEPREFIX`, else `~/.wine`) |
| `--wine PATH` | the wine binary that runs the prefix (default: `$WINE`, else `wine` on the `PATH`) |
| `--release TAG` | the release to download |
| `--packages DIR` | packages already downloaded into DIR (`.tar.zst` or extracted) |
| `--uninstall` | put back what the install replaced, and remove its overrides and files |

The installer:

- checks the packages against their `SHA256SUMS`;
- checks that the prefix's own DLLs match the package: x86-64 for the x86_64 package, Aarch64 for the arm64 one;
- copies the DLLs into the prefix's `system32`, keeping the ones they replace in `<prefix>/vkd3d-proton-macos/backup`;
- sets `native` DLL overrides for them;
- installs MoltenVK into `<prefix>/vkd3d-proton-macos/moltenvk`, with Apple's Metal Shader Converter library beside
  it. VKD3D-Proton hands eligible DXIL shaders (compute; vertex, mesh, amplification and pixel) to the converter
  instead of compiling them through SPIR-V and Metal source, which cuts their compile time. `METALSHARP_MSC=0` turns
  this off.

### Run

Run programs with the launcher the installer writes, or source its environment first:

```bash
~/my-prefix/vkd3d-proton-macos/wine game.exe
source ~/my-prefix/vkd3d-proton-macos/env.sh && wine game.exe
```

The environment points Wine at this MoltenVK. A Wine with a Vulkan loader finds it through `VK_DRIVER_FILES`. A Wine
that loads MoltenVK as `libvulkan.dylib` finds it through `DYLD_LIBRARY_PATH`.

The environment also sets `WINEDEBUG=-all` unless `WINEDEBUG` is already set. With Wine's default debug channels on,
VKD3D-Proton reads an unfilled driver ID and refuses the device ("Lacking support for single texel alignment").

MetalSharp Wine's `bin/wine` is a wrapper that clears Vulkan's variables. Pass the binary it runs instead:
`--wine MetalSharp-Wine.app/Contents/MacOS/wine`. MetalSharp Wine also ships this lane itself:
`GRAPHICS_BACKEND=vkd3d` uses it without installing anything.

### Tested

On an Apple M6 (macOS 27.2), with the D3D12 performance probe (`tests/perf`):

- the x86_64 package, in a prefix of MetalSharp's x86_64 Wine 11.17 (under Rosetta 2): offscreen scenes and a
  swap chain (`present`);
- the arm64 package, in a prefix of MetalSharp Wine 11.20 (arm64, FEX), with the probe's x86_64 build: offscreen
  scenes.

Presenting through the arm64 package's DXGI is MetalSharp Wine's VKD3D-Proton lane. God of War Ragnarök presents
with it there.
