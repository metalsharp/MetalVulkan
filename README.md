<div align="center">

<h1>MetalVulkan</h1>

<p>
  A Vulkan 1.4 implementation for macOS, and Direct3D 12 down to 3 on top of it.
</p>

<p>
  <a href="https://github.com/metalsharp/MetalVulkan/releases/latest"><img src="https://img.shields.io/github/v/release/metalsharp/MetalVulkan?style=for-the-badge" alt="Release"></a>
  <a href="LICENSE"><img src="https://img.shields.io/badge/License-AGPL--3.0-blue.svg?style=for-the-badge" alt="AGPL-3.0 License"></a>
  <a href="https://github.com/metalsharp/MetalVulkan/actions/workflows/build.yml"><img src="https://img.shields.io/github/actions/workflow/status/metalsharp/MetalVulkan/build.yml?branch=main&style=for-the-badge&label=Build" alt="Build"></a>
</p>

<pre>Vulkan programs                    ┐
Direct3D 12        → VKD3D-Proton  ├→ MetalVulkan's Vulkan 1.4 (MoltenVK) → Metal
Direct3D 11 to 3   → DXVK          ┘</pre>

</div>

___

**Vulkan.** At its core is MetalSharp's MoltenVK, a Vulkan 1.4 driver for Metal with 184 extensions: ray tracing
pipelines, ray queries and acceleration structures; mesh shaders; transform feedback; dynamic rendering, extended
dynamic state 3 and pipeline libraries; descriptor indexing, push descriptors and timeline semaphores; host image
copy, fragment shader interlock and barycentrics; present timing and waits; and Metal interop (`VK_EXT_metal_objects`,
`VK_EXT_external_memory_metal`). It loads like any Vulkan driver: native macOS programs through the Vulkan loader, and
Windows programs through Wine's `winevulkan`. SPIR-V shaders go to Metal through SPIRV-Cross, and Direct3D 12's DXIL
and DXBC ones straight through Apple's Metal Shader Converter. MetalFX does upscaling and frame generation, and
Metal 4 is used where the system has it.

**Direct3D.** On top of it, VKD3D-Proton runs Direct3D 12, and DXVK ([`dxvk/`](dxvk), with d7vk's ddraw) runs
DXGI and Direct3D 11 down to 3. It is one DXVK for VKD3D-Proton's swap chains and every older API, so a Windows game
gets one lane whatever API it uses, with DLSS on MetalFX.

Each [release](https://github.com/metalsharp/MetalVulkan/releases/latest) has the universal Vulkan driver (MoltenVK),
and the Direct3D DLLs for x86_64 Wine, 32-bit programs, and arm64 Wine with FEX (ARM64X, with NEON on the hot CPU
paths).

## Capabilities

Measured on an Apple M6 (macOS 27.2):

| | |
| --- | --- |
| Vulkan | **1.4**, 184 device and instance extensions, a portability driver |
| Shader Model | **6.8** |
| Feature levels | **12_1** by default; **12_2** with `MVK_CONFIG_ENABLE_EXPERIMENTAL_RAY_TRACING=1` |
| Ray tracing | DXR **1.1** with that setting |
| Variable-rate shading | Tier 2 (16-pixel tiles) |
| Mesh shaders, sampler feedback | Tier 1, tier 0.9 |
| Tiled resources, conservative rasterization, resource binding | Tier 4, tier 3, tier 3 |
| Also | ROVs, depth bounds, barycentrics, fully typed format casting, copy-queue timestamps, logic operations |

The full matrix is in [docs/features.md](docs/features.md), and the regression gate in
[docs/validation.md](docs/validation.md).

## Install

### As a Vulkan driver

The `moltenvk-<tag>-universal` package is a Vulkan ICD (arm64 and x86_64). Point the Vulkan loader at it:

```bash
tar -xf moltenvk-<tag>-universal.tar.zst
export VK_DRIVER_FILES="$PWD/moltenvk-<tag>-universal/MoltenVK_icd.json"
vulkaninfo --summary
```

It is a portability driver (`"is_portability_driver": true` in `MoltenVK_icd.json`), as upstream MoltenVK's manifest
has said since 2022: MoltenVK implements Vulkan within the portability subset's limits (`VK_KHR_portability_subset`),
and the Vulkan loader only shows such a driver to applications that ask for it, by enabling
`VK_KHR_portability_enumeration` and setting `VK_INSTANCE_CREATE_ENUMERATE_PORTABILITY_BIT_KHR`. `vulkaninfo` does.
An application that doesn't fails `vkCreateInstance`, and the loader logs "Found drivers that contain devices which
support the portability subset, but the instance does not enumerate portability drivers!". To run one you can't
change, copy the manifest, set `"is_portability_driver": false` in the copy, and point `VK_DRIVER_FILES` at it (keep
the copy next to `libMoltenVK.dylib`, which its `library_path` names relative to itself). The loader then offers
MoltenVK as an ordinary driver.

### Direct3D in CrossOver (and CrossOver 27 Preview), Gcenx's Wine, Sikarugir or Whisky

MetalSharp Wine has MetalVulkan built in. For any other Wine, download the `vkd3d-proton-<tag>-x86_64`,
`dxvk-<tag>-x86_64`, `dxvk-<tag>-i386`, `moltenvk-<tag>-universal` and `metalvulkan-wine-<tag>` packages from the
latest release, extract them side by side, and run the installer on a CrossOver bottle or a Wine prefix. For an arm64
bottle of CrossOver 27 Preview, use `vkd3d-proton-<tag>-arm64` and `dxvk-<tag>-arm64x` instead of the two x86_64
packages:

```bash
./metalvulkan-wine-<tag>/install-metalvulkan.sh --bottle "My Bottle"
./metalvulkan-wine-<tag>/install-metalvulkan.sh --wine "/Applications/Wine Devel.app" --prefix ~/my-prefix
```

Then start programs as usual, with no launcher or environment variables. Direct3D 12 runs at feature level 12_2, and
everything down to DirectDraw runs on MetalVulkan, 64- and 32-bit. A small Wine module, `metalvulkan.dll` and
`metalvulkan.so`, points the Wine's Vulkan at MetalVulkan's MoltenVK, so Wine itself doesn't need changing.
[docs/install.md](docs/install.md) explains how, and lists the settings.

### Direct3D in a Wine prefix, with a launcher

Download a VKD3D-Proton package and the MoltenVK package from the latest release, extract them side by side, and run
the installer on your Wine prefix:

```bash
tar -xf vkd3d-proton-<tag>-x86_64.tar.zst      # or -arm64 for an arm64 Wine with FEX
tar -xf moltenvk-<tag>-universal.tar.zst
./vkd3d-proton-<tag>-x86_64/install-x86_64-wine.sh --prefix ~/my-prefix --wine /path/to/wine
~/my-prefix/vkd3d-proton-macos/wine game.exe
```

The DXVK packages (`dxvk-<tag>-x86_64`, `-i386`, `-arm64x`) add Direct3D 9 to 3 and 32-bit programs.
[docs/install.md](docs/install.md) covers the packages, the options, running programs and uninstalling.
[docs/runtime.md](docs/runtime.md) covers MetalFX, DLSS, and the switches for pipeline compilation, Metal Shader
Converter, ExecuteIndirect and presentation.

## Build from source

```bash
git clone https://github.com/metalsharp/MetalVulkan.git
cd MetalVulkan
scripts/fetch-sources.sh   # VKD3D-Proton, MoltenVK, NVAPI and DXC with their patches; DXVK's submodules
make tools                 # check the host and the toolchain (docs/requirements.md)
make vkd3d                 # d3d12.dll and d3d12core.dll
make moltenvk              # the universal libMoltenVK.dylib
scripts/build-dxvk.sh arm64x   # DXVK (also x86_64, i386)
```

`make help` lists every target, and [docs/Development.md](docs/Development.md) explains them. Don't mix `d3d12.dll`
and `d3d12core.dll` from different builds.

```text
Makefile        build, probe, package and documentation targets
dxvk/           DXVK 3.2 on MoltenVK, with d7vk's ddraw (formerly metalsharp/DXVK-MacOS)
docs/           guides, and dated evidence
install/        installers: any Wine or CrossOver bottle (install-metalvulkan.sh), and x86_64 and arm64 prefixes
patches/        this project's changes to VKD3D-Proton, dxil-spirv, MoltenVK, SPIRV-Cross and DXC
scripts/        build, probe and packaging tools
shim/           MetalVulkan's Wine module (metalvulkan.dll/.so), which points other Wines at its MoltenVK
sources/        source clones (ignored)
toolchain/      llvm-mingw and other local tools (ignored)
artifacts/      builds, staging and evidence
```

## Documentation

[docs/README.md](docs/README.md) is the index.

| | Guides |
| --- | --- |
| Using it | [install](docs/install.md) · [runtime and switches](docs/runtime.md) · [features](docs/features.md) · [tracing](docs/tracing.md) |
| Building and releasing | [requirements](docs/requirements.md) · [development](docs/Development.md) · [validation](docs/validation.md) · [release](docs/release.md) |
| Shader conversion | [Metal Shader Converter](docs/metal-shader-converter.md) · [feature coverage](docs/msc-feature-coverage.md) · [geometry and tessellation emulation](docs/msc-geometry-emulation.md) |
| History | [v1.0 final state](docs/Final.md) · [the ARM64X rebuild](docs/metalsharp-wine-arm64x.md) |

[Contributing](CONTRIBUTING.md) · [Security](SECURITY.md) · [Code of Conduct](CODE_OF_CONDUCT.md)

## License

This repository's own code, scripts and documentation are licensed under the
[GNU Affero General Public License v3.0](LICENSE). The projects it builds keep their own licenses, and so do this
repository's changes to them: in `patches/`, and `dxvk/`, which is DXVK's zlib license
([dxvk/LICENSE](dxvk/LICENSE)). Each release package carries the licenses of what it contains:

| Component | In the release | License | License file |
| --- | --- | --- | --- |
| [VKD3D-Proton](https://github.com/HansKristian-Work/vkd3d-proton) | `d3d12.dll`, `d3d12core.dll` | LGPL-2.1 | `LICENSE.vkd3d-proton` |
| [DXVK](https://github.com/doitsujin/dxvk) and [d7vk](https://github.com/WinterSnowfall/d7vk) (`dxvk/`) | `dxgi.dll`, `d3d11.dll`, `d3d10core.dll`, `d3d9.dll`, `d3d8.dll`, `ddraw.dll` | zlib (dxbc-spirv: MIT) | `LICENSE.dxvk` or `LICENSE`, `LICENSE.dxbc-spirv` |
| [MoltenVK](https://github.com/KhronosGroup/MoltenVK) and [SPIRV-Cross](https://github.com/KhronosGroup/SPIRV-Cross) | `libMoltenVK.dylib` | Apache-2.0 | `LICENSE.MoltenVK` |
| Metal Shader Converter headers | built into `libMoltenVK.dylib` | Apache-2.0 | `metal_irconverter/LICENSE.txt` in MoltenVK's source |
| [DirectXShaderCompiler](https://github.com/microsoft/DirectXShaderCompiler)'s dxilconv | `libdxbcconverter.dylib` (DXBC to DXIL) | University of Illinois/NCSA | `LICENSE.dxc.txt` |
| Apple Metal Shader Converter 4.0 beta 3 | `libmetalirconverter.dylib` | Apple's license | `LICENSE.metal-shaderconverter.rtf`, `ACKNOWLEDGEMENTS.metal-shaderconverter.rtf` |

Apple's Metal Shader Converter library is proprietary. It ships unmodified, with Apple's signature, agreement and
acknowledgements, and only for shader conversion on Macs. [docs/metal-shader-converter.md](docs/metal-shader-converter.md)
explains what it does here and how Apple's agreement allows that.
