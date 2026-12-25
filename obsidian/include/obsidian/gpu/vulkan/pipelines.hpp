// Graphics pipeline and render-pass cache.
//
// Vulkan 1.1 mobile drivers (all Android GPUs before the 1.3 dynamic-rendering extension) require
// classic render passes, so a pass's attachment configuration becomes a cached `VkRenderPass`
// and its framebuffers follow. Pipelines are keyed on the RHI's `PipelineDesc`, so the renderer
// asks for "terrain.opaque" once and gets a compiled pipeline back for the rest of the session.
//
// Mobile specifics encoded here:
//   * No multisampling by default; a tile-based GPU resolves in tile memory only when it must,
//     and Minecraft's art gains little from MSAA at phone resolution.
//   * Depth is written only by opaque passes and discarded (`DontCare`) at pass end wherever the
//     caller does not need it, which keeps depth in tile memory.
//   * Reversed-Z with GREATER/GREATER_EQUAL so a 512-chunk view keeps precision.
#pragma once

#include <map>
#include <string>
#include <unordered_map>
#include <vector>

#include <vulkan/vulkan.h>

#include "obsidian/base/handle.hpp"
#include "obsidian/base/result.hpp"
#include "obsidian/gpu/device.hpp"
#include "obsidian/gpu/shader.hpp"
#include "obsidian/gpu/vulkan/vulkan_context.hpp"

namespace obsidian::gpu::vulkan {

class ResourceManager;

// Attachment configuration that decides a render pass's compatibility.
struct RenderPassKey {
    Format color_format = Format::Bgra8Unorm;
    Format depth_format = Format::Depth32Float;
    bool has_depth = true;
    LoadOp color_load = LoadOp::Clear;
    StoreOp color_store = StoreOp::Store;
    LoadOp depth_load = LoadOp::Clear;
    StoreOp depth_store = StoreOp::DontCare;
    bool depth_read_only = false;

    [[nodiscard]] std::string describe() const;
    friend bool operator==(const RenderPassKey& a, const RenderPassKey& b) noexcept;
};

class PipelineLibrary {
public:
    PipelineLibrary(Context& context, ResourceManager& resources, const ShaderLibrary& shaders);
    ~PipelineLibrary();
    PipelineLibrary(const PipelineLibrary&) = delete;
    PipelineLibrary& operator=(const PipelineLibrary&) = delete;

    [[nodiscard]] base::Result<PipelineHandle> create(const PipelineDesc& desc);
    [[nodiscard]] VkPipeline pipeline(PipelineHandle handle) const;
    [[nodiscard]] VkPipelineLayout pipeline_layout() const noexcept { return layout_; }
    [[nodiscard]] VkDescriptorSetLayout frame_set_layout() const noexcept {
        return frame_set_layout_;
    }
    [[nodiscard]] VkDescriptorSetLayout texture_set_layout() const noexcept {
        return texture_set_layout_;
    }

    // Returns (and caches) the render pass matching `key`. Created on first use.
    [[nodiscard]] base::Result<VkRenderPass> render_pass(const RenderPassKey& key);
    [[nodiscard]] static RenderPassKey key_for(const PassDesc& pass, Format color_format);

    void set_color_format(Format format) { color_format_ = format; }
    [[nodiscard]] Format color_format() const noexcept { return color_format_; }
    // Rebuilds every pipeline for a new colour format, keeping the handles the renderer holds.
    [[nodiscard]] base::Status rebuild_for_color_format(Format format);

private:
    [[nodiscard]] base::Result<VkPipeline> build(const PipelineDesc& desc, VkRenderPass render_pass);

    Context& context_;
    // The allocator behind the pipeline layouts; kept for the same reason as the shader library.
    [[maybe_unused]] ResourceManager& resources_;
    const ShaderLibrary& shaders_;
    VkDescriptorSetLayout frame_set_layout_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout texture_set_layout_ = VK_NULL_HANDLE;
    VkPipelineLayout layout_ = VK_NULL_HANDLE;
    Format color_format_ = Format::Bgra8Unorm;

    std::map<std::string, VkRenderPass> render_passes_;
    std::vector<std::pair<PipelineDesc, VkPipeline>> pipelines_;
};

}  // namespace obsidian::gpu::vulkan
