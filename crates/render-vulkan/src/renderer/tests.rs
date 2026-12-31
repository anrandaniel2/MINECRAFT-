use super::*;
use crate::shader::compile_wgsl;

const VERTEX_WGSL: &str = r#"
    @vertex
    fn vs_main(@builtin(vertex_index) index: u32) -> @builtin(position) vec4<f32> {
        var positions = array<vec2<f32>, 3>(
            vec2<f32>(0.0, -0.8),
            vec2<f32>(-0.8, 0.8),
            vec2<f32>(0.8, 0.8),
        );
        let position = positions[index];
        return vec4<f32>(position, 0.0, 1.0);
    }
"#;

const FRAGMENT_WGSL: &str = r#"
    @fragment
    fn fs_main() -> @location(0) vec4<f32> {
        return vec4<f32>(0.2, 0.6, 1.0, 1.0);
    }
"#;

/// The foundation renders an actual frame: a vertex-index triangle into an
/// offscreen target, read back and checked pixel by pixel. Without a Vulkan
/// device (no loader/ICD in the sandbox) the test reports the missing fixture
/// and passes, matching the existing SPIR-V tests' convention.
#[test]
#[expect(
    clippy::print_stderr,
    reason = "a missing-GPU skip notice belongs on stderr, not in diagnostics"
)]
fn renders_a_triangle_offscreen() {
    let mut renderer = match Renderer::new(&RendererConfig::default()) {
        Ok(renderer) => renderer,
        Err(error) => {
            eprintln!("missing fixture: Vulkan device ({error})");
            return;
        }
    };
    let profile = *renderer.profile();
    let vertex = compile_wgsl(VERTEX_WGSL, "vs_main", &profile).unwrap();
    let fragment = compile_wgsl(FRAGMENT_WGSL, "fs_main", &profile).unwrap();
    let (width, height) = (64, 64);
    let format = vk::Format::R8G8B8A8_UNORM;
    let target = renderer
        .create_texture(
            width,
            height,
            format,
            vk::ImageUsageFlags::COLOR_ATTACHMENT | vk::ImageUsageFlags::TRANSFER_SRC,
            vk::SampleCountFlags::TYPE_1,
        )
        .unwrap();
    let render_pass = renderer
        .create_color_render_pass(
            format,
            vk::SampleCountFlags::TYPE_1,
            vk::ImageLayout::TRANSFER_SRC_OPTIMAL,
        )
        .unwrap();
    let layout = renderer.create_pipeline_layout(&[]).unwrap();
    let pipeline = renderer
        .create_graphics_pipeline(&GraphicsPipelineDesc {
            vertex_shader: &vertex,
            fragment_shader: &fragment,
            vertex_entry: "vs_main",
            fragment_entry: "fs_main",
            layout,
            render_pass,
            subpass: 0,
            vertex_bindings: &[],
            vertex_attributes: &[],
            topology: vk::PrimitiveTopology::TRIANGLE_LIST,
            sample_count: vk::SampleCountFlags::TYPE_1,
            depth_test: false,
            depth_write: false,
            depth_compare: vk::CompareOp::ALWAYS,
            blend_enable: false,
            viewport: vk::Viewport {
                x: 0.0,
                y: 0.0,
                width: width as f32,
                height: height as f32,
                min_depth: 0.0,
                max_depth: 1.0,
            },
            scissor: vk::Rect2D {
                offset: vk::Offset2D { x: 0, y: 0 },
                extent: vk::Extent2D { width, height },
            },
        })
        .unwrap();
    let framebuffer = renderer
        .create_framebuffer(render_pass, target.view, width, height)
        .unwrap();
    let device = renderer.device().clone();
    let command_buffer = renderer.begin_frame().unwrap();
    let clear = vk::ClearValue {
        color: vk::ClearColorValue {
            float32: [0.0, 0.0, 0.0, 1.0],
        },
    };
    let begin_info = vk::RenderPassBeginInfo::default()
        .render_pass(render_pass)
        .framebuffer(framebuffer)
        .render_area(vk::Rect2D {
            offset: vk::Offset2D { x: 0, y: 0 },
            extent: vk::Extent2D { width, height },
        })
        .clear_values(std::slice::from_ref(&clear));
    // SAFETY: Recording between begin_frame and submit_frame on this
    // renderer's own device, pipeline and framebuffer.
    unsafe {
        device.cmd_begin_render_pass(command_buffer, &begin_info, vk::SubpassContents::INLINE);
        device.cmd_bind_pipeline(command_buffer, vk::PipelineBindPoint::GRAPHICS, pipeline);
        device.cmd_draw(command_buffer, 3, 1, 0, 0);
        device.cmd_end_render_pass(command_buffer);
    }
    renderer.submit_frame().unwrap();
    let pixels = renderer.read_texture_rgba(&target).unwrap();
    renderer.wait_idle().unwrap();
    let pixel = |x: u32, y: u32| -> [u8; 4] {
        let at = ((y * width + x) * 4) as usize;
        [pixels[at], pixels[at + 1], pixels[at + 2], pixels[at + 3]]
    };
    let center = pixel(32, 32);
    // Fragment colour (0.2, 0.6, 1.0, 1.0) as unorm8, with rounding slack.
    assert!((40..=60).contains(&center[0]), "center red {center:?}");
    assert!((140..=165).contains(&center[1]), "center green {center:?}");
    assert!(center[2] >= 250, "center blue {center:?}");
    assert_eq!(center[3], 255, "center alpha");
    assert_eq!(pixel(2, 2), [0, 0, 0, 255], "corner stays clear colour");
    assert!(renderer.allocator_stats().live_allocations >= 1);

    renderer.destroy_framebuffer(framebuffer);
    renderer.destroy_pipeline(pipeline);
    renderer.destroy_pipeline_layout(layout);
    renderer.destroy_render_pass(render_pass);
    renderer.destroy_texture(target);
}
