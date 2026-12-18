# Performance analysis and optimization plan

Scope: the whole client workspace, weighted toward what the player feels on a Snapdragon-class
Android device at 2304x1440 / 90 Hz: frame time, chunk appearance, and hitches while walking.

Everything below is grounded in the code as it stands at `1e5d796`. Where a number comes from
the device overlay it is marked **measured**; where it comes from reading the code it is marked
**code**. Where I would need a profile to be sure, it is marked **unverified** and the plan
starts by measuring it.

## 1. How a frame is spent

```
winit redraw
  └─ main app Update .............. input routing, camera, physics tick, UI, HUD
      └─ stream handed to the world-service thread (client-runtime/src/world_service.rs)
          ├─ WorldStream::poll  ..... ingress, decode dispatch, commit, scheduling
          ├─ worker pool ............ mesh / decode / light / summary lanes
          └─ reclaim before next First
  └─ render app (pipelined) ....... extraction, prepare, GPU cull, indirect draws, present
      └─ publication allowance ..... geometry uploads, budgeted
```

Three thread groups do the work: the frame thread, one world-service thread that owns
`WorldStream` between frames, and a Rayon pool split into foreground/background
(`chunk-pipeline/src/stream/workers.rs`).

**code** — the pool already reserves cores for the frame (`FRAME_CORES = 2`), keeps at least
three world threads, splits `2/3` background (light and summaries run at lowered thread
priority, `Lane::below_frame`), ages queued decode and light work past waiting mesh work
(`DECODE_MAX_WAIT = 4 ms`, `LIGHT_MAX_WAIT = 16 ms`), and puts a local block edit in a
front-of-queue mailbox every worker checks first.

**code** — the frame thread's streaming share is bounded twice: `WORLD_POLL_BUDGET = 3 ms`
(scaled to the frame interval, floored at 1 ms, `stream/commit_budget.rs`), and uploads go
through `PublicationServiceConfig::DEFAULT`: 512 items / 64 MB per frame, 8 192 items/s,
1 ms of preparation time.

Conclusion: **the policy layer is not the problem.** The budgets are sane and mostly generous
compared with what the device can swallow. The problems are per-job cost and fan-out.

## 2. Measured evidence

From the player's debug overlay:

- `fps 55 | 18.0 avg / 31.3 ms max` — 55 fps against a 90 Hz panel, i.e. the loop is missing
  refreshes at a fixed-refresh display. Turning while walking reads as choppy even at a 30 fps
  cap, so cadence is not the whole story (see the input section).
- `Peak worker ms: decode 150.91 / mesh 125.12` — these are **single job maxima**
  (`stats.max_decode_duration`, `stats.max_mesh_duration`, surfaced at
  `app/src/hud_tools/debug_overlay/details.rs:144`). A 125 ms mesh job and a 150 ms decode job
  are enormous: one such job occupies a worker for an eighth of a second and every chunk behind
  it waits.
- `Peak light ... / remesh ...` — `max_remesh_latency`, i.e. the worst wait between a section
  being invalidated and its replacement publishing.

## 3. Findings

### F1 — A mesh job is 50-100x more expensive than it should be (**code**, **measured**)

`crates/meshing/src/chunk/build.rs` builds one 16x16x16 section in this shape:

```rust
for face in Face::ALL {                                   // 6 faces
    let columns = exposed_columns(...);                   // per-face column masks
    for slice in 0..SIDE {                                // 16 slices
        for v in 0..SIDE {                                // 16 rows
            for u in exposed cells of the row {
                lighting_scratch[v * SIDE + u] = bake_quad(...);   // AO + smooth light, 4+ samples
                let block = visuals.resolve(network_id_mode, entry.network_value);  // asset lookup
            }
        }
        greedy_slice(...);                                // merge + per-candidate material resolve
    }
}
```

Per visible cell that is: `facts.at()` (palette), `bake_quad()` (four-corner smooth lighting and
occlusion), a `visuals.resolve()` call for emission, and then in `greedy_slice`
(`chunk/opaque.rs:325`) one or more `resolver.face_material()` calls per candidate cell during
the width scan, repeated for every row the height scan tests, plus `leaves.is_deep()` and the
seasonal-coverage probe for leaf materials. `face_material` is called **inside** the
`while !positional && width < binary_width` loop and again `width` times per height row, so the
same cell is resolved repeatedly: a merged 16x16 slab resolves roughly `w*h` candidates instead
of `w+h`.

A section with 2 000 exposed faces therefore does tens of thousands of virtualized
`RuntimeAssets` lookups plus 48 000 `bake_quad` corner samples. Nothing here is vectorised, and
every one of them is a bounds-checked, branch-heavy call. That is why a single job peaks at
125 ms.

**Target:** typical section 1-2 ms, worst 6 ms.

### F2 — Remesh fan-out comes from removals, not edits (**code**, corrected)

**Correction.** An earlier revision of this document claimed a block edit marks the full 3x3x3 of
27 sections with no geometric gate. That is wrong, and the code says so: `commit_block_mutations`
builds a `NeighbourReach` and a changed-cell list per mutation, and `mark_block_mutation_changed`
filters every dependent through `reach.mesh_reaches(..)` plus the per-section
`MeshDependencyMask` (`diagonal_ao`, `liquid`, `seasonal_foliage`). A one-block edit in the middle
of a section therefore marks one section, not 27.

The ungated 27-way fan-out is on the **removal** side. `remove_light_key` calls
`mark_mesh_neighbourhood_dirty`, which marks every one of the 27 neighbours unconditionally,
because a section leaving the light set can legitimately be sampled by any of them. Every eviction
therefore costs 27 remesh marks, and the eviction source is F4's vertical residency churn and F3's
LOD boundary crossings - which is why the storms arrive when you descend or when the LOD ring
moves, not when you break a block.

Two counters now separate the two (`mesh_invalidations`, `mesh_invalidations_from_removal`), shown
in the overlay as `Remesh marks: N (M from removals)`.

### F3 — Crossing the LOD radius remeshes whole columns (**code**)

`demote_full_detail_column` / `withdraw_full_detail_column`
(`stream/full_detail.rs:400`) mark every resident and known-air section of a column dirty, up to
24 sections per column. Walking along the boundary remeshes a few columns at a time
(`FULL_DETAIL_HYSTERESIS_CHUNKS = 2` damps the flapping but does not bound the burst).

### F4 — Vertical residency churn on descent (**code**, **unverified**)

`stream/vertical_residency.rs` drops sections past the window with a 64-section budget and
re-requests them on the way back (`enqueue_request(key.chunk(), key.y, 1, None)`). Climbing or
falling past the margin therefore produces a burst of drop-and-remesh pairs. The sweep is now
gated to section crossings, but the *request* path still fires per section.

### F5 — Greedy merging stops at any lighting change (**code**)

`greedy_slice` requires `lighting_scratch[...] == lighting` for both the width and height scans.
`PackedQuadLighting` is exact, so in open, smoothly lit terrain the merge ratio collapses to
single-cell runs, which is simultaneously the mesh cost (F1) and the GPU cost (more quads).
Vanilla's lit surfaces are smooth, not constant, so this gate mostly fires.

### F6 — There is no GPU-side timing on Android (**code**)

`crates/render/src/gpu_timing` has frame timing for Metal (`gpu_timing/metal_frame.rs`).
Vulkan timestamp queries exist in the render graph plumbing but there is no Android frame-time
readout, so on the player's device we cannot separate "CPU-bound at 18 ms" from "GPU-bound at
18 ms". Every fps decision after this point is guesswork until this exists.

### F7 — Decode peaks at 150 ms (**measured**, cause **unverified**)

`DecodeJob` covers sub-chunk payload decoding, block-update batches and synced mutations
(`stream/commit_budget.rs:179-232`). A 150 ms peak suggests either a large column-batched
payload being decoded in one job, or a lock held across a full palette rebuild. This needs
per-phase instrumentation before any change.

### F8 — Input sampling is not frame-aligned on touch (**code**, fix committed)

Touch look accumulates in `CapturedContact::look_delta` and is taken once per frame, so at 90 Hz
sampling and 55 fps rendering some frames receive one event's motion and the next receives two.
A light, total-rotation-conserving low-pass now runs on touch look only
(`camera/look.rs::filter_touch`, constant 22 ms, never entering the ringing regime).

### F9 — Subsystems that are already in good shape (**code**)

- GPU culling and chunk draw compaction run as compute passes with indirect draws
  (`crates/render/src/chunk/gpu/`, `gpu_cull/`); the CPU does not rebuild a draw list per frame.
- Uploads are credit-based with a byte budget and a preparation-time cap (F5 budget above).
- Chunk meshing already runs off the frame thread with cancellation
  (`cancel_mesh_job`) and result staging (`MAX_STAGED_MESH_COMPLETIONS = 256`,
  32 MiB byte cap).
- Far terrain already draws distant columns from summaries without meshing them, and the
  full-detail radius with hysteresis is in place.
- The settings surface, persistence and preset tables are code-generated from one table
  (`launcher/src/menu/settings_options/definitions.rs`), which is why adding LOD rows was a
  small, low-risk change.

## 3a. Prior art: what the fast implementations actually do

Researched the fast open-source voxel meshers. The gap between them and this engine's mesher
is not 2x, it is orders of magnitude, and the reason is a specific technique:

**Binary greedy meshing (BGM).** `cgerikj/binary-greedy-meshing` (C++, MIT) reports **50-200 us
per chunk, 74 us average single-threaded**, on chunks of 62^3 - that is 238 000 voxels, 58x the
voxels of our 16^3 section. The Rust port `Inspirateur/binary-greedy-meshing` (MIT, on
crates.io, used by the Bevy voxel game Riverbed) reports **65-100 us** for the same volume,
about **30x faster than `block-mesh-rs`** (~3 ms) on the same machine. Its own `fast_mesh` entry
point is ~4x faster than its `mesh` entry point, because it takes precomputed opacity and
transparency masks instead of building them per call.

Scaled to our section size, that is **roughly 10-30 us per 16^3 section**. Against the 125 ms
peak job measured on the device, our mesher is ~1000x off - which says the fix is not to tune
the existing loops but to adopt the technique.

What BGM does that `chunk/build.rs` does not:

1. **It never samples voxels per cell in the merge loop.** It builds, per axis, a row of 64-bit
   *face visibility masks* with a handful of bitwise ops (`!(self_plane & !neighbour_plane)`),
   then merges by taking the leftmost set bit and running `trailing_zeros`/`leading_zeros` over
   whole words. Our `exposed_columns` already produces per-column bits - the merge loop is the
   part that still resolves material per candidate cell.
2. **Merging compares packed ids, never objects.** Light, type and width/height are packed into
   one `u64` per quad (`(type << 32) | (h << 24) | (w << 18) | (z << 12) | (y << 6) | x`) and the
   merge compares integers. Our `PackedQuad` is already 8 bytes and vertex-pulled, so this
   output format matches ours almost exactly.
3. **The masks are maintained, not recomputed.** `fast_mesh` is 4x faster than `mesh` because
   the caller keeps the opaque/transparent masks up to date as blocks change. This also gives
   free raycasting/collision data.
4. **It merges 64 cells per instruction pair** because the chunk width equals the word width.
   Our 16-wide rows use 16 bits of a `u64` - a quarter of the available parallelism is unused,
   and it is the reason BGM's chunk-size choice (62 padded to 64) matters.

**Vercidium / Sector's Edge** (`Vercidium/voxel-mesh-generation`, C#) takes the opposite
trade: runs along X and Y instead of greedy quads, **0.43-0.53 ms per 32^3 chunk**, ~20% *more*
triangles but **~390% faster** mesh generation. His blog documents 5.15 ms -> 0.48 ms per chunk
through inlining, single-dimensional arrays, per-thread scratch reuse and avoiding allocations.

**Videos.** I cannot watch video, so these are from their descriptions and write-ups, not from a
frame-by-frame review: "Blazingly Fast Greedy Mesher - Voxel Engine Optimizations" reports ~40x
from binary masks, cutting voxel samples per chunk from 1.1M to 39k; Vercidium's "I made
Minecraft, but it's 10x faster" covers binary greedy meshing plus GPU culling, which this engine
already does.

**What this changes in the plan:** P2 is no longer "cache a few lookups in the existing mesher".
It becomes "port the BGM merge into `crates/meshing`, keeping this engine's lighting, biome,
leaf and liquid rules". P3 (merge ratio) is still worth doing, but it is dwarfed by P2.

**LOD note.** Riverbed's LOD (select every n-th block, scale it up) hit a hard wall because 62
is divisible only by 2 and 31, giving two badly spaced levels
(`Inspirateur/riverbed` issue #70). Our 16^3 sections divide cleanly by 2 and 4, so the 1/2 and
1/4 ladder asked for earlier has no divisibility problem - a real advantage of this engine's
granularity.

## 3b. Should the CPU work move into Bevy ECS?

There is a well-documented case for doing it: a Bevy game (`mkappworks-dev/tesserae` PR #5)
moved generation, light solving and meshing onto `AsyncComputeTaskPool` as per-chunk jobs over
`Arc` snapshots, with a per-stage **in-flight cap** and a per-stage **landing cap** per tick. Its
numbers: mesh 342 us, light 139 us, generation 98 us per chunk; main-thread streaming cost fell
~35x, the worst tick 22-27 ms -> 0.7 ms, and the fill time 7.2 s -> 1.6 s. Spawning a job costs
0.7 us against a 3.6 ns early-out, so the cap matters more than the spawn.

The trap is documented too: Bevy's multithreaded executor runs every `Send` system on the same
`ComputeTaskPool` (`bevy_ecs/src/schedule/executor/multi_threaded.rs`), so long blocking jobs
that fill that pool stall whole frames - another project reported exactly that with a 4-thread
pool monopolised by load work (`krazyjakee/etgold` issue #109). Bevy's own troubleshooting notes
also warn that polling a finished `Task` twice panics.

Our engine already has strictly more than the ECS pattern provides: a dedicated pool with two
cores reserved for the frame, four priority lanes, aging past wait so light cannot starve mesh,
per-key cancellation, and staged publication. Moving that onto `ComputeTaskPool` would give up
the reservation and share the pool with ECS scheduling.

**Recommendation:** keep the dedicated pool as the executor, and take the ECS-shaped parts of
the pattern where they genuinely reduce risk:

- one entity per sub-chunk with mesh/light/residency state as components, so invalidation is a
  query over change detection instead of hand-maintained `BTreeSet`s and cursors (this is where
  the 27-section fan-out and the residency cursor live today);
- per-stage in-flight and landing caps, as in tesserae, expressed as resources;
- keep the lane pool and its frame-core reservation for execution.

Net: ECS for bookkeeping and scheduling *decisions*, not for the worker execution.

## 4. Plan

Ordered by (impact on the reported symptoms) / (risk). Each phase is independently shippable.

### P0 — Instrument before touching (1 build)

1. Per-phase mesh timings inside `build.rs`: `exposed_columns`, `bake_quad` total, `greedy_slice`
   total, liquid, leaves, output packing — accumulated per job, surfaced as one overlay row
   `Mesh phases: cols X / light Y / greedy Z`.
2. Counters for invalidation fan-out: sections marked dirty per edit, per column crossing, per
   residency request; overlay row `Remesh: N dirty / M queued / P published`.
3. Decode phases: palette unpack, block write, light decode, emission resolve.
4. Vulkan timestamp queries on Android so the overlay can print `GPU: x ms` like it already does
   on Metal.

Exit criterion: we can point at the phase that owns the 125 ms and the 150 ms.

### P1 — Cut the removal fan-out (F2 corrected, F3, F4)

The target is no longer the block-edit path, which is already scoped. It is the 27 marks per
evicted section:

1. **Only mark neighbours that can see the removal.** A neighbour whose mesh dependency mask shows
   no diagonal AO, no liquid and no light sampling toward the removed section cannot have used it.
   Filter the 27 by the same masks the block-edit path already consults.
2. **Coalesce a batch of removals into one fan-out.** Descending evicts a column's sections in
   bursts; the union of their neighbourhoods is far smaller than 27 per section. Mark once per
   frame from the union, then dispatch.
3. **Reduce evictions themselves** (F4): raise vertical hysteresis so a section just outside the
   radius is kept until the camera has moved a section's worth further.
4. **Dispatch credit:** bound how many remesh jobs one frame's invalidation may dispatch, so a
   burst spreads over frames instead of one long stall.

Measure with the two new counters before and after: the ratio
`mesh_invalidations_from_removal / evictions` should fall from 27 toward the number of neighbours
that actually sample light.

### P2 — Replace the mesher's inner loops with the binary technique (F1, section 3a)

0. **Port the BGM merge.** Restructure `chunk/build.rs` + `chunk/opaque.rs` into: maintained
   per-section occupancy bitmask; per-axis 64-bit face masks from bit ops; merge with
   `trailing_zeros` over whole words comparing packed material and light keys; emit the existing
   8-byte `PackedQuad`. Keep the lighting, biome tint, seasonal leaf, oversize and liquid rules
   as planes consulted by the merge rather than as per-cell calls inside it. Target: 10-30 us
   per section, matching the published 65-100 us for 58x the volume. This is a new module
   alongside the current mesher, selectable by a debug toggle, so it can be A/B measured on
   device before the old path is deleted.
1. **Maintain the masks incrementally** on block edits (BGM's `fast_mesh` is 4x `mesh` for
   exactly this reason), which also gives raycast/collision data for free.
2. **Cache the per-cell planes once per section**: material id per (cell, face),
   occlusion/`leaves.is_deep`, seasonal exposure. Computed in one pass, then read by both
   `exposed_columns` and `greedy_slice`. Removes the repeated `face_material` resolution the
   greedy loops do today.
2. **Memoise asset resolution** per `network_value` (a small direct-mapped table, like the
   existing `known_emission` memo but keyed per value and covering material, tint and flags).
   `RuntimeAssets::resolve` is the single most-called non-trivial function in the job.
3. **Defer lighting**: run the merge first against the cached planes, then `bake_quad` only for
   the cells of the quads that survived (a merged quad needs its own lighting anyway; the
   current code bakes every exposed cell before merging).
4. Consider `bake_quad` vectorisation last, only if P0 says it still dominates.

Expected: 5-20x on dense sections; the 125 ms peak should land in single digits.

### P3 — Raise the merge ratio (F5) — measure first

Quantise the lighting gate used for merging (e.g. the light key packs each channel to 4 bits)
so smooth-lit surfaces merge, while the quad's own lighting stays exact. This trades a barely
visible lighting step inside a merged quad for far fewer quads: less mesh time, less upload,
fewer draws. Gate behind the existing smooth-lighting setting and measure the quad count in the
overlay before and after.

### P4 — Decode (F7)

Instrument, then: split large column payloads across sub-chunk jobs, move any palette rebuild off
the lock, and never batch block-update mutations into a job that already exceeds its budget.

### P5 — fps

Only after P0's GPU timing exists:

1. If **GPU-bound**: the quad count (P3), far-terrain tile overdraw, and render scale are the
   levers. The engine already has FSR-style upscaling and SMAA; the likely win is fewer, larger
   quads and tighter far-terrain tile coverage.
2. If **CPU-bound**: P1-P3 remove the worker storms, and the remaining frame-thread cost is UI,
   HUD, physics and input — measurable per-system with the stage profiler
   (`CINNABAR_STAGE_PROFILE`).
3. Cadence: at 90 Hz, a 55 fps loop cannot present evenly; either make 45 fps the sustainable
   target (every second refresh) or reduce the frame to fit 11.1 ms. This is a policy decision
   the numbers from P0 will inform.

## 5. Can the world service move to the GPU?

Short answer: **no, not the whole step; and not before P1-P3, which are cheaper and lower risk.**
The long answer, by part:

| Part | GPU verdict |
| --- | --- |
| Block storage, palettes, revisions, request bookkeeping | **No.** Authoritative client state, mutated by network packets, read by collision, mining, light and the HUD. Branchy, pointer-chasing, latency-sensitive. |
| Protocol decode | **No.** Serialization and validation, streaming from tokio channels; GPUs are bad at variable-length parsing with errors. |
| Worldgen noise | **Yes, genuinely.** Perlin/simplex + density fields over whole columns is embarrassingly parallel and the classic GPU-voxel win — but this client gets terrain from the server, so there is nothing to generate locally. |
| Lighting floods | **Poor fit.** Skylight/block-light propagation is a queue-driven data-dependent flood with serial dependencies; GPU implementations exist but need persistent queues and multiple dispatches, and the divergence wastes the SIMD width. Not worth it on a mobile GPU that is already the fps limiter. |
| Greedy meshing | **Plausible but not first.** A bitmap-scanline greedy mesher maps to compute reasonably (per-slice masks, prefix/scan tricks), and the output could stay in GPU buffers feeding the existing indirect draw path, avoiding readback. But: it needs the block data resident in GPU buffers with change propagation, the current mesher needs neighbourhood data (27 sections for lights and liquids), and the engine's mesh output format is packed 64-bit quads with lighting already baked. This is a multi-month rewrite with a real risk of being *slower* on a thermally-limited phone, where compute competes with the same bandwidth the frame needs. |

The engine is already GPU-first where it pays: culling, draw compaction, tint baking and the
indirect draw path are compute/GPU work, and the CPU only streams. The remaining CPU cost is the
mesher and the decode, which P2 and P4 attack directly for a fraction of the effort.

If a GPU experiment is wanted later, the honest first candidate is **GPU greedy meshing of
far-terrain tiles only** — self-contained, no lighting, no liquid, no collision consumers —
used as a measurement of whether the approach can pay off at all before touching near meshing.

## 7. Techniques from the voxel-engine talk, triaged

Source: a VoxelEngine-style devlog (transcript supplied by the author), covering single-triangle
quads, binary greedy meshing, structure pre-passes, `fill`/`copy` block placement, binary masks,
binary cellular automata caves, and GPU frustum + Hi-Z culling. Its engine generates the whole
world at once and is generation-bound; this client receives terrain from a server, so its largest
wins (structure placement, cave noise, terrain fill) have no code here to apply to. The rest:

| Technique | Verdict |
|---|---|
| Binary greedy meshing (credits Tantan's video) | **Already adopted** - P2's port. The talk's 25-35 % render win is for *rendering* merged quads, on top of the meshing-time win we are chasing. |
| **One triangle per quad** instead of two | **Do not adopt now.** It is a render-side win of 3-10 % on desktop by their measurement, and it needs a fragment-side cut of the triangle's overhang, which is a `discard` or a scissor test. This is a tiled mobile GPU at 2304x1440 where the cost is fill rate, not index throughput: our index buffer is a shared constant (`STATIC_QUAD_INDICES = [0, 1, 2, 0, 2, 3]`, one instance per quad, `constants.rs:23`), so the saved indices are nearly free to begin with, while a `discard` on every terrain fragment disables the early-Z behaviour our Hi-Z culling depends on. Revisit only if profiling shows geometry-stage cost dominating. |
| GPU frustum culling + Hi-Z | **Already have it** (`chunk/gpu_cull/{cull,hiz,raster}.wgsl`), which validates F9. Their 2x figure is from adding it to an engine that lacked it. |
| **Binary masks for collision, underwater state and raycasts** | **Adopt, and it converges with P2.** Their masks are the same occupancy data the mesher uses. Maintained per-section solid/opaque masks would serve collision, raycast, underwater checks and BGM's `fast_mesh` from one structure - BGM's 4x `fast_mesh` advantage exists precisely because the caller keeps those masks up to date. |
| **Dependency pre-pass so parallel workers never stall** | **Partially have it; the lesson applies.** They compute cross-chunk structure pieces before the parallel phase and hand them over through a thread-safe map. Our analogue is the light halo: `requeue_current_mesh_completion` exists because a mesh job can arrive before its neighbours' borders are published. The transferable improvement is ordering, not locking: publish the 27-neighbour border identity before dispatching the job, so the requeue path becomes the exception rather than a routine cost. |
| `fill`/`copy` on flat arrays for block placement | **Not applicable** - no worldgen here. The analogous micro-win is clearing light words and plane arrays with `fill` in P2's per-section scratch, which is already how the planes are reset. |
| Binary cellular-automata caves | **Not applicable** - server-side generation. |
| Whole-world LOD with each level twice as wide | **Already the design** (`docs/lod-plan.md`: five levels, 64 cells per tile at every level). |

Net: one new action (maintained occupancy masks shared by meshing, collision and raycasts) and
one ordering refinement (publish neighbour borders before dispatch, not on requeue).

## 6. Metrics

Every phase above is judged by rows that already exist or are added in P0:

- `Mesh: queued / running | light` — backlog depth (exists).
- `Peak worker ms: decode / mesh` and `Peak light / remesh` — the numbers that matter here
  (exist).
- `Mesh phases:` — new in P0.
- `Remesh: dirty / queued / published` — new in P0.
- `GPU:` — new on Android in P0.

Success for this plan, in the player's terms: walking and turning stays even (P1/P2 plus the
touch fix), breaking a block never hitches (P1), and chunk appearance never regresses (the
budgets above must not be raised to buy frame time).
