//! Output dimensions retained when a view renders at a smaller internal resolution.
use bevy::prelude::{Component, UVec2};

/// Marks a reduced render view without changing its window, layout, or input coordinates.
#[derive(Component, Clone, Copy, Debug)]
pub struct RenderScaleOutput(pub UVec2);

/// Selects RCAS sharpness in stops; `None` resolves EASU without sharpening.
#[derive(bevy::prelude::Resource)]
pub struct RenderScaleSharpen(pub Option<f32>);

/// Chooses how a reduced world image is reconstructed at the output resolution.
#[derive(bevy::prelude::Resource, Clone, Copy, Debug, Default, PartialEq, Eq)]
pub enum RenderScaleUpscale {
    /// FSR1 EASU, with RCAS sharpening when [`RenderScaleSharpen`] requests it.
    #[default]
    Fsr,
    /// One linear sample. Adaptive resolution uses it so reconstruction cannot cost more
    /// than the world pixels it replaces on a mobile GPU.
    Bilinear,
}

/// Applies internal camera sizes before allocation fallbacks inspect those dimensions.
#[derive(bevy::prelude::SystemSet, Clone, Debug, PartialEq, Eq, Hash)]
pub struct RenderScaleSystems;
