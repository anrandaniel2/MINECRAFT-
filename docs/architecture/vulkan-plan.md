# Native Vulkan renderer: architecture and migration plan (Phase 2)

Companion to `vulkan-audit.md` (what exists today). This document fixes the new
backend's boundaries and the order in which the wgpu backend is replaced. Phase 3
(the foundation in `crates/render-vulkan`) implements the parts marked *foundation*;
everything else is specified here so later phases do not renegotiate the design.

## Principles

* **Direct `ash`, no wrapper crate.** `ash` is already in the lock graph (0.38.0,
  transitive via `gpu-allocator`/`wgpu-hal`), so depending on it directly adds no new
  packages. `gpu-allocator` is deliberately *not* used: the memory manager is small,
  exists to be measured, and its policy (block sizes, growth) must be Cinnabar's.
* **The backend owns the GPU; nobody else does.** Device, queues, memory, pipelines,
  descriptor pools, command pools, swapchain and frame synchronization live in
  `render-vulkan`. Gameplay, networking and publication never name a `vk::` type.
* **Consume engine-free data.** Inputs are the existing CPU-side streams
  (`meshing` packed quads/lighting, `render-model` geometry, `render-api` values) and
  the shaderpack crate's validated `naga` modules. `render-vulkan` never depends on
  `render-scene`, Bevy or wgpu (enforced by `tools/architecture/policy.toml`:
  only listed engine crates may reach Bevy/wgpu packages).
* **Preserve proven CPU-side systems.** Meshing, chunk residency/publication, pipeline
  warmup requests, and present-mode policy types keep their owners and semantics. The
  migration changes how bytes reach the GPU, not who produces them.
* **Vendor behavior is data, not branches scattered through draw code.** A
  `VendorProfile` derived from the physical device's vendor id carries SPIR-V options,
  pipeline-compile serialization, and culling/draw-mode gates. Unsupported or
  unproven paths fall back to the generic Vulkan path.
* **No per-frame GPU allocation.** Resources are persistent; uploads go through a
  staging ring (foundation: synchronous one-time copies; terrain phase: ring buffers
  per frame slot). Synchronization is frame-fence based; the only waits are on fences
  for slots being reused.

## Crate layout

New crate `crates/render-vulkan` (package `render-vulkan`), registered in the root
`Cargo.toml` workspace members, `tools/architecture/policy.toml`, and
`docs/architecture/workspace.md`.

| Module | Owns |
| --- | --- |
| `vendor` | `GpuVendor`, `VendorProfile` (SPIR-V version, varying labelling, compile serialization, culling/draw gates) and its tests. |
| `device` | Entry/instance creation, physical-device enumeration and scoring, queue-family selection, logical device + queues, `DeviceCaps`. |
| `memory` | Block suballocator: per-memory-type blocks, aligned first-fit free ranges with coalescing, allocation statistics. Vulkan calls isolated behind the pure range logic so the logic is unit-tested without a GPU. |
| `shader` | `naga` → SPIR-V compilation (WGSL directly, or a validated `naga::Module` for shader packs) under a vendor profile. |
| `pipeline` | Shader-module creation, pipeline layouts, graphics (later compute) pipeline creation through the persistent `VkPipelineCache`, render passes. |
| `frame` | Per-slot command pools/buffers, semaphores and fences; frames-in-flight policy. |
| `swapchain` | Surface creation from `raw-window-handle` values (Win32/Xlib/Wayland/Android) and swapchain create/recreate/acquire/present. |
| `renderer` | The owning `Renderer`: device + allocator + pipeline cache + frames + tracking of live buffers/images for ordered teardown; buffer/image creation, one-time upload/download helpers. |

Allowed local dependencies (policy): `render-api`, `render-model`. Nothing else —
in particular not `render-scene`, `chunk-pipeline`, `client-world` or `protocol`,
matching the current `render` crate's forbidden transitive edges.

## Device and queue selection

* Instance API version: request 1.3, floor at 1.1 (present/composition needs).
  Compatibility with older mobile drivers is by *not requiring* 1.3-only features:
  dynamic rendering and synchronization2 are enabled only when the device reports
  them, and the render-pass path remains the default.
* Extensions enabled conditionally from the enumerated list: `VK_KHR_swapchain`
  (only with a surface), `VK_KHR_draw_indirect_count` when present (terrain wants
  counted indirect draws; the fixed-size zero-instance form is the fallback).
  Portability enumeration is requested on Apple platforms. Validation layers are
  enabled only when explicitly configured and present.
* Physical-device scoring prefers, in order: required graphics queue (and present
  support when a surface exists), discrete GPU, integrated GPU, virtual/other.
  The scoring function is pure and unit-tested; vendor quirks never affect selection,
  only the resulting `VendorProfile`.
* Queues: one graphics queue (present-capable when windowed). A distinct
  transfer/compute family is recorded when one exists for later asynchronous uploads;
  it is not required.

## GPU memory manager

Replaces wgpu's implicit allocator policy (the 4–16 MiB manual blocks in
`device_settings.rs` were a workaround for it) with an explicit one:

* Blocks are per memory type, sized between 4 MiB and 256 MiB (larger allocations get
  a dedicated block). Ranges are first-fit with alignment padding returned to the free
  list; frees coalesce neighbours.
* Allocations carry `(memory_type, block, offset, size)`; buffers/images bind at their
  sub-offset. The allocator is `&mut`-owned by the renderer (single submission thread),
  so there are no locks and no atomics on the alloc path.
* Statistics (live bytes/blocks/allocations) are exposed for the benchmark harness —
  the Vulkan analogue of today's upload attribution in `queue_writes.rs`.
* Freeing GPU work requires the owning frame fence to have been signalled; the frame
  module enforces slot reuse ordering, and arena code (terrain phase) will retire
  ranges through the same fence discipline instead of `vkDeviceWaitIdle`.

## Frame model

Frames-in-flight defaults to 2 (3 only if measurement on a target shows it wins;
latency matters more than the extra slot). Each slot owns a command pool + primary
command buffer, an image-available semaphore, a render-finished semaphore and a fence
created signalled. The frame loop mirrors today's ordering wins:

1. Wait the slot fence, reset the slot's command buffer.
2. Prepare uploads/submission for this frame (overlaps swapchain wait, as
   `swap_chain.rs` defers acquisition until after preparation today).
3. Acquire the swapchain image, record, submit with the fence, present.

Present-mode preference comes from the existing policy types in `render-api`
(FIFO guaranteed; mailbox/immediate only where the surface offers them), preserving
the remedies in `present_mode.rs` at the application layer.

## Shaders and pipelines

* Source continues to be WESL composed to WGSL (existing `shader_source`) and
  shader-pack GLSL translated by the `shaderpack` crate. Both end at validated
  `naga` modules, which the backend compiles to SPIR-V itself:
  * Adreno/Mali proprietary drivers: SPIR-V 1.3, no varying labelling on Adreno —
    the same options `shader_safety/spirv_tests.rs` already proves out, now selected
    from the physical device instead of a test matrix.
  * Bounds-check policies stay `Restrict` for index/buffer/image accesses.
* Pipeline creation is serialized on the vendors whose drivers compile one pipeline
  per device at a time (Mali, affected PowerVR, proprietary Adreno) — a property of
  the device, applied in one place.
* `VkPipelineCache` is created from the app's existing pipeline-cache directory
  (`RendererSetup.pipeline_cache_dir`) and its data written back, so warmup persists
  across runs exactly as today. Cache data is keyed by driver/device naturally by
  Vulkan; see risks.

## Terrain mapping (Phase 4 sketch, unchanged data)

| wgpu today (`crates/render/src/chunk`) | Vulkan backend |
| --- | --- |
| Persistent arena buffers (quads, geometry stream, origins, biome, indexes, indirect + offset mirror) | Same byte layouts in suballocated `VkBuffer`s; one descriptor set per stream class |
| `ChunkGpuArena` growth with full-shadow copies | Same growth policy initially (measure), then range-relocation without shadows if profiling indicts copies |
| GPU cull compute + multi-draw indirect (count or fixed) | Compute pipeline + `vkCmdDrawIndexedIndirectCount` when `VK_KHR_draw_indirect_count` was enabled, else fixed-size; **CPU culling on Mali/PowerVR** (vendor profile), **direct draws on proprietary Adreno** (vendor profile) |
| Queue writes per publication | Staging-ring upload folded into the ring's one-time/asynchronous copy, budgeted identically |

The packed-quad vertex reconstruction, biome/light indexing and visibility admission
stay in shaders/CPU code with the same inputs; only the binding machinery changes.

## Surfaces (Phase 3 foundation, completed in Phase 7)

`swapchain.rs` creates `VkSurfaceKHR` from `raw-window-handle` values: Win32
(`VK_KHR_win32_surface`), Xlib and Wayland (`VK_KHR_xlib_surface` /
`VK_KHR_wayland_surface`), Android (`VK_KHR_android_surface`). Apple platforms report
an unsupported-surface error in the foundation; MoltenVK/portability-subset handling
is a Phase 7 item gated on the existing Apple GPU identity rules in `render-api`.

## Phased migration with exit criteria

| Phase | Deliverable | Exit gate |
| --- | --- | --- |
| 3 Foundation | `render-vulkan` crate: device/queues, allocator, pipeline cache, frames, surface+swapchain, offscreen triangle render + readback test | `cargo check --tests -p render-vulkan`; GPU test renders and reads back expected pixels where a device exists; pure-logic tests pass everywhere |
| 4 Terrain | Arena buffers, uploads, cull compute, indirect/direct draws, terrain shaders via naga→SPIR-V | `terrain_pixels_`-equivalent captures match wgpu output; Mali/PowerVR CPU-cull and Adreno direct-draw gates active from vendor profile |
| 5 Complete rendering | Actors/UI/particles/weather/clouds/post ported consumer by consumer | Per-system pixel/unit tests at parity with the wgpu path |
| 6 Mobile optimization | Vendor-profile tuning driven by on-device profiles (Mali Offline Compiler, Adreno/PowerVR counters where available) | Each optimization lands with before/after measurements on the named GPU class; generic fallback retained |
| 7 Migration | App composition selects the Vulkan backend; wgpu backend deleted subsystem by subsystem | Full client feature matrix green on the new path; wgpu/Bevy-render code removed only where replaced |
| 8 Validation | Benchmark protocol below on desktop + each mobile vendor class | Reported improvements measured, not asserted; sustained (thermal) runs included |

The wgpu backend stays functional until its replacement passes the same phase gate;
there is no flag-day rewrite.

## Benchmark protocol (Phase 8 preview)

Identical resolution, render distance, world, camera path, settings and refresh rate
for both backends. Metrics from `docs/benchmarks.md`: average/1%/0.1% low FPS,
frame-time p50/p95/p99, CPU stage splits, sampled GPU spans, RSS, plus the backend's
own counters (draws, pipeline switches, descriptor updates, upload bytes, allocation
count, pipeline compile time). Tools: criterion benches for CPU costs, the
`cinnabar-mcp` resident-render benchmark for frame/GPU time, `packaging/android/`
scripts for on-device runs, sustained sessions for thermal behaviour. No number is
reported without the run that produced it.

## Risks and open questions

* **Pipeline cache portability**: cache blobs are driver/device-specific; a blob from
  one driver version must never be fed to another. The cache header is validated by
  the driver, but corrupt/mismatched blobs cost a full recompile — version the
  on-disk cache by device identity (the app already namespaces by data root).
* **Descriptor indexing**: bindless-style terrain would want
  `descriptorIndexing`; older Mali/Adreno parts restrict it. The design uses per-class
  SSBOs (as today), so nothing depends on it.
* **Dynamic rendering**: 1.3-core on recent parts, an extension elsewhere, absent on
  some shipping mobile drivers. Render passes remain the default; dynamic rendering
  is adopted only per-device after measurement (tile-store behaviour differs by GPU).
* **Surface creation on Apple**: deferred (see above); the wgpu/Metal path carries
  Apple until the portability subset is proven.
* **`render-scene` coupling**: several submission resources encode wgpu formats.
  Porting consumers must translate at the boundary; the new crate's refusal to depend
  on `render-scene` is what forces that translation to stay honest.
* **Validation on tile GPUs**: khronos validation is slow on mobile and some layers
  misreport on proprietary drivers; it stays opt-in, off by default in release.
