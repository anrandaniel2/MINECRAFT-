# Vulkan migration audit (Phase 1)

Baseline commit: `431c9792` (`dev`). This audit describes the renderer as it exists in
source, not as documentation claims it to be. It was produced by inspecting the crates,
shaders, packaging and benchmarks named below. No performance numbers are stated because
none were measured for this audit; the reproducible baseline commands are recorded at the
end so the old and new backends can be compared under identical conditions later.

## What Cinnabar's renderer is today

The client is a from-scratch Rust Bedrock client. Rendering is split by layer:

| Layer | Crate / path | Responsibility |
| --- | --- | --- |
| Contracts | `crates/render-api` | Dependency-free publication authority, pacing bounds, skin layout, hardware tiers (`hardware_tier.rs`), upscaling and VSync preferences. Must stay GPU-type-free. |
| CPU render data | `crates/render-model` | Engine-free geometry and frame data (actors, equipment, text, UI models, terrain units). No Bevy/wgpu types. |
| Submission | `crates/render-scene` | ECS resources that carry prepared frames from presentation to the backend (chunk queues, actor frames, UI publications, GPU timing, upload profiling). |
| CPU meshing | `crates/meshing` | Chunk, liquid, biome and cloud geometry. Emits packed 8-byte quads (`PackedQuad`, `meshing/src/types.rs`) whose corners a vertex shader reconstructs, plus lighting sidecars and model refs. |
| Residency | `crates/chunk-pipeline` | Bounded terrain residency, worker scheduling and publication (`WorldStream`); owns *when* sections mesh and publish, never GPU types. |
| Backend | `crates/render` | The current Bevy/wgpu backend: terrain, actors, UI, particles, atmosphere, post-processing, present policy, device probing. |
| Shader packs | `crates/shaderpack` | Java OptiFine/Iris pack loading and translation to validated `naga` modules with binding reflection; `render` builds pipelines from those modules. |
| Composition | `app/src/app.rs`, `app/src/app/render_setup*` | Plugin assembly, guarded adapter probing, backend selection and crash recovery before any GPU resource exists. |

`crates/render/src` contains 234,932 lines of Rust and 9,839 lines of WESL/WGSL.
`wgpu::` appears 4,089 times across 334 files. The workspace locks 1,024 packages.
`ash` (0.38.0+1.3.281) is present only transitively, through `gpu-allocator 0.28.0` and
`wgpu-hal`; no workspace crate depends on it directly. `raw-window-handle 0.6.2` is also
already in the lock graph.

## Where Bevy and wgpu participate in rendering

* **App composition** (`app/src/app.rs`): stock Bevy `RenderPlugin`, `AntiAliasPlugin`
  and `PostProcessPlugin` are disabled; a guarded `RenderPlugin` is built instead by
  `render_setup/guarded.rs` after probing every candidate backend/adapter against the
  client's feature and limit requirements (`render_setup/device.rs`), with a
  crash-recovery startup guard (`launcher_host::renderer_startup::StartupGuard`).
  `render::PipelineCompilationPlugin` persists the pipeline cache into the app-provided
  `pipeline_cache_dir`.
* **Backend plugins** (`crates/render/src/lib.rs` exports): chunk terrain
  (`ChunkRenderPlugin`), actors (`ActorRenderPlugin`), atmosphere/clouds, UI
  (`UiRenderPlugin`), viewmodel/hand rigs, dropped items, particles, block entities,
  entity shadows, depth SMAA, motion blur, far terrain, panorama, screen overlays,
  exact camera position, plus cross-cutting `InputPacingPlugin`, `PresentModePolicyPlugin`
  and `GpuTimingPlugin`. Each registers extract/prepare/render systems in Bevy's render
  schedule and creates wgpu pipelines, bind groups and buffers directly.
* **Frame structure**: extraction into `render-scene` resources, preparation (arena
  publication, pipeline warmup), then render passes into a retained MSAA scene target
  (`scene_target.rs` keeps sample coverage until one final resolve before
  post-processing), then UI composite and present. Swapchain acquisition is deferred
  until after preparation and timed (`swap_chain.rs`), so CPU prep overlaps the wait.
* **Device policy** (`device_settings.rs`): manual sub-allocation blocks of 4–16 MiB
  (Bevy's default 128–256 MiB blocks pin memory behind one live buffer), storage-buffer
  limits raised to the terrain layouts' requirement, backend object labels discarded
  unless debugging (a driver call per resource otherwise), bundled DXC selection on
  Windows, and legacy-Intel DX12 detection.

## CPU→GPU transfers and GPU allocations today

* All queue writes funnel through `queue_writes.rs`, which attributes each
  `write_buffer`/`write_texture` to its call site via
  `render_scene::runtime_profile_uploads`. This attribution is worth preserving: it is
  how upload cost per owner is known today.
* Terrain uploads go through a persistent GPU arena (`chunk/gpu/arena.rs`,
  `chunk/gpu/upload*.rs`, `upload_staging.rs`): packed quads, a shared geometry stream,
  origins, biome words, index buffers, an indirect-command buffer and its vertex-offset
  mirror. Growth migrates live ranges (tracked as `full_shadow_bytes` in
  `ChunkGpuUploadStats`) and publication is budgeted per frame with an elapsed-time
  allowance. Unchanged sections are not re-uploaded.
* Actor artwork uploads are budgeted in bytes per frame
  (`actor_render/artwork_upload.rs`), demand before prewarming
  (`actor_render/artwork.rs`).
* Out-of-memory during publication must not reach Bevy's error handler:
  `gpu_allocation.rs` wraps builds in wgpu error scopes (`checked`/`fallible`) and a
  per-device `FailureFlag` so owners skip or retry work instead of losing the device.
* The main-pass colour target is retained across frames and reallocated only when size,
  format or sample count changes (`scene_target.rs::matches`).

## Existing optimizations any replacement must preserve

* **Packed terrain vertices**: meshing emits 8-byte quads; the vertex shader rebuilds
  corners from packed fields. Buffer-resident biome/light data is indexed, not baked
  per-vertex.
* **GPU-driven terrain culling** (`chunk/gpu_cull/`): persistent per-slot records, a
  compute cull with two-phase current-frame occlusion (plus a HiZ rasterizer,
  `hiz.wgsl`), and compacted multi-draw-indirect submission — either count-based
  (`MULTI_DRAW_INDIRECT_COUNT`) or fixed-size with zero-instance filler commands.
  Direct-draw devices fall back to CPU-validated draws with read-back occlusion bits
  (`direct.rs`).
* **Pipeline warmup and caching**: pipelines for the next view are requested before
  entities arrive (`pipeline_warmup.rs`, per-owner `PendingPipelines`), and the cache
  persists to disk between runs.
* **Present policy** (`present_mode.rs`): mode preference/remedy publication, frame
  latency tied to the VSync choice from window creation, and a DX12-specific remedy.
  `render-api` owns the portable preference types (`VsyncMode`, `VrrPreference`,
  `UpscalingMode`).
* **Render scaling**: internal views can render below output resolution
  (`render_scale.rs`), while a full-size UI target is kept allocated so scale changes
  reuse compiled pipelines.
* **Pacing**: input pacing with Reflex-style bounds (`input_pacing.rs`), GPU timing
  spans (`gpu_timing.rs`), and deferred swapchain acquisition timed separately from
  preparation.

## Mobile-driver limitations already encoded in the tree

These are load-bearing facts a Vulkan backend must reproduce or consciously replace:

* **Mali (ARM vendor `0x13B5`) and PowerVR (`0x1010`)**: GPU terrain culling is forced
  off — the drivers fault in the terrain compute path
  (`chunk/gpu_cull/mod.rs::gpu_cull_unstable`). CPU culling is the fallback.
* **Adreno (Qualcomm vendor `0x5143`)**: the proprietary Vulkan driver produces empty
  indirect terrain draws on tested GPUs, so terrain uses direct draws
  (`chunk/gpu/types.rs::direct_draws_required`). Adreno DX12 is treated the same way.
* **Pipeline compilation**: Mali, affected PowerVR and proprietary Adreno drivers
  compile one shader/pipeline per device at a time (workspace `Cargo.toml` patch notes
  for the wgpu fork). Parallel pipeline creation is therefore not available on the
  primary mobile targets.
* **SPIR-V generation**: proprietary Adreno and Mali get SPIR-V 1.3 (no
  `OpCopyLogical`); Adreno vertex shaders skip `LABEL_VARYINGS`
  (`shader_safety/spirv_tests.rs`). Older Mali compilers fault on bool struct members
  merged across returns; this is gated by a Mali Offline Compiler test (`MALIOC`).
* **Android/Adreno**: a robust GLES context must never be opened even to probe — it can
  break later shader links process-wide. The Vulkan path needs no GLES probe at all.
* **Vulkan robustness details from the wgpu fork**: logical allocation layouts stay
  separate, either native image-robustness feature is accepted, and empty descriptor
  pools need one entry before Vulkan 1.3.215.

## Reuse vs replace

| Keep as-is | Replace behind the same contracts |
| --- | --- |
| `render-api` contracts (publication, pacing, hardware tiers, present preferences) | `crates/render` wgpu/Bevy backend (phased: terrain first, then actors/UI/particles/post) |
| `render-model` CPU geometry and `meshing` packed streams | wgpu bind groups → Vulkan descriptor sets with the same buffer contents |
| `chunk-pipeline` residency, scheduling and bounded publication | wgpu queue writes → batched staging-ring uploads into persistent Vulkan buffers |
| `shaderpack` naga modules and WESL→WGSL composition | naga→SPIR-V options gain an explicit vendor profile instead of wgpu-hal's |
| Present-mode *policy* types and remedies | Bevy surface/swapchain handling → owned Vulkan surface + swapchain |
| Pipeline-cache directory and warmup *requests* | `PipelineCache` creation → direct `VkPipelineCache` with the same persistence |

`render-scene` is the boundary to cross carefully: it is an ECS-carried submission
layer whose resources name wgpu-adjacent concepts (formats, timestamps). The Vulkan
backend must consume the engine-free data (`render-model`, `meshing` streams,
`render-api` values) and the publication acknowledgements, not depend on `render-scene`
itself — that direction would pull wgpu into the new crate and violate the repository's
engine-crate rule (`tools/architecture/policy.toml`).

## Bottlenecks and risks identified from source

1. **Driver-call density**: ~4,089 direct `wgpu::` uses mean every resource creation,
   bind-group layout and queue write crosses wgpu-hal validation and its own
   allocation/pooling policy before reaching Vulkan. The 4–16 MiB manual sub-allocation
   tuning in `device_settings.rs` exists precisely because the default policy pins
   memory.
2. **Arena growth copies**: terrain arena growth performs full-shadow copies of live
   ranges; growth policy is a bandwidth cost on integrated/mobile memory.
3. **Serialized pipeline compiles on mobile drivers** (above) make compile-time
   parallelism unavailable exactly where frame budgets are tightest; warmup timing and
   the on-disk cache carry the load.
4. **Per-frame queue writes** for actor artwork, UI and particles are numerous small
   transfers; uploaded-byte attribution exists (`queue_writes.rs`) but the transfers
   themselves are not batched into a single staging ring.
5. **Bevy render-schedule overhead**: extraction/prepare/render systems, deferred
   resources and bind-group recreation are framework costs a direct backend does not
   pay. Quantifying this needs the resident-render benchmark, not assertion.

## Baseline reproduction (to run before/after each migration step)

No baseline numbers are claimed here; the toolchain was unavailable while auditing.
From `docs/benchmarks.md`, on identical hardware/settings:

```sh
cargo bench --locked -p world -p meshing -p chunk-pipeline \
  --features chunk-pipeline/benchmark-support --bench chunk_costs -- --save-baseline chunks
cargo bench --locked -p world -p meshing -p chunk-pipeline \
  --features chunk-pipeline/benchmark-support --bench flight_costs
cargo test --locked -p render --lib terrain_pixels_ -- --nocapture --test-threads=1
cargo test --locked -p render --lib terrain_spirv_validates   # needs spirv-val or SPIRV_VAL
cargo test --locked -p render --lib terrain_programs_keep_bools  # needs MALIOC
```

Plus the scripted resident-render benchmark (`cinnabar-mcp --benchmark …`), which
reports average/1%/0.1% low FPS, frame-time percentiles, CPU stage splits, sampled GPU
spans and RSS — the metrics the Vulkan backend must move. On-device terrain runs use
`packaging/android/test-terrain.sh` (pushes the test binary, captures frames, refuses
stale output).

## Functionality that must survive migration

Terrain (opaque, transparent, liquid), water/lava shading, lighting and biome tints,
GPU/CPU culling paths, far terrain, clouds/atmosphere/weather, particles, actors with
skins/armor/cosmetics/animation, block entities, dropped items, hand/viewmodel rigs,
nametags, text, HUD/menus/JSON UI, media screens, shader packs, render scaling, MSAA,
dynamic resolution, motion blur/depth-SMAA post passes, and the present-mode policy.
See `docs/architecture/vulkan-plan.md` for the phased port order and exit criteria.
