# The iOS core

MetalVulkan's MoltenVK builds for iOS and iPadOS from the same sources as the Mac's: Vulkan 1.4 on Metal, with what
this repository adds to MoltenVK (ray tracing pipelines, mesh shaders, sparse resources, MetalFX, Metal Reflex).
It is the driver only. DXVK, VKD3D-Proton and Wine are Windows programs and have no place in an iOS app; an iOS app
that speaks Vulkan links this.

## Building

```sh
scripts/build-moltenvk-ios.sh --externals   # the first time, and after changing External/SPIRV-Cross
scripts/build-moltenvk-ios.sh
```

It needs an Xcode with the iOS SDK (set `DEVELOPER_DIR` if it is not the selected one) and the sources of
`scripts/fetch-sources.sh`. The results are in `artifacts/mvk-ios`:

| File | What |
| --- | --- |
| `MoltenVK.xcframework` | the static library (`ios-arm64/libMoltenVK.a`) |
| `dynamic/MoltenVK.xcframework` | `MoltenVK.framework`, to embed in an app |

Both are for arm64 devices on iOS 17 and later. The Mac build and the iOS build share `sources/MoltenVK`; each puts
its own SPIRV-Cross and SPIRV-Tools in place first (`scripts/moltenvk-ext-xcframeworks.sh`), so they can be built in
either order.

## What differs from the Mac

- **No private Metal API.** The Mac build is made with `MVK_USE_METAL_PRIVATE_API=1`; an App Store app may not use it,
  so the iOS build leaves it off. What that costs is what MoltenVK itself documents for that switch.
- **No Metal Shader Converter.** Apple ships its library for macOS only, and MoltenVK loads it at run time: on iOS it
  is not found, and SPIR-V goes through SPIRV-Cross, as it does on a Mac without the converter.
- **Shared semaphores stay in the process.** The page that OpenCL and Vulkan share on the Mac can be handed to
  another process there; an iOS app has no other process to hand it to.
- **Placed mappings** (`VK_EXT_map_memory_placed`) use `vm_remap`, iOS's name for the same call.

## What has been checked

The build completes and links for `arm64-apple-ios17.0` with Xcode 27.3 and its iOS 27.3 SDK, and the framework
exports the Vulkan entry points (571, among them `vkCreateMetalSurfaceEXT`, `vkCreateRayTracingPipelinesKHR` and
`vkLatencySleepNV`). It has not been run on a device or in the Simulator: nothing here says how it behaves there.
