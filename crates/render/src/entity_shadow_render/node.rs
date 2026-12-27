use super::*;

type EntityShadowQuery = (
    &'static ExtractedCamera,
    &'static ViewTarget,
    &'static SceneTarget,
    &'static ViewDepthStencilTexture,
    &'static ViewUniformOffset,
    &'static EntityShadowView,
);

/// Multiplies the visible ground under every caster by the frame's shadow colour.
pub(crate) fn entity_shadows(
    world: &World,
    query: bevy::render::renderer::ViewQuery<EntityShadowQuery>,
    mut context: RenderContext,
) -> bevy::ecs::error::Result {
    let (camera, target, scene, depth, offset, state) = query.into_inner();
    let context = &mut context;
    let gpu = world.resource::<EntityShadowGpu>();
    let (Some([x0, y0, x1, y1]), Some((_, bind_group)), Some(pipeline)) = (
        state.rect,
        state.bind_group.as_ref(),
        world
            .resource::<PipelineCache>()
            .get_render_pipeline(state.pipeline),
    ) else {
        return Ok(());
    };
    if gpu.count == 0
        || world
            .get_resource::<render_scene::PanoramaScene>()
            .is_some_and(|panorama| !panorama.game_visible())
    {
        return Ok(());
    }
    let extent = crate::render_bounds::extent(scene.color_view(true));
    let Some(rect) = crate::render_bounds::scissor(
        render_model::UiScissor::new(x0, y0, x1.saturating_sub(x0), y1.saturating_sub(y0)),
        extent,
    ) else {
        return Ok(());
    };
    let colour = scene.color_attachment(target, true);
    let mut pass = context.begin_tracked_render_pass(RenderPassDescriptor {
        label: Some("entity shadows"),
        color_attachments: &[Some(colour)],
        // The discs are ground decals: kept where they lie on the ground, hidden behind it.
        depth_stencil_attachment: Some(depth.get_attachment(StoreOp::Store)),
        timestamp_writes: crate::gpu_timing::render_pass_timestamps(
            world,
            render_scene::RuntimeStage::GpuShadows,
        ),
        occlusion_query_set: None,
        multiview_mask: None,
    });
    if let Some(viewport) = camera.viewport.as_ref() {
        let Some(viewport) = crate::render_bounds::viewport(viewport, extent) else {
            return Ok(());
        };
        pass.set_camera_viewport(&viewport);
    }
    pass.set_scissor_rect(rect.x, rect.y, rect.width, rect.height);
    pass.set_render_pipeline(pipeline);
    pass.set_bind_group(0, bind_group, &[offset.offset]);
    pass.set_vertex_buffer(0, gpu.mesh.slice(..));
    pass.draw(0..SHADOW_QUAD_VERTICES as u32, 0..gpu.count);

    Ok(())
}
