# Native Vulkan renderer: audit and plan

Status: Phase 1 (audit) and Phase 2 (architecture) only. No Vulkan renderer code
exists yet. Every claim below was read from the repository at base commit
`431c9792`; items marked **unverified** were not compiled or run.

## 1. Current renderer coupling (measured by grep, base commit)

| Area | Bevy-coupled files | wgpu-coupled files | Notes |
| --- | --- | --- | --- |
| `crates/render/src` | 500 | 334 | Bevy ECS, render graph, `RenderApp`, `PipelineCache`, `Specializer`, `SpecializerKey` |
| `crates/render-scene/src` | 57 | 0 | Resources are Bevy `Resource`/`Component`/`ExtractComponent` |
| `crates/render-model`, `meshing`, `chunk-pipeline` | 0 | 0 | Bevy-free CPU models; the reusable base |
| `crates/render-api` | 0 | 0 | `dependency_free`, std-only contracts |

Shaders: 40 `.wgsl`/`.wesl` sources in `crates/render/src`, composed through
`shader_source::composed` and Bevy's shader loader (`chunk/constants.rs` uses
Bevy `Handle<Shader>` UUIDs).

Renderer modules touching GPU resources: `chunk/` (terrain arena, indirect
commands, tint cache, texture upload, visibility), `actor_render`, `atmosphere_render`,
`cloud`, `far_terrain`, `weather`, `particles`, `viewmodel`, `ui_render`,
`shaderpack`, `swap_chain`/`present_mode`, `upload_staging`/`pool`,
`gpu_allocation`, `world_passes`, `motion_blur`, `transparent`.

## 2. Terrain data path (what a Vulkan port must reproduce)

- Geometry is **not** vertex-buffered. `chunk/pipeline/layouts.rs` binds
  storage buffers: quads (`PackedQuad`, 8 B), lighting sidecars
  (`PackedQuadLighting`, 8 B), model refs (`PackedModelRef`, 16 B), model draw
  refs (8 B), liquid quads (`PackedLiquidQuad`, 16 B), a per-chunk origin table
  (32 B), biome words, view uniform, atmosphere uniform, and texture arrays.
- A "compact" layout (`compact_chunk_bind_group_layout`) packs tables into
  binding 2 for adapters with few storage slots. Vulkan's
  `maxPerStageDescriptorStorageBuffers` (typically ≥ 16 on mobile, but must be
  queried) must be checked the same way (`required_vertex_storage_buffers`).
- Draws are indirect (`INDEXED_INDIRECT_BYTES = 20`), with a `vertex_unit`
  path (`units.rs`) and `gpu_cull` compute culling. Opaque terrain draws use
  vertex buffer 0 carrying a per-draw offset (`draw_offsets_layout`) to work
  around DX12 base-vertex behaviour.
- Arena: `chunk/gpu/arena.rs` suballocates quads/origins/biome words in
  free-range buffers with reserved room, residency, and priority-ordered
  uploads; `gpu_allocation.rs` tracks OOM with checked/fallible scopes.
- Upload budget: `ChunkRenderQueue` (512 items / 64 MiB default) drives
  per-frame upload byte budgets in `render-scene/src/chunk/queue.rs`.
- Visibility: CPU frustum test in `chunk/visibility.rs` (f32 plane test with
  bounded rounding, ordered output), plus fog-based hiding.

These are the parts to keep as data contracts: the `meshing` packed layouts,
`render-scene::ChunkRenderInstance`, the queue and budgets, and the visibility
planner are engine-independent in intent even though `render-scene` currently
imports Bevy for its resource derives.

## 3. Device and presentation facts

- `app/src/app/render_setup/device.rs` and `crates/render/src/device_settings.rs`
  build wgpu instances, select adapters, request limits, and set
  `MemoryHints::Manual` with 4–16 MiB sub-allocation blocks.
- Required downlevel flags: `BASE_VERTEX`, `VERTEX_STORAGE`,
  `FRAGMENT_STORAGE`, `BUFFER_BINDINGS_NOT_16_BYTE_ALIGNED`, `VIEW_FORMATS`,
  `NON_POWER_OF_TWO_MIPMAPPED_TEXTURES`, `MULTISAMPLED_SHADING`.
- Present modes: `present_mode.rs` maps Auto/Vsync/NoVsync to
  `PresentationIntent`; an affected-driver Immediate remedy exists for one
  Windows DX12 driver.
- Frame pacing already exists in `render-model` (`frame_pacing`, `dynamic_resolution`,
  `cadence`): admission cadence at 20/30 Hz when occluded/unfocused, and a
  GPU-bound-only resolution ladder (85/75/65/57/50 %).
- `ash = "0.38"` is already a dependency of `client-shell` (linux/windows) and
  `app` (windows), used only for memory-heap and device-ID queries.
  `Cargo.lock` already contains `ash 0.38.0+1.3.281` and `libloading`.

## 4. Existing optimisations to preserve or re-prove

- Packed 8-byte quads and storage-buffer vertex pulling (no vertex buffers).
- Dedup of pending chunk uploads by key; byte-budgeted upload admission.
- Pooled staging with `Stats` (staged/fallback/overflow/grown slots).
- Sub-chunk CPU frustum culling that equals Bevy's result, with cached lists.
- Dynamic resolution driven by measured GPU time.
- Tint cache baking via compute (`gpu/tint_cache.rs`), gated by adapter support.

Nothing in this list has been re-measured in this session.

## 5. Bottlenecks identified by reading code (unmeasured)

These are hypotheses to test, not findings:

1. Per-frame Bevy extract/prepare of ~57 scene resource modules, and
   `Specializer` keys for every pipeline variant (terrain has ~10 variants per
   MSAA/format combination).
2. wgpu's per-command-list driver calls; `wgpu` is already told to discard HAL
   labels (`backend_labels`), which indicates this cost was seen.
3. Storage-buffer-heavy terrain on tile-based GPUs: 5–8 vertex-stage storage
   reads per quad, plus texture-array sampling per fragment.
4. Upload path: quads are copied CPU → staging → arena each time a chunk changes.

## 6. Baseline status

- `cargo`/`rustc` 1.101.0 are now available in the sandbox (installed from the
  PyPI package `rustc-bin`, not from rustup). The pinned toolchain is 1.100.0.
- **Blocker:** crates.io (`index.crates.io`, `static.crates.io`) is unreachable
  from the sandbox, so `cargo` cannot fetch the workspace's ~hundreds of crates
  (Bevy, wgpu, naga, ash). Nothing in the Rust workspace can be compiled or
  tested here yet.
- **Blocker:** no Vulkan loader (`libvulkan`) or GPU device is present, so no
  Vulkan frame can be produced in this sandbox. Phase 3's "render a real frame"
  must run on a machine with a Vulkan driver, and on an Adreno/Mali/PowerVR
  device for Phase 6.
- The existing benchmark harness (`docs/benchmarks.md`) requires the wgpu-based
  client and hardware replays; a like-for-like old/new comparison needs both
  backends built on the same device.

## 7. Phase 2 architecture

### Crate boundaries

- `render-vk` (new, Bevy-free, wgpu-free): Vulkan instance/device/queue,
  swapchain, memory arenas, buffer/image pools, command recording, sync,
  pipeline cache, SPIR-V shader loading. Depends on `ash` and `libloading`
  only. Must be registered in `tools/architecture/policy.toml` with an
  explicit allow-list and listed in `docs/architecture/workspace.md`.
- Shader toolchain: keep WESL/WGSL as sources and compile to SPIR-V offline
  (naga, already pinned at 31.0.1, can emit SPIR-V) in the build step; no
  runtime shader compiler in the Vulkan backend.
- `render-scene` stays the submission contract; its Bevy derives are removed
  only after the Vulkan backend consumes it through plain Rust types.
- `render-model`, `meshing`, `chunk-pipeline`, `render-api` are reused unchanged.

### Ownership

- `render-vk::Device` owns the `VkDevice`, queues and the frame-slot ring.
- Persistent arenas: one device-local arena per terrain stream (quads,
  lighting, origins, biome words) using the existing `arena.rs` free-range
  logic, plus a host-visible staging ring sized from the existing
  `upload_staging` budgets. No per-frame `vkAllocateMemory`.
- Frames in flight: 2 on mobile by default, 3 only when measured to help.
- Synchronisation: one timeline semaphore per queue where available, binary
  semaphores fall back on older drivers. No per-frame `vkDeviceWaitIdle`.
- Presentation uses the existing `PresentationIntent` and frame cadence logic.

### Rendering API surface (first cut)

- `Renderer::begin_frame(&FrameInputs) -> FrameContext`
- `FrameContext::upload_chunks(&[ChunkRenderInstance], budget)`
- `FrameContext::draw_terrain(&TerrainPassDesc)`
- `FrameContext::end_frame() -> PresentResult`

### Platform integration

- Native: `ash` loads the Vulkan loader; surface created from the window
  handle already held by the client shell.
- Android: `VK_KHR_android_surface` from the `ANativeWindow`; GLES remains the
  fallback path through the existing backend selection until Vulkan is proven.

### Migration order

1. Phase 3: device, swapchain, one frame (clear + one textured quad), in a
   new crate with its own test binary. Gate: builds, runs on a Vulkan driver.
2. Phase 4: terrain arena + indirect draw of one chunk set, compared against
   the wgpu path on the same world and camera.
3. Phase 5: actors, UI, particles, weather, clouds, transparency, shadows, in
   that order of dependency.
4. Phase 6/8: profiling on Adreno, Mali and PowerVR; sustained thermal runs.
5. Phase 7: switch the app over behind a launch flag, then delete wgpu code.

### Risks

- Feature scope: the `render` crate is ~400k lines across render-related
  crates; the Vulkan port is a multi-session project, not one change.
- Shader parity: WESL → SPIR-V output must match the existing visual output.
- Unverifiable here: all GPU behaviour, and any performance claim, requires
  devices not available in this sandbox.
