use super::*;
use crate::scene_sampling::tests::{fixture, pixel, texture};

/// Uses the production blend and depth states to verify overlap on a real GPU.
#[test]
fn overlapping_discs_multiply_every_covered_sample() {
    let Some((device, queue, adapter)) = fixture() else {
        return;
    };
    let format = TextureFormat::Rgba8Unorm;
    let gpu = EntityShadowGpu::new(&device);
    for samples in [1, 2, 4, 8] {
        let depth_format = bevy::core_pipeline::core_3d::CORE_3D_DEPTH_FORMAT;
        if [format, depth_format].into_iter().any(|format| {
            !adapter
                .get_texture_format_features(format)
                .flags
                .sample_count_supported(samples)
        }) {
            eprintln!("skipping shadow coverage {samples} samples: missing attachment support");
            continue;
        }
        let scene = texture(
            &device,
            format,
            samples,
            TextureUsages::RENDER_ATTACHMENT
                | if samples == 1 {
                    TextureUsages::COPY_SRC
                } else {
                    TextureUsages::empty()
                },
        );
        let scene_view = scene.create_view(&default());
        let resolved = texture(
            &device,
            format,
            1,
            TextureUsages::RENDER_ATTACHMENT | TextureUsages::COPY_SRC,
        );
        let resolved_view = resolved.create_view(&default());
        // Reverse depth clears to zero, so a fragment at zero passes `GreaterEqual`.
        let depth = texture(
            &device,
            depth_format,
            samples,
            TextureUsages::RENDER_ATTACHMENT,
        );
        let depth_view = depth.create_view(&default());
        let descriptor = pipeline_descriptor(gpu.layout.clone(), format, samples);
        let source = format!(
            "
@vertex fn vertex(@builtin(vertex_index) i: u32) -> @builtin(position) vec4<f32> {{
    return vec4(vec2(f32((i << 1u) & 2u), f32(i & 2u)) * 2.0 - vec2(1.0), 0.0, 1.0);
}}
@fragment fn fragment(@builtin(sample_index) sample: u32) -> @location(0) vec4<f32> {{
    if {}u > 1u && sample == {}u {{ discard; }}
    return vec4(0.5, 0.5, 0.5, 1.0);
}}",
            samples,
            samples - 1
        );
        let shader = device
            .wgpu_device()
            .create_shader_module(wgpu::ShaderModuleDescriptor {
                label: Some("shadow coverage fixture"),
                source: wgpu::ShaderSource::Wgsl(source.into()),
            });
        let pipeline =
            device
                .wgpu_device()
                .create_render_pipeline(&wgpu::RenderPipelineDescriptor {
                    label: Some("shadow coverage fixture"),
                    layout: None,
                    vertex: wgpu::VertexState {
                        module: &shader,
                        entry_point: Some("vertex"),
                        compilation_options: default(),
                        buffers: &[],
                    },
                    fragment: Some(wgpu::FragmentState {
                        module: &shader,
                        entry_point: Some("fragment"),
                        compilation_options: default(),
                        targets: &descriptor.fragment.unwrap().targets,
                    }),
                    primitive: default(),
                    depth_stencil: descriptor.depth_stencil,
                    multisample: descriptor.multisample,
                    multiview_mask: None,
                    cache: None,
                });
        let mut encoder = device.create_command_encoder(&Default::default());
        {
            let mut pass = encoder.begin_render_pass(&wgpu::RenderPassDescriptor {
                label: Some("overlapping shadow fixture"),
                color_attachments: &[Some(wgpu::RenderPassColorAttachment {
                    view: &scene_view,
                    depth_slice: None,
                    resolve_target: (samples > 1).then_some(&*resolved_view),
                    ops: wgpu::Operations {
                        load: wgpu::LoadOp::Clear(wgpu::Color::WHITE),
                        store: wgpu::StoreOp::Store,
                    },
                })],
                depth_stencil_attachment: Some(wgpu::RenderPassDepthStencilAttachment {
                    view: &depth_view,
                    depth_ops: Some(wgpu::Operations {
                        load: wgpu::LoadOp::Clear(0.0),
                        store: wgpu::StoreOp::Discard,
                    }),
                    stencil_ops: None,
                }),
                timestamp_writes: None,
                occlusion_query_set: None,
                multiview_mask: None,
            });
            pass.set_pipeline(&pipeline);
            pass.draw(0..3, 0..2);
        }
        let actual = pixel(
            &device,
            &queue,
            vec![encoder.finish()],
            if samples > 1 { &resolved } else { &scene },
        );
        // Each disc multiplies the samples it covers, so an overlap darkens twice: the second
        // disc leaves one sample alone, which is what vanilla's quads do.
        let expected = if samples == 1 {
            (0.25 * 255.0).round() as u8
        } else {
            ((0.25 * (samples - 1) as f32 + 0.5) / samples as f32 * 255.0).round() as u8
        };
        for channel in &actual[..3] {
            assert!(
                channel.abs_diff(expected) <= 1,
                "{samples} samples: {actual:?} expected {expected}"
            );
        }
        assert_eq!(actual[3], 255);
    }
}
