#include "obsidian/gpu/vulkan/pipelines.hpp"

#include <array>

#include "obsidian/base/log.hpp"
#include "obsidian/gpu/vertex.hpp"
#include "obsidian/gpu/vulkan/resources.hpp"

namespace obsidian::gpu::vulkan {
namespace {

VkFormat to_vk_format(Format format) {
    switch (format) {
        case Format::Rgba8Unorm:
            return VK_FORMAT_R8G8B8A8_UNORM;
        case Format::Rgba8Srgb:
            return VK_FORMAT_R8G8B8A8_SRGB;
        case Format::Bgra8Unorm:
            return VK_FORMAT_B8G8R8A8_UNORM;
        case Format::Bgra8Srgb:
            return VK_FORMAT_B8G8R8A8_SRGB;
        case Format::Rgba16Float:
            return VK_FORMAT_R16G16B16A16_SFLOAT;
        case Format::R8Unorm:
            return VK_FORMAT_R8_UNORM;
        case Format::Depth32Float:
            return VK_FORMAT_D32_SFLOAT;
        case Format::Depth24UnormStencil8:
            return VK_FORMAT_D24_UNORM_S8_UINT;
        case Format::Undefined:
            return VK_FORMAT_UNDEFINED;
    }
    return VK_FORMAT_UNDEFINED;
}

VkCompareOp to_vk_compare(DepthTest test) {
    switch (test) {
        case DepthTest::Less:
            return VK_COMPARE_OP_LESS;
        case DepthTest::LessEqual:
            return VK_COMPARE_OP_LESS_OR_EQUAL;
        case DepthTest::Greater:
            return VK_COMPARE_OP_GREATER;
        case DepthTest::GreaterEqual:
            return VK_COMPARE_OP_GREATER_OR_EQUAL;
        case DepthTest::Disabled:
            break;
    }
    return VK_COMPARE_OP_ALWAYS;
}

VkCullModeFlags to_vk_cull(CullMode mode) {
    switch (mode) {
        case CullMode::None:
            return VK_CULL_MODE_NONE;
        case CullMode::Front:
            return VK_CULL_MODE_FRONT_BIT;
        case CullMode::Back:
            return VK_CULL_MODE_BACK_BIT;
    }
    return VK_CULL_MODE_NONE;
}

VkPrimitiveTopology to_vk_topology(PrimitiveTopology topology) {
    switch (topology) {
        case PrimitiveTopology::Lines:
            return VK_PRIMITIVE_TOPOLOGY_LINE_LIST;
        case PrimitiveTopology::TriangleStrip:
            return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP;
        case PrimitiveTopology::Triangles:
            break;
    }
    return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
}

VkBlendFactor blend_color_factor(BlendMode mode) {
    switch (mode) {
        case BlendMode::Additive:
            return VK_BLEND_FACTOR_SRC_ALPHA;
        case BlendMode::PremultipliedAlpha:
            return VK_BLEND_FACTOR_ONE;
        case BlendMode::AlphaBlend:
            return VK_BLEND_FACTOR_SRC_ALPHA;
        case BlendMode::Opaque:
            break;
    }
    return VK_BLEND_FACTOR_ONE;
}

VkBlendFactor blend_alpha_factor(BlendMode mode) {
    switch (mode) {
        case BlendMode::Additive:
            return VK_BLEND_FACTOR_ONE;
        case BlendMode::PremultipliedAlpha:
        case BlendMode::AlphaBlend:
            return VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        case BlendMode::Opaque:
            break;
    }
    return VK_BLEND_FACTOR_ZERO;
}

// Vertex attributes per layout, again matching the shader location declarations.
std::vector<VkVertexInputAttributeDescription> attributes_for(VertexLayoutKind layout) {
    std::vector<VkVertexInputAttributeDescription> attributes;
    const auto add = [&attributes](std::uint32_t location, std::uint32_t offset, VkFormat format) {
        VkVertexInputAttributeDescription description{};
        description.location = location;
        description.binding = 0;
        description.format = format;
        description.offset = offset;
        attributes.push_back(description);
    };
    switch (layout) {
        case VertexLayoutKind::Terrain:
            add(0, offsetof(TerrainVertex, x), VK_FORMAT_R32G32B32_SFLOAT);
            add(1, offsetof(TerrainVertex, u), VK_FORMAT_R16G16_UNORM);
            add(2, offsetof(TerrainVertex, sky_light), VK_FORMAT_R8G8B8A8_UNORM);
            add(3, offsetof(TerrainVertex, tint_r), VK_FORMAT_R8G8B8A8_UNORM);
            break;
        case VertexLayoutKind::Entity:
            add(0, offsetof(EntityVertex, x), VK_FORMAT_R32G32B32_SFLOAT);
            add(1, offsetof(EntityVertex, nx), VK_FORMAT_R32G32B32_SFLOAT);
            add(2, offsetof(EntityVertex, u), VK_FORMAT_R16G16_UNORM);
            add(3, offsetof(EntityVertex, r), VK_FORMAT_R8G8B8A8_UNORM);
            break;
        case VertexLayoutKind::Ui:
            add(0, offsetof(UiVertex, x), VK_FORMAT_R32G32_SFLOAT);
            add(1, offsetof(UiVertex, u), VK_FORMAT_R32G32_SFLOAT);
            add(2, offsetof(UiVertex, r), VK_FORMAT_R8G8B8A8_UNORM);
            break;
        case VertexLayoutKind::Particle:
            add(0, offsetof(ParticleVertex, x), VK_FORMAT_R32G32B32_SFLOAT);
            add(1, offsetof(ParticleVertex, u), VK_FORMAT_R32G32_SFLOAT);
            add(2, offsetof(ParticleVertex, r), VK_FORMAT_R8G8B8A8_UNORM);
            break;
        case VertexLayoutKind::Sky:
            break;
    }
    return attributes;
}

std::uint32_t stride_for(VertexLayoutKind layout) {
    switch (layout) {
        case VertexLayoutKind::Terrain:
            return sizeof(TerrainVertex);
        case VertexLayoutKind::Entity:
            return sizeof(EntityVertex);
        case VertexLayoutKind::Ui:
            return sizeof(UiVertex);
        case VertexLayoutKind::Particle:
            return sizeof(ParticleVertex);
        case VertexLayoutKind::Sky:
            return 0;
    }
    return 0;
}

}  // namespace

std::string RenderPassKey::describe() const {
    return std::string{to_string(color_format)} + "/" + std::string{to_string(depth_format)} +
           (has_depth ? "/d" : "/nod") + (depth_read_only ? "ro" : "rw") +
           std::to_string(static_cast<int>(color_load)) + std::to_string(static_cast<int>(color_store)) +
           std::to_string(static_cast<int>(depth_load)) + std::to_string(static_cast<int>(depth_store));
}

bool operator==(const RenderPassKey& a, const RenderPassKey& b) noexcept {
    return a.color_format == b.color_format && a.depth_format == b.depth_format &&
           a.has_depth == b.has_depth && a.color_load == b.color_load &&
           a.color_store == b.color_store && a.depth_load == b.depth_load &&
           a.depth_store == b.depth_store && a.depth_read_only == b.depth_read_only;
}

PipelineLibrary::PipelineLibrary(Context& context, ResourceManager& resources,
                                 const ShaderLibrary& shaders)
    : context_(context), resources_(resources), shaders_(shaders) {
    // Set 0: frame constants (view/projection/lighting), dynamic offset so every frame slot and
    // every pass view share one buffer.
    VkDescriptorSetLayoutBinding frame_binding{};
    frame_binding.binding = 0;
    frame_binding.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
    frame_binding.descriptorCount = 1;
    frame_binding.stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;

    VkDescriptorSetLayoutCreateInfo frame_info{};
    frame_info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    frame_info.bindingCount = 1;
    frame_info.pBindings = &frame_binding;
    if (context_.api.create_descriptor_set_layout(context_.device, &frame_info, nullptr,
                                                  &frame_set_layout_) != VK_SUCCESS) {
        OBS_ERROR("vulkan", "failed to create the frame descriptor set layout");
    }

    // Set 1: one sampler and one texture array. Binding the atlas as an array lets the terrain
    // pass switch between atlas tiles with an index in the vertex data rather than rebinding.
    VkDescriptorSetLayoutBinding texture_bindings[2]{};
    texture_bindings[0].binding = 0;
    texture_bindings[0].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER;
    texture_bindings[0].descriptorCount = 1;
    texture_bindings[0].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    texture_bindings[1].binding = 1;
    texture_bindings[1].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    texture_bindings[1].descriptorCount = 16;
    texture_bindings[1].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;

    VkDescriptorSetLayoutCreateInfo texture_info{};
    texture_info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    texture_info.bindingCount = 2;
    texture_info.pBindings = texture_bindings;
    if (context_.api.create_descriptor_set_layout(context_.device, &texture_info, nullptr,
                                                  &texture_set_layout_) != VK_SUCCESS) {
        OBS_ERROR("vulkan", "failed to create the texture descriptor set layout");
    }

    const std::array<VkDescriptorSetLayout, 2> layouts{frame_set_layout_, texture_set_layout_};
    VkPushConstantRange push_range{};
    push_range.stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
    push_range.offset = 0;
    push_range.size = sizeof(DrawPushConstants);

    VkPipelineLayoutCreateInfo layout_info{};
    layout_info.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    layout_info.setLayoutCount = static_cast<std::uint32_t>(layouts.size());
    layout_info.pSetLayouts = layouts.data();
    layout_info.pushConstantRangeCount = 1;
    layout_info.pPushConstantRanges = &push_range;
    if (context_.api.create_pipeline_layout(context_.device, &layout_info, nullptr, &layout_) !=
        VK_SUCCESS) {
        OBS_ERROR("vulkan", "failed to create the pipeline layout");
    }
}

PipelineLibrary::~PipelineLibrary() {
    for (auto& [desc, pipeline] : pipelines_) {
        (void)desc;
        if (pipeline != VK_NULL_HANDLE) {
            context_.api.destroy_pipeline(context_.device, pipeline, nullptr);
        }
    }
    for (auto& [key, render_pass] : render_passes_) {
        (void)key;
        context_.api.destroy_render_pass(context_.device, render_pass, nullptr);
    }
    if (layout_ != VK_NULL_HANDLE) {
        context_.api.destroy_pipeline_layout(context_.device, layout_, nullptr);
    }
    if (frame_set_layout_ != VK_NULL_HANDLE) {
        context_.api.destroy_descriptor_set_layout(context_.device, frame_set_layout_, nullptr);
    }
    if (texture_set_layout_ != VK_NULL_HANDLE) {
        context_.api.destroy_descriptor_set_layout(context_.device, texture_set_layout_, nullptr);
    }
}

RenderPassKey PipelineLibrary::key_for(const PassDesc& pass, Format color_format) {
    RenderPassKey key;
    if (!pass.color_attachments.empty()) {
        key.color_load = pass.color_attachments.front().load;
        key.color_store = pass.color_attachments.front().store;
    }
    key.has_depth = pass.depth_attachment.has_value();
    if (key.has_depth) {
        key.depth_load = pass.depth_attachment->load;
        key.depth_store = pass.depth_attachment->store;
        key.depth_read_only = pass.depth_attachment->read_only;
    }
    key.color_format = color_format;
    key.depth_format = Format::Depth32Float;
    return key;
}

base::Result<VkRenderPass> PipelineLibrary::render_pass(const RenderPassKey& key) {
    const std::string name = key.describe();
    if (const auto existing = render_passes_.find(name); existing != render_passes_.end()) {
        return existing->second;
    }

    std::array<VkAttachmentDescription, 2> attachments{};
    std::array<VkAttachmentReference, 2> references{};
    std::uint32_t attachment_count = 0;

    VkAttachmentDescription color{};
    color.format = to_vk_format(key.color_format);
    color.samples = VK_SAMPLE_COUNT_1_BIT;
    color.loadOp = key.color_load == LoadOp::Load
                       ? VK_ATTACHMENT_LOAD_OP_LOAD
                       : (key.color_load == LoadOp::Clear ? VK_ATTACHMENT_LOAD_OP_CLEAR
                                                          : VK_ATTACHMENT_LOAD_OP_DONT_CARE);
    color.storeOp = key.color_store == StoreOp::Store ? VK_ATTACHMENT_STORE_OP_STORE
                                                      : VK_ATTACHMENT_STORE_OP_DONT_CARE;
    color.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    color.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    color.initialLayout = key.color_load == LoadOp::Load ? VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL
                                                         : VK_IMAGE_LAYOUT_UNDEFINED;
    // The final subpass leaves colour in shader-readable layout so the UI/tonemap pass or the
    // swapchain present can consume it without an extra explicit barrier.
    color.finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    attachments[attachment_count] = color;
    references[attachment_count].attachment = 0;
    references[attachment_count].layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    ++attachment_count;

    if (key.has_depth) {
        VkAttachmentDescription depth{};
        depth.format = to_vk_format(key.depth_format);
        depth.samples = VK_SAMPLE_COUNT_1_BIT;
        depth.loadOp = key.depth_load == LoadOp::Load
                           ? VK_ATTACHMENT_LOAD_OP_LOAD
                           : (key.depth_load == LoadOp::Clear ? VK_ATTACHMENT_LOAD_OP_CLEAR
                                                              : VK_ATTACHMENT_LOAD_OP_DONT_CARE);
        depth.storeOp = key.depth_store == StoreOp::Store ? VK_ATTACHMENT_STORE_OP_STORE
                                                          : VK_ATTACHMENT_STORE_OP_DONT_CARE;
        depth.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        depth.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        depth.initialLayout = key.depth_load == LoadOp::Load
                                  ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL
                                  : VK_IMAGE_LAYOUT_UNDEFINED;
        depth.finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
        attachments[attachment_count] = depth;
        ++attachment_count;
    }

    VkSubpassDescription subpass{};
    subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpass.colorAttachmentCount = 1;
    subpass.pColorAttachments = &references[0];
    VkAttachmentReference depth_reference{};
    if (key.has_depth) {
        depth_reference.attachment = 1;
        depth_reference.layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
        subpass.pDepthStencilAttachment = &depth_reference;
    }

    // Tile-based GPUs begin a render pass as a load at the tile and end it as a store; the
    // dependency below is the only place the engine waits on the previous pass writing the same
    // attachment, which is what keeps consecutive passes inside tile memory on a TBDR driver.
    VkSubpassDependency dependency{};
    dependency.srcSubpass = VK_SUBPASS_EXTERNAL;
    dependency.dstSubpass = 0;
    dependency.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                              VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
    dependency.dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                              VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
    dependency.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
                               VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    dependency.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT |
                               VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
                               VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
                               VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;

    VkRenderPassCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
    info.attachmentCount = attachment_count;
    info.pAttachments = attachments.data();
    info.subpassCount = 1;
    info.pSubpasses = &subpass;
    info.dependencyCount = 1;
    info.pDependencies = &dependency;

    VkRenderPass pass = VK_NULL_HANDLE;
    if (const VkResult result =
            context_.api.create_render_pass(context_.device, &info, nullptr, &pass);
        result != VK_SUCCESS) {
        return error_from("vkCreateRenderPass", result);
    }
    render_passes_.emplace(name, pass);
    return pass;
}

base::Result<PipelineHandle> PipelineLibrary::create(const PipelineDesc& desc) {
    const auto pass = render_pass(RenderPassKey{color_format_, desc.depth_format, true,
                                                LoadOp::Load, StoreOp::Store, LoadOp::Load,
                                                StoreOp::DontCare, false});
    if (!pass.ok()) {
        return pass.error();
    }
    auto pipeline = build(desc, pass.value());
    if (!pipeline.ok()) {
        return pipeline.error();
    }
    pipelines_.emplace_back(desc, pipeline.value());
    return base::Result<PipelineHandle>{base::PipelineHandle{
        static_cast<std::uint32_t>(pipelines_.size() - 1), 1}};
}

VkPipeline PipelineLibrary::pipeline(PipelineHandle handle) const {
    if (handle.index() >= pipelines_.size()) {
        return VK_NULL_HANDLE;
    }
    return pipelines_[handle.index()].second;
}

base::Status PipelineLibrary::rebuild_for_color_format(Format format) {
    color_format_ = format;
    std::vector<std::pair<PipelineDesc, VkPipeline>> rebuilt;
    std::vector<std::pair<PipelineDesc, VkPipeline>> previous;
    previous.swap(pipelines_);
    for (const auto& [desc, old_pipeline] : previous) {
        if (old_pipeline != VK_NULL_HANDLE) {
            context_.api.destroy_pipeline(context_.device, old_pipeline, nullptr);
        }
        const auto pass = render_pass(RenderPassKey{color_format_, desc.depth_format, true,
                                                    LoadOp::Load, StoreOp::Store, LoadOp::Load,
                                                    StoreOp::DontCare, false});
        if (!pass.ok()) {
            return pass.error();
        }
        auto pipeline = build(desc, pass.value());
        if (!pipeline.ok()) {
            return pipeline.error();
        }
        rebuilt.emplace_back(desc, pipeline.value());
    }
    pipelines_ = std::move(rebuilt);
    return {};
}

base::Result<VkPipeline> PipelineLibrary::build(const PipelineDesc& desc, VkRenderPass render_pass) {
    const SpirvModule* vertex = shaders_.find(desc.vertex_shader);
    const SpirvModule* fragment = shaders_.find(desc.fragment_shader);
    if (vertex == nullptr || fragment == nullptr) {
        return base::Error{base::ErrorCode::NotFound,
                           "pipeline " + desc.name + " needs shaders " + desc.vertex_shader + "/" +
                               desc.fragment_shader};
    }

    const auto make_module = [this](const SpirvModule& module) -> base::Result<VkShaderModule> {
        VkShaderModuleCreateInfo info{};
        info.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
        info.codeSize = module.bytes().size();
        info.pCode = module.words.data();
        VkShaderModule created = VK_NULL_HANDLE;
        if (const VkResult result =
                context_.api.create_shader_module(context_.device, &info, nullptr, &created);
            result != VK_SUCCESS) {
            return error_from("vkCreateShaderModule", result);
        }
        return created;
    };

    auto vertex_module = make_module(*vertex);
    if (!vertex_module.ok()) {
        return vertex_module.error();
    }
    auto fragment_module = make_module(*fragment);
    if (!fragment_module.ok()) {
        context_.api.destroy_shader_module(context_.device, vertex_module.value(), nullptr);
        return fragment_module.error();
    }

    VkPipelineShaderStageCreateInfo stages[2]{};
    stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = vertex_module.value();
    stages[0].pName = "main";
    stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = fragment_module.value();
    stages[1].pName = "main";

    const auto attributes = attributes_for(desc.vertex_layout);
    VkVertexInputBindingDescription binding{};
    binding.binding = 0;
    binding.stride = stride_for(desc.vertex_layout);
    binding.inputRate = VK_VERTEX_INPUT_RATE_VERTEX;

    VkPipelineVertexInputStateCreateInfo vertex_input{};
    vertex_input.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
    vertex_input.vertexBindingDescriptionCount = binding.stride == 0 ? 0u : 1u;
    vertex_input.pVertexBindingDescriptions = binding.stride == 0 ? nullptr : &binding;
    vertex_input.vertexAttributeDescriptionCount = static_cast<std::uint32_t>(attributes.size());
    vertex_input.pVertexAttributeDescriptions = attributes.empty() ? nullptr : attributes.data();

    VkPipelineInputAssemblyStateCreateInfo input_assembly{};
    input_assembly.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    input_assembly.topology = to_vk_topology(desc.topology);

    // Viewport and scissor are dynamic: the render graph sets them per pass and the UI renderer
    // changes scissor per control, which would otherwise need a pipeline per clip rectangle.
    VkPipelineViewportStateCreateInfo viewport_state{};
    viewport_state.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
    viewport_state.viewportCount = 1;
    viewport_state.scissorCount = 1;

    VkPipelineRasterizationStateCreateInfo raster{};
    raster.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
    raster.polygonMode = VK_POLYGON_MODE_FILL;
    raster.cullMode = to_vk_cull(desc.cull);
    // Front faces are counter-clockwise in Vulkan's y-down framebuffer coordinates. Checking this
    // by hand is easy to get backwards: project a block's top face through render::Camera and the
    // signed area of the projected triangle is negative, which is the counter-clockwise side. With
    // VK_FRONT_FACE_CLOCKWISE every terrain face was culled and the device showed only the clear
    // colour; obsidian_render_tests pins the winding so it cannot drift again.
    raster.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    raster.lineWidth = 1.0f;
    // Depth clamp lets the shadow and far-terrain passes keep geometry without a near clip.
    raster.depthClampEnable = VK_FALSE;
    raster.rasterizerDiscardEnable = VK_FALSE;
    raster.depthBiasEnable = VK_FALSE;

    VkPipelineMultisampleStateCreateInfo multisample{};
    multisample.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
    multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

    VkPipelineDepthStencilStateCreateInfo depth{};
    depth.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
    depth.depthTestEnable = desc.depth_test != DepthTest::Disabled ? VK_TRUE : VK_FALSE;
    depth.depthWriteEnable = desc.depth_write ? VK_TRUE : VK_FALSE;
    depth.depthCompareOp = to_vk_compare(desc.depth_test);
    depth.depthBoundsTestEnable = VK_FALSE;
    depth.stencilTestEnable = VK_FALSE;

    VkPipelineColorBlendAttachmentState blend{};
    blend.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                           VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    blend.blendEnable = desc.blend != BlendMode::Opaque ? VK_TRUE : VK_FALSE;
    blend.srcColorBlendFactor = blend_color_factor(desc.blend);
    blend.dstColorBlendFactor = blend_alpha_factor(desc.blend);
    blend.colorBlendOp = VK_BLEND_OP_ADD;
    blend.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
    blend.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    blend.alphaBlendOp = VK_BLEND_OP_ADD;

    VkPipelineColorBlendStateCreateInfo blend_state{};
    blend_state.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    blend_state.attachmentCount = 1;
    blend_state.pAttachments = &blend;

    const std::array<VkDynamicState, 2> dynamic_states{VK_DYNAMIC_STATE_VIEWPORT,
                                                       VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dynamic{};
    dynamic.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
    dynamic.dynamicStateCount = static_cast<std::uint32_t>(dynamic_states.size());
    dynamic.pDynamicStates = dynamic_states.data();

    VkGraphicsPipelineCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    info.stageCount = 2;
    info.pStages = stages;
    info.pVertexInputState = &vertex_input;
    info.pInputAssemblyState = &input_assembly;
    info.pViewportState = &viewport_state;
    info.pRasterizationState = &raster;
    info.pMultisampleState = &multisample;
    info.pDepthStencilState = &depth;
    info.pColorBlendState = &blend_state;
    info.pDynamicState = &dynamic;
    info.layout = layout_;
    info.renderPass = render_pass;
    info.subpass = 0;

    VkPipeline pipeline = VK_NULL_HANDLE;
    const VkResult result = context_.api.create_graphics_pipelines(
        context_.device, VK_NULL_HANDLE, 1, &info, nullptr, &pipeline);
    context_.api.destroy_shader_module(context_.device, vertex_module.value(), nullptr);
    context_.api.destroy_shader_module(context_.device, fragment_module.value(), nullptr);
    if (result != VK_SUCCESS) {
        return error_from("vkCreateGraphicsPipelines(" + desc.name + ")", result);
    }
    OBS_DEBUG("vulkan", "pipeline %s created", desc.name.c_str());
    return pipeline;
}

}  // namespace obsidian::gpu::vulkan
