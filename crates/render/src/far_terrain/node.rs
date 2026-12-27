use bevy::{
    prelude::World,
    render::{
        camera::ExtractedCamera,
        render_phase::TrackedRenderPass,
        render_resource::{PipelineCache, RenderPassDescriptor, StoreOp},
        renderer::RenderContext,
        view::{ViewDepthStencilTexture, ViewTarget, ViewUniformOffset},
    },
};

use super::gpu::FarTerrainView;
use crate::scene_target::SceneTarget;

type FarTerrainQuery = (
    &'static ExtractedCamera,
    &'static ViewTarget,
    &'static SceneTarget,
    &'static ViewDepthStencilTexture,
    &'static ViewUniformOffset,
    &'static FarTerrainView,
);

/// Whether this view draws far tiles into its own pass this frame.
///
/// A view without the bind group, a compiled pipeline or the lightmap has nothing to encode, so
/// the pass stays closed instead of opening an empty one.
pub(crate) fn draws(world: &World, state: &FarTerrainView) -> bool {
    !state.visible.is_empty()
        && state.bind_group.is_some()
        && world
            .get_resource::<PipelineCache>()
            .is_some_and(|cache| cache.get_render_pipeline(state.pipeline).is_some())
        && world.get_resource::<crate::lighting::LightmapGpu>().is_some()
        && !world
            .get_resource::<render_scene::PanoramaScene>()
            .is_some_and(|panorama| !panorama.game_visible())
}

/// Binds the far terrain pipeline, view uniforms and lightmap, then issues one instanced draw per
/// visible tile into an open world pass.
pub(crate) fn draw_into<'a>(
    world: &'a World,
    offset: &ViewUniformOffset,
    state: &'a FarTerrainView,
    pass: &mut TrackedRenderPass<'a>,
) -> bool {
    let (Some((_, bind_group)), Some(pipeline), Some(lightmap)) = (
        state.bind_group.as_ref(),
        world
            .get_resource::<PipelineCache>()
            .and_then(|cache| cache.get_render_pipeline(state.pipeline)),
        world.get_resource::<crate::lighting::LightmapGpu>(),
    ) else {
        return false;
    };
    pass.set_render_pipeline(pipeline);
    pass.set_bind_group(0, bind_group, &[offset.offset]);
    pass.set_bind_group(1, &lightmap.bind_group, &[]);
    for draw in &state.visible {
        pass.draw(
            draw.quads.start * 6..draw.quads.end * 6,
            draw.slot..draw.slot + 1,
        );
    }
    true
}

/// One instanced draw per visible tile; no pass at all when nothing is visible.
pub(super) fn far_terrain(
    world: &World,
    query: bevy::render::renderer::ViewQuery<FarTerrainQuery>,
    mut context: RenderContext,
) -> bevy::ecs::error::Result {
    let view_entity = query.entity();
    let (camera, target, scene, depth, offset, state) = query.into_inner();
    if !draws(world, state) {
        return Ok(());
    }
    // Far tiles encode their own colour when the ordinary opaque pass does, so both write the
    // raw view of the scene texture and later world passes can share the attachment.
    let gamma = crate::scene_target::opaque_gamma(
        camera.hdr,
        world
            .get::<render_scene::EnhancedRendering>(view_entity)
            .is_some(),
    );
    let extent = crate::render_bounds::extent(scene.color_view(gamma));
    let viewport = camera
        .viewport
        .as_ref()
        .map(|viewport| crate::render_bounds::viewport(viewport, extent));
    if matches!(viewport, Some(None)) {
        return Ok(());
    }
    let mut pass = context.begin_tracked_render_pass(RenderPassDescriptor {
        label: Some("far terrain"),
        color_attachments: &[Some(scene.color_attachment(target, gamma))],
        depth_stencil_attachment: Some(depth.get_attachment(StoreOp::Store)),
        timestamp_writes: crate::gpu_timing::render_pass_timestamps(
            world,
            render_scene::RuntimeStage::GpuFarTerrain,
        ),
        occlusion_query_set: None,
        multiview_mask: None,
    });
    if let Some(Some(viewport)) = viewport {
        pass.set_camera_viewport(&viewport);
    }
    draw_into(world, offset, state, &mut pass);
    Ok(())
}
