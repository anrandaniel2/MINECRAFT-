//! Scales the 3D view; screen-space UI is composited later at native output resolution.
use bevy::{
    camera::{CameraOutputMode, MainPassResolutionOverride},
    prelude::*,
    render::{
        Extract, ExtractSchedule, Render, RenderApp, RenderSystems,
        camera::{ExtractedCamera, sort_cameras},
        sync_world::RenderEntity,
        view::ExtractedView,
    },
};
use client_presentation::camera::FlyCamera;
use client_state::{PlayerRuntime, RuntimeSettings};
#[cfg(not(target_arch = "wasm32"))]
use render::FramePacing;
use render_scene::RuntimeStageProfiler;
use std::time::Duration;

#[cfg(not(target_arch = "wasm32"))]
use crate::present_mode::DisplayRefresh;

const MIN_RENDER_SCALE: f32 = ui::MIN_RENDER_SCALE_PERCENT as f32 / 100.0;

/// Lowest fraction adaptive resolution may choose, keeping a 2304x1440 panel above 900x576.
#[cfg(not(target_arch = "wasm32"))]
const MIN_DYNAMIC_SCALE: f32 = 0.4;
/// Fraction of the frame budget the GPU may occupy before the scale drops.
#[cfg(not(target_arch = "wasm32"))]
const DYNAMIC_BUDGET_FRACTION: f32 = 0.85;
/// Fraction of the frame budget below which the scale may rise again.
#[cfg(not(target_arch = "wasm32"))]
const DYNAMIC_HEADROOM_FRACTION: f32 = 0.55;
/// Seconds between downward adjustments.
#[cfg(not(target_arch = "wasm32"))]
const DYNAMIC_DROP_INTERVAL: f32 = 0.4;
/// Seconds of low GPU time required before the scale rises.
#[cfg(not(target_arch = "wasm32"))]
const DYNAMIC_HEADROOM_HOLD: f32 = 1.5;
/// Seconds between upward adjustments.
#[cfg(not(target_arch = "wasm32"))]
const DYNAMIC_RAISE_INTERVAL: f32 = 0.5;
/// Frame intervals above this multiple mean the renderer missed a whole refresh.
#[cfg(not(target_arch = "wasm32"))]
const DYNAMIC_MISSED_REFRESH: f32 = 1.35;
/// Frame intervals below this multiple leave room to raise the scale without timestamps.
#[cfg(not(target_arch = "wasm32"))]
const DYNAMIC_LOOSE_FRACTION: f32 = 0.75;
/// Frame intervals longer than this are pauses and never feed the controller.
#[cfg(not(target_arch = "wasm32"))]
const DYNAMIC_MAX_SAMPLE_SECS: f32 = 0.2;
#[cfg(not(target_arch = "wasm32"))]
const DEFAULT_FRAME_SECS: f32 = 1.0 / 60.0;
/// Seconds a lower scale is given to improve the achieved frame interval before it is trusted.
#[cfg(not(target_arch = "wasm32"))]
const DYNAMIC_PROBE_SECONDS: f32 = 1.2;
/// A drop must bring the achieved interval below this fraction of its baseline to stay.
#[cfg(not(target_arch = "wasm32"))]
const DYNAMIC_PROBE_IMPROVEMENT: f32 = 0.9;
/// Seconds after an unhelpful drop before the resolution may drop again.
#[cfg(not(target_arch = "wasm32"))]
const DYNAMIC_INEFFECTIVE_HOLD: f32 = 6.0;
/// GPU time below this share of the achieved frame interval leaves clear headroom.
#[cfg(not(target_arch = "wasm32"))]
const DYNAMIC_GPU_FRAME_SHARE: f32 = 0.45;

#[derive(Resource)]
struct RenderScaleOverride(Option<f32>);

#[derive(Component)]
struct RenderScaleRequest(f32);

/// The adaptive multiplier applied to the saved resolution; `1.0` renders at the saved size.
#[derive(Resource, Clone, Copy, Debug, PartialEq)]
pub(crate) struct DynamicRenderScale(pub(crate) f32);

impl Default for DynamicRenderScale {
    fn default() -> Self {
        Self(1.0)
    }
}

/// A recent scale drop waiting to prove it shortened the achieved frame interval.
#[cfg(not(target_arch = "wasm32"))]
struct ScaleProbe {
    before: f32,
    baseline_frame_nanos: f32,
    elapsed: f32,
}

/// Adaptive resolution state; the transform is pure so tests step it without a window.
#[cfg(not(target_arch = "wasm32"))]
#[derive(Resource)]
struct DynamicResolution {
    enabled: bool,
    scale: f32,
    /// Smoothed GPU duration in nanoseconds when the GPU reports one.
    smoothed_gpu_nanos: f32,
    /// Smoothed achieved frame interval in nanoseconds.
    smoothed_frame_nanos: f32,
    /// Last GPU sample consumed, so a repeated read-back is not smoothed twice.
    last_gpu_nanos: Option<u64>,
    /// Whether the last observation carried a GPU duration rather than only a frame interval.
    gpu_samples: bool,
    have_gpu: bool,
    have_frame: bool,
    cooldown: f32,
    headroom: f32,
    probe: Option<ScaleProbe>,
    /// Seconds during which resolution stays put because a drop did not help.
    ineffective_for: f32,
}

#[cfg(not(target_arch = "wasm32"))]
impl DynamicResolution {
    fn new(enabled: bool) -> Self {
        Self {
            enabled,
            scale: 1.0,
            smoothed_gpu_nanos: 0.0,
            smoothed_frame_nanos: 0.0,
            last_gpu_nanos: None,
            gpu_samples: false,
            have_gpu: false,
            have_frame: false,
            cooldown: 0.0,
            headroom: 0.0,
            probe: None,
            ineffective_for: 0.0,
        }
    }

    /// Returns the scale that replaces the current one, or `None` when it stays.
    fn observe(&mut self, gpu: Option<Duration>, budget: Duration, dt: Duration) -> Option<f32> {
        if !self.enabled || budget.is_zero() {
            return None;
        }
        let dt_secs = dt.as_secs_f32();
        if !dt_secs.is_finite() || dt_secs > DYNAMIC_MAX_SAMPLE_SECS {
            return None;
        }
        self.cooldown = (self.cooldown - dt_secs).max(0.0);
        self.ineffective_for = (self.ineffective_for - dt_secs).max(0.0);
        let budget_nanos = budget.as_secs_f32() * 1_000_000_000.0;
        let target = budget_nanos * DYNAMIC_BUDGET_FRACTION;
        let frame_sample = dt_secs * 1_000_000_000.0;
        if self.have_frame {
            self.smoothed_frame_nanos += (frame_sample - self.smoothed_frame_nanos) * 0.2;
        } else {
            self.smoothed_frame_nanos = frame_sample;
            self.have_frame = true;
        }
        let use_gpu = gpu.is_some();
        match gpu {
            Some(gpu) => {
                let nanos = u64::try_from(gpu.as_nanos()).unwrap_or(u64::MAX);
                if self.last_gpu_nanos != Some(nanos) || !self.gpu_samples {
                    self.last_gpu_nanos = Some(nanos);
                    let sample = nanos as f32;
                    if self.gpu_samples && self.have_gpu {
                        self.smoothed_gpu_nanos += (sample - self.smoothed_gpu_nanos) * 0.3;
                    } else {
                        self.smoothed_gpu_nanos = sample;
                    }
                    self.gpu_samples = true;
                    self.have_gpu = true;
                }
            }
            None => {
                self.gpu_samples = false;
                self.last_gpu_nanos = None;
                self.have_gpu = false;
                self.smoothed_gpu_nanos = 0.0;
            }
        }
        // A drop is trusted only when the achieved frame interval improves. When the GPU
        // finishes earlier but the same interval remains, resolution was not the limiter.
        if let Some(mut probe) = self.probe.take() {
            probe.elapsed += dt_secs;
            if probe.elapsed < DYNAMIC_PROBE_SECONDS {
                self.probe = Some(probe);
                return None;
            }
            if self.have_frame
                && self.smoothed_frame_nanos
                    > probe.baseline_frame_nanos * DYNAMIC_PROBE_IMPROVEMENT
            {
                self.ineffective_for = DYNAMIC_INEFFECTIVE_HOLD;
                self.cooldown = 0.0;
                self.headroom = 0.0;
                if self.scale < probe.before {
                    self.scale = probe.before;
                    return Some(self.scale);
                }
            }
        }
        if use_gpu && !self.have_gpu {
            return None;
        }
        let frame_missed =
            self.have_frame && self.smoothed_frame_nanos > budget_nanos * DYNAMIC_MISSED_REFRESH;
        let gpu_within_frame = self.have_gpu
            && self.have_frame
            && self.smoothed_gpu_nanos < self.smoothed_frame_nanos * DYNAMIC_GPU_FRAME_SHARE;
        let over_limit = if self.have_gpu {
            self.smoothed_gpu_nanos > target && (!gpu_within_frame || !frame_missed)
        } else {
            frame_missed
        };
        if over_limit
            && self.ineffective_for <= 0.0
            && self.cooldown <= 0.0
            && self.scale > MIN_DYNAMIC_SCALE
        {
            let ratio = if self.have_gpu {
                (self.smoothed_gpu_nanos / target).max(1.0)
            } else {
                (self.smoothed_frame_nanos / budget_nanos).max(1.0)
            };
            let proposed = (self.scale / ratio.sqrt()).clamp(MIN_DYNAMIC_SCALE, 1.0);
            let stepped = proposed.clamp(self.scale - 0.25, self.scale - 0.02);
            let next = ((stepped * 100.0).round() / 100.0).clamp(MIN_DYNAMIC_SCALE, 1.0);
            if next < self.scale {
                self.probe = Some(ScaleProbe {
                    before: self.scale,
                    baseline_frame_nanos: self.smoothed_frame_nanos.max(1.0),
                    elapsed: 0.0,
                });
                self.scale = next;
                self.cooldown = DYNAMIC_DROP_INTERVAL;
                self.headroom = 0.0;
                return Some(self.scale);
            }
        }
        let has_headroom = if self.have_gpu {
            self.smoothed_gpu_nanos < target * (DYNAMIC_HEADROOM_FRACTION / DYNAMIC_BUDGET_FRACTION)
                || self.have_frame
                    && self.smoothed_gpu_nanos < self.smoothed_frame_nanos * DYNAMIC_GPU_FRAME_SHARE
        } else {
            self.smoothed_frame_nanos < budget_nanos * DYNAMIC_LOOSE_FRACTION
        };
        if has_headroom && self.scale < 1.0 {
            self.headroom += dt_secs;
            // A CPU-bound frame that lowers resolution without helping gets its pixels back
            // quickly instead of staying blurry for the GPU's sake.
            let wasted = frame_missed && gpu_within_frame;
            let hold = if wasted { 0.5 } else { DYNAMIC_HEADROOM_HOLD };
            let step = if wasted { 0.1 } else { 0.05 };
            if self.headroom >= hold && self.cooldown <= 0.0 {
                let next = ((self.scale + step) * 100.0).round().min(100.0) / 100.0;
                if next > self.scale {
                    self.scale = next;
                    self.cooldown = DYNAMIC_RAISE_INTERVAL;
                    self.headroom = 0.0;
                    return Some(self.scale);
                }
            }
        } else {
            self.headroom = 0.0;
        }
        None
    }

    /// Returns native scale when the controller stops being applicable, restoring it once.
    fn reset(&mut self) -> Option<f32> {
        self.smoothed_gpu_nanos = 0.0;
        self.smoothed_frame_nanos = 0.0;
        self.last_gpu_nanos = None;
        self.gpu_samples = false;
        self.have_gpu = false;
        self.have_frame = false;
        self.cooldown = 0.0;
        self.headroom = 0.0;
        self.probe = None;
        self.ineffective_for = 0.0;
        (self.scale != 1.0).then(|| {
            self.scale = 1.0;
            1.0
        })
    }
}

/// Resolves the saved setting during extraction while retaining a diagnostic override.
pub(super) fn install(app: &mut App) {
    let scale = parse_scale(std::env::var("CINNABAR_RENDER_SCALE").ok().as_deref());
    app.init_resource::<DynamicRenderScale>();
    #[cfg(not(target_arch = "wasm32"))]
    {
        let mobile = cfg!(any(target_os = "android", target_os = "ios"));
        let enabled = parse_flag(std::env::var("CINNABAR_DYNAMIC_RESOLUTION").ok().as_deref())
            .unwrap_or(mobile)
            && scale.is_none();
        app.insert_resource(DynamicResolution::new(enabled))
            .add_systems(PostUpdate, update_dynamic_resolution);
    }
    let Some(render_app) = app.get_sub_app_mut(RenderApp) else {
        return;
    };
    render_app
        .insert_resource(RenderScaleOverride(scale))
        .add_systems(ExtractSchedule, extract_scale_requests)
        .add_systems(
            Render,
            scale_extracted_camera
                .in_set(RenderSystems::CreateViews)
                .in_set(render::RenderScaleSystems)
                .before(sort_cameras),
        );
}

/// Parses an explicit boolean environment override; invalid values keep the platform default.
#[cfg(not(target_arch = "wasm32"))]
fn parse_flag(value: Option<&str>) -> Option<bool> {
    match value?.trim().to_ascii_lowercase().as_str() {
        "1" | "true" | "yes" | "on" => Some(true),
        "0" | "false" | "no" | "off" => Some(false),
        _ => None,
    }
}

/// Drops the world resolution while the GPU exceeds its share of the display interval, and
/// raises it back while there is clear headroom. Menus and a manual resolution keep their size.
#[cfg(not(target_arch = "wasm32"))]
#[allow(clippy::too_many_arguments)]
fn update_dynamic_resolution(
    time: Option<Res<Time<Real>>>,
    settings: Option<Res<RuntimeSettings>>,
    player: Option<Res<PlayerRuntime>>,
    profiler: Option<Res<RuntimeStageProfiler>>,
    display: Option<Res<DisplayRefresh>>,
    pacing: Option<Res<FramePacing>>,
    mut state: ResMut<DynamicResolution>,
    mut published: ResMut<DynamicRenderScale>,
) {
    if !state.enabled {
        return;
    }
    let Some(time) = time else {
        return;
    };
    let configured = settings.as_ref().map_or(100, |settings| {
        settings.user_settings_update().1.video.render_scale_percent
    });
    // Menus and a manual resolution keep their size; only an in-world native view adapts.
    let in_world = player
        .as_ref()
        .is_some_and(|player| player.inventory.local_runtime_id().is_some());
    if configured < 100 || !in_world {
        if let Some(scale) = state.reset()
            && published.0 != scale
        {
            published.0 = scale;
        }
        return;
    }
    let interval = profiler
        .as_ref()
        .map(|profiler| profiler.frame_interval())
        .filter(|interval| !interval.is_zero())
        .or_else(|| {
            display
                .as_ref()
                .and_then(|display| display.0.refresh)
                .map(|rate| Duration::from_nanos(rate.period_nanos()))
        })
        .or_else(|| {
            pacing
                .as_ref()
                .and_then(|pacing| pacing.rate)
                .map(|rate| Duration::from_nanos(rate.period_nanos()))
        })
        .unwrap_or(Duration::from_secs_f32(DEFAULT_FRAME_SECS));
    let gpu = profiler
        .as_ref()
        .and_then(|profiler| profiler.latest_gpu_frame_time());
    if let Some(scale) = state.observe(gpu, interval, time.delta())
        && published.0 != scale
    {
        info!(
            target: "render_scale",
            scale,
            budget_ms = interval.as_secs_f64() * 1_000.0,
            "adaptive render resolution"
        );
        published.0 = scale;
    }
}

/// Invalid overrides retain the saved setting instead of creating empty or oversized attachments.
fn parse_scale(value: Option<&str>) -> Option<f32> {
    value
        .and_then(|value| value.parse::<f32>().ok())
        .filter(|value| value.is_finite() && (MIN_RENDER_SCALE..=1.0).contains(value))
}

/// Bounds rounding at small window sizes while keeping every attachment nonempty.
fn scaled_size(size: UVec2, scale: f32) -> UVec2 {
    (size.as_vec2() * scale).round().as_uvec2().max(UVec2::ONE)
}

/// Defers requests alongside camera extraction, before render-world camera creation completes.
#[allow(clippy::too_many_arguments)]
fn extract_scale_requests(
    mut commands: Commands,
    scale: Res<RenderScaleOverride>,
    settings: Extract<Option<Res<RuntimeSettings>>>,
    player: Extract<Option<Res<PlayerRuntime>>>,
    dynamic: Extract<Option<Res<DynamicRenderScale>>>,
    owners: Extract<Query<RenderEntity, With<FlyCamera>>>,
    previous: Query<(Entity, &RenderScaleRequest)>,
    filter: Option<Res<render::RenderScaleSharpen>>,
    upscale: Option<Res<render::RenderScaleUpscale>>,
) {
    let configured = scale.0.unwrap_or_else(|| {
        settings.as_ref().map_or(1.0, |settings| {
            f32::from(settings.user_settings_update().1.video.render_scale_percent) / 100.0
        })
    });
    let adaptive = dynamic
        .as_ref()
        .map_or(1.0, |dynamic| dynamic.0)
        .clamp(MIN_RENDER_SCALE, 1.0);
    let using_dynamic = scale.0.is_none() && adaptive < configured;
    let scale = if using_dynamic { adaptive } else { configured };
    let sharpen = settings
        .as_ref()
        .map_or(ui::DEFAULT_RENDER_SCALE_SHARPEN, |settings| {
            settings.user_settings_update().1.video.render_scale_sharpen
        })
        && !using_dynamic;
    let sharpen = sharpen.then_some(ui::FSR_SHARPNESS_STOPS);
    if filter.as_ref().map(|filter| filter.0) != Some(sharpen) {
        commands.insert_resource(render::RenderScaleSharpen(sharpen));
    }
    let upscale_filter = if using_dynamic {
        render::RenderScaleUpscale::Bilinear
    } else {
        render::RenderScaleUpscale::Fsr
    };
    if upscale.as_deref().copied() != Some(upscale_filter) {
        commands.insert_resource(upscale_filter);
    }
    // StartGame identity survives the between-frame world-stream handoff and clears on leave.
    let in_world = player
        .as_ref()
        .is_some_and(|player| player.inventory.local_runtime_id().is_some());
    let scale = if in_world && (MIN_RENDER_SCALE..=1.0).contains(&scale) {
        scale
    } else {
        1.0
    };
    for (entity, _) in &previous {
        if scale == 1.0 || !owners.iter().any(|owner| owner == entity) {
            commands
                .entity(entity)
                .remove::<(RenderScaleRequest, render::RenderScaleOutput)>();
        }
    }
    for owner in &owners {
        if scale < 1.0
            && !previous
                .get(owner)
                .is_ok_and(|(_, request)| request.0 == scale)
        {
            commands.entity(owner).insert(RenderScaleRequest(scale));
        }
    }
}

/// Changes only the extracted view before Bevy allocates its color and depth attachments.
fn scale_extracted_camera(
    mut commands: Commands,
    owners: Query<(Entity, &RenderScaleRequest)>,
    mut views: Query<(
        Entity,
        &mut ExtractedCamera,
        &mut ExtractedView,
        Has<MainPassResolutionOverride>,
    )>,
    outputs: Query<&render::RenderScaleOutput>,
) {
    for (owner, scale) in &owners {
        let Ok((_, camera, view, overridden)) = views.get(owner) else {
            continue;
        };
        let target = camera.target.clone();
        let compatible = target.is_some()
            && !overridden
            && camera.viewport.is_none()
            && matches!(
                camera.output_mode,
                CameraOutputMode::Write {
                    blend_state: None,
                    ..
                }
            )
            && view.viewport.xy() == UVec2::ZERO
            && camera.physical_target_size == camera.physical_viewport_size
            && camera.physical_target_size == Some(view.viewport.zw());
        let unique = views
            .iter()
            .filter(|(_, camera, _, _)| camera.target == target)
            .count()
            == 1;
        let (_, mut camera, mut view, _) = views.get_mut(owner).expect("extracted owner exists");
        if scale.0 == 1.0 || !compatible || !unique {
            if outputs.contains(owner) {
                commands.entity(owner).remove::<render::RenderScaleOutput>();
            }
            continue;
        }
        let output = camera.physical_target_size.expect("compatible target size");
        if output.min_element() == 0 {
            continue;
        }
        let size = scaled_size(output, scale.0);
        camera.physical_target_size = Some(size);
        camera.physical_viewport_size = Some(size);
        view.viewport = UVec4::new(0, 0, size.x, size.y);
        if !outputs.get(owner).is_ok_and(|current| current.0 == output) {
            commands
                .entity(owner)
                .insert(render::RenderScaleOutput(output));
            info!(target: "render_scale", output_width = output.x, output_height = output.y,
                render_width = size.x, render_height = size.y, "using reduced render resolution");
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use bevy::{
        camera::{ClearColorConfig, MsaaWriteback, NormalizedRenderTarget},
        ecs::schedule::ScheduleLabel,
        render::{
            MainWorld,
            render_resource::TextureFormat,
            view::{ColorGrading, RetainedViewEntity},
        },
    };

    /// Builds a native camera/view pair without changing its projection.
    fn camera(size: UVec2) -> (ExtractedCamera, ExtractedView) {
        (
            ExtractedCamera {
                target: Some(NormalizedRenderTarget::None {
                    width: size.x,
                    height: size.y,
                }),
                physical_viewport_size: Some(size),
                physical_target_size: Some(size),
                viewport: None,
                schedule: bevy::core_pipeline::Core3d.intern(),
                order: 0,
                output_mode: CameraOutputMode::default(),
                msaa_writeback: MsaaWriteback::default(),
                clear_color: ClearColorConfig::Default,
                sorted_camera_index_for_target: 0,
                exposure: 1.0,
                hdr: false,
            },
            ExtractedView {
                retained_view_entity: RetainedViewEntity::new(Entity::PLACEHOLDER.into(), None, 0),
                clip_from_view: Mat4::IDENTITY,
                world_from_view: GlobalTransform::default(),
                clip_from_world: None,
                target_format: TextureFormat::Rgba8UnormSrgb,
                viewport: UVec4::new(0, 0, size.x, size.y),
                color_grading: ColorGrading::default(),
                invert_culling: false,
            },
        )
    }

    #[test]
    fn extraction_scales_only_internal_sizes_and_restores_native_after_resize() {
        let mut world = World::new();
        let output = UVec2::new(1280, 720);
        let entity = world.spawn((camera(output), RenderScaleRequest(0.5))).id();
        let mut system = IntoSystem::into_system(scale_extracted_camera);
        system.initialize(&mut world);
        system.run((), &mut world).unwrap();
        let scaled = world.get::<ExtractedCamera>(entity).unwrap();
        assert_eq!(scaled.physical_target_size, Some(UVec2::new(640, 360)));
        assert_eq!(
            scaled.target,
            camera(output).0.target,
            "output target stays native"
        );
        let view = world.get::<ExtractedView>(entity).unwrap();
        assert_eq!(view.viewport, UVec4::new(0, 0, 640, 360));
        assert_eq!(
            view.clip_from_view,
            Mat4::IDENTITY,
            "projection is unchanged"
        );
        assert_eq!(
            world.get::<render::RenderScaleOutput>(entity).unwrap().0,
            output
        );

        let resized = UVec2::new(960, 540);
        world.entity_mut(entity).insert(camera(resized));
        system.run((), &mut world).unwrap();
        assert_eq!(
            world
                .get::<ExtractedCamera>(entity)
                .unwrap()
                .physical_target_size,
            Some(UVec2::new(480, 270))
        );
        assert_eq!(
            world.get::<render::RenderScaleOutput>(entity).unwrap().0,
            resized
        );

        world.entity_mut(entity).insert(camera(resized));
        world.get_mut::<RenderScaleRequest>(entity).unwrap().0 = 1.0;
        system.run((), &mut world).unwrap();
        assert_eq!(
            world
                .get::<ExtractedCamera>(entity)
                .unwrap()
                .physical_target_size,
            Some(resized)
        );
        assert_eq!(
            world.get::<ExtractedView>(entity).unwrap().viewport.zw(),
            resized
        );
        assert!(world.get::<render::RenderScaleOutput>(entity).is_none());
    }

    #[test]
    fn extraction_preserves_partial_and_shared_outputs_and_scales_hdr() {
        for mode in 0..3 {
            let mut world = World::new();
            let output = UVec2::new(1280, 720);
            let mut components = camera(output);
            match mode {
                0 => components.0.hdr = true,
                1 => {
                    components.0.viewport = Some(bevy::camera::Viewport {
                        physical_size: output / 2,
                        ..default()
                    })
                }
                _ => {
                    world.spawn(camera(output));
                }
            }
            let entity = world.spawn((components, RenderScaleRequest(0.5))).id();
            let mut system = IntoSystem::into_system(scale_extracted_camera);
            system.initialize(&mut world);
            system.run((), &mut world).unwrap();
            assert_eq!(
                world
                    .get::<ExtractedCamera>(entity)
                    .unwrap()
                    .physical_target_size,
                Some(if mode == 0 { output / 2 } else { output })
            );
            assert_eq!(
                world.get::<render::RenderScaleOutput>(entity).is_none(),
                mode != 0
            );
        }
    }

    #[test]
    fn native_extraction_stays_empty_and_losing_the_owner_clears_scaled_policy() {
        let mut world = World::new();
        let entity = world.spawn_empty().id();
        let mut main = MainWorld::default();
        let owner = main
            .spawn((FlyCamera::default(), RenderEntity::from(entity)))
            .id();
        let mut player = PlayerRuntime(player_state::PlayerState::new(1));
        player.inventory.publish_local_runtime_id(1, 42).unwrap();
        main.insert_resource(player);
        world.insert_resource(main);
        world.insert_resource(RenderScaleOverride(Some(1.0)));
        let mut system = IntoSystem::into_system(extract_scale_requests);
        system.initialize(&mut world);
        system.run((), &mut world).unwrap();
        assert_eq!(
            world.resource::<render::RenderScaleSharpen>().0,
            Some(ui::FSR_SHARPNESS_STOPS),
        );

        assert!(world.get::<RenderScaleRequest>(entity).is_none());
        assert!(world.get::<render::RenderScaleOutput>(entity).is_none());

        world.resource_mut::<RenderScaleOverride>().0 = Some(0.5);
        system.run((), &mut world).unwrap();
        assert_eq!(world.get::<RenderScaleRequest>(entity).unwrap().0, 0.5);
        world
            .entity_mut(entity)
            .insert(render::RenderScaleOutput(UVec2::new(1280, 720)));
        world
            .resource_mut::<MainWorld>()
            .entity_mut(owner)
            .remove::<FlyCamera>();
        system.run((), &mut world).unwrap();
        assert!(world.get::<RenderScaleRequest>(entity).is_none());
        assert!(world.get::<render::RenderScaleOutput>(entity).is_none());
    }

    #[test]
    fn scaling_requires_start_game_identity_and_clears_on_session_retirement() {
        let mut world = World::new();
        let entity = world.spawn_empty().id();
        let mut main = MainWorld::default();
        main.spawn((FlyCamera::default(), RenderEntity::from(entity)));
        world.insert_resource(main);
        world.insert_resource(RenderScaleOverride(Some(0.5)));
        let mut system = IntoSystem::into_system(extract_scale_requests);
        system.initialize(&mut world);
        system.run((), &mut world).unwrap();
        assert!(world.get::<RenderScaleRequest>(entity).is_none());

        world
            .resource_mut::<MainWorld>()
            .insert_resource(PlayerRuntime(player_state::PlayerState::new(1)));
        system.run((), &mut world).unwrap();
        assert!(world.get::<RenderScaleRequest>(entity).is_none());

        world
            .resource_mut::<MainWorld>()
            .resource_mut::<PlayerRuntime>()
            .inventory
            .publish_local_runtime_id(1, 42)
            .unwrap();
        // Extraction needs no borrowed world stream while its worker owns it.
        for _ in 0..2 {
            system.run((), &mut world).unwrap();
            assert_eq!(world.get::<RenderScaleRequest>(entity).unwrap().0, 0.5);
        }
        world
            .entity_mut(entity)
            .insert(render::RenderScaleOutput(UVec2::new(1280, 720)));
        world
            .resource_mut::<MainWorld>()
            .resource_mut::<PlayerRuntime>()
            .begin_session(2);
        system.run((), &mut world).unwrap();
        assert!(world.get::<RenderScaleRequest>(entity).is_none());
        assert!(world.get::<render::RenderScaleOutput>(entity).is_none());
    }

    #[test]
    fn scale_is_explicit_bounded_and_native_by_default() {
        assert_eq!(parse_scale(Some("0.1")), Some(0.1));
        assert_eq!(parse_scale(Some("0.37")), Some(0.37));
        assert_eq!(parse_scale(Some("0.5")), Some(0.5));
        assert_eq!(parse_scale(Some("0.75")), Some(0.75));
        assert_eq!(parse_scale(Some("1")), Some(1.0));
        for value in [
            None,
            Some("0"),
            Some("0.09"),
            Some("-0.5"),
            Some("2"),
            Some("NaN"),
            Some("inf"),
            Some("invalid"),
        ] {
            assert_eq!(parse_scale(value), None);
        }
    }

    #[test]
    fn resize_uses_fresh_output_dimensions_and_keeps_a_nonempty_frame() {
        assert_eq!(
            scaled_size(UVec2::new(1280, 720), 0.5),
            UVec2::new(640, 360)
        );
        assert_eq!(scaled_size(UVec2::new(961, 541), 0.5), UVec2::new(481, 271));
        assert_eq!(scaled_size(UVec2::ONE, 0.1), UVec2::ONE);
        assert_eq!(scaled_size(UVec2::new(961, 541), 0.1), UVec2::new(96, 54));
    }

    const FRAME_BUDGET: Duration = Duration::from_micros(11_000);
    const FRAME: Duration = Duration::from_micros(16_000);

    #[test]
    fn dynamic_scale_drops_when_gpu_exceeds_the_budget() {
        let mut controller = DynamicResolution::new(true);
        let dropped = controller
            .observe(Some(Duration::from_micros(19_000)), FRAME_BUDGET, FRAME)
            .expect("a GPU frame above the budget lowers the scale");
        assert!((MIN_DYNAMIC_SCALE..0.8).contains(&dropped), "{dropped}");
        assert!(
            controller.probe.is_some(),
            "a drop waits for the frame interval to prove it helped"
        );
        assert_eq!(
            controller.observe(Some(Duration::from_micros(9_000)), FRAME_BUDGET, FRAME),
            None,
            "the probe holds further changes until the interval is known"
        );
        let mut low = DynamicResolution::new(true);
        low.have_frame = true;
        low.smoothed_frame_nanos = 100_000_000.0;
        low.scale = MIN_DYNAMIC_SCALE + 0.02;
        let clamped = low.observe(
            Some(Duration::from_micros(500_000)),
            FRAME_BUDGET,
            Duration::from_micros(60_000),
        );
        assert_eq!(clamped, Some(MIN_DYNAMIC_SCALE));
    }

    #[test]
    fn dynamic_scale_holds_when_the_gpu_fits() {
        let mut controller = DynamicResolution::new(true);
        for _ in 0..30 {
            assert_eq!(
                controller.observe(Some(Duration::from_micros(8_000)), FRAME_BUDGET, FRAME),
                None
            );
        }
        assert_eq!(controller.scale, 1.0);
    }

    #[test]
    fn dynamic_scale_rises_only_after_sustained_headroom() {
        let mut controller = DynamicResolution::new(true);
        let dropped = controller
            .observe(Some(Duration::from_micros(19_000)), FRAME_BUDGET, FRAME)
            .unwrap();
        let mut rose = None;
        for frame in 0..900u64 {
            let gpu = Duration::from_nanos(4_000_000 + frame * 1_000);
            if let Some(scale) = controller.observe(Some(gpu), FRAME_BUDGET, FRAME_BUDGET) {
                rose = Some((frame, scale));
                break;
            }
        }
        let (frame, scale) = rose.expect("sustained headroom raises the scale");
        assert!(scale > dropped && scale <= 1.0);
        assert!(
            frame > 60,
            "the scale did not rise before a second of headroom"
        );
    }

    #[test]
    fn dynamic_scale_restores_a_drop_that_does_not_improve_the_frame() {
        let mut controller = DynamicResolution::new(true);
        let slow = Duration::from_micros(24_000);
        let dropped = controller
            .observe(Some(Duration::from_micros(19_000)), FRAME_BUDGET, slow)
            .expect("a GPU frame above the budget lowers the scale");
        assert!(dropped < 1.0);
        let mut restored = None;
        for frame in 0..200u64 {
            // The GPU gets cheaper, but a CPU-bound frame interval stays at 24 ms.
            let gpu = Duration::from_micros(8_000) + Duration::from_nanos(frame * 1_000);
            if let Some(scale) = controller.observe(Some(gpu), FRAME_BUDGET, slow) {
                restored = Some(scale);
                break;
            }
        }
        assert_eq!(restored, Some(1.0), "an unhelpful drop returns the pixels");
        assert!(
            controller.ineffective_for > 0.0,
            "the controller pauses further drops after a wasted change"
        );
        assert_eq!(
            controller.observe(Some(Duration::from_micros(40_000)), FRAME_BUDGET, slow),
            None,
            "no drop is attempted during the ineffective hold"
        );
        assert_eq!(controller.scale, 1.0);
    }

    #[test]
    fn dynamic_scale_keeps_a_drop_that_improves_the_frame() {
        let mut controller = DynamicResolution::new(true);
        let dropped = controller
            .observe(
                Some(Duration::from_micros(19_000)),
                FRAME_BUDGET,
                Duration::from_micros(33_000),
            )
            .unwrap();
        for frame in 0..200u64 {
            let gpu = Duration::from_micros(8_000) + Duration::from_nanos(frame * 1_000);
            controller.observe(Some(gpu), FRAME_BUDGET, Duration::from_micros(22_000));
            if controller.probe.is_none() {
                break;
            }
        }
        assert!(
            controller.probe.is_none(),
            "the probe completed within the improved interval"
        );
        assert_eq!(
            controller.scale, dropped,
            "a drop that shortens the frame interval stays"
        );
    }

    #[test]
    fn dynamic_scale_without_gpu_timestamps_ignores_vsync_interval() {
        let mut controller = DynamicResolution::new(true);
        for _ in 0..60 {
            assert_eq!(controller.observe(None, FRAME_BUDGET, FRAME_BUDGET), None);
        }
        assert_eq!(controller.scale, 1.0);
        let mut dropped = false;
        for _ in 0..60 {
            if controller
                .observe(None, FRAME_BUDGET, Duration::from_micros(20_000))
                .is_some()
            {
                dropped = true;
                break;
            }
        }
        assert!(dropped, "missed refresh intervals lower the scale");
    }

    #[test]
    fn dynamic_scale_resets_and_honours_its_switch() {
        let mut controller = DynamicResolution::new(true);
        controller
            .observe(Some(Duration::from_micros(19_000)), FRAME_BUDGET, FRAME)
            .unwrap();
        assert_eq!(controller.reset(), Some(1.0));
        assert_eq!(controller.reset(), None);
        let mut off = DynamicResolution::new(false);
        assert_eq!(
            off.observe(Some(Duration::from_micros(19_000)), FRAME_BUDGET, FRAME),
            None
        );
        assert_eq!(off.scale, 1.0);
    }

    #[test]
    fn boolean_override_accepts_common_spellings() {
        for value in ["1", "true", "TRUE", "yes", "on"] {
            assert_eq!(parse_flag(Some(value)), Some(true));
        }
        for value in ["0", "false", "No", "off"] {
            assert_eq!(parse_flag(Some(value)), Some(false));
        }
        for value in ["", "maybe"] {
            assert_eq!(parse_flag(Some(value)), None);
        }
        assert_eq!(parse_flag(None), None);
    }
}
