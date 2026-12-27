# Merging the transparent pass into the opaque pass

Attempted 2026-12-27 on `arena/86c42e75-minecraft`. One of the three blockers is
removed by `4dd1960`; the other two are structural and still stand. All three were
read from the code, not measured.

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

## Blocker 3: the shadow pass cannot share a pass with the depth it reads

`entity_shadows` binds the scene depth as a *sampled texture*
(`entity_shadow_render/gpu.rs`, depth `TextureSampleType::Depth`) and marks shadow
volumes in a stencil attachment of its own, with `depth_ops: None`. Wgpu forbids
reading a texture while it is also attached to the same pass, which is exactly why
this pass exists separately.

The consequence is that transparency cannot move into the opaque pass without also
changing where shadows run relative to it:

- Draw shadows after the fused transparency: water is darkened by ground shadows
  that vanilla puts underneath it. A visible change where a shadow overlaps water.
- Keep shadows first: the transparent phase has no pass to join, because the only
  pass after the shadows is the transparent pass itself.

Far terrain and the block-entity passes *could* move into the opaque pass, since
both are ordinary depth-tested draws; the shadow technique is the one that pins the
order.

## Why the depth-attachment rework does not work either

The obvious repair is to draw the shadow hull with the hardware depth test instead of
reading the surface depth. For a convex volume that needs the front and back face
crossings combined per pixel, which needs a stencil plane on the *world* depth. The
world depth has none:

- `CORE_3D_DEPTH_FORMAT` is `Depth32Float` and is referenced by 53 files.
- Bevy owns `ViewDepthStencilTexture`; nothing in this repository inserts it.
- `frame_generation` validates its input depth as single-sampled `Depth32Float` with
  finite reversed depth (`frame_generation.rs`), and that reversed float depth is what
  keeps a 10-chunk view free of z-fighting.

Adding a stencil plane therefore means replacing Bevy's view depth and every pipeline
that matches it, and losing float precision that frame generation depends on. Marking
shadows in a stencil is not available at a price this change can pay.

## What would unblock it

1. **Draw shadows as vanilla-shaped flat decals** — a quad at the caster's feet,
  depth-tested `GreaterEqual` with no depth write and no depth read. That needs no
  stencil plane: the current `NotEqual`/`Replace` mask exists only to stop two volumes
  darkening one sample twice, and overlapping decals blending twice is what vanilla
  itself does. Visible change: shadows stop hugging terrain contours and become the
  flat discs vanilla draws. Permission needed.
2. **Accept shadows over water** and fuse transparency into the opaque pass with the
  per-range replay. Cheaper, visible, needs the owner's permission.

## Consequence for the frame budget

The projection in [the draw path](android-terrain-draw-path.md) credited fusion
with 2.5–3.5 ms toward the 90 fps target. Colour-space unification — the first of
two prerequisites — is landed; the second is the shadow technique. Until then the
transparent pass keeps its own load and store.
