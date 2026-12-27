# Distance fog

Distance fog — the per-fragment fade from a surface's lit colour toward the sky colour as camera
distance grows — is **removed** from every world shader the engine renders. The owner asked for the
feature gone rather than cheaper, so this is a deliberate visual change, not a regression.

## What a fragment does now

| Program | Before | Now |
| --- | --- | --- |
| `chunk.wesl` | `full_distance_fog_amount` computed `sqrt(dot(offset, offset))`, a fog-start compare and a divide, then mixed into the opaque/leaf/masked products | `distance_fog_amount` returns `0.0`; `native_leaf_colour`, `native_cube_colour` and `native_masked_cube_colour` return the whole product |
| `liquid.wesl` | two inline fades (native water and the shared transfer) | `apply_distance_fog` returns its colour; `native_liquid_colour` returns its lit product |
| `model.wesl` | same fade for entities, block entities and unit tiles | `distance_fog_amount` is `0.0`, `apply_distance_fog` returns its colour |
| `lighting.wesl` | `world_fog_amount` shared by actors, dropped items, block entities, far terrain and terrain markers | returns `0.0`; `actor_distance_fog` no longer pays the fog gamma encode |
| `weather.wesl` | rain/snow particles faded by distance | lit colour only |
| `terrain_markers.wesl` | faded by the shared fade | lit colour only |

The savings are one `distance`, one `sqrt`, one divide, one compare and (for actors) a `tint_to_gamma`
encode per world fragment. The magnitude is **unmeasured** on the target device; the frame model that
put the whole frame at 25 ms on an Adreno 650 puts opaque terrain at 15.1 ms, of which 12.3 ms is
pixel-dependent, so the ceiling for removing a few fragment instructions is small.

## What is deliberately kept

- **The shared atmosphere uniform.** `fog_color_start`, `fog_end_time` and `fog_gamma` are still
  filled by `atmosphere_render` and still bound at group 0, binding 15 in every world program. The
  shader pack reads those fields, and `every_world_shader_keeps_the_shared_atmosphere_uniform_without_distance_fog`
  pins the binding down.
- **Sky and weather atmosphere.** Camera-medium fog (underwater, dense rain), the sky gradient, the
  End sky's fog resolve and the rain/thunder tint are untouched: they are not distance fog.
- **Cloud distance fade**, which uses `fog_end_time.z`/`.w` as geometry parameters rather than a
  surface colour fade.
- **Liquid vertex alpha fade** at `liquid_distance.x`, which is camera fade, not fog.
- **`CINNABAR_TERRAIN_ABLATE=fog`.** The key still parses so existing capture scripts keep working,
  but nothing branches on it any more, so ablating it changes no image.

## Visible consequences

1. No fade at the render-distance edge: chunks and far-terrain tiles appear at full colour and pop in.
2. The far-terrain LOD boundary is visible where coarse tiles meet fine ones, because nothing washes
   the seam toward the sky.
3. Objects at long range keep full contrast, so actors and items no longer sink into the horizon.
