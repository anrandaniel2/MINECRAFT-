use super::*;
use render_scene::EntityShadowScene;

/// Retains the drawn rectangle and bindings for this view's shadow coverage.
#[derive(Component)]
pub(crate) struct EntityShadowView {
    pub(super) pipeline: CachedRenderPipelineId,
    pub(super) rect: Option<[u32; 4]>,
    pub(super) bind_group: Option<(BindGroupKey, BindGroup)>,
}

#[derive(Clone, Copy, PartialEq, Eq)]
pub(super) struct BindGroupKey {
    pub(super) instances: BufferId,
    pub(super) view_uniforms: BufferId,
}

type ShadowViews<'w, 's> = Query<
    'w,
    's,
    (
        Entity,
        &'static ExtractedView,
        &'static ViewTarget,
        &'static Msaa,
        Option<&'static mut EntityShadowView>,
    ),
    With<Camera3d>,
>;

/// Keeps each view's drawn rectangle and pipeline current, and inserts one only for views whose
/// discs reach the target.
pub(crate) fn prepare_shadow_views(
    mut commands: Commands,
    scene: Res<EntityShadowScene>,
    cache: Res<PipelineCache>,
    mut gpu: ResMut<EntityShadowGpu>,
    mut views: ShadowViews,
) {
    for (entity, view, target, msaa, state) in &mut views {
        let clip_from_world = view
            .clip_from_world
            .unwrap_or_else(|| view.clip_from_view * view.world_from_view.to_matrix().inverse());
        let rect = shadow_screen_rect(clip_from_world, &scene.0.shadows, view.viewport.to_array());
        let format = target.main_texture().format().remove_srgb_suffix();
        let Some(mut state) = state else {
            if rect.is_none() {
                continue;
            }
            let pipeline = gpu.pipeline(&cache, format, msaa.samples());
            commands.entity(entity).insert(EntityShadowView {
                pipeline,
                rect,
                bind_group: None,
            });
            continue;
        };
        state.rect = rect;
        if rect.is_some() {
            state.pipeline = gpu.pipeline(&cache, format, msaa.samples());
        }
    }
}

/// Rebinds only when the uploaded buffer storage changes.
pub(crate) fn prepare_shadow_bind_groups(
    device: Res<RenderDevice>,
    cache: Res<PipelineCache>,
    gpu: Res<EntityShadowGpu>,
    view_uniforms: Res<ViewUniforms>,
    mut views: Query<&mut EntityShadowView>,
) {
    let (Some(binding), Some(uniforms)) = (
        view_uniforms.uniforms.binding(),
        view_uniforms.uniforms.buffer(),
    ) else {
        return;
    };
    for mut state in &mut views {
        if state.rect.is_none() {
            continue;
        }
        let key = BindGroupKey {
            instances: gpu.instances.id(),
            view_uniforms: uniforms.id(),
        };
        if state
            .bind_group
            .as_ref()
            .is_some_and(|(known, _)| *known == key)
        {
            continue;
        }
        let bind_group = device.create_bind_group(
            "entity shadow bind group",
            &cache.get_bind_group_layout(&gpu.layout),
            &[
                BindGroupEntry {
                    binding: 0,
                    resource: binding.clone(),
                },
                BindGroupEntry {
                    binding: 1,
                    resource: gpu.instances.as_entire_binding(),
                },
                BindGroupEntry {
                    binding: 2,
                    resource: gpu.params.as_entire_binding(),
                },
            ],
        );
        state.bind_group = Some((key, bind_group));
    }
}
