# Runtime behaviour and switches

How the runtime compiles pipelines, runs ExecuteIndirect, presents and converts shaders, and the environment variables
that change each. Every switch below is optional: the defaults are what the runtime is tested with.

- [Configuration files](#configuration-files)
- [MetalFX and DLSS](#metalfx-and-dlss)
- [Metal Reflex](#metal-reflex)
- [Pipeline compilation](#pipeline-compilation)
- [Caches and recovery](#caches-and-recovery)
- [Memory budget](#memory-budget)
- [Metal Shader Converter](#metal-shader-converter)
- [ExecuteIndirect and indirect draws](#executeindirect-and-indirect-draws)
- [Command encoding](#command-encoding)
- [Presentation](#presentation)
- [Reported features](#reported-features)
- [CPU paths on Apple Silicon](#cpu-paths-on-apple-silicon)

## Configuration files

The arm64 package ships `vkd3d.conf` and `dxvk.conf`. The installer copies them into `<prefix>/vkd3d-proton-macos/`
(a reinstall keeps your edits), and `env.sh` points `VKD3D_CONFIG_FILE` and `DXVK_CONFIG_FILE` at them. MetalSharp
writes its own; other Wines use these. A path in either variable may be a Unix path or a Windows one (`Z:/...`).

## MetalFX and DLSS

### MetalFX upscaling

MetalFX spatial upscaling scales the swap chain to the display where a game renders smaller than its window. It is on
in `vkd3d.conf` (`d3d12.metalSpatialUpscale`) and `dxvk.conf` (`d3d11.metalSpatialUpscale`); `VKD3D_METALFX_SPATIAL=1`
or `0` overrides the file for D3D12.

### DLSS

DLSS Super Resolution, Ray Reconstruction and Frame Generation run on MetalFX. The package's NGX core (`nvngx.dll`,
signed with the Mullion NGX key, whose certificate the lane's DXGI trusts in the prefix) and NVAPI answer only games
that DXGI shows an NVIDIA GPU: uncomment the `dxgi.customVendorId = 10de` lines in `dxvk.conf` under the game's
`[Game.exe]` section.

Ray Reconstruction and Frame Generation need the game to ship `nvngx_dlssd.dll` and `nvngx_dlssg.dll`, as on Windows.
Frame Generation needs macOS 27. It makes its frames of the game's frame without UI and the frame as presented, so all
that the game draws over the first, and does to the scene behind a menu, is in the frames between too. Without a frame
without UI it uses the frame as presented.

Vulkan programs get Super Resolution and Ray Reconstruction with `METALSHARP_VULKAN_DLSS=1`, which is how RTX Remix
(Vulkan on ARM64 and x86_64) uses them. Wine then loads the NGX core when the program makes its Vulkan instance, and
`MetalSharpRegisterVulkanNGX` in it writes the registry values and the certificate that NVIDIA's NGX library looks for.
Frame Generation and Neural Rendering are reported as unavailable.

Remix's sparse rendering (`RTX_SPARSE_RENDERING_ENABLE=1`) traces part of the pixels and leaves the rest to Ray
Reconstruction. MetalFX's denoiser loses the light of so few samples, so MoltenVK first spreads it over the pixels of
the same surface and over the last frames. At 45% of the pixels, Portal with RTX's own setting, frames take about 12%
less time in a room seen through glass, and what is behind glass smears where the picture moves; at 10% all of the
picture is grainy. Some games turn it on in their `rtx.conf`: `RTX_SPARSE_RENDERING_ENABLE=0` turns it off over that.
Remix's Super Resolution needs NVIDIA extensions that MoltenVK does not have: with DLSS chosen and Ray Reconstruction
off, Remix renders at full resolution, so pick TAA-U there.

`METALSHARP_DLSS_SCALE=ultra_performance` (or a share of the output's width, 0.25 to 1) has the game render at that
scale whatever DLSS mode it picks. Remix's Auto mode renders 1080p at 960x540; at 640x360 the room behind glass took
17 ms a frame instead of 33 on an M6, a little softer.

### MetalFX switches

MetalFX's temporal scaler is made without stopping the queue.

| Variable | Effect |
| --- | --- |
| `MVK_CONFIG_METALFX_SYNCHRONOUS_INIT=1` | Wait for MetalFX's temporal scaler to be made. |
| `METALSHARP_VULKAN_DLSS=1` | Offer DLSS Super Resolution and Ray Reconstruction to Vulkan programs. |
| `MVK_CONFIG_METALFX_OUTPUT_MOTION=1` | Let MetalFX take output-resolution motion vectors itself (macOS 27), instead of a downscale pass. |

## Metal Reflex

A game that the GPU limits runs ahead of it: it simulates and submits the next frame while the GPU still draws the
last one, so each frame waits, finished, in a queue, and what it shows is older by that wait. Metal Reflex starts each
frame later, just late enough that its work arrives as the GPU becomes free. The frame rate stays what the GPU gives;
the input a frame was built from is newer.

It is `VK_NV_low_latency2` in MoltenVK, which is what NVIDIA Reflex is on Vulkan. DXVK and VKD3D-Proton use it for a
game's own Reflex setting, which reaches them through the package's NVAPI (`NvAPI_D3D_SetSleepMode`, `_Sleep`,
`_SetLatencyMarker`, `_GetLatency`); a Vulkan game uses the extension itself. MoltenVK measures the GPU time of each
frame from its command buffers and the time the game needs to make one, and ends each sleep at "GPU free" minus
"time to make a frame". The frame limit of a sleep mode (`minimumIntervalUs`) holds to a tenth of a millisecond.

Boost: Apple GPUs have no clock for a driver to hold high, which is what NVIDIA's boost does. Here it asks macOS for
exact timers and the fastest scheduling for the game (latency and throughput tier 0), and spends the last fifth of a
millisecond of each sleep on the clock.

`tests/vk/reflex.c` is a GPU-bound program with a queue of three frames: on an M-series GPU its frames went from
18.6 ms to 8.0 ms between the start of the simulation and the end of the GPU's work, at the same frame rate.

| Variable | Effect |
| --- | --- |
| `METALSHARP_REFLEX=1` | Pace every program, whether it asks or not (`2`: with boost). A program's own sleep mode then decides instead. |
| `METALSHARP_REFLEX=off` | Take no program's low latency mode. |
| `METALSHARP_REFLEX_FPS=<n>` | A frame limit for every program, with or without the mode. |
| `METALSHARP_REFLEX_TRACE=1` | Log each sleep: how long it was and how late it ended. |

## Pipeline compilation

### In MoltenVK

Creating a pipeline returns once its shaders are converted. Metal compiles it meanwhile, started from the creating
thread and finished by its completion handler, so no thread waits for it; the first draw or dispatch that uses the
pipeline waits if it isn't done. Metal is given as many compiles as it runs at a time and the rest wait their turn in
MoltenVK, where a pipeline that commands are recorded with goes first and one that was destroyed goes last.

| Variable | Effect |
| --- | --- |
| `MVK_CONFIG_DEFERRED_PIPELINES=0` | Compile in the creating call instead. |
| `MVK_CONFIG_PARALLEL_STAGE_COMPILE=0` | Compile a pipeline's fragment shader after its vertex shader, instead of alongside it on one of MoltenVK's stage compile threads (2 to 8, half the CPU cores). A fragment shader no thread has started yet when the pipeline needs it compiles on the creating thread. |
| `MVK_CONFIG_SHOULD_MAXIMIZE_CONCURRENT_COMPILATION=0` | Don't have Metal compile with as many threads as the machine has (the default). |
| `MVK_CONFIG_PIPELINE_COMPILE_WAIT_LIMIT=s` | How long a draw or dispatch waits for its pipeline's compile before it is skipped (default 30 s; `0` waits for ever). Later ones are skipped without a wait until the compile is done. Waits are logged at 2 and 10 s and counted, with a summary at exit. |
| `MVK_CONFIG_PIPELINE_COMPILES_AT_ONCE=n` | Give Metal at most n compiles at a time (default: as many as Metal says it runs). |

### DXVK pipeline replay

DXVK builds each pipeline at its first draw or dispatch, as MoltenVK has no graphics pipeline libraries. It records
those pipelines (their shaders' names and their state) in `<exe>.dxvk.replay`, beside its shader cache, and on later
launches builds each on a background thread once the game has created its shaders, so the draw finds it built.
While one builds, it is listed in `<exe>.dxvk.replay-inflight`; a launch that finds that file left behind leaves out
the pipelines it lists. DXVK's log ends with how many pipelines replay built and how many were still built at a draw.

| Variable | Effect |
| --- | --- |
| `DXVK_PIPELINE_REPLAY=0` | No pipeline replay (also `dxvk.pipelineReplay = False` in `dxvk.conf`). `DXVK_SHADER_CACHE=0` turns it off too. |

## Caches and recovery

MoltenVK keeps each game's pipeline cache (`<app>-<key>.mvkpc`), Metal binary archive and converted shaders
(`<app>.msc/`) in `~/Library/Caches/MoltenVK`. The pipeline cache ends with a checksum and is written before
it replaces the old one, in that order on the disk too (`F_BARRIERFSYNC`); one that fails its checksum is renamed `.damaged` and rebuilt. Once a
launch, in the background, pipeline caches of other MoltenVK builds unused for 3 days and binary archives of other
macOS builds are removed, and `<app>.msc/` is cut back to 384 MB when it passes 512 MB, the files used longest ago
first.

The binary archive is a set of files, `<app>-<macOS build>-s<n>-<gpu>.metalarchive`, one for each time it is written
(soon after the first pipelines, then 30 seconds later at the earliest, the wait doubling up to 30 minutes, and at
exit). Metal fails to write an archive a second time once it holds two pipelines that share a shader, and drops what
was added in between, so no archive is written twice. All of a game's files are opened at launch, on other threads;
the first pipeline waits for them. Past 256 files or 1 GB the smallest, then the oldest, are removed. Metal keeps an
open archive in memory, so once fewer than 8 pipelines were made in each 3 seconds for half a minute the files are let
go of, and they are opened again when 64 are made in 3 seconds, as when a level loads. The working folders Metal's archiver leaves behind at each write
(`com.apple.gpuarchiver/gpuarchiver-*` in the user's cache folder, under the app's bundle identifier) are removed
once they are an hour old.

A shader still converting when the process died twice is converted no more: its pipelines use SPIR-V from then on
(listed in `<app>.msc-deny`). If three launches in a row end before presenting 300 frames, without reaching `exit()`,
the game's caches are set aside (renamed `.quarantine`) and built again.

| Variable | Effect |
| --- | --- |
| `MVK_CONFIG_PIPELINE_CACHE_PRUNE=0` | Never remove old caches. |
| `MVK_CONFIG_BINARY_ARCHIVE_KEEP=s` | How long the binary archive's files stay in memory while hardly any pipeline is made (default 30 s; `0` keeps them). |
| `MVK_CONFIG_MSC_QUARANTINE=0` | Convert every shader, whatever happened to it before. |
| `METALSHARP_SAFE_MODE=0` | Never set a game's caches aside. |
| `MVK_CONFIG_GPU_ERROR_BUDGET=n` | Carry on after up to n page faults, timeouts or out-of-memory errors of a command buffer in 10 s, instead of losing the device at the first (default 0). |
| `MVK_CONFIG_FLIGHT_RECORDER=0` | No flight recorder (`docs/tracing.md`). |

## Memory budget

On Apple GPUs the budget `VK_EXT_memory_budget` reports, which DXVK's allocator and DXGI's `QueryVideoMemoryInfo`
pass on, is 0.7 of Metal's recommended working set. It drops while macOS is short of memory: at a pressure warning to
a little under what the process holds (by a tenth of it, at least 256 MB), between a half and three quarters of the
working set, and at critical pressure to half. DXVK then frees its empty memory chunks, and DXGI tells games that
registered for it that the budget changed, so memory goes back to macOS before it pages. The lowered budget moves in
256 MB steps and stays for 10 seconds after the pressure ends, so it doesn't swing with each reading. Pressure is read
at most every 250 ms, and MoltenVK's log says when the budget changes. This is Mullion's memory-pressure governor and
budget factor.

Under pressure MoltenVK also gives memory back itself: idle temporary buffers are freed instead of kept for reuse,
pooled buffers no command uses are marked purgeable, converted shaders held in memory drop by half, and fewer
depth-bounds snapshots are kept.

| Variable | Effect |
| --- | --- |
| `MVK_CONFIG_MEMORY_BUDGET_FACTOR=f` | The budget at normal pressure, as a share of the working set (0.25 to 1). `1` is the budget before the governor. |
| `MVK_CONFIG_MEMORY_PRESSURE_GOVERNOR=0` | Keep the budget at that share whatever macOS's memory pressure. |
| `MVK_CONFIG_MAX_VRAM_SIZE_MB=n` | Report at most n MB of video memory: caps the heap size and the working set, and with them the budget. For games that size their settings from video memory and pick more than the Mac can hold. |

## Metal Shader Converter

Apple's Metal Shader Converter turns DXIL and DXBC shaders straight into Metal libraries for most pipelines (compute;
vertex, mesh, amplification and pixel), skipping SPIR-V and Metal source.

### What is converted

Tessellation pipelines of DXIL shaders run in the converter's emulation: a mesh pipeline whose object stage runs the
vertex and hull shaders and whose mesh stage runs the tessellator and the domain shader, so a tessellated draw no
longer ends the render pass for compute passes. Isolines, DXBC tessellation and ExecuteIndirect with such a PSO use
SPIR-V.

### What stays on SPIR-V

These stay on SPIR-V: geometry shaders, tessellation with a geometry shader, stream output, logic operations,
conservative rasterization, the depth bounds test, view instancing, ray queries, 64-bit atomics, barycentrics,
residency feedback, min/max sampler filtering, and three-component 32-bit typed buffers.

### How a shader is routed

VKD3D-Proton decides whether a DXIL compute shader goes to the converter from a scan of its DXIL, without compiling it
to SPIR-V. It compiles the SPIR-V only for a shader the converter turns down, or when a converted pipeline needs its
SPIR-V pipeline (ExecuteIndirect, or a view or sampler the converter would read wrongly). Graphics shaders still compile
to SPIR-V first.

### Disk cache

Converted shaders are kept on disk beside MoltenVK's pipeline cache (`<app>.msc/`, one file each), so a relaunch
converts none of them again, even after a macOS update or after the same converter was installed again. The converter
targets the GPU's Apple family and the running macOS. The libraries are mapped from these files, and one that no
pipeline is being made of is let go of, so they take little memory.

A pixel shader that writes the depth, in a pipeline without a depth attachment, is converted a second time without that
output: Direct3D ignores it there, and Metal makes no pipeline of it.

### Converter switches

| Variable | Effect |
| --- | --- |
| `METALSHARP_MSC=0` | Keep every pipeline on SPIR-V. |
| `METALSHARP_MSC=compute` | Convert compute pipelines only; graphics ones stay on SPIR-V. |
| `METALSHARP_MSC_DXBC=0` | Keep DXBC (SM 4.x and 5.x) shaders on SPIR-V. |
| `METALSHARP_MSC_SCAN=0` | Compile DXIL compute shaders to SPIR-V before deciding, as graphics shaders are. `check` compiles them too and logs any flag the scan missed (`MSC scan check`). |
| `VKD3D_MSC_TESSELLATION=0` | Keep tessellation pipelines on SPIR-V. |
| `MVK_CONFIG_MSC_DISK_CACHE=0` | No disk cache of converted shaders. |
| `MVK_CONFIG_MSC_TARGET_DEVICE=0` | Target the converter's oldest devices and macOS instead of the running ones. |

## ExecuteIndirect and indirect draws

- ExecuteIndirect of 25 or more draws whose signature has only root constants runs from one Metal indirect command
  buffer.
- ExecuteIndirect that sets root constants or root descriptors writes them into a converted pipeline's top-level
  argument buffer, so the pipeline stays the converter's instead of switching to a SPIR-V one compiled for it.
- An indirect draw with a count buffer of 25 or more draws (ExecuteIndirect of draws alone) runs only the counted
  draws, from an indirect command buffer encoded before the render pass. ExecuteIndirect of dispatches alone with a
  count buffer runs only the counted dispatches.
- ExecuteIndirect inside a render pass doesn't end it: its kernels run before the pass begins.

| Variable | Effect |
| --- | --- |
| `MVK_CONFIG_DGC_RENDER_ICB_MIN_SEQUENCES` | Draw count from which root-constant ExecuteIndirect uses an indirect command buffer (default 25; `0` turns it off). |
| `MVK_CONFIG_INDIRECT_COUNT_ICB_MIN_DRAWS` | The same threshold for count-buffer draws (default 25; `0` turns it off). |
| `MVK_CONFIG_DGC_HOIST=0` | Run ExecuteIndirect's kernels in place, ending the render pass. |

## Command encoding

### Where command lists are encoded

Command lists encode into Metal at submission, on the queue's own thread, so the submitting thread keeps going.
They can instead encode when their recording ends, on the thread that recorded them.

| Variable | Effect |
| --- | --- |
| `MVK_CONFIG_PREFILL_METAL_COMMAND_BUFFERS=1` | Encode command lists when their recording ends (at most half the queue's Metal command buffers held so). |

### Shared command buffers and render passes

Small submissions share Metal command buffers and render passes:

- **Submissions.** A submission that finds another queued behind it leaves its Metal command buffer open for that
  one, so an engine that executes each command list on its own pays for one Metal command buffer per group and not
  per list. With ray tracing on (`MVK_CONFIG_ENABLE_EXPERIMENTAL_RAY_TRACING=1`) every submission keeps its own.
- **Render passes.** Within a submission, a command list that ends in a rendering which stores its targets hands its
  Metal render pass to the next list when that one begins by loading the same targets.
- **Resolves.** A `ResolveSubresource` that directly follows the rendering into its multisampled source, into a
  destination already in `RESOLVE_DEST`, is done by that render pass as it stores the target, with no pass of its
  own.
- **Dispatches.** Runs of single dispatches separated by UAV barriers go into serial compute encoders, which need no
  barrier between dispatches.
- **Renderings without attachments.** One that only writes buffers and images from its shaders is made as large as the
  viewports and scissors it is drawn with, not as its render area, which VKD3D-Proton gives as 32768 x 32768: Metal goes
  through every tile of that.

| Variable | Effect |
| --- | --- |
| `MVK_CONFIG_COALESCE_SUBMISSIONS=0` | One Metal command buffer per submission. |
| `MVK_CONFIG_COALESCE_SUBMISSIONS_MAX_COMMANDS=n` | A submission of more than n commands is not held for the next one (default 1024). |
| `MVK_CONFIG_COALESCE_SUBMISSIONS_MAX_USEC=n` | The longest a Metal command buffer is held open for later submissions (default 200 µs). |
| `MVK_CONFIG_CONTINUE_RENDER_PASSES=0` | Every command list ends its own Metal render passes. |
| `MVK_CONFIG_CONTINUE_RENDER_PASSES_MAX_DRAWS=n` | A render pass is handed on only up to n draws (default 256): past that, separate passes let the GPU overlap their vertex and fragment work. |
| `MVK_CONFIG_FOLD_RESOLVES=0` | Every resolve runs as a render pass of its own. |
| `MVK_CONFIG_FIT_EMPTY_RENDERING=0` | Renderings without attachments are as large as their render area. |
| `MVK_CONFIG_ADAPTIVE_DISPATCH=0` | Dispatches always go into concurrent compute encoders, with a Metal barrier for each UAV barrier. |

## Presentation

`Present` with a SyncInterval of 2 to 4 holds each frame for that many refreshes (through relative present targets),
so a game capped at half or a third of the refresh rate stays capped. The refresh rate is that of the screen the window
is on, measured again every 30 presents, so it follows the window to another screen and a change of refresh rate.

While frames are generated between the game's own (DLSS Frame Generation) and vertical sync is off, each present is
kept from the last one by the mean time between them, as both frames of a pair are done at nearly the same time. A
frame is held for no longer than that. With vertical sync on, the display spaces them.

| Variable | Effect |
| --- | --- |
| `MVK_CONFIG_MAXIMUM_PRESENT_FRAME_RATE=n` | Show at most n frames a second, for games without a frame cap of their own. Frames are aligned to refreshes, so the rate shown is the refresh rate divided by a whole number, at most n (on 120 Hz, `60` gives 60 and `50` gives 40). |
| `MVK_CONFIG_PRESENT_WAIT_AT_GPU_COMPLETION=1` | A present wait (DXVK's frame latency) ends when the frame's GPU work completes, not when it is on screen. Frames then queue ahead of the display by up to a refresh or two more. |
| `METALSHARP_FRAME_METERING=0` | Show generated frames as soon as they are done. |

### HUDs

DXVK's own HUD works as on other platforms, for Direct3D 11 to 8: `DXVK_HUD=fps,devinfo` (or `full`), or
`dxvk.hud = fps,devinfo` in `dxvk.conf`. Apple's Metal Performance HUD (`MTL_HUD_ENABLED=1`) shows over any game; on
MetalSharp Wine, whose `winemetal.dll` gives DXVK a way to add a line to it, DXVK names its version and the API it runs
there too.

## Reported features

The first two leave out features that run slowly here, for games that pick a faster path without them. The others turn
ray tracing on, set what it keeps, try mutable descriptors and test the Metal 3 paths:

| Variable | Effect |
| --- | --- |
| `MVK_CONFIG_RAY_TRACING_MIN_APPLE_FAMILY=9` | Report no ray tracing on GPUs before Apple family 9, which trace rays in compute. |
| `MVK_CONFIG_CONSERVATIVE_RASTERIZATION=0` | Report no conservative rasterization, which is emulated. D3D12 feature level 12_1 needs it, so 12_0 is reported. |
| `MVK_CONFIG_ENABLE_EXPERIMENTAL_RAY_TRACING=1` | Turn on MoltenVK's ray tracing pipelines: feature level 12_2 and DXR 1.1. |
| `MVK_CONFIG_ACCELERATION_STRUCTURE_SERIALIZATION` | Which acceleration structure builds keep a copy of their geometry, which serializing one needs: `0` none, `1` all, `2` those after the app first makes a serialization query pool. The default is `1`, and `2` for VKD3D-Proton. |
| `VKD3D_MOLTENVK_MUTABLE_DESCRIPTORS=1` | Have VKD3D-Proton use `VK_EXT_mutable_descriptor_type`: one binding for all of a descriptor heap's views, instead of one for each type. Not tested with games. |
| `METALSHARP_METAL_VERSION=3` | Run MoltenVK as on macOS 14 and 15 (no MSL 4.0, Metal 4 family features, sampler reduction or sparse resources), to test the Metal 3 paths on a newer system. |

### Acceleration structure builds and ray dispatches

Builds, refits and instance conversions recorded together run in one Metal encoder, where the GPU overlaps them, and
only a barrier that they need ends it. A build that keeps a copy of its geometry for serialization makes it on the GPU
timeline in the same pass, and a rebuild or refit of the same size reuses the buffer.

`vkCmdTraceRaysKHR` runs in 8x8 tiles, which keeps neighbouring rays together; indirect dispatches run in rows. A
pipeline whose hit groups are all triangles with no any-hit shader traces as if its geometry were opaque, unless the
ray's flags ask otherwise: nothing could tell the difference, and Metal skips its intersection functions.

Acceleration structures can be placed in sparse buffers: their storage is then a Metal buffer of their own.

Recursion can go 31 levels deep, as in Direct3D 12. A pipeline's call stack is as deep as it asks for, so one that asks
for less pays for less.

Ray queries in mesh shaders, and in geometry shaders, which run as mesh shaders, get their threadgroups filled up to
whole SIMD-groups with idle threads. Metal's ray queries lose hits there in SIMD-groups that aren't full.

With Metal argument buffers, acceleration structures can be bound after the descriptor set is used in a recording
(`descriptorBindingAccelerationStructureUpdateAfterBind`), up to a million of them.

What Metal's ray tracing does differently:

- A ray that passes exactly through the shared corner of several boxes can miss them.
- A ray that passes exactly through the edge two triangles share hits both, so an any-hit shader runs for each.
- Any-hit and intersection shaders can't use ray queries: pipelines whose shaders do aren't created.

### Linear images

Metal can't back a 1D, 3D, mipmapped or array image with linear memory, so creating one with linear tiling fails, and
some games quit when it does (Red Dead Redemption 2, during its first load). With
`MVK_CONFIG_LINEAR_TILING_FALLBACK=1` such an image is created with optimal tiling instead. What the host writes to
its memory then reaches the image when the memory is flushed, as for any optimal image in host-visible memory.

### Cooperative matrices

On Apple7 GPUs and later, with macOS 14 or later, MoltenVK offers `VK_KHR_cooperative_matrix`,
`VK_KHR_shader_bfloat16`, `VK_EXT_shader_float8`, `VK_EXT_cooperative_matrix_maintenance1` and
`VK_EXT_shader_ocp_microscaling_types` for native Vulkan programs (machine learning runtimes such as ncnn and llama.cpp's Vulkan backend, and upscalers). A cooperative matrix
becomes a Metal `simdgroup_matrix`: 8x8x8, in subgroup scope, in compute shaders only. The types it reports are FP16 x FP16 + FP16, FP16 x FP16 + FP32, FP32 x FP32 + FP32,
BF16 x BF16 + BF16 and BF16 x BF16 + FP32, and for FP8 (E4M3 and E5M2) any pair of FP8 types + FP16 or FP32, and
E4M3 x E4M3 + E4M3 and E5M2 x E5M2 + E5M2. Matrix sizes may be specialization constants. Direct3D games don't use them.

Metal has no 8-bit floating-point type, so an FP8 value is its bits, and shaders convert to and from FP8 in software,
rounding to nearest even (and saturating where the conversion is decorated to). An FP8 matrix holds its values as
halfs, which represent every E4M3 and E5M2 value exactly: it multiplies at FP16 speed, not faster, and an FP8
accumulator adds in FP32, then rounds.

`VK_EXT_cooperative_matrix_maintenance1` has all five of its features. Metal's SIMD-group matrices have no
reductions, transposes or per-component operations, so shaders move each invocation's two components between the
invocations of the SIMD-group: a row reduction takes 2 shuffles, a column reduction 6, a whole-matrix reduction 5,
and a transpose 4. Converting between uses without a transpose costs nothing. 2x2 reductions, which make 4x4 matrices,
are not supported, since the matrices are 8x8 only. `vkGetPhysicalDeviceCooperativeMatrixProperties2EXT` reports
the same types for subgroup scope at the SIMD-group width (32) or a varying subgroup size, and none for saturating
accumulation, which applies only to integer types.

`VK_EXT_shader_ocp_microscaling_types` has all four of its features: FP4 (E2M1), FP6 (E2M3 and E3M2), E8M0 and
MXINT8, the element and scale types of OCP microscaling formats such as MXFP4. Shaders only move these values and
convert them to wider types, so like FP8 values they are their bits (FP4 and FP6 in the low bits of a byte), and
conversions decode them to FP32 in software, exactly, then round to FP16, BF16 or FP8 where they convert to those
(every E8M0 value is an FP32, the smallest a denormal, and kept). Unpacking FP4 and FP6 values from integers
(`OpBitcastExtractEXT`, and bitcasts between their vectors and integers) is shifts and masks. The extension adds no
cooperative matrix types.

### Maintenance extensions

MoltenVK has `VK_KHR_maintenance1` through `VK_KHR_maintenance12`. `VK_KHR_maintenance11` needs an Apple GPU.
What 10 to 12 do here:

- **Depth/stencil resolves.** `vkCmdResolveImage2` resolves depth and stencil images with the modes
  `VkResolveImageModeInfoKHR` names: depth with sample zero, min or max, and stencil with sample zero. It can resolve
  one aspect and leave the other as it was. A region that isn't the whole level resolves into a scratch image first,
  then copies to the destination. Copying one aspect of a depth/stencil image now goes through a buffer, which
  keeps the other aspect; a texture-to-texture copy would copy both.
- **sRGB vertex attributes.** These decode from nonlinear to linear in the vertex shader. Metal fetches them as
  UNORM. Before, MoltenVK passed the stored values through as they were.
- **Properties.**
  - `resolveSrgbFormatAppliesTransferFunction` is true: Metal averages sRGB samples in linear space. It can't be
    switched off, so `resolveSrgbFormatSupportsTransferFunctionControl` is false.
  - `rgba4OpaqueBlackSwizzled` is false. Metal's opaque black border colour for `ABGR4Unorm`, which the 4-bit RGBA
    formats use, swaps red and alpha.
  - `maxInputAttachmentIndex` is `maxPerStageDescriptorInputAttachments`.
- **Single-layer aliasing.** With `VK_IMAGE_CREATE_ALIAS_SINGLE_LAYER_DESCRIPTOR_BIT_KHR`, a 2D view can be used as a
  2D array in a shader, and a one-layer 2D array view as 2D. Apple GPUs take either type of texture as the other,
  which is why `VK_KHR_maintenance11` needs one.
- **Queues.** Every queue family copies depth and stencil, and reports an image transfer granularity of (1,1,1).
  `pQueuePriorities` may be NULL.
- **`vkCmdEndRendering2KHR`** is supported.

### Long vectors

`VK_EXT_shader_long_vector` lets shaders use vectors of any number of components, not only two to four. Direct3D's
Shader Model 6.9 long vectors need it under vkd3d-proton. Metal's vectors have two to four components, so a longer
one (or a one-component one) becomes `spvVec<T, N>`, an array of N components. Its operators, and the Metal functions
a shader calls on it, work a component at a time. Like an array, it's aligned as its component type and takes N of
them, so it matches std430, scalar and std140 buffer layouts. An array of them with a larger stride, as std430 and
std140 give, has padded elements. `maxVectorComponents` is 1024, Direct3D's limit. Since these are arrays, this is
not a hardware limit. A vector whose component count is a specialization constant is not supported. The loops over a
long vector's components are unrolled. In threadgroups of more than 64 threads, Metal can corrupt long vectors kept
on a thread's stack: threads read other threads' values. Unrolled, the vectors stay in registers.

### Cooperative vectors

`VK_NV_cooperative_vector` and `VK_EXT_cooperative_vector` let a shader multiply a vector by a matrix in memory, the
building block of small neural networks in shaders. Metal has no such instruction, so a cooperative vector is a Metal
vector or a long vector, and each operation is a loop over the matrix. Performance is that of ordinary shader code.

The EXT extension's API is the NV one's under new names, with a feature structure of its own. Its SPIR-V loads a
matrix into an abstract value before multiplying by it, and makes an outer product into an abstract accumulator
before adding it to memory. MoltenVK's loaded matrix is where the matrix is in memory, which can't change while the
shader runs, and its accumulator holds the outer product's two vectors.

- **Types.** Supported: the 17 combinations of input, matrix and result types that the extension describes, each with
  and without transposing. These include FP16, FP32, FP8 (E4M3 and E5M2), 8-bit integers and packed 8-bit integers.
  Integer products sum in 64 bits, which wrap to the result type. When converting to a narrower input interpretation,
  floats round to nearest even and integers clamp. An EXT bias converts to the result type the same way, and the EXT
  instructions' signedness operands apply.
- **Matrix layouts.** Row-major, column-major, and the inferencing and training optimal layouts. The optimal layouts
  are row-major and tightly packed, with sizes padded to a multiple of 64 bytes. `vkConvertCooperativeVectorMatrixNV`
  converts on the host and `vkCmdConvertCooperativeVectorMatrixNV` in a compute dispatch. Both convert between
  layouts and between FP32, FP16 and FP8.
- **Training.** `OpCooperativeVectorOuterProductAccumulateNV`, `OpCooperativeVectorReduceSumAccumulateNV` and
  `OpCooperativeVectorMatrixAccumulateEXT` add into memory atomically, in FP16 or FP32.
- **Stages.** Every stage. Geometry shaders run as mesh shaders, whose compiler crashes if a buffer's first access is
  through a pointer of another type, so there each matrix and vector is read once through its own type first.
- **Limits.** `maxCooperativeVectorComponents` is 256: Metal's compiler fails on some shaders with 1024 8-bit
  components. A vector's component count can be a specialization constant, whose value is fixed when the pipeline is
  made; an EXT matrix type with specialization constant operands is not supported.
  `cooperativeVectorRobustBufferAccess` is not supported: matrix accesses aren't bounds checked.
- **Ray tracing stages.** Matrix multiplies are separate functions there, not inlined as elsewhere: Metal's compiler
  fails on a ray tracing shader with several inlined.

### Shader execution reordering

`VK_EXT_ray_tracing_invocation_reorder` comes with ray tracing pipelines (`MVK_CONFIG_ENABLE_EXPERIMENTAL_RAY_TRACING=1`).
Metal has no execution reordering, so `rayTracingInvocationReorderReorderingHint` is
`VK_RAY_TRACING_INVOCATION_REORDER_MODE_NONE_EXT` and the reorder instructions do nothing. Hit objects work. Tracing
into one runs the any-hit and intersection shaders. Executing it runs the closest-hit or miss shader. A hit object can
also be recorded from a ray query or made as a miss. Motion blur variants are not supported, since MoltenVK has no
motion blur.

### 64-bit atomics in ray tracing shaders

Every ray tracing stage can use 64-bit atomics on buffers, as the radiance cache (SHaRC) in RTX Remix does. They go
through the lock table the other stages use, whose address is in each dispatch's record (`tests/vk/rtatomic64.c`).

### Variables read before they are written

In SPIR-V such a variable has some value. In MSL reading it is undefined behavior, and Metal's compiler then takes the
code that leads there as never run. NVIDIA's texture decompressor (RTX IO, in RTX Remix games) has one lane take a turn
and broadcast it from a variable the other lanes leave unset: every lane ran that one lane's code, and the decompressor
never ended. Shader variables therefore start at zero, except arrays of more than 16 elements
(`tests/vk/undefbroadcast.c`).

### Descriptor heaps

`VK_EXT_descriptor_heap` replaces descriptor sets with two heaps in buffers, one for resources and one for
samplers, that applications write descriptors into themselves. vkd3d-proton 3.2 uses it by default when a driver has
it. It needs residency sets (macOS 15 or later) and tier 2 argument buffers: every resource stays resident through the
device's residency set, since a heap can name any of them.

- **Descriptors.** An image, sampler or texel buffer descriptor is its Metal resource ID: 8 bytes. A uniform or storage
  buffer descriptor is its address and size, and so is an acceleration structure's: 16 bytes. A Y'CbCr image takes
  one descriptor per plane (`combinedImageSamplerDescriptorCount`). Image views, texel buffer views and samplers
  made for descriptors are cached by their create info. An image view lives as long as its image. A texel buffer view
  is made from its memory, not the buffer whose address it was written from, so it stays valid while any buffer
  bound to that memory still has the address. Each distinct sampler written with `vkWriteSamplerDescriptorsEXT`
  stays until the device is destroyed, and Metal allows about 2,000 of them; embedded samplers don't count.
- **Shaders with descriptor sets.** A pipeline made with `VK_PIPELINE_CREATE_2_DESCRIPTOR_HEAP_BIT_EXT` maps each
  set and binding to the heaps with `VkShaderDescriptorSetAndBindingMappingInfoEXT`. Every source is supported: a
  constant offset, an index in push data, behind an address in it or in the shader record, an array of indices, data
  in the heap, push data or the shader record, and buffer and acceleration structure addresses. Embedded samplers,
  Y'CbCr ones included, become constexpr samplers compiled into the shader. Untyped access chains can point into a
  mapped resource from any function: helper functions take its descriptor's address. Robust buffer access checks
  buffers against the sizes in their descriptors; uniform data in the heap, push data or the shader record, and
  buffers at addresses, aren't checked.
- **Acceleration structures.** A shader finds the structure from its address through the table of acceleration
  structure addresses, as it does for `OpConvertUToAccelerationStructureKHR`.
- **Ray tracing pipelines** (which need `MVK_CONFIG_ENABLE_EXPERIMENTAL_RAY_TRACING=1`) take the bound heaps and the
  push data from the dispatch of `vkCmdTraceRaysKHR`.
- **Shaders that use the heaps.** `SPV_EXT_descriptor_heap` shaders (untyped pointers into `ResourceHeapEXT` and
  `SamplerHeapEXT`, `OpBufferPointerEXT`, `OpConstantSizeOfEXT`, `ArrayStrideIdEXT` and `OffsetIdEXT`) read the heaps as
  bytes. Storage images loaded from a heap are read-write, and 64-bit image atomics work on them.
- **Push data.** `vkCmdPushDataEXT` writes up to 4 KB (`maxPushDataSize`, which is `maxPushConstantsSize`).
- **Limits.** The resource heap holds up to 4 GB, the sampler heap 4096 samplers. No range is reserved. Null image
  descriptors report a size of 0. Capture and replay is not supported: Metal assigns resource IDs, and a
  resource can't be made again with the one it had.
- **Not supported.** Shaders with arrays of arrays of descriptors in the heaps: creating such a pipeline fails.

### Other shader extensions

- **`VK_KHR_shader_untyped_pointers`.** Untyped pointers are byte pointers in Metal. Loads, stores, copies and atomics
  through them read and write the bytes their types lay out, at the offsets the access chains compute.
- **`VK_KHR_device_address_commands`.** Copies between memory and images, fills, updates, vertex and index buffer
  binds, indirect draws and dispatches, and query result copies take device addresses. MoltenVK finds the buffer that
  holds each range, and drops a command whose range no buffer holds. Like buffer device addresses, it needs macOS 13.
- **`VK_KHR_pipeline_library_group_handles` and `VK_EXT_pipeline_library_group_handles`.** Ray tracing pipeline
  libraries have shader group handles, which the pipelines linking them keep.
- **`VK_EXT_shader_subgroup_partitioned`.** A partition's mask comes from a ballot loop that takes the invocations
  equal to the first one left (floats that compare equal, or have the same bits, share one). Partitioned reductions
  and scans have each invocation read the others in its partition. Metal's compiler can merge a floating-point
  subgroup reduction in a branch with the same one outside it, which gives the CTS's float partitioned cases wrong
  reference values: they fail, though the partitioned results are right.
- **`VK_EXT_shader_split_barrier`.** The arrive does nothing and the wait is a whole Metal barrier, which every
  invocation reaches after arriving.
- **`VK_EXT_shader_replicated_composites`.** Replicated vectors, matrices, arrays (including arrays of arrays), structs
  and cooperative matrices, as constants, specialization constants and values. A cooperative matrix specialization
  constant can't live in Metal's constant address space, so it's filled from its scalar where it's used.
- **`VK_EXT_shader_uniform_buffer_unsized_array`.** A uniform buffer's last member can be a runtime array: it's declared
  with one element and indexed past it, like a storage buffer's.
- **`VK_GOOGLE_hlsl_functionality1`, `VK_GOOGLE_decorate_string` and `VK_GOOGLE_user_type`.** The decorations they add
  are annotations, which shader conversion ignores.
- **`VK_KHR_workgroup_memory_explicit_layout`.** The Block variables in workgroup memory alias: each is a reference into
  one threadgroup array as large as the largest, laid out at its members' offsets as a buffer is. Scalar layout, 8-bit
  and 16-bit access are supported. A variable pointer to an array that an `OpPhi` or `OpSelect` picks doesn't compile
  yet, which fails the CTS's `copy_memory.variable_pointers`.
- **`VK_EXT_shader_64bit_indexing`.** Shaders index with 64-bit values where the SPIR-V does.

### Other extensions

- **`VK_AMD_buffer_marker`.** A marker is written once the commands before it are done, whatever stage it names. Inside a
  render pass, the Metal render pass ends for the write and starts again, keeping its attachments.
- **`VK_EXT_shader_module_identifier`.** An identifier is the SPIR-V's size and two hashes of it. MoltenVK keeps no
  shaders by identifier, so a pipeline whose stages give only identifiers returns `VK_PIPELINE_COMPILE_REQUIRED`, which
  the extension allows.
- **`VK_EXT_depth_bias_control`.** `vkCmdSetDepthBias2EXT` with the default representation, which is
  `vkCmdSetDepthBias`'s. The float and forced-UNORM representations and exact bias aren't supported.
- **`VK_EXT_map_memory_placed`.** A placed mapping shares the memory's pages at the address given, with
  `mach_vm_remap`, so the GPU and the placed mapping see the same memory. The alignment is the page size (16 KB on
  Apple Silicon). Whole memory and ranges can be placed, and unmapping with `VK_MEMORY_UNMAP_RESERVE_BIT_EXT` leaves
  the range reserved and inaccessible.
- **`VK_KHR_external_memory_fd` and `VK_KHR_external_semaphore_fd`.** Memory and binary semaphores as file
  descriptors, for other `VkDevice`s, other processes and MetalCL's OpenCL (macOS).
  - Memory is a POSIX shared memory object that each side maps and wraps in a `MTLBuffer`, so nothing is copied.
  - Images have their texels in rows in that memory, whatever their tiling. A 1D or 2D color image with one level and
    one layer is a linear texture on the memory. Metal has no such textures for 3D images, arrays, mipmaps and depth:
    those have a texture of their own, copied to and from the memory at the queue family ownership transfers to and
    from `VK_QUEUE_FAMILY_EXTERNAL`.
  - A semaphore is a page of shared memory that counts its signals and waits. Inside one process the GPU waits for a
    `MTLSharedEvent`; between processes the signal goes through the CPU. Timeline semaphores and fences have no
    descriptors.
- **Devices that exist at the same time** have Metal queues of their own. They used to share them, and a wait that one
  submitted held back the signal that another submitted after it.
- **`VK_KHR_unified_image_layouts`.** Metal has no image layouts, so every layout works for every use, video decoding's
  included.
- **`VK_KHR_copy_memory_indirect`.** Copies to memory and to images from commands in device memory, by compute
  kernels. Copies to images go through a staging buffer.
- **`VK_EXT_memory_decompression`.** GDeflate 1.0, by a compute kernel: a 32-thread threadgroup per region, one thread
  per GDeflate lane. It needs buffer device addresses (macOS 13). Barriers treat the decompression stage as a copy.
- **`VK_EXT_primitive_restart_index`.** Only with the Metal private API (`MVK_CONFIG_USE_METAL_PRIVATE_API=1`), which
  sets Metal's restart index. Index conversion, adjacency rewrites and the geometry stage restart at it too.
- **`VK_EXT_vertex_attribute_robustness`.** A vertex input with no attribute reads (0, 0, 0, 1).
- **`VK_EXT_depth_clamp_control`, `VK_EXT_depth_clamp_zero_one` and `VK_KHR_depth_clamp_zero_one`.** Depth clamps to
  the viewport's range, to [0, 1], or to a range the app sets.
- **`VK_EXT_attachment_feedback_loop_layout` and `VK_EXT_attachment_feedback_loop_dynamic_state`.** Metal has no
  layouts, so an attachment can be sampled while it's rendered to as it can in the general layout.
- **`VK_KHR_pipeline_executable_properties`.** Each stage is an executable, with its MSL as its internal representation.
- **`VK_EXT_extended_dynamic_state3`: depth clip range and tessellation domain origin.** Both change the shaders, so a
  pipeline that makes them dynamic is built once for each value it can take (up to four times), and draws use the
  build that matches the state set.
- **`VK_EXT_vertex_input_dynamic_state`.** The vertex input state is part of Metal's pipeline and of the vertex shader's
  code, so a pipeline is built for each vertex input state it is drawn with, at the first draw that uses it. That draw
  waits for the build; later ones find it. Apps that know their vertex layouts should keep them in the pipeline.

- **`VK_EXT_graphics_pipeline_library`.** Metal compiles whole pipelines, so a library holds its part of the state and
  linking compiles the pipeline. `graphicsPipelineLibraryFastLinking` and
  `graphicsPipelineLibraryIndependentInterpolationDecoration` are false. DXVK and VKD3D-Proton need the second, so they
  go on making whole pipelines.
- **`VK_KHR_pipeline_binary`.** A binary holds a pipeline's SPIR-V and the MSL it was converted to, so a pipeline made
  from one skips the conversion. There is one per pipeline, and no internal cache to look keys up in.
- **`VK_EXT_mutable_descriptor_type`.** Bindings of samplers, images, texel buffers and buffers in any mix, each
  descriptor one 64-bit resource. It needs Metal 3 argument buffers and residency sets (macOS 15). VKD3D-Proton keeps a
  binding per type, which is what games have been tested with; `VKD3D_MOLTENVK_MUTABLE_DESCRIPTORS=1` has it use mutable
  bindings instead.
- **`VK_EXT_blend_operation_advanced`.** Every operation, on every color attachment, coherently. Metal has none of them,
  so the fragment shader reads the attachment and blends. It needs an Apple GPU.
- **`VK_EXT_custom_resolve`.** A rendering with a custom resolve is two Metal render passes: one up to
  `vkCmdBeginCustomResolveEXT`, and one that draws into the resolve attachments and reads the others.
- **Subgroups in geometry shaders.** They run as mesh shaders, which have them.

### Video decoding

`VK_KHR_video_queue`, `VK_KHR_video_decode_queue`, `VK_KHR_video_decode_h264`, `VK_KHR_video_decode_h265`,
`VK_KHR_video_decode_av1` and `VK_KHR_video_decode_vp9` decode H.264, H.265, AV1 and VP9 with VideoToolbox, on the first
queue family:

- **H.264.** 8-bit 4:2:0 progressive streams, in the Baseline, Main and High profiles, up to 4096x4096 and level 5.2.
- **H.265.** 4:2:0 streams in the Main (8-bit) and Main 10 (8 or 10-bit) profiles, up to 8192x4320 and level 6.0.
- **AV1.** 4:2:0 streams of the Main profile in 8 or 10 bits, film grain included, on GPUs that decode it (M3 and later).
- **VP9.** 4:2:0 streams of profile 0 (8-bit) and profile 2 (10-bit), from 64x64 up to 8192x4352 and level 6.0, where
  macOS has its hardware decoder. A stream can change its size at a key frame. VideoToolbox has no way to change it
  between key frames, as some video calls do: those pictures fail, with a warning, until the next key frame.
- 8-bit pictures are `VK_FORMAT_G8_B8R8_2PLANE_420_UNORM` images, 10-bit ones
  `VK_FORMAT_G10X6_B10X6R10X6_2PLANE_420_UNORM_3PACK16`. Metal's multi-planar images have one layer, so the decoded
  picture buffer must be separate images (`VK_VIDEO_CAPABILITY_SEPARATE_REFERENCE_IMAGES_BIT_KHR`).
- A decode waits in the GPU's timeline for VideoToolbox, then copies the decoded planes into the output image. The
  session keeps its own reference frames, so the DPB images aren't read; they're written like the output.
- `VK_KHR_video_maintenance1` and `VK_KHR_video_maintenance2`: images and buffers made for any profile, and parameter
  sets given with each picture instead of in a session parameters object.
- Pictures are decoded whole. What a stream's cropping cuts off is there too, as Vulkan leaves cropping to the app.
- Sessions and their parameters need no device memory. Queries say whether each picture was decoded.

### Video encoding

`VK_KHR_video_encode_queue`, `VK_KHR_video_encode_h264` and `VK_KHR_video_encode_h265` encode with VideoToolbox's hardware
encoder, on the first queue family. It needs macOS 13 and an Apple GPU.

- **H.264.** 8-bit 4:2:0 in the Main and High profiles, up to 4096x2304.
- **H.265.** 4:2:0 in the Main (8-bit) and Main 10 (10-bit) profiles, from 128x64 up to 8192x4320.
- **Pictures.** I and P, of one slice. A P picture can refer to one picture. VideoToolbox can only predict from the
  picture it encoded last, so a P picture that names another one is coded without prediction, as an I slice: it decodes
  correctly and takes more bits. VideoToolbox has no B pictures in this mode.
- **Rate control.** Constant QP from 1 to 51, constant and variable bitrate, and the default. One layer.
- **Parameter sets.** The coding tools are VideoToolbox's choice, so the app's parameter sets are overridden to match them.
  Apps have to write the ones `vkGetEncodedVideoSessionParametersKHR` returns, as Vulkan requires. H.265 key frames also
  bring them along when they were overridden, for apps that write their own.
- The reconstructed pictures stay in VideoToolbox, so DPB images aren't written.
- Feedback queries give the offset, the size, and whether parameter sets were overridden, with a status.
- AV1 can't be encoded: VideoToolbox has no AV1 encoder.


## CPU paths on Apple Silicon

The arm64 package's ARM64X builds have no SSE2, so VKD3D-Proton's and DXVK's SIMD paths run on NEON there: descriptor
copies (CopyDescriptors finds each descriptor set's runs with bit scans), non-temporal descriptor writes (STNP), the
Metal Shader Converter's per-draw root argument pushes, spin waits (`isb`), D3D9 constant updates and d7vk's software
vertex processing.
