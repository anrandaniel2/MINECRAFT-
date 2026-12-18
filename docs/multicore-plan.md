# Threads and cores: where the work runs, and what is still serial

Companion to `docs/optimization-plan.md` (what the work costs) and `docs/lod-plan.md` (far
terrain). This document is about **who runs it**: the pools, the lanes, the caps, and the
remaining single-threaded paths.

## 1. Current topology (read from the code, not assumed)

**One dedicated pool, not the global one.** `chunk-pipeline` builds its own rayon pool of
`cores - FRAME_CORES` threads (`FRAME_CORES = 2`, floor `MIN_WORLD_THREADS = 3`), so the main and
render threads are never borrowed by world work (`stream/workers.rs:27,61`). It splits into
*favoured* groups: `background = threads * 2 / 3`, which both caps light width and marks the
threads that may take below-frame work.

**Four lanes, in scheduling order** (`stream/workers.rs:36`): `Mesh`, `Decode`, `Light`,
`Summary`. `Light` and `Summary` run below frame priority; `Mesh` and `Decode` gate chunks
appearing, so they keep normal priority. Aging stops starvation: a decode job jumps the order
after `DECODE_MAX_WAIT = 4 ms`, a light job after `LIGHT_MAX_WAIT = 16 ms`.

**Per-lane admission** (`stream.rs`):
`MAX_IN_FLIGHT_DECODE_JOBS = 32`, `DECODE_DISPATCH_BUDGET_PER_POLL = 32`,
`MAX_IN_FLIGHT_LIGHT_JOBS = 32` with an effective cap of
`(light_workers / 2).clamp(2, 32)`, mesh dispatch budget 32 with a starved floor of 4
(`stream/polling.rs:52,58`), and `WORK_RESULT_CAPACITY = 512` completed results before the
channel backpressures the worker.

**What is on the GPU instead**: culling, Hi-Z occlusion, draw emission and the compaction that
feeds indirect draws (`chunk/gpu_cull/*.wgsl`). Seven compute shaders exist in the whole tree and
none of them mesh. Mesh *generation* is CPU (`crates/meshing`), which is why the mesh job's cost
is a CPU problem and not a GPU one.

**Outbound terrain demand** is capped at `OUTBOUND_REQUEST_CAPACITY = 64` columns, now
`outbound_request_capacity()`, readable through `CINNABAR_REQUEST_CAPACITY` (ceiling 512).

## 2. What C2ME does, and what of it exists here

C2ME parallelises four things: world generation, chunk I/O, lighting, and chunk
(de)serialisation, with a dependency-ordered scheduler (`FlowSched`) so workers never block on a
chunk that is not ready. Mapped onto this client:

| C2ME lever | This engine |
|---|---|
| World generation | **Not ours.** The server generates; we receive. C2ME's headline 17-34x is generation throughput on a server, and no client-side change can produce it. |
| Chunk I/O | Far-terrain cache only: `REGION_FLUSH_COLUMNS = 128`, 5 s flush, 64 MiB/server. Already off-thread but see M2. |
| Lighting | Lane exists, aged, capped per section. |
| Serialisation | **Was serial per packet; now fanned out** (M1). |
| Dependency-ordered scheduling | Already stricter here: mesh jobs check the light halo and requeue instead of blocking (`mesh_light_halo_is_current`). |
| `smoothChunkSendingRate` | Already here as the commit budget: 512 items / 64 MiB / 1 ms per frame. |

The one thing C2ME proves that is worth copying: **the per-thread win comes from better code,
not more threads.** C2ME is ~120 % faster than vanilla on a *single* thread. Fan-out hides slow
per-item code; it does not fix it, which is why `docs/optimization-plan.md` P0 comes first here
too.

## 3. Findings

**M1 - One packet was decoded on one worker (fixed, `df92310`).** A `SubChunkBatch` is one
packet's sections and `prepare_sub_chunks` walked it serially, so a column's worth of sections
was one job on one core. Entries above 4 now decode through `into_par_iter` (indexed, so order
is preserved and the batch is identical), with a serial path kept for wasm where there is no
pool. This is the shape of the measured `decode 150.91 ms` peak.

**M2 - Far-terrain tile builds run on the global rayon pool.** `crates/far-terrain/src/tile_set.rs:309`
uses `rayon::spawn`, i.e. the process-wide pool sized to *all* cores, not the `cores - 2` world
pool. Up to `MAX_TILE_BUILDS = 4` tiles can be meshing on the threads reserved for the frame.
This is a real overlap between "chunk loading is fast" and "the frame is smooth", and it is the
only pool in the engine that bypasses the reservation.

**M3 - Request saturation is unmeasured.** We admit 64 columns, and at 24 sections a column that
is ~1 500 offsets against a packet allowance of 8 192. Whether 64 is a limiter or not is
unknown; the overlay now prints `awaiting/capacity`, which answers it in one run.

**M4 - The light lane is the narrowest.** Its cap is `light_workers / 2`, floored at 2 and
capped at 32, and only background threads take it. With `cores - 2` split 2:1, an 8-core device
gives 6 world threads, 4 background, so a light width of 2. Light is also what remesh waits on,
so this width is on the critical path for chunk appearance.

**M5 - The main thread still does per-section bookkeeping.** Every poll: dirty-set walks, request
admission, completion drains, publication staging, each budgeted but not individually timed on
device. `docs/optimization-plan.md` F2's 27-section fan-out is main-thread work as much as worker
work.

**M6 - Nested fan-out has no credit policy.** M1 fans a batch across the pool from inside a pool
worker. Rayon handles this without deadlock (work-stealing, and a one-thread pool degrades to
serial), but nothing bounds how much of the pool one batch may take. Two large packets at once
can own every worker and delay light behind them - the one way this change can hurt.

**M7 - Pools ignore ARM core topology.** Every pool sizes from `available_parallelism()`, which
counts logical cores, not big.LITTLE clusters. On a phone with 4 little and 4 big cores, "6 world
threads" can mean most of them on little cores, and `below_frame` priority is a hint the OS may
ignore.

## 4. Plan

### C0 - Measure what the threads do (1 build, with P0)

1. Per-lane mean and peak job time, extending the mesh mean already added: decode, light, mesh,
   summary. Same reasoning as the mesh mean: a peak is a wall-clock maximum and a preempted
   worker inflates it.
2. Per-lane in-flight and queued depth in the overlay (mesh, light, decode, request).
3. Main-thread poll time, split into drain, admission and publication.
4. `CINNABAR_REQUEST_CAPACITY` readout, which is already printed as `awaiting/capacity`.

Gate for everything below: a lane is only widened or re-prioritised when its measured depth is
persistently at the cap or its queue wait is at the aging threshold.

### C1 - Bound the fan-out (small, follows directly from M1/M6)

Introduce a per-batch credit: at most `min(entries, foreground_workers - 1)` entries decode
concurrently, so a batch can never own the whole pool. Implemented as a chunked parallel iterator
(`par_chunks` sized from the pool width) rather than `into_par_iter`, which keeps order and makes
the bound explicit.

### C2 - Bring far terrain inside the reservation (M2)

Give far-terrain tile builds a way to run on the world pool (a `Summary` lane job submitted
through a callback the app installs), instead of `rayon::spawn` on the global pool. This removes
the only path where terrain meshing can occupy a frame core, and it makes far-tile cost visible
in the same per-lane telemetry as everything else.

### C3 - Light width (M4, gated on C0)

If light queue wait sits at `LIGHT_MAX_WAIT = 16 ms`, raise the floor from 2 and let foreground
threads take light when no mesh or decode job is waiting. This is a scheduling change in
`workers.rs`, not a new pool, and it must not lengthen mesh queue wait.

### C4 - Request saturation (M3, one run, no code if the knob is enough)

Read `awaiting/capacity` while flying into new terrain. Pinned at the cap: raise
`CINNABAR_REQUEST_CAPACITY` to 128, then 192, and watch decode backlog and commit time. Never
pinned: the server or the link is the limiter, and the cap stays.

### C5 - Topology-aware sizing (M7)

On Linux/Android, read the big-core count from
`/sys/devices/system/cpu/cpu*/cpufreq/cpuinfo_max_freq` and size the world pool from big cores
alone, falling back to `available_parallelism()`. A phone that reports 8 cores but has 4 fast
ones should not be sizing a 6-thread pool as if they were equals.

### C6 - Move stream state to ECS bookkeeping (deferred, `docs/optimization-plan.md` 3b)

Per-section entities with mesh/light/residency components, so the dirty-set walks of M5 become
queries over change detection. Execution stays on the dedicated pool: Bevy's executor runs every
`Send` system on `ComputeTaskPool`, which is exactly the pool a long mesh job must never occupy.

## 5. Invariants this plan must not break

1. Two cores stay out of the world pool (`FRAME_CORES`), whatever the core count.
2. No world job ever runs on `ComputeTaskPool`, and no finished `Task` is polled twice.
3. Every fan-out preserves input order (indexed iterators only), so a batch's result is
   identical serial and parallel.
4. Per-key cancellation stays: a job whose section was superseded is discarded, not landed.
5. Ordering, revisions and the light halo remain the authority; no lane may reorder visible
   terrain state.
6. Bounded work per frame on the main thread stays bounded; widening a lane must never widen a
   poll budget.

## 6. Acceptance

For each step, on device, at 90 Hz: chunk fill time into fresh terrain, the per-lane queues and
mean job times, `Peak worker ms`, frame time during a fill, and whether terrain ever shows an
unfilled hole where the near/far seams meet. A step ships only if fill time falls or a peak falls
without raising frame time.
