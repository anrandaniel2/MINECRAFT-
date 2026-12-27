//! Entity shadows are the soft disc vanilla draws on the ground under each caster.
//! See `docs/reference/entity-shadows.md`.
use std::sync::Arc;

/// Height above the feet, in caster radii, that keeps a disc clear of the ground it lies on.
pub const SHADOW_LIFT: f32 = 0.01;
/// One square in `[-1, 1]` on x and z, as two triangles.
pub const SHADOW_QUAD_VERTICES: usize = 6;
/// Most casters one frame draws; bounded by the tracked actor table.
pub const MAX_ENTITY_SHADOWS: usize = 8_192;

/// Neutral multiplier the scene colour is scaled by inside a shadow.
const SHADOW_GREY: f32 = 0.7;
/// Largest per-channel tint the sky adds around the grey.
const SHADOW_TINT_SPAN: f32 = 0.03;
const LUMINANCE: [f32; 3] = [0.2126, 0.7152, 0.0722];

/// One caster as the GPU reads it.
#[repr(C)]
#[derive(Clone, Copy, Debug, Default, PartialEq, bytemuck::Pod, bytemuck::Zeroable)]
pub struct EntityShadow {
    pub feet: [f32; 3],
    pub radius: f32,
}

impl EntityShadow {
    /// World-space `(min, max)` of the disc.
    #[must_use]
    pub fn bounds(&self) -> ([f32; 3], [f32; 3]) {
        let [x, y, z] = self.feet;
        let reach = self.radius.abs();
        ([x - reach, y, z - reach], [x + reach, y + SHADOW_LIFT * reach, z + reach])
    }
}

/// Radius-1 triangle list, two triangles over `[-1, 1]` on x and z.
#[must_use]
pub fn shadow_quad_mesh() -> [[f32; 3]; SHADOW_QUAD_VERTICES] {
    let corner = |x: f32, z: f32| [x, 0.0, z];
    [
        corner(-1.0, -1.0),
        corner(1.0, -1.0),
        corner(1.0, 1.0),
        corner(-1.0, -1.0),
        corner(1.0, 1.0),
        corner(-1.0, 1.0),
    ]
}

/// Uniform block shared by every shadow in a frame.
#[repr(C)]
#[derive(Clone, Copy, Debug, PartialEq, bytemuck::Pod, bytemuck::Zeroable)]
pub struct EntityShadowParams {
    /// Encoded-colour multiplier applied at the centre of a shadow, faded out to its rim.
    pub colour: [f32; 4],
}

impl EntityShadowParams {
    #[must_use]
    pub fn new(colour: [f32; 4]) -> Self {
        Self { colour }
    }
}

/// The encoded-colour multiplier: a 0.7 grey nudged up to 0.03 per channel toward the hue of the
/// sky (half strength over a 0.4 floor) blended with the sunrise glow by its alpha.
#[must_use]
pub fn entity_shadow_colour(sky: [f32; 3], sunrise: [f32; 4]) -> [f32; 4] {
    let glow = if sunrise[3].is_finite() {
        sunrise[3].clamp(0.0, 1.0)
    } else {
        0.0
    };
    let tint: [f32; 3] = std::array::from_fn(|channel| {
        (sky[channel] * 0.5 + 0.4) * (1.0 - glow) + sunrise[channel] * glow
    });
    let luminance: f32 = tint
        .iter()
        .zip(LUMINANCE)
        .map(|(value, weight)| value * weight)
        .sum();
    let deviation = tint.map(|value| value - luminance);
    let largest = deviation
        .iter()
        .fold(0.0_f32, |largest, value| largest.max(value.abs()));
    // A grey tint's rounding noise reads as grey rather than an arbitrary hue.
    if !(largest > 1.0e-6 && largest.is_finite()) {
        return [SHADOW_GREY, SHADOW_GREY, SHADOW_GREY, 1.0];
    }
    let scale = SHADOW_TINT_SPAN / largest;
    let [r, g, b] = deviation.map(|value| SHADOW_GREY + value * scale);
    [r, g, b, 1.0]
}

/// Pixel rectangle `[x0, y0, x1, y1)` covering every disc inside `viewport` (`[x, y, w, h]`),
/// or `None` when none reaches it. A disc touching the camera plane covers the viewport.
#[must_use]
pub fn shadow_screen_rect(
    clip_from_world: glam::Mat4,
    shadows: &[EntityShadow],
    viewport: [u32; 4],
) -> Option<[u32; 4]> {
    let [vx, vy, width, height] = viewport.map(|value| value as f32);
    let mut low = [f32::INFINITY; 2];
    let mut high = [f32::NEG_INFINITY; 2];
    for shadow in shadows {
        let (min, max) = shadow.bounds();
        let corners: [glam::Vec4; 8] = std::array::from_fn(|corner| {
            let pick = |axis: usize| {
                if corner >> axis & 1 == 0 {
                    min[axis]
                } else {
                    max[axis]
                }
            };
            clip_from_world * glam::Vec4::new(pick(0), pick(1), pick(2), 1.0)
        });
        let behind = corners
            .iter()
            .filter(|clip| clip.w.is_nan() || clip.w <= 1.0e-4)
            .count();
        if behind == corners.len() {
            continue;
        }
        if behind > 0 {
            low = [vx, vy];
            high = [vx + width, vy + height];
            break;
        }
        for clip in corners {
            let x = vx + (clip.x / clip.w * 0.5 + 0.5) * width;
            let y = vy + (0.5 - clip.y / clip.w * 0.5) * height;
            low = [low[0].min(x), low[1].min(y)];
            high = [high[0].max(x), high[1].max(y)];
        }
    }
    let x0 = low[0].floor().max(vx);
    let y0 = low[1].floor().max(vy);
    let x1 = high[0].ceil().min(vx + width);
    let y1 = high[1].ceil().min(vy + height);
    (x0 < x1 && y0 < y1).then_some([x0 as u32, y0 as u32, x1 as u32, y1 as u32])
}

/// This frame's casters; the revision moves only when the list changes.
#[derive(Clone, Debug, PartialEq)]
pub struct EntityShadowFrame {
    pub shadows: Arc<[EntityShadow]>,
    pub revision: u64,
}

impl Default for EntityShadowFrame {
    fn default() -> Self {
        Self {
            shadows: Arc::from([]),
            revision: 0,
        }
    }
}

impl EntityShadowFrame {
    /// Adopts `staged`, allocating only when it differs from the current list.
    pub fn publish(&mut self, staged: &[EntityShadow]) -> bool {
        let staged = &staged[..staged.len().min(MAX_ENTITY_SHADOWS)];
        if *self.shadows == *staged {
            return false;
        }
        self.shadows = Arc::from(staged);
        self.revision = self.revision.wrapping_add(1);
        true
    }
}

#[cfg(test)]
mod tests;
