# Entity shadows

Each caster draws one soft disc on the ground under its feet, the flat shape vanilla's shadow
quad has. The disc multiplies the encoded colour it covers, fading to no change at its rim.

| Rule | Vanilla |
| --- | --- |
| Shape | One square spanning one caster radius each way, faded radially from full strength at the feet to none at the rim (`1 − smoothstep(0, 1, d / r)`). |
| Height | The disc lies at the feet plus 0.01 radii, clear of the ground it shades. |
| Receivers | Whatever passes the depth test at that pixel: the ground, block faces, slabs, other casters. Translucent surfaces (water, clouds) are drawn later and receive none. |
| Occlusion | Hidden behind nearer geometry by the ordinary `GreaterEqual` depth test, with no depth write. |
| Opacity | Full strength under the caster, fading to nothing at the rim. |
| Blend | `scene × colour` on the encoded (gamma) colour. |
| Overlap | Two discs over one pixel multiply twice, which is what vanilla's quads do. |
| Colour | 0.7 grey. Tint = lerp(sky × 0.5 + 0.4, sunrise rgb, sunrise alpha); each channel is offset by 0.03 × (tint − luminance) / max |tint − luminance| (Rec. 709 luminance). A grey tint leaves 0.7. Alpha 1. |
| Lighting | No light term: the multiplier applies to the already-lit colour. |
| Radius | Collision-box width after applying server scale and the minimum collision size. Players without streamed bounds use a base width of 0.6. |
| Radius overrides | ghast, happy ghast, creaking ×0.8; spider, cave spider ×0.7; armadillo ×0.575; horse, donkey, mule, skeleton and zombie horse ×0.6; ender dragon ×0.3; tadpole ×0.5; iron golem, shulker ×0.5 (×0.25 as babies); baby turtle ×0.33; slime, magma cube, sulfur cube: variant × 0.25; tripod camera, end crystal 0.5; boat, chest boat 1.0; parrot riding anything 0; spectator player 0. |
| No shadow | armor stand, area effect cloud, cushion, fishing hook, every minecart, XP orb, leash knot, eye of ender, lightning, primed TNT, falling block, firework, painting; every projectile type (arrows, tridents, thrown items, potions, fireballs, skulls, llama spit, shulker bullet, wind charges, evocation fang, ice bomb). |
| Hidden by state | Dead or zero health, on fire, invisible, breathing point under water or lava, riding a vehicle that is not invisible. |
| Drop | Ghast −0.875 and happy ghast −0.5 of height × scale below the feet. |
| Casters | Only actors in the frame's actor render list. Signs in some block states cast a 0.2 shadow from the block centre (not implemented). |
| Setting | None: the `options.entityShadows` string has no control; always on. |

## Cinnabar

- `render_model::EntityShadow` owns the feet and radius; `client_world` owns caster rules;
  `render::EntityShadowRenderPlugin` draws every disc in one instanced draw, bounded to the
  screen rectangle the discs reach.
- The disc reads no depth samples and needs no stencil, so it is an ordinary depth-tested draw
  that can be hosted by any pass owning the scene colour and depth. `docs/evidence/transparent-pass-fusion.md`
  records why that matters.
- Rigged casters, including the local player, are the bodies the actor frame drew. First person
  hides the local body and its shadow; third person uses the body's render-time feet.
- Provisional: dropped items are culled by their disc; the breathing point is the eye at
  0.9 × height. These remain unconfirmed.
