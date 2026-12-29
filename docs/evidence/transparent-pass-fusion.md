# Merging the transparent pass into the opaque pass

Attempted 2026-12-27 on `arena/86c42e75-minecraft`. Two of the three blockers are
removed by `4dd1960` (colour space) and `78448b0` (shadows); the phase replay in
blocker 2 is what remains. All three were read from the code, not measured.

## What the merge would save

The pass profiler puts the sorted transparent pass at 3.4 ms full resolution and
3.3 ms at half width and height ([draw path](android-terrain-draw-path.md)), so its
cost does not follow pixels. Fusing it into the pass that already owns the colour
and depth removes one load and one store of both attachments at 1080×2400.

## Blocker 1: the world was drawn through two views of one texture — removed

`SceneTarget` keeps an encoded and a linear view of the same colour texture. A
render pass has one colour attachment, so passes that name different views can
never share one.

| Pass | Colour attachment (before `4dd1960`) |
|---|---|
| opaque and cutout | `color_attachment(target, opaque_gamma(..))` |
| far terrain | `color_attachment(target, false)` |
| block entities | `opaque_gamma(..)` for solid, `!hdr` for overlays |
| entity shadows | `color_attachment(target, true)` |
| sorted transparency | `admitted(..)`, which is `opaque_gamma(..)` |

Far terrain was the only world pass that disagreed. `4dd1960` has it return its
gamma values directly and target the raw view, so every world pass over the scene
texture now names the same attachment in ordinary views. The stored bytes are
unchanged, because the removed conversion only round-tripped already-quantised
gamma values.

## Blocker 2: the transparent phase is not one range

`gamma_transparent` does not replay the phase. It groups the sorted items into
contiguous runs of equal blend colour space (`contiguous_ranges`), begins a pass per
run against that run's attachment, and defers filtered nametags to a second
invocation. After `4dd1960` the ordinary families all land in one gamma run, so this
is a single pass in practice, but the phase still needs to be replayed with that
grouping, not with a plain `SortedRenderPhase::render`.

## Blocker 3: the shadow pass could not share a pass with the depth it read — removed

`entity_shadows` binds the scene depth as a *sampled texture*
(`entity_shadow_render/gpu.rs`, depth `TextureSampleType::Depth`) and marks shadow
volumes in a stencil attachment of its own, with `depth_ops: None`. Wgpu forbids
reading a texture while it is also attached to the same pass, which is exactly why
this pass exists separately.

That pinned the pass: transparency could not move into the opaque pass without also
changing where shadows ran relative to it. `78448b0` replaced the technique with the
vanilla ground disc, which is depth *tested* rather than depth sampled and needs no
stencil, so nothing is pinned any more. Far terrain, the block-entity draws and the
discs are now all ordinary depth-tested draws over one attachment, and hosting them
in the opaque pass is legal.

## The rework that was not taken

Marking the hull in a stencil was the other way to keep the contour-following
volume. It needs the front and back crossings combined per pixel, which needs a
stencil plane on the *world* depth, and the world depth has none:

- `CORE_3D_DEPTH_FORMAT` is `Depth32Float` and is referenced by 53 files.
- Bevy owns `ViewDepthStencilTexture`; nothing in this repository inserts it.
- `frame_generation` validates its input depth as single-sampled `Depth32Float` with
  finite reversed depth (`frame_generation.rs`), and that reversed float depth is what
  keeps a 10-chunk view free of z-fighting.

So the volume could not have kept its shape at a price this change can pay.

## What landed

The replay is in `crates/render/src/scene_tail.rs`. One node, `scene_tail`, runs between
`ScenePass::Opaque` and `ScenePass::Transparent` and encodes a single pass over the scene
colour and depth:

1. far terrain (`far_terrain::node::draw_into`),
2. the shadow discs (`entity_shadow_render::node::draw_into`),
3. retained block grids (`chunk::blocks::drawing::encode`),
4. sorted transparency, when `gamma_pass::tail_run` finds one contiguous run of native
   gamma draws and nothing deferred.

The order keeps every constraint the separate nodes had: far tiles are the ground the
discs multiply, retained grids cover the discs where they stand, and water blends last so
it never darkens a disc drawn under it. Families that can still own a pass — far terrain,
shadows and retained grids when their plugins installed first — are detected through
`node_installed`, and the tail leaves them alone instead of drawing them twice.

`gamma_transparent` skips a view whose run the tail drew, recorded in
`HostedTransparency` and reset at the top of every tail invocation so a stale mark cannot
hide a phase. HDR and Enhanced views write linear colour, so their far tiles and retained
grids share the tail's pass while the discs, which blend into the encoded view, take a
second pass after it; shader-pack views draw nothing in the tail and keep the previous
pass structure unchanged.

Pass spans sum per stage, so the tail's timestamp uses `RuntimeStage::GpuOpaque`: the
opaque row grows by the world tail's cost and the separate transparent row disappears.
That is the profiler behaviour the merge was asked for, not a lost measurement. A view
whose phase cannot fuse still shows its own transparent row.

## Consequence for the frame budget

The projection in [the draw path](android-terrain-draw-path.md) credited fusion
with 2.5–3.5 ms toward the 90 fps target. Both prerequisites are landed and the replay
now runs, but the size of the win is unmeasured: no GPU or profiler was available where
this was written. The pass count fell from five colour passes to one in ordinary LDR
views, which removes four load/store pairs of a 13.3 MB attachment at 2304x1440.
