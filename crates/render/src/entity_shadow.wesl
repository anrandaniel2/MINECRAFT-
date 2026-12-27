// Entity shadows: the soft disc vanilla draws on the ground under each caster.

import bevy_render::view::View;

// Mirrors render_model::EntityShadowParams.
struct ShadowParams {
    colour: vec4<f32>,
}

@group(0) @binding(0) var<uniform> view: View;
// Feet in xyz, radius in w.
@group(0) @binding(1) var<storage, read> casters: array<vec4<f32>>;
@group(0) @binding(2) var<uniform> params: ShadowParams;

// Height above the feet, in caster radii, that keeps a disc clear of the ground it lies on.
const SHADOW_LIFT: f32 = 0.01;

struct VertexOutput {
    @builtin(position) position: vec4<f32>,
    @location(0) offset: vec2<f32>,
}

@vertex
fn shadow_vertex(
    @location(0) corner: vec3<f32>,
    @builtin(instance_index) instance: u32,
) -> VertexOutput {
    let caster = casters[instance];
    var out: VertexOutput;
    out.position = view.clip_from_world * vec4<f32>(
        caster.xyz + vec3<f32>(corner.x, SHADOW_LIFT, corner.z) * caster.w,
        1.0,
    );
    out.offset = corner.xz;
    return out;
}

@fragment
fn shadow_fragment(in: VertexOutput) -> @location(0) vec4<f32> {
    // Vanilla's shadow texture is a soft disc: full strength under the caster, nothing at the
    // rim. Overlapping discs blend twice, which is what vanilla's own quads do.
    let falloff = 1.0 - smoothstep(0.0, 1.0, length(in.offset));
    return vec4<f32>(
        mix(vec3<f32>(1.0), params.colour.rgb, falloff * params.colour.a),
        1.0,
    );
}
