use super::*;
use render_scene::{AtmosphereFrame, EntityShadowScene};

#[derive(Resource)]
pub(crate) struct EntityShadowGpu {
    pub(super) mesh: Buffer,
    pub(super) instances: Buffer,
    pub(super) capacity: u64,
    pub(super) params: Buffer,
    pub(super) params_value: Option<EntityShadowParams>,
    pub(super) uploaded_revision: Option<u64>,
    pub(super) count: u32,
    pub(super) layout: BindGroupLayoutDescriptor,
    /// Pipelines match both the scene format and its coverage samples.
    pub(super) pipelines: Vec<((TextureFormat, u32), CachedRenderPipelineId)>,
    /// Instance and parameter uploads, for the unchanged-frame contract.
    pub(crate) uploads: u64,
}

impl EntityShadowGpu {
    /// Allocates the disc mesh, the parameter block, and the bind group layout.
    pub(super) fn new(device: &RenderDevice) -> Self {
        let mesh = shadow_quad_mesh();
        let mesh =
            device.create_buffer_with_data(&bevy::render::render_resource::BufferInitDescriptor {
                label: Some("entity shadow disc"),
                contents: bytemuck::cast_slice(&mesh),
                usage: BufferUsages::VERTEX,
            });
        let entry = |binding, visibility, ty| BindGroupLayoutEntry {
            binding,
            visibility,
            ty,
            count: None,
        };
        let layout = BindGroupLayoutDescriptor::new(
            "entity shadow bind group layout",
            &[
                entry(
                    0,
                    ShaderStages::VERTEX_FRAGMENT,
                    BindingType::Buffer {
                        ty: BufferBindingType::Uniform,
                        has_dynamic_offset: true,
                        min_binding_size: Some(ViewUniform::min_size()),
                    },
                ),
                entry(
                    1,
                    ShaderStages::VERTEX,
                    BindingType::Buffer {
                        ty: BufferBindingType::Storage { read_only: true },
                        has_dynamic_offset: false,
                        min_binding_size: NonZeroU64::new(INSTANCE_BYTES),
                    },
                ),
                entry(
                    2,
                    ShaderStages::FRAGMENT,
                    BindingType::Buffer {
                        ty: BufferBindingType::Uniform,
                        has_dynamic_offset: false,
                        min_binding_size: NonZeroU64::new(
                            size_of::<EntityShadowParams>() as u64
                        ),
                    },
                ),
            ],
        );
        Self {
            mesh,
            instances: instance_buffer(device, 64),
            capacity: 64,
            params: device.create_buffer(&BufferDescriptor {
                label: Some("entity shadow parameters"),
                size: size_of::<EntityShadowParams>() as u64,
                usage: BufferUsages::UNIFORM | BufferUsages::COPY_DST,
                mapped_at_creation: false,
            }),
            params_value: None,
            uploaded_revision: None,
            count: 0,
            layout,
            pipelines: Vec::new(),
            uploads: 0,
        }
    }

    /// Reuses pipelines until the attachment format or sample count changes.
    pub(super) fn pipeline(
        &mut self,
        cache: &PipelineCache,
        format: TextureFormat,
        samples: u32,
    ) -> CachedRenderPipelineId {
        let key = (format, samples);
        if let Some((_, id)) = self.pipelines.iter().find(|(known, _)| *known == key) {
            return *id;
        }
        let id =
            cache.queue_render_pipeline(pipeline_descriptor(self.layout.clone(), format, samples));
        self.pipelines.push((key, id));
        id
    }
}

impl crate::pipeline_warmup::PrewarmPipelines for EntityShadowGpu {
    /// Uses the view's format and sample count, as `prepare_shadow_views` does.
    fn prewarm(
        &mut self,
        cache: &PipelineCache,
        view: crate::pipeline_warmup::WarmView,
        ids: &mut crate::pipeline_warmup::WarmupIds,
    ) -> Result<(), bevy::prelude::BevyError> {
        let format = if view.hdr {
            render_scene::SCENE_HDR_FORMAT
        } else {
            render_scene::SCENE_COLOR_FORMAT
        };
        ids.push(self.pipeline(cache, format.remove_srgb_suffix(), view.msaa.samples()));
        Ok(())
    }
}

/// Allocates storage only when the caster capacity grows.
fn instance_descriptor(capacity: u64) -> BufferDescriptor<'static> {
    BufferDescriptor {
        label: Some("entity shadow casters"),
        size: capacity * INSTANCE_BYTES,
        usage: BufferUsages::STORAGE | BufferUsages::COPY_DST,
        mapped_at_creation: false,
    }
}

fn instance_buffer(device: &RenderDevice, capacity: u64) -> Buffer {
    device.create_buffer(&instance_descriptor(capacity))
}

/// Multiplies the ground under each caster, like the vanilla shadow quads.
pub(super) fn pipeline_descriptor(
    layout: BindGroupLayoutDescriptor,
    format: TextureFormat,
    samples: u32,
) -> RenderPipelineDescriptor {
    RenderPipelineDescriptor {
        label: Some("entity shadow pipeline".into()),
        layout: vec![layout],
        vertex: VertexState {
            constants: Default::default(),
            shader: SHADER,
            shader_defs: Vec::new(),
            entry_point: Some("shadow_vertex".into()),
            buffers: vec![VertexBufferLayout {
                array_stride: 12,
                step_mode: VertexStepMode::Vertex,
                attributes: vec![VertexAttribute {
                    format: VertexFormat::Float32x3,
                    offset: 0,
                    shader_location: 0,
                }],
            }],
        },
        fragment: Some(FragmentState {
            constants: Default::default(),
            shader: SHADER,
            shader_defs: Vec::new(),
            entry_point: Some("shadow_fragment".into()),
            targets: vec![Some(ColorTargetState {
                format,
                blend: Some(BlendState {
                    color: BlendComponent {
                        src_factor: BlendFactor::Zero,
                        dst_factor: BlendFactor::Src,
                        operation: BlendOperation::Add,
                    },
                    alpha: BlendComponent {
                        src_factor: BlendFactor::Zero,
                        dst_factor: BlendFactor::One,
                        operation: BlendOperation::Add,
                    },
                }),
                write_mask: ColorWrites::COLOR,
            })],
        }),
        multisample: MultisampleState {
            count: samples,
            ..default()
        },
        depth_stencil: Some(DepthStencilState {
            format: bevy::core_pipeline::core_3d::CORE_3D_DEPTH_FORMAT,
            depth_write_enabled: Some(false),
            depth_compare: Some(CompareFunction::GreaterEqual),
            stencil: StencilState::default(),
            bias: default(),
        }),
        primitive: PrimitiveState {
            cull_mode: None,
            ..default()
        },
        ..default()
    }
}

/// The colour multiplier for this frame's sky; Nether and End have no sunrise glow.
pub(super) fn shadow_params(atmosphere: &AtmosphereFrame) -> EntityShadowParams {
    let sunrise = if atmosphere.sky_kind() == SkyKind::Overworld {
        render_model::celestial::raw_sunrise_band(atmosphere.celestial_angle())
    } else {
        [0.0; 4]
    };
    let sky = atmosphere.sky_zenith().map(linear_to_srgb);
    EntityShadowParams::new(entity_shadow_colour(sky, sunrise))
}

/// Converts the sky tint to the encoded space used by ordinary shadow blending.
pub(super) fn linear_to_srgb(value: f32) -> f32 {
    if value <= 0.003_130_8 {
        value * 12.92
    } else {
        1.055 * value.powf(1.0 / 2.4) - 0.055
    }
}

/// Uploads changed casters and lighting without rebuilding unchanged resources.
pub(crate) fn prepare_shadow_buffers(
    scene: Res<EntityShadowScene>,
    atmosphere: Option<Res<AtmosphereFrame>>,
    uploads: crate::upload_staging::FrameUploads,
    mut gpu: ResMut<EntityShadowGpu>,
) {
    let frame = &scene.0;
    if gpu.uploaded_revision != Some(frame.revision) {
        let needed = frame.shadows.len() as u64;
        if needed > gpu.capacity {
            let capacity = needed.next_power_of_two();
            if let Some(instances) =
                crate::gpu_allocation::buffer(&uploads.device, &instance_descriptor(capacity))
            {
                gpu.capacity = capacity;
                gpu.instances = instances;
            }
        }
        // Out of memory casts the shadows that fit and retries the rest next frame.
        let fitted = needed.min(gpu.capacity);
        if fitted > 0 {
            let shadows = &frame.shadows[..fitted as usize];
            uploads.write(&gpu.instances, 0, bytemuck::cast_slice(shadows));
            gpu.uploads += 1;
        }
        gpu.count = fitted as u32;
        gpu.uploaded_revision = (fitted == needed).then_some(frame.revision);
    }
    let params = shadow_params(&atmosphere.map(|frame| *frame).unwrap_or_default());
    if gpu.params_value != Some(params) {
        uploads.write(&gpu.params, 0, bytemuck::bytes_of(&params));
        gpu.params_value = Some(params);
        gpu.uploads += 1;
    }
}
