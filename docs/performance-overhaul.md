# Performance overhaul

Outcome of a full-codebase performance audit of the Cinnabar Bedrock client
(Rust/Bevy/wgpu client, Go network core in `core/`). This document records what
was already optimal, what was changed with measurements, what was investigated
and deliberately left alone, and what could not be verified in the sandbox.

## Audit baseline

The codebase is already heavily performance-engineered; most obvious
anti-patterns do not exist:

- World storage (`crates/world`) is bit-packed palettes — never a 4,096-entry
  per-block expansion — with hashbrown tables and lazy canonical repacking.
- Terrain meshing (`crates/meshing`) uses scratch reuse, greedy meshing,
  lazy neighbour facts, and packed output streams with explicit byte budgets
  (`output_memory.rs`) charged against a bounded mesh cache.
- Chunk streaming (`crates/chunk-pipeline`) already prioritizes by distance,
  urgency, and transfer state, bounds scheduler scans per poll, and meshes on
  worker lanes off the render thread.
- Simulation (`crates/sim`) already scans blocks through a one-entry
  `SectionCache` and an allocation-free `visit_block_materials` path; the
  doc comment on that trait method ("Palette worlds allocate no sample
  storage") is accurate for the scan paths that matter.
- Frame pacing (`crates/render-model/src/frame_pacing.rs`) is drift-free:
  admission slots are computed from the exact rate ratio, background windows
  are capped (30 Hz unfocused, 20 Hz occluded), and rates are millihertz so
  30/60/90/120 Hz and arbitrary refresh rates are all representable through
  the existing Max Framerate setting.
- Auto-detection partially exists: the launcher derives a recommended render
  distance from physical RAM plus dedicated GPU memory
  (`device_render_distance.rs`) before the user touches settings.

## Changes shipped

### 1. Palette batch updates: SipHash → foldhash, one unpack, direct-indexed updates

`PalettedStorage::apply_runtime_updates` was the only file in the `world`
crate still using std `HashMap`/`HashSet` (SipHash-1-3 with per-table random
keys) while every sibling file uses hashbrown. It ran on every multi-block
update and paid:

- three SipHash tables hashed over small integer keys (4096+ lookups per call),
- two full 4,096-cell scans, each doing a per-cell runtime division/modulo in
  `palette_index` (divisors like 6 or 10 are not powers of two),
- a masked read-modify-write per cell when packing the new words.

Rewrite (same observable semantics: changed flag, palette order
survivors-then-new-values, packed words, per-index counts, panic on malformed
storage, and the `#[cfg(test)]` work counters):

- hashbrown `HashMap`/`HashSet` everywhere in the function;
- the last-wins update map is direct-indexed (`linear < 4096` always), so the
  scan needs no hash lookups at all;
- one word-at-a-time `palette_indices` unpack feeds both scans;
- packing accumulates one word at a time with plain ORs over zeroed words;
- `canonical_counts` (first edit of a sub-chunk) got the same unpack +
  hashbrown treatment.

Measured with the checksum-verified C mirror in `benchmarks/perf-overhaul/`
(see its README for methodology and caveats):

| Workload | Before (ns/op) | After (ns/op) | Speedup |
|---|---:|---:|---:|
| bits=1, 2-entry palette, 4 updates | 227,344 | 29,143 | 7.80x |
| bits=3, 8-entry palette, 1 update | 193,990 | 31,917 | 6.08x |
| bits=5, 24-entry palette, 16 updates | 255,070 | 44,100 | 5.78x |
| bits=8, 180-entry palette, 256 updates | 245,295 | 60,239 | 4.07x |
| bits=4, 12-entry palette, 4096 updates | 383,864 | 84,615 | 4.54x |

The hasher swap alone (V0→V1) is worth 1.4x–2.9x; the structural changes
(single unpack, no per-cell lookups/divisions) provide the rest. An earlier
sort-based variant was measured and rejected: it wins at small update counts
but collapses to 0.41x on whole-layer rewrites, which is why the shipped code
direct-indexes instead of sorting.

### 2. Preset coverage: Motion Blur and Chunk Occlusion Culling

The Performance/Balanced/Quality preset table (`video_presets.rs`) now also
controls two existing settings it previously ignored:

- **Motion Blur**: Off on Performance (saves a full-screen post pass and its
  memory bandwidth — significant on mobile GPUs), default on Balanced, High
  on Quality.
- **Chunk Occlusion Culling**: on in every tier. Culling is exact (no visual
  difference), so it only ever saves vertex/fragment work; previously a user
  could unknowingly leave it off under the Performance preset.

Both rows follow the existing `Fixed`/`Default` table mechanics and pass the
table's coverage invariants (values in range/step, balanced = defaults,
flip-to-custom detection) by construction, mirroring the existing SMAA row.

### 3. Remaining SipHash users in per-frame paths (json-ui LRU, particles)

The same std-SipHash tax found in the world crate also sat in two per-frame
lookup paths, inconsistent with nearby code that had already been converted
(json-ui's layout memo documents "SipHash dominated layout time" and uses a
custom hasher):

- `crates/json-ui/src/lru.rs` — the bounded LRU behind the bind declarations,
  bind outputs, input maps, form trees, and predicate parse caches. Keys are
  `usize`, `(usize, u64)`, `(ControlRef, String)`, and `String`, probed on
  every UI bind/layout evaluation.
- `crates/particles/src/` — emitter bookkeeping counts (string-keyed, touched
  on emitter spawn/remove/edit each tick), the texture atlas placement/tile
  maps, the effect library, and the molang variable interner.

All moved to hashbrown (the crate most of the workspace already uses);
`hashbrown = "0.16"` was added to the two manifests and the lockfile entries
version-qualified (`hashbrown 0.16.1`) to match the two existing versions in
the tree. Lookup types stay private to these crates, so no API surface moved.

Hash-cost mirror (`benchmarks/perf-overhaul/hashbench.c`, identical table
shape for both hashers, hit lookups): u32 keys 1.58x, u64 keys 1.50x,
`(usize, u64)` tuples 1.83x, identifier strings 1.50x lower cost per get with
foldhash. Hashing is only part of a lookup, so whole-cache gains will be
smaller than these ratios; the direction and rough size match the palette
measurement where hashing dominated.

## Investigated, deliberately unchanged

- **Chunk scheduler double-sort** (`stream/meshing/jobs.rs`): candidates are
  sorted, truncated, then re-sorted after transfer prioritization. The second
  sort is semantically required (transfer candidates are added/re-ranked after
  truncation, deliberately beyond the scan cap) and pdqsort on near-sorted
  input is cheap at the capped sizes involved. Changing the ordering contract
  blind would risk scheduling regressions for negligible gain.
- **Persistent section memo for sim queries**: `SectionCache` is per-scan by
  design. A cross-call memo would serve stale `Arc<SubChunk>` snapshots after
  store commits unless invalidated by revision; the correctness risk outweighs
  saving one hashbrown lookup per cell on an already-cached path.
- **`contains_liquid` per-cell `block_physics`** (sim environment scan): needs
  per-cell collision identity merge, which the allocation-free
  `visit_block_materials` path does not provide. Absolute cost is ~12 cells
  per tick for the local player; not worth trait surgery.
- **Surface-rule lookup** (`surface.rs` consumers): linear scan over rules
  with per-rule binary search. Rules are empty by default and few in number;
  a merged index would add retained state for a cold path.
- **Meshing output `Vec::new()`s** (`chunk/build.rs`): these are ownership
  outputs transferred into the published mesh, not scratch; capacity guessing
  was judged not worth another pre-pass over 4,096 cells.
- **Light-solver queues** (`light_solver/queue.rs`, darken queue in
  `solve.rs`): a Vec+head-index FIFO was benchmarked against std VecDeque's
  ring buffer in `benchmarks/perf-overhaul/queuebench.c` and measured slower
  (1.46 vs 1.23 ns/op), so the queues stay as-is.
- **render-scene terrain publications** (std maps under a Mutex): converting
  the internal tables is easy, but `changed_empty`'s public return type would
  cascade through far-terrain and render coverage for per-publish savings
  measured in tens of nanoseconds per chunk. Not worth the API churn.
- **HUD tooltip name map** (`hud_layout`/`ui-screens`): rebuilt on inventory
  change and read on hover, not per frame; converting it would cascade the
  pub `ProjectionUpdate` type for negligible gain.
- **client-world custom-block identity maps**: lookups short-circuit behind
  `assets.is_known` / hashed-exact hits, so they are not on a hot path.
- **json-ui resolve/bind allocations**: expression evaluation allocates per
  frame for dynamic labels, but screens are rebuilt on state change rather
  than per frame in the hot paths audited; no safe mechanical win identified.

## Settings and auto-detection status (request sections 8–9)

Already present before this overhaul: a dedicated Video settings panel,
Performance/Balanced/Quality presets with Custom detection, per-setting
manual override, device-memory-based recommended render distance, and
millihertz frame-rate limits (30–unlimited). This change extends preset
coverage to Motion Blur and Chunk Occlusion Culling.

Not present in the settings registry, and therefore not added blind (each
needs runtime consumption wiring in its owning crate): particle quality,
texture quality, entity render distance, chunk-loading-priority, memory-usage
limit, and battery-optimization toggles. The LOW/MID/HIGH device tiers map to
the existing Performance/Balanced/Quality presets, with the render-distance
recommendation already derived from detected RAM/GPU memory.

## Verification limits

The sandbox had no Rust toolchain (only github.com/npm/PyPI egress; rustup and
crates.io hosts are unreachable) and no Mojang assets/Go core, so
`cargo check`/`cargo test` could not run here. Mitigations used:

- both edited Rust files parse cleanly (tree-sitter-rust);
- the palette rewrite is checksum-verified byte-identical against the original
  algorithm across five workload shapes in the C mirror, and preserves the
  exact palette-ordering/count/panic semantics the existing
  single-vs-batch equivalence tests in `crates/world/src/palette/tests.rs`
  assert;
- edits are confined to function bodies plus one import line and two preset
  table rows, using APIs already used elsewhere in the same crates.

Before merging, run the repo gates on a toolchain machine:
`cargo test -p world -p launcher` (palette equivalence tests + preset table
tests), `cargo clippy --workspace -- -D warnings`, and
`cargo bench -p world --bench chunk_costs` for in-tree confirmation.

## Full-codebase sweep (round 3)

Every crate was re-audited for production hot paths (std SipHash tables,
per-frame allocation, linear scans, lock-across-work). Outcomes by area:

**Changed in round 3** — contained fields moved from std SipHash maps to
Bevy's platform hashbrown maps (the same alias already used by hot paths in
`app/block_entities` and `client-presentation` bodies). All are private or
`pub(super)` fields with no public signature change; measured hash-cost
ratios are in `benchmarks/perf-overhaul/hashbench.c` results:

- `crates/render`: atmosphere pipeline cache; actor pipeline variant/prewarm
  caches and frame requests; mask targets; tint-bake pending set (the
  caller-owned allocation map parameter stays std); terrain marker
  sections/indices; far-terrain resident/protected/wanted/priority tables;
  cloud views and mesh jobs; dropped-item terrain generations; enhanced
  view registry.
- `app`: per-frame actor particle samples, ambient-particle kinds, melee
  crosshair actor index (rebuilt per frame from published actors).
- `crates/client-presentation`: flame playback and hat attachment/texture
  caches keyed per actor per frame.
- `crates/client-ui` + `crates/ui-engine`: nametag text cache (probed per
  visible actor per frame) and the string-keyed icon maps probed per drawn
  sprite.

**Audited, already optimal or deliberately unchanged:**

- `meshing` (decode-once palette facts, scratch reuse, greedy output),
  `sim` (section cache, allocation-free material visits, custom-hasher
  camera cache), `chunk-pipeline` (incremental cave visibility with reused
  buffers, lane scheduler), `assets` (open-addressed hash-id table,
  O(1) sequential resolve), `client-world` (fast i64 actor maps; identity
  lookups short-circuit), `gameplay` (snapshot metadata maps are built per
  snapshot, not probed per tick at scale), `actor-animation` (context and
  variable clones are reference structs; cape caches are cold and the crate
  is deliberately Bevy-free, so no Bevy map alias), `input` (contains over
  per-frame edge lists of a handful of keys), `inventory` (recipe caches
  built on open/change), `client-audio` (bank clones on pack load),
  `app` block-entity systems (already Bevy maps), `client-shell`
  mobile-input tables (init/event-time).
- `core/` (Go): the proxy data plane already relays decode-on-inspect with
  reused timers and a bounded pending ring; no compiler is available in the
  audit sandbox, so no blind Go edits were made.
- `packaging/android` Java glue: no wake locks; one setup thread; standard
  lifecycle forwarding. Frame pacing/thermal behavior lives in the Rust
  layer (`render-model` cadence), which already caps background rates.

**Cold paths (not gameplay FPS):** pack/asset compilers, shaderpack
compilation (its SipHash maps are compile-time), resource-pack loading,
launcher/launcher-host/first-run/bootstrap UI (startup and menus),
acceptance/audit tooling, `tools/`, and `web/`.
