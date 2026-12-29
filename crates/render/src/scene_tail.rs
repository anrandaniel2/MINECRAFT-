//! One world pass after opaque: far tiles, ground shadows, retained block grids and, when it is a
//! single native gamma run, sorted transparency.
//!
//! Each family used to open its own pass over the same scene colour texture, so every boundary
//! stored the whole attachment and loaded it again. On a 2304x1440 target that is 13.3 MB a
//! boundary, and four boundaries separate the opaque pass from the resolve. Sharing one pass keeps
//! the draw order the separate nodes had - far terrain, shadows, retained grids, then transparency,
//! which stays last so water never darkens the decals drawn under it - while paying one load and
//! one store.
//!
//! The pass is only encoded when at least one family has something to draw, so a view with no far
//! tiles, no casters, no retained grids and no transparency costs nothing here.

use bevy::{
    camera::{MainPassResolutionOverride, Viewport},
    core_pipeline::{Core3d, Core3dSystems},
    prelude::*,
    render::{
        RenderApp,
        camera::ExtractedCamera,
        render_phase::ViewSortedRenderPhases,
        render_resource::{RenderPassDescriptor, StoreOp},
        renderer::RenderContext,
        view::{ExtractedView, ViewDepthStencilTexture, ViewTarget, ViewUniformOffset},
    },
};
use std::{
    collections::HashSet,
    sync::{Mutex, PoisonError},
};

use crate::{
    entity_shadow_render::view::EntityShadowView, far_terrain::gpu::FarTerrainView,
    scene_target::SceneTarget,
};

/// Marks the schedule that hosts the world tail, so the families it draws keep their systems out.
#[derive(Resource)]
pub(crate) struct Installed;

/// The views whose sorted transparency the tail drew inside its own pass this frame.
#[derive(Resource, Default)]
pub(crate) struct HostedTransparency(Mutex<HashSet<Entity>>);

impl HostedTransparency {
    fn set(&self, view: Entity, hosted: bool) {
        let mut views = self.0.lock().unwrap_or_else(PoisonError::into_inner);
        if hosted {
            views.insert(view);
        } else {
            views.remove(&view);
        }
    }

    fn contains(&self, view: Entity) -> bool {
        self.0
            .lock()
            .unwrap_or_else(PoisonError::into_inner)
            .contains(&view)
    }
}

/// Records whether this frame's sorted transparency is already inside the tail pass.
fn set_hosted(world: &World, view: Entity, hosted: bool) {
    if let Some(state) = world.get_resource::<HostedTransparency>() {
        state.set(view, hosted);
    }
}

/// Whether the tail drew this view's transparency, so the sorted phase must not draw it twice.
pub(crate) fn hosted(world: &World, view: Entity) -> bool {
    world
        .get_resource::<HostedTransparency>()
        .is_some_and(|state| state.contains(view))
}

type SceneTailQuery = (
    &'static ExtractedCamera,
    &'static ExtractedView,
    &'static ViewTarget,
    &'static SceneTarget,
    &'static ViewDepthStencilTexture,
    Option<&'static MainPassResolutionOverride>,
    Option<&'static Msaa>,
    Option<&'static render_scene::EnhancedRendering>,
    Option<&'static render_scene::shaderpack::ShaderPackRendering>,
    Option<&'static bevy::anti_alias::smaa::Smaa>,
    Option<&'static ViewUniformOffset>,
    Option<&'static FarTerrainView>,
    Option<&'static EntityShadowView>,
);

/// Draws every family that shares the scene colour space into one pass, in that order.
pub(crate) fn scene_tail(
    world: &World,
    query: bevy::render::renderer::ViewQuery<SceneTailQuery>,
    mut context: RenderContext,
) -> bevy::ecs::error::Result {
    let entity = query.entity();
    // A view this node skips must not stay marked from the frame that did host its transparency.
    set_hosted(world, entity, false);
    let (camera, view, target, scene, depth, resolution, msaa, enhanced, pack, smaa, offset, far, shadow) =
        query.into_inner();
    if crate::scene_target::unavailable(world, entity)
        || !crate::shaderpack::native_pass_enabled(world, entity, false)
    {
        return Ok(());
    }
    let samples = msaa.copied().unwrap_or(Msaa::Off);
    let enhanced = enhanced.is_some();
    // The raw scene view carries the encoded colour space; HDR and Enhanced views keep their
    // linear passes and therefore their separate nodes.
    let gamma = crate::scene_target::opaque_gamma(camera.hdr, enhanced);
    // A family that still owns its own pass keeps drawing there; the tail only takes over the
    // ones whose nodes were never installed.
    let far_draws = !crate::far_terrain::node_installed(world)
        && offset.is_some()
        && far.is_some_and(|state| crate::far_terrain::node::draws(world, state));
    let shadow_draws = !crate::entity_shadow_render::node_installed(world)
        && offset.is_some()
        && shadow.is_some_and(|state| crate::entity_shadow_render::node::draws(world, scene, state));
    let blocks_draw = !crate::chunk::blocks::node_installed(world)
        && crate::chunk::blocks::drawing::contains(world, entity, None, Some(false));
    let sorted = gamma
        .then(|| {
            crate::chunk::transparent::gamma_pass::tail_run(
                world,
                entity,
                camera,
                view,
                samples,
                enhanced,
                smaa.is_some(),
                pack.is_some(),
            )
        })
        .flatten();
    if !far_draws && !shadow_draws && !blocks_draw && sorted.is_none() {
        return Ok(());
    }
    let extent = crate::render_bounds::extent(scene.color_view(gamma));
    let viewport = Viewport::from_viewport_and_override(camera.viewport.as_ref(), resolution)
        .map(|viewport| crate::render_bounds::viewport(&viewport, extent));
    let (viewport, scissor) = match viewport {
        // A camera viewport outside the attachment draws nothing at all.
        Some(None) => return Ok(()),
        Some(Some(viewport)) => {
            let scissor = render_model::UiScissor::new(
                viewport.physical_position.x,
                viewport.physical_position.y,
                viewport.physical_size.x,
                viewport.physical_size.y,
            );
            (Some(viewport), scissor)
        }
        None => (
            None,
            render_model::UiScissor::new(0, 0, extent[0], extent[1]),
        ),
    };
    // The discs blend into the encoded view, so they share this pass only when this view draws
    // encoded colour; HDR and Enhanced views take them in a second pass below.
    let shadows_share = shadow_draws && gamma;
    let mut pass = context.begin_tracked_render_pass(RenderPassDescriptor {
        label: Some("world tail: far terrain, shadows, retained grids, transparency"),
        color_attachments: &[Some(scene.color_attachment(target, gamma))],
        depth_stencil_attachment: Some(depth.get_attachment(StoreOp::Store)),
        // One pass, one row: spans sum per stage, so the tail's time reads as opaque scene cost
        // instead of appearing again under a separate transparency row.
        timestamp_writes: crate::gpu_timing::render_pass_timestamps(
            world,
            render_scene::RuntimeStage::GpuOpaque,
        ),
        occlusion_query_set: None,
        multiview_mask: None,
    });
    if let Some(viewport) = &viewport {
        pass.set_camera_viewport(viewport);
    }
    if far_draws
        && let (Some(offset), Some(state)) = (offset, far)
    {
        crate::far_terrain::node::draw_into(world, offset, state, &mut pass);
    }
    // The discs multiply the ground that is already drawn, including far tiles behind it.
    if shadows_share
        && let (Some(offset), Some(state)) = (offset, shadow)
    {
        crate::entity_shadow_render::node::draw_into(world, scene, offset, state, &mut pass);
    }
    // Retained grids keep their own shading, so they draw after the discs and cover them where
    // they stand on the ground.
    if blocks_draw {
        pass.set_scissor_rect(scissor.x, scissor.y, scissor.width, scissor.height);
        crate::chunk::blocks::drawing::encode(world, entity, None, false, Some(false), &mut pass);
    }
    // Sorted transparency stays last: water blends over the discs without darkening them.
    if let Some(range) = sorted
        && let Some(phase) = world
            .get_resource::<ViewSortedRenderPhases<bevy::core_pipeline::core_3d::Transparent3d>>()
            .and_then(|phases| phases.get(&view.retained_view_entity))
    {
        pass.set_scissor_rect(scissor.x, scissor.y, scissor.width, scissor.height);
        if let Err(error) = phase.render_range(&mut pass, world, entity, range) {
            bevy::log::error!("Error rendering sorted transparency in the world tail: {error:?}");
        }
        set_hosted(world, entity, true);
    }
    drop(pass);
    // A view whose world pass is linear still multiplies the discs through the encoded view.
    if shadow_draws
        && !gamma
        && let (Some(offset), Some(state)) = (offset, shadow)
    {
        let mut pass = context.begin_tracked_render_pass(RenderPassDescriptor {
            label: Some("world tail shadows"),
            color_attachments: &[Some(scene.color_attachment(target, true))],
            depth_stencil_attachment: Some(depth.get_attachment(StoreOp::Store)),
            timestamp_writes: crate::gpu_timing::render_pass_timestamps(
                world,
                render_scene::RuntimeStage::GpuShadows,
            ),
            occlusion_query_set: None,
            multiview_mask: None,
        });
        if let Some(viewport) = &viewport {
            pass.set_camera_viewport(viewport);
        }
        crate::entity_shadow_render::node::draw_into(world, scene, offset, state, &mut pass);
    }
    Ok(())
}

/// The boundary the tail runs in, between the opaque scene and the sorted phase.
#[derive(SystemSet, Clone, Debug, PartialEq, Eq, Hash)]
pub(crate) struct SceneTailLabel;

/// Hosts the shared pass once the families that draw into it are installed.
pub struct SceneTailRenderPlugin;

impl Plugin for SceneTailRenderPlugin {
    fn build(&self, app: &mut App) {
        let Some(render_app) = app.get_sub_app_mut(RenderApp) else {
            return;
        };
        render_app.init_resource::<HostedTransparency>();
        install_graph(render_app.world_mut());
    }
}

fn install_graph(world: &mut World) {
    if world.contains_resource::<Installed>() {
        return;
    }
    let installed = world
        .try_schedule_scope(Core3d, |_, schedule| {
            let tail = crate::gpu_timing::profiled(
                scene_tail,
                Some(render_scene::RuntimeStage::GpuOpaque),
                "SceneTail",
            )
            .in_set(SceneTailLabel)
            .after(crate::scene_target::ScenePass::Opaque)
            .after(crate::chunk::GpuCullLateLabel)
            .before(crate::scene_target::ScenePass::Transparent)
            .in_set(Core3dSystems::MainPass);
            #[cfg(feature = "enhanced")]
            let tail = tail.before(crate::enhanced::snapshot::EnhancedSnapshotLabel);
            schedule.add_systems(tail);
        })
        .is_ok();
    if installed {
        world.insert_resource(Installed);
    }
}

/// Whether the tail owns this frame's world families, so their own nodes must not draw.
pub(crate) fn installed(world: &World) -> bool {
    world.contains_resource::<Installed>()
}

#[cfg(test)]
mod tests {
    use super::*;

    fn spawn_id(world: &mut World) -> Entity {
        world.spawn_empty().id()
    }

    #[test]
    fn a_view_is_marked_only_while_the_tail_draws_its_transparency() {
        let mut world = World::new();
        let view = spawn_id(&mut world);
        world.init_resource::<HostedTransparency>();
        set_hosted(&world, view, true);
        assert!(hosted(&world, view));
        // The next frame clears the mark before deciding again, so a skipped view is not hidden.
        set_hosted(&world, view, false);
        assert!(!hosted(&world, view));
    }

    #[test]
    fn a_world_without_the_installed_tail_hosts_nothing() {
        let mut world = World::new();
        let view = spawn_id(&mut world);
        set_hosted(&world, view, true);
        assert!(!hosted(&world, view));
        assert!(!installed(&world));
    }
}
