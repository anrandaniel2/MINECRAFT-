//! Graphics pipeline and render-pass creation through the persistent pipeline
//! cache.
//!
//! The desc carries SPIR-V words (from the `shader` module) rather than source, so
//! shader-pack modules and WGSL take the same path. Shader modules are destroyed
//! as soon as the pipeline exists, per Vulkan practice. Pipeline creation
//! serialization for drivers that compile one pipeline per device at a time is the
//! renderer's job (it owns the lock); this module only builds and submits the
//! create-info chain.

use crate::error::{Error, Result};
use ash::vk;
use std::ffi::CString;

/// Everything needed to build one graphics pipeline. Vertex/fragment SPIR-V words
/// come from [`crate::shader`]; the caller owns pipeline, layout and render-pass
/// lifetimes and destroys them through the renderer.
pub struct GraphicsPipelineDesc<'a> {
    /// Vertex shader SPIR-V words.
    pub vertex_shader: &'a [u32],
    /// Fragment shader SPIR-V words.
    pub fragment_shader: &'a [u32],
    /// Vertex entry point name.
    pub vertex_entry: &'a str,
    /// Fragment entry point name.
    pub fragment_entry: &'a str,
    /// Pipeline layout (descriptor-set layouts and push ranges).
    pub layout: vk::PipelineLayout,
    /// Compatible render pass.
    pub render_pass: vk::RenderPass,
    /// Subpass index to draw in.
    pub subpass: u32,
    /// Vertex input bindings; empty for `vertex_index`-driven shaders.
    pub vertex_bindings: &'a [vk::VertexInputBindingDescription],
    /// Vertex input attributes matching `vertex_bindings`.
    pub vertex_attributes: &'a [vk::VertexInputAttributeDescription],
    /// Primitive topology.
    pub topology: vk::PrimitiveTopology,
    /// Rasterization sample count; must match the render pass attachments.
    pub sample_count: vk::SampleCountFlags,
    /// Whether depth testing is enabled.
    pub depth_test: bool,
    /// Whether depth writes are enabled.
    pub depth_write: bool,
    /// Depth comparison.
    pub depth_compare: vk::CompareOp,
    /// Whether the single colour attachment blends.
    pub blend_enable: bool,
    /// Static viewport (baked at creation; dynamic viewport is a later phase).
    pub viewport: vk::Viewport,
    /// Static scissor.
    pub scissor: vk::Rect2D,
}

/// Creates a pipeline layout from descriptor-set layouts (push ranges come later
/// with the first consumer that needs them).
pub fn create_pipeline_layout(
    device: &ash::Device,
    set_layouts: &[vk::DescriptorSetLayout],
) -> Result<vk::PipelineLayout> {
    let create_info =
        vk::PipelineLayoutCreateInfo::default().set_layouts(set_layouts);
    // SAFETY: Plain layout creation on a live device.
    unsafe { device.create_pipeline_layout(&create_info, None) }
        .map_err(|result| Error::vulkan("create_pipeline_layout", result))
}

/// Creates a one-colour-attachment render pass: external → subpass 0 → final layout.
///
/// Tile-based mobile GPUs keep attachments in tile memory across one pass, so a
/// single-subpass pass with `CLEAR`/`STORE` is the shape that stays on-chip; later
/// phases split passes where the current renderer splits them.
pub fn create_color_render_pass(
    device: &ash::Device,
    format: vk::Format,
    samples: vk::SampleCountFlags,
    final_layout: vk::ImageLayout,
) -> Result<vk::RenderPass> {
    let attachment = vk::AttachmentDescription {
        format,
        samples,
        load_op: vk::AttachmentLoadOp::CLEAR,
        store_op: vk::AttachmentStoreOp::STORE,
        stencil_load_op: vk::AttachmentLoadOp::DONT_CARE,
        stencil_store_op: vk::AttachmentStoreOp::DONT_CARE,
        initial_layout: vk::ImageLayout::UNDEFINED,
        final_layout,
        ..Default::default()
    };
    let attachment_ref = vk::AttachmentReference {
        attachment: 0,
        layout: vk::ImageLayout::COLOR_ATTACHMENT_OPTIMAL,
    };
    let subpass = vk::SubpassDescription::default()
        .pipeline_bind_point(vk::PipelineBindPoint::GRAPHICS)
        .color_attachments(std::slice::from_ref(&attachment_ref));
    let dependency = vk::SubpassDependency {
        src_subpass: vk::SUBPASS_EXTERNAL,
        dst_subpass: 0,
        src_stage_mask: vk::PipelineStageFlags::COLOR_ATTACHMENT_OUTPUT,
        src_access_mask: vk::AccessFlags::empty(),
        dst_stage_mask: vk::PipelineStageFlags::COLOR_ATTACHMENT_OUTPUT,
        dst_access_mask: vk::AccessFlags::COLOR_ATTACHMENT_READ
            | vk::AccessFlags::COLOR_ATTACHMENT_WRITE,
        ..Default::default()
    };
    let create_info = vk::RenderPassCreateInfo::default()
        .attachments(std::slice::from_ref(&attachment))
        .subpasses(std::slice::from_ref(&subpass))
        .dependencies(std::slice::from_ref(&dependency));
    // SAFETY: Plain render-pass creation on a live device.
    unsafe { device.create_render_pass(&create_info, None) }
        .map_err(|result| Error::vulkan("create_render_pass", result))
}

/// Builds one graphics pipeline from `desc`, destroying its shader modules before
/// returning (the compiled pipeline outlives them).
pub fn create_graphics_pipeline(
    device: &ash::Device,
    cache: vk::PipelineCache,
    desc: &GraphicsPipelineDesc<'_>,
) -> Result<vk::Pipeline> {
    let vertex_entry = CString::new(desc.vertex_entry)
        .map_err(|_| Error::Shader("vertex entry point contains a NUL byte".into()))?;
    let fragment_entry = CString::new(desc.fragment_entry)
        .map_err(|_| Error::Shader("fragment entry point contains a NUL byte".into()))?;
    let vertex_module_info = vk::ShaderModuleCreateInfo::default().code(desc.vertex_shader);
    let fragment_module_info =
        vk::ShaderModuleCreateInfo::default().code(desc.fragment_shader);
    // SAFETY: The SPIR-V words come from the shader module (validated upstream)
    // and outlive these calls.
    let vertex_module = unsafe { device.create_shader_module(&vertex_module_info, None) }
        .map_err(|result| Error::vulkan("create_shader_module(vertex)", result))?;
    // SAFETY: Same contract as the vertex module above.
    let fragment_module = unsafe { device.create_shader_module(&fragment_module_info, None) }
        .map_err(|result| {
            // SAFETY: The vertex module exists and is destroyed exactly once here.
            unsafe { device.destroy_shader_module(vertex_module, None) };
            Error::vulkan("create_shader_module(fragment)", result)
        })?;
    let stages = [
        vk::PipelineShaderStageCreateInfo {
            module: vertex_module,
            p_name: vertex_entry.as_ptr(),
            stage: vk::ShaderStageFlags::VERTEX,
            ..Default::default()
        },
        vk::PipelineShaderStageCreateInfo {
            module: fragment_module,
            p_name: fragment_entry.as_ptr(),
            stage: vk::ShaderStageFlags::FRAGMENT,
            ..Default::default()
        },
    ];
    let vertex_input = vk::PipelineVertexInputStateCreateInfo::default()
        .vertex_binding_descriptions(desc.vertex_bindings)
        .vertex_attribute_descriptions(desc.vertex_attributes);
    let assembly = vk::PipelineInputAssemblyStateCreateInfo {
        topology: desc.topology,
        ..Default::default()
    };
    let viewport_state = vk::PipelineViewportStateCreateInfo::default()
        .viewports(std::slice::from_ref(&desc.viewport))
        .scissors(std::slice::from_ref(&desc.scissor));
    let rasterization = vk::PipelineRasterizationStateCreateInfo {
        polygon_mode: vk::PolygonMode::FILL,
        cull_mode: vk::CullModeFlags::NONE,
        front_face: vk::FrontFace::COUNTER_CLOCKWISE,
        line_width: 1.0,
        ..Default::default()
    };
    let multisample = vk::PipelineMultisampleStateCreateInfo {
        rasterization_samples: desc.sample_count,
        ..Default::default()
    };
    let stencil = vk::StencilOpState {
        fail_op: vk::StencilOp::KEEP,
        pass_op: vk::StencilOp::KEEP,
        depth_fail_op: vk::StencilOp::KEEP,
        compare_op: vk::CompareOp::ALWAYS,
        ..Default::default()
    };
    let depth_stencil = vk::PipelineDepthStencilStateCreateInfo {
        depth_test_enable: u32::from(desc.depth_test),
        depth_write_enable: u32::from(desc.depth_write),
        depth_compare_op: desc.depth_compare,
        front: stencil,
        back: stencil,
        ..Default::default()
    };
    let blend_attachment = vk::PipelineColorBlendAttachmentState {
        blend_enable: u32::from(desc.blend_enable),
        src_color_blend_factor: vk::BlendFactor::SRC_ALPHA,
        dst_color_blend_factor: vk::BlendFactor::ONE_MINUS_SRC_ALPHA,
        color_blend_op: vk::BlendOp::ADD,
        src_alpha_blend_factor: vk::BlendFactor::ONE,
        dst_alpha_blend_factor: vk::BlendFactor::ZERO,
        alpha_blend_op: vk::BlendOp::ADD,
        color_write_mask: vk::ColorComponentFlags::RGBA,
    };
    let color_blend = vk::PipelineColorBlendStateCreateInfo::default()
        .attachments(std::slice::from_ref(&blend_attachment));
    let create_info = vk::GraphicsPipelineCreateInfo::default()
        .stages(&stages)
        .vertex_input_state(&vertex_input)
        .input_assembly_state(&assembly)
        .viewport_state(&viewport_state)
        .rasterization_state(&rasterization)
        .multisample_state(&multisample)
        .depth_stencil_state(&depth_stencil)
        .color_blend_state(&color_blend)
        .layout(desc.layout)
        .render_pass(desc.render_pass)
        .subpass(desc.subpass);
    // SAFETY: Every state struct and entry-point string above outlives the call;
    // the shader modules are destroyed only after it returns.
    let pipelines = unsafe { device.create_graphics_pipelines(cache, &[create_info], None) };
    // SAFETY: Both modules were created above and are destroyed exactly once here,
    // after pipeline creation either way.
    unsafe {
        device.destroy_shader_module(vertex_module, None);
        device.destroy_shader_module(fragment_module, None);
    }
    let mut pipelines = pipelines.map_err(|(_, result)| {
        Error::vulkan("create_graphics_pipelines", result)
    })?;
    Ok(pipelines.pop().expect("one pipeline was requested"))
}

/// Creates a framebuffer of one colour attachment view.
pub fn create_framebuffer(
    device: &ash::Device,
    render_pass: vk::RenderPass,
    view: vk::ImageView,
    width: u32,
    height: u32,
) -> Result<vk::Framebuffer> {
    let create_info = vk::FramebufferCreateInfo::default()
        .render_pass(render_pass)
        .attachments(std::slice::from_ref(&view))
        .width(width)
        .height(height)
        .layers(1);
    // SAFETY: Plain framebuffer creation on a live device.
    unsafe { device.create_framebuffer(&create_info, None) }
        .map_err(|result| Error::vulkan("create_framebuffer", result))
}
