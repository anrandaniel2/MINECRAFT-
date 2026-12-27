# Merging the transparent pass into the opaque pass

Attempted 2026-12-27 on `arena/86c42e75-minecraft`; not landed. Two independent
architectural facts block it, and either one alone is enough to change the frame's
appearance. Both were read from the code, not measured.

## What the merge would save

The pass profiler puts the sorted transparent pass at 3.4 ms full resolution and
3.3 ms at half width and height ([draw path](android-terrain-draw-path.md)), so its
cost does not follow pixels. Fusing it into the pass that already owns the colour
and depth removes one load and one store of both attachments at 1080×2400.

## Blocker 1: the world is drawn through two views of one texture

`SceneTarget` keeps an encoded and a linear view of the same colour texture
(`crates/render/src/scene_target.rs`), and the passes between opaque and
transparent do not agree on which one to bind:

| Pass | Colour attachment | File |
|---|---|---|
| opaque and cutout | `scene.color_attachment(target, gamma)` | `scene_target/nodes.rs` |
| far terrain | `scene.color_attachment(target, false)` | `far_terrain/node.rs` |
| block entities | differs per branch | `chunk/blocks/drawing.rs` |
| sorted transparency | one pass per contiguous colour-space range | `chunk/transparent/gamma_pass.rs` |

A render pass has one colour attachment, so no pass can host draws from both
colour spaces. `gamma_transparent` does not merely begin a pass: it groups the
sorted phase into contiguous ranges of equal colour space
(`contiguous_ranges`), and begins a separate pass per range with that range's
attachment, deferring filtered nametags to a second invocation. Fusing the phase
into the opaque pass would blend linear-space items through the encoded view, or
the reverse, and would lose the nametag deferral.

## Blocker 2: four passes write the same target between opaque and transparent

Systems ordered `.after(ScenePass::Opaque).before(ScenePass::Transparent)`:

- `far_terrain` (`far_terrain.rs:73`) — opaque horizon geometry, linear view
- `entity_shadow_render` (`entity_shadow_render.rs:127`) — blended ground decals
- `chunk::blocks::BlockPass::Opaque` (`chunk/blocks.rs:204`) — block entities
- `enhanced::snapshot` (`enhanced/graph.rs:44`) — enhanced rendering only
- late cull and overdraw raster — compute and instrumentation, no colour writes

Transparency drawn at the end of the opaque pass would land under all of them:
the horizon would be painted over water pixels, and blended shadows would sit
beneath the surface. Their own ordering relative to each other is unconstrained,
so there is no single "last" pass to append to.

## What would unblock it

1. **One colour space for the whole world path.** Then every world pass binds the
   same view, the tail passes can become one pass, and the sorted phase is a
   candidate to be drawn there. This changes how far terrain and any linear-space
   material is encoded, so it changes output.
2. **A world tail pass** that hosts far terrain, block entities, entity shadows and
   the sorted transparency with the per-range attachment switching inside it. Still
   needs (1) to drop the extra loads; without it the tail is one pass per colour
   space, which is what ships today.

Neither is a one-commit change, so the merge is parked here rather than shipped
gated: a gate that only opened when far terrain was invisible would never open in
flight, and one that ignored the colour-space split would render water wrongly.

## Consequence for the frame budget

The projection in [the draw path](android-terrain-draw-path.md) credited fusion
with 2.5–3.5 ms toward the 90 fps target. That estimate assumed the transparent
pass could be appended to the opaque pass. It cannot, as shipped. Reaching 11.1 ms
therefore needs either the colour-space unification above or a lever that reduces
per-pixel work, such as compressed block textures.
