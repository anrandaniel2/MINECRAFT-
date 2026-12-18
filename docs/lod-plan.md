# Far-terrain LODs: prior art and the plan

Status: research complete, reference chosen by the author on 2026-12-16 - **follow the Rust
Distant Horizons port** (`denizsahin7744/distant-horizons-for-horizon-client`) rather than the
Java mod: ids in the render bits and textures from the atlas with mipmaps, not flat colour plus
a noise shader. No code changed yet. Companion to `docs/optimization-plan.md`.

## 1. What this engine has today

`crates/far-terrain` is already a quadtree clipmap, which is the right shape:

- `LEVEL_COUNT = 5` levels; level `l` has cells `2^l` blocks wide (`config.rs`).
- Every tile is `TILE_CELLS = 64` cells a side, so **a tile at any level holds the same cell
  count** and a tile at level `l` spans `64 * 2^l` blocks. Mesh build cost is therefore roughly
  level-independent, which is the property Joris Rijsdijk calls out as the reason to double
  chunk size as LOD halves (jorisar.nl/blog/VoxelPlanets).
- A tile splits into four children while it is nearer than `LEVEL_SPLIT_DISTANCE = 1.0` of its
  own width from the near-terrain edge; `EDGE_MARGIN_BLOCKS` keeps the finest ring built.
- Cracks are hidden by `SKIRT_DEPTH_BLOCKS = 16` of side skirt, not by stitching.
- Summaries are per-column `SurfaceCell { height, rgb, water_depth }` (`summary.rs`, 6 bytes a
  cell, DEFLATE, 32 MiB memory budget / 64 MiB per server on disk / 512 MiB global).
- Rebuilds are rate-limited to one per tile per `TILE_REBUILD_INTERVAL = 250 ms`, four builds
  concurrent, `TILE_BUILD_COLUMNS_PER_UPDATE = 1024`.

So geometry LOD exists and is structurally sound. The complaints are about what it *looks*
like and what it costs, and the three real gaps are:

1. **No textures.** `SurfaceCell.rgb` is a colour averaged at summary time; the far terrain
   draws flat per-cell colour. There is nothing for a level to change *texture*-wise, which is
   exactly the reported problem: near terrain is atlas-textured, far terrain is flat, and the
   seam reads as a visible line at the near/far boundary.
2. **Averaging in colour space loses identity.** Sand averaged with grass yields mud, and once
   the id is gone no shader can recover which texture it was.
3. **Level selection is a bare distance test.** Crossing a threshold re-splits/merges whole
   subtrees with no grid alignment, which is the far-terrain half of the remesh spikes.

## 2. What the reference implementations do

### Distant Horizons (Java, the definitive Minecraft LOD mod)

- Converts each loaded chunk into **columns of runs**: block id, biome, height, block light,
  sky light. Runs are merged into 64x64-block leaf sections and propagated up a **quadtree**,
  each level merging `2x2` columns into one (DeepWiki: `distant-horizons-core`;
  `denizsahin7744/distant-horizons-for-horizon-client` describes the same pipeline in Rust).
- **Detail drops with distance** by `log(distance / unit) / log(base)` with five horizontal
  quality presets - the same ladder shape as our five levels.
- **Rendering avoids textures by design.** The developer (cola98765) states DH keeps a separate
  LOD layer drawn below the real chunks for float precision, and uses three internal shaders
  instead of block textures: a light shader with a lightmap that tracks time of day, a **noise
  texture to lessen the feeling of flat coloured blocks**, and SSAO
  (answeroverflow.com/m/1235859250388008970).
- Persistence is a per-world SQLite database; data is generated once per area and reloaded.
- Cheap, high-value rules from its mesher: **non-colliding blocks (grass, flowers) contribute
  only their light, never their colour**, so vegetation does not paint a carpet on the ground
  below it; **dark underground runs are folded away** (cave culling); **snow colours the block
  under it**; culling and merging compare block ids.

### Distant Horizons ported to Rust (`denizsahin7744/distant-horizons-for-horizon-client`)

The one implementation that solves the texture problem the way this engine needs:

- It stores **the block id in the render bits, not an averaged colour**, and draws far terrain
  **with each block's own atlas texture**, "mipmaps give the averaged colour Distant Horizons
  computes for far terrain", tinted by biome.
- Far chunks are generated at their own detail level, and a `2x2` merge only overwrites a
  column when all four children have data, so one visited chunk never blanks generated terrain
  around it.
- Non-colliding blocks pass on only their light, for the carpet reason above.
- The game's own chunks are **cut out of** the LODs, so the near and far renderers never
  fight for the same pixels.

### Voxel octree LOD (smooth terrain, for the transition rules)

- **Zylann/godot_voxel `VoxelLodTerrain`**: each mesh block carries an 8-bit
  **`transition_mask`** marking which faces border a higher LOD; transition meshes are built
  from it. Data blocks are padded by one block so meshing can see neighbours, and mesh blocks
  are a power-of-two multiple of data blocks.
- **Joris Rijsdijk** (jorisar.nl/blog/SmoothVoxelTerrain, /VoxelPlanets): computes
  `LOD(p, c) = ceil(log2(max(1, ||p - c||inf / (2 * SHELL_RADIUS))))`, then *corrects* the
  result by testing whether the point falls in that LOD's shell or the one below, so regions
  are **grid-aligned** rather than following a raw distance curve. Ring nodes are taken only
  from high LOD to low (6 directions instead of 27) and stored in a second hashmap indexed at
  half resolution. His stated principle: a chunk mesh should depend only on the voxel data,
  never on a neighbour's mesh.
- **Voxel Tools docs**: cracks are usually handled either by stitching or by **fading**: render
  parent and children together briefly while one fades out, which hides popping with minimal
  CPU. Also warns that coarse LODs erase thin geometry.

## 3. Verdict: what to copy

**Choose the Rust Distant Horizons port's texture rule, not Distant Horizons' own shader
trick.** It is the only one of the two that satisfies the standing requirement that LODs
*visibly change textures*: with the block's own texture and mipmapped sampling, level 0 samples
the top mip and level 4 samples a heavily averaged mip, so the change is real, per level, and
the near/far seam disappears because both renderers draw the same atlas. DH's native approach
(flat colour + noise + SSAO) is cheaper on GPU but never changes texture - it only hides that it
has none.

Concretely, in this codebase:

### L1 - Carry ids, not colours (the change that makes textures possible)

`SurfaceCell` becomes `{ height, block id, biome tint id, light (sky, block), water_depth }`,
still 6-8 bytes with packing. `TILE_CELLS` averaging then picks a **representative id** (most
frequent, or the majority class) instead of a mean colour; colour for a cell is
`atlas(block id) * biome tint` at draw time, with mips supplying the average. This is the same
decision the Horizon port documents: "render colour bits hold the block's id, not an averaged
colour".

Cost: `summary.rs` format version bump (it is already versioned with `FORMAT_VERSION`), a new
dithering choice inside `tile_mesh.rs` when a 64-cell tile averages a 16x16 block patch, and the
far-terrain shader gains an atlas sample and a mip bias per level.

### L2 - Per-level mip bias and the anti-flat shader

- Level `l` samples with mip bias `l` (level 0 = top mip, level 4 = the averaged mip). This is
  the visible texture change, and it is a one-line change per level in the draw call.
- Adopt DH's two cheap tricks for the flatness that remains at the coarsest level: an
  animated **sky/block light term** (we already carry light in the summary) and a **noise
  texture** modulating the colour slightly. Do not adopt SSAO - it is a full-screen cost we
  cannot afford at 90 Hz on this SoC.
- Skip colour for non-colliding blocks (grass, flowers, torches) as DH does: they contribute
  only their light, so distant meadows do not become a flat carpet of one averaged plant.

### L3 - Grid-aligned level selection (the remesh-spike half)

Replace the raw `LEVEL_SPLIT_DISTANCE` test with Rijsdijk's shell-corrected formula so a tile's
level is a function of a **quantised distance band**, not of the exact camera offset. Then
crossing a band boundary changes only the ring of tiles that actually left the band, instead of
the subtree it currently re-splits. Keep `EDGE_MARGIN_BLOCKS` and the existing hysteresis;
that combination is what makes the LOD boundary stop triggering whole-column rebuilds.

Optional, only if popping is still visible after L3: Voxel Tools' fade (draw parent and children
together for ~150 ms, cross-fade), which is far cheaper than transition meshes and does not
introduce neighbour dependencies.

### L4 - Memory, render and world-service savings from the same change

- Memory: ids + tint + light pack smaller than the current 6 bytes **and** drop the two rgb
  averaging accumulators (`[u32; 3]` per cell during `TileGrid::build`), so the 32 MiB budget
  covers more world.
- Render: one atlas texture and one material for far terrain replaces any per-cell colour
  attribute, so the vertex collapses to position + id + tint + light - fewer bytes per instance
  and fewer bandwidth-limited draws at 1440p.
- World service: because a tile now averages ids instead of colours, tile rebuilds become
  **idempotent** for equal terrain, so `TILE_REBUILD_INTERVAL` can rise and a rebuilt tile can
  be compared against the last one cheaply; unchanged tiles skip publication entirely.

### Not adopted, and why

- **Transvoxel / transition cells**: for marching-cubes surfaces, not blocky column LODs; we
  have skirts.
- **Octree voxel storage**: our summaries are already column runs; an octree would buy cave
  fidelity we have explicitly traded away (mountains/holes, the slider).
- **Mesh simplification (QEM/Fast-Quadric)**: our far geometry is 2.5 faces per cell; there is
  nothing to simplify.

## 3a. How far terrain renders today (found while starting L1)

Worth recording, because it makes the texture work smaller than L1 assumed:

- `crates/render/src/far_terrain.wesl` is a bespoke pipeline (`far terrain pipeline`,
  `far_vertex` / `far_fragment`), not the chunk material path. It draws packed quads from a storage
  buffer, one instance per tile, six vertices per quad.
- Colour comes from `colours: texture_2d_array<f32>` - **a per-tile colour texture, one texel per
  tile cell**, read with `textureLoad(colours, cell, layer, 0)`. So every far fragment is already
  a texture lookup, and the "texture" is a blurred average baked at summary time.
- Lighting is `terrain_light_colour(vec2(0.0, 15.0))` - a constant full-sky sample, so far terrain
  ignores the light the summary already carries.
- Coarse tiles cut themselves out over near columns in the fragment stage (`near_column`), so
  near/far overlap is already handled.
- `tile.level` doubles cell size per level; the shader already has it as `cell_blocks`.

That means L1/L2 do **not** need a new pipeline, a new vertex format or a new draw path. They need:

1. `SurfaceCell` (and the tile cell texture) to carry a **block id** instead of/in addition to rgb,
   with `FORMAT_VERSION` bumped in `summary.rs`.
2. The colour texture to become an **id texture** (one `u32` texel per cell), or a second texture
   beside it, so the average stays available as a fallback for blocks with no atlas entry.
3. A small uniform palette: block id -> atlas layer + tint, uploaded once per session.
4. `far_fragment` to read the id, `textureSampleLevel(atlas, sampler, uv, f32(level) + BASE_MIP)`
   and multiply by shade and the summary's light instead of the constant `vec2(0.0, 15.0)`.

**Where the atlas lives (found while starting step 3):** the near-terrain shader samples five
block atlas pages, each a `texture_2d_array<f32>` - `block_textures_page_0..4` at bindings 4, 5,
19, 20 and 21 of `crates/render/src/chunk.wesl`, with the material-to-page/layer/uv mapping done
in the chunk vertex stage from the packed quad's material id. Far terrain has none of that: its
group 0 holds only view, quads, tiles, `colours` and `near_columns`.

So step 3 is not just a shader edit - the far pipeline's bind group must gain the same page
array(s) plus a sampler, and the mapping from a `SurfaceCell` material id to (page, layer, uv)
must come from the same table the chunk path uses. That is the piece still outstanding; it is a
bind-group layout change across `far_terrain/gpu.rs` and the shader, and it wants its own build
rather than being appended to a batch that has already queued twelve changes.

`textureSampleLevel` with an explicit level is what makes the change **visible**: level 0 samples
the crisp atlas, level 4 samples the averaged mip, and the transition between them is the whole
feature. Sampling with implicit derivatives instead would make the mip depend on screen coverage
rather than on LOD, which is not the point.

## 4. Videos

I cannot watch video, so these are cited from their descriptions and accompanying write-ups,
and I have not verified any frame-level claim:

- "Voxel Terrain, part 3" (youtube.com/watch?v=jQWE3QzbWXQ) - implements LOD **with blending
  between transitions and gap filling at LOD boundaries**, which is the fade approach in L3.
- "Distant Horizons - Alpha 2.0" (linked from the DH GitLab readme) - the mod's own demo reel;
  useful only for what the levels look like at distance.
- The Transvoxel explainer (transvoxel.org) and its student implementation write-up cover
  stitching; relevant only if we ever move to smooth terrain.
- A TerraVol devlog (snwscf.wordpress.com) reports LOD1 column builds dropping from **0.6 ms to
  0.01 ms per chunk** because 19 of 20 coarse chunks are uniform and need no meshing - the same
  "most coarse cells are empty or equal" early-out our tile mesher should keep.

The strongest evidence here is written, not filmed: the Horizon port's id-instead-of-colour
rule, and DH's non-colliding-block and cave-culling rules.

## 5. Order of work

1. **L1** ids instead of colours, plus the format bump. This alone makes level differences
   visible in texture.
2. **L2** mip bias per level, light term, noise, non-colliding skip.
3. **L3** shell-aligned level selection.
4. **L4** the memory/render/world-service passes those enable.

Acceptance checks, in the order they can be verified on device: the near/far seam is no longer
a visible line; the same hillside at levels 0-4 shows four distinct texture resolutions; the
`FarTerrainLod` slider changes what is drawn and `LodStartDistance = 0` still auto-selects;
far-terrain memory in the overlay falls below today's figure for the same radius.
