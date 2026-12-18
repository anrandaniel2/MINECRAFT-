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

### F2 — One block edit invalidates up to 27 sections (**code**)

`SubChunkKey::mesh_neighbourhood_dependents()` (`crates/world/src/chunk.rs:96`) is the full
3x3x3 neighbourhood. `mark_mesh_neighbourhood_dirty` (`stream/dirty.rs:441`) marks all of them
with no geometric gate, while the light path next to it *does* gate by `changed_faces`
(`mark_changed_light_mesh_dependents`). Breaking a block in the middle of a section cannot
change any neighbour's geometry, yet all 26 are remeshed. With F1's cost that is a
**3 second** worker storm for one block break, which is exactly the "lag spike from remeshing"
the player reports.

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

### P1 — Kill the remesh fan-out (biggest single win for the reported spikes)

1. **Geometric invalidation.** Replace the unconditional 27-section mark with an
   affected-face computation: an edit invalidates its own section, plus a neighbour only when
   the edited block lies on the face shared with that neighbour (a corner block touches three).
   Interior edits mark one section. Light-dependent invalidation keeps its existing
   `changed_faces` gate.
2. **Budget the burst.** Give edit-driven remesh dispatch a time credit per frame
   (e.g. 1.5 ms of estimated worker time, in addition to the existing urgent lane's
   `URGENT_DISPATCH_BUDGET = 4`), and keep the previous mesh on screen until the replacement
   publishes rather than withdrawing it (the staged-publication path already supports this).
3. **Bound the LOD boundary burst** the same way: column demotion marks dirty but dispatch is
   charged against the same credit, so a boundary crossing spreads over a few frames instead of
   one.

Expected: a block break goes from ~27 jobs to 1-4; the spike disappears rather than shrinking.

### P2 — Make a mesh job cheap (F1)

1. **Cache the per-cell planes once per section**: material id per (cell, face),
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
