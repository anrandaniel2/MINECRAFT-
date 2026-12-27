use super::*;

type EntityShadowQuery = (
    &'static ExtractedCamera,
    &'static ViewTarget,
    &'static SceneTarget,
    &'static ViewDepthStencilTexture,
    &'static ViewUniformOffset,
    &'static EntityShadowView,
);

/// The scissor covering every drawn disc, intersected with the attachment.
fn coverage(scene: &SceneTarget, state: &EntityShadowView) -> Option<render_model::UiScissor> {
    let [x0, y0, x1, y1] = state.rect?;
    crate::render_bounds::scissor(
        render_model::UiScissor::new(x0, y0, x1.saturating_sub(x0), y1.saturating_sub(y0)),
        crate::render_bounds::extent(scene.color_view(true)),
    )
}

/// Whether this view multiplies any disc into the frame.
pub(crate) fn draws(world: &World, scene: &SceneTarget, state: &EntityShadowView) -> bool {
    state.bind_group.is_some()
        && coverage(scene, state).is_some()
        && world
            .get_resource::<EntityShadowGpu>()
            .is_some_and(|gpu| gpu.count != 0)
        && !world
            .get_resource::<render_scene::PanoramaScene>()
            .is_some_and(|panorama| !panorama.game_visible())
}

/// Multiplies the visible ground under every caster into an open world pass, scissored to the
/// rectangle the discs cover.
pub(crate) fn draw_into<'a>(
    world: &'a World,
    scene: &SceneTarget,
    offset: &ViewUniformOffset,
    state: &'a EntityShadowView,
    pass: &mut TrackedRenderPass<'a>,
) -> bool {
    let (Some(rect), Some(gpu), Some((_, bind_group)), Some(pipeline)) = (
        coverage(scene, state),
        world.get_resource::<EntityShadowGpu>(),
        state.bind_group.as_ref(),
        world
            .get_resource::<PipelineCache>()
            .and_then(|cache| cache.get_render_pipeline(state.pipeline)),
    ) else {
        return false;
    };
    pass.set_scissor_rect(rect.x, rect.y, rect.width, rect.height);
    pass.set_render_pipeline(pipeline);
    pass.set_bind_group(0, bind_group, &[offset.offset]);
    pass.set_vertex_buffer(0, gpu.mesh.slice(..));
    pass.draw(0..SHADOW_QUAD_VERTICES as u32, 0..gpu.count);
    true
}

/// Multiplies the visible ground under every caster by the frame's shadow colour.
pub(crate) fn entity_shadows(
    world: &World,
    query: bevy::render::renderer::ViewQuery<EntityShadowQuery>,
    mut context: RenderContext,
) -> bevy::ecs::error::Result {
    let (camera, target, scene, depth, offset, state) = query.into_inner();
    let context = &mut context;
    if !draws(world, scene, state) {
        return Ok(());
    }
    let extent = crate::render_bounds::extent(scene.color_view(true));
    let viewport = camera
        .viewport
        .as_ref()
        .map(|viewport| crate::render_bounds::viewport(viewport, extent));
    if matches!(viewport, Some(None)) {
        return Ok(());
    }
    let mut pass = context.begin_tracked_render_pass(RenderPassDescriptor {
        label: Some("entity shadows"),
        color_attachments: &[Some(scene.color_attachment(target, true))],
        // The discs are ground decals: kept where they lie on the ground, hidden behind it.
        depth_stencil_attachment: Some(depth.get_attachment(StoreOp::Store)),
        timestamp_writes: crate::gpu_timing::render_pass_timestamps(
            world,
            render_scene::RuntimeStage::GpuShadows,
        ),
        occlusion_query_set: None,
        multiview_mask: None,
    });
    if let Some(Some(viewport)) = viewport {
        pass.set_camera_viewport(&viewport);
    }
    draw_into(world, scene, offset, state, &mut pass);
    Ok(())
}
