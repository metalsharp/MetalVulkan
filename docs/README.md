# Documentation

The guides for installing, running, building and releasing MetalVulkan. The [project README](../README.md) has the
overview and the quick install.

## Using MetalVulkan

| Guide | Covers |
|---|---|
| [install.md](install.md) | Installing a release into CrossOver, another Wine, or a MetalSharp Wine prefix |
| [runtime.md](runtime.md) | How the runtime behaves, and every switch: MetalFX and DLSS, Metal Reflex, pipeline compilation, caches, memory, shader conversion, command encoding and presentation |
| [features.md](features.md) | The D3D12 feature-level ladder and the reported capability matrix |
| [tracing.md](tracing.md) | `METALSHARP_TRACE`: one flag for shader, present, memory, sync, GPU and CPU logs |
| [ios.md](ios.md) | The iOS core: MoltenVK built for iOS from the same sources, what differs there, and what has been checked |

## Building and releasing

| Guide | Covers |
|---|---|
| [requirements.md](requirements.md) | Host, compiler, SDK, Wine and shader tools |
| [Development.md](Development.md) | Setup, Make targets, building each component, the DXGI validation lanes and debugging |
| [validation.md](validation.md) | Probe staging, the runtime environment and the regression gate |
| [release.md](release.md) | The release packages, how CI builds them, and publishing |

## Shader conversion

| Guide | Covers |
|---|---|
| [metal-shader-converter.md](metal-shader-converter.md) | Apple's Metal Shader Converter library: what it does here, and its license |
| [msc-feature-coverage.md](msc-feature-coverage.md) | What the converter does with each shader feature, and which shaders stay on SPIR-V |
| [msc-geometry-emulation.md](msc-geometry-emulation.md) | What the converter's geometry and tessellation emulation expects from its caller |

## History

| Record | Covers |
|---|---|
| [Final.md](Final.md) | The v1.0 release: shipped state, feature matrix, evidence and limitations |
| [metalsharp-wine-arm64x.md](metalsharp-wine-arm64x.md) | Rebuilding the v1.0 runtime from source as ARM64X for MetalSharp Wine |

DXVK's own notes are in [`dxvk/README.md`](../dxvk/README.md) and [`dxvk/docs`](../dxvk/docs). Dated measurements and
test records are in [`artifacts/evidence`](../artifacts/evidence).

## Project policies

- [Contributing](../CONTRIBUTING.md)
- [Security](../SECURITY.md)
- [Code of Conduct](../CODE_OF_CONDUCT.md)
