// The shipped Vulkan device: instance/device creation, frame pacing, descriptor management and
// command recording.
//
// Frame structure on mobile:
//   * Two frames in flight with a fence each. Three would raise latency on a phone compositor
//     and pressure memory that the chunk pipeline wants for meshes.
//   * One command pool per frame slot, reset wholesale instead of freeing buffers.
//   * One descriptor pool per frame slot, reset every frame; sets are allocated per pass so the
//     texture array can be rewritten without invalidating a submitted set.
//   * Uploads (textures, mesh data) are staged through host-visible memory inside the frame that
//     consumes them, and freed after the fence for that frame signals.
#pragma once

#include <array>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include <vulkan/vulkan.h>

#include "obsidian/gpu/device.hpp"
#include "obsidian/gpu/shader.hpp"
#include "obsidian/gpu/vulkan/pipelines.hpp"
#include "obsidian/gpu/vulkan/resources.hpp"
#include "obsidian/gpu/vulkan/swapchain.hpp"
#include "obsidian/gpu/vulkan/vulkan_context.hpp"

namespace obsidian::gpu::vulkan {

struct VulkanDeviceOptions {
    SurfaceInfo surface;
    bool enable_validation = false;
    // Preferred swapchain format; the device falls back when the surface cannot provide it.
    Format preferred_format = Format::Bgra8Unorm;
    std::uint32_t frames_in_flight = 2;
    std::string application_name = "Obsidian";
};

class VulkanDevice final : public Device {
public:
    ~VulkanDevice() override;

    // Creates the instance, selects a physical device, creates the logical device and the
    // swapchain. Returns `Unsupported` when no Vulkan driver is present so the caller can fall
    // back to the reference backend instead of failing to start.
    [[nodiscard]] static base::Result<std::unique_ptr<VulkanDevice>> create(
        const VulkanDeviceOptions& options, const ShaderLibrary& shaders);

    [[nodiscard]] std::string_view backend_name() const noexcept override { return "vulkan"; }
    [[nodiscard]] const DeviceCaps& caps() const noexcept override { return caps_; }
    [[nodiscard]] DeviceStatistics statistics() const noexcept override { return stats_; }

    [[nodiscard]] base::Result<BufferHandle> create_buffer(const BufferDesc& desc,
                                                           base::ByteSpan initial) override;
    void destroy_buffer(BufferHandle buffer) override;
    [[nodiscard]] base::Status write_buffer(BufferHandle buffer, std::uint64_t offset,
                                            base::ByteSpan data) override;
    [[nodiscard]] base::Result<TextureHandle> create_texture(const TextureDesc& desc) override;
    [[nodiscard]] base::Status upload_texture(TextureHandle texture, base::ByteSpan pixels,
                                              std::uint32_t mip, std::uint32_t layer) override;
    void destroy_texture(TextureHandle texture) override;
    [[nodiscard]] base::Result<SamplerHandle> create_sampler(const SamplerDesc& desc) override;
    [[nodiscard]] base::Result<PipelineHandle> create_pipeline(const PipelineDesc& desc) override;
    void set_color_format(Format format) override;

    [[nodiscard]] base::Result<FrameContext> begin_frame() override;
    [[nodiscard]] base::Status begin_pass(const PassDesc& desc) override;
    [[nodiscard]] base::Status end_pass() override;
    [[nodiscard]] base::Status end_frame() override;
    void wait_idle() override;
    [[nodiscard]] base::Status resize(Extent2D extent) override;
    [[nodiscard]] base::Result<std::vector<std::uint8_t>> read_back_color() override;
    [[nodiscard]] CommandEncoder& encoder() override;

    [[nodiscard]] const Context& context() const noexcept { return context_; }
    [[nodiscard]] ResourceManager& resources() noexcept { return *resources_; }
    [[nodiscard]] Swapchain& swapchain() noexcept { return *swapchain_; }
    // True when the backend could not create a surface and renders offscreen.
    [[nodiscard]] bool headless() const noexcept { return swapchain_->headless(); }
    // The command buffer of the frame slot being recorded; the encoder forwards to it.
    [[nodiscard]] VkCommandBuffer command_buffer() const;

private:
    class Encoder;

    explicit VulkanDevice(const ShaderLibrary& shaders);

    [[nodiscard]] base::Status create_instance(const VulkanDeviceOptions& options);
    [[nodiscard]] base::Status pick_physical_device();
    [[nodiscard]] base::Status create_logical_device(const VulkanDeviceOptions& options);
    void resolve_capabilities();
    [[nodiscard]] base::Status create_frame_resources();
    void destroy_frame_resources();

    [[nodiscard]] VkFramebuffer framebuffer_for(const std::string& key, VkRenderPass pass,
                                                VkImageView color, VkImageView depth);
    void update_texture_set();

    friend class Encoder;

    // Held so the device outlives the library it was built with; pipelines read it themselves.
    [[maybe_unused]] const ShaderLibrary& shaders_;
    Context context_;
    DeviceCaps caps_;
    DeviceStatistics stats_;
    std::unique_ptr<ResourceManager> resources_;
    std::unique_ptr<Swapchain> swapchain_;
    std::unique_ptr<PipelineLibrary> pipelines_;
    std::unique_ptr<Encoder> encoder_;

    struct FrameResources {
        VkCommandPool command_pool = VK_NULL_HANDLE;
        VkCommandBuffer command_buffer = VK_NULL_HANDLE;
        VkFence fence = VK_NULL_HANDLE;
        VkSemaphore image_available = VK_NULL_HANDLE;
        VkSemaphore render_finished = VK_NULL_HANDLE;
        VkDescriptorPool descriptor_pool = VK_NULL_HANDLE;
        VkDescriptorSet frame_set = VK_NULL_HANDLE;
        BufferHandle uniform_buffer{};
        void* uniform_mapped = nullptr;
    };
    std::vector<FrameResources> frames_;
    std::vector<FrameResources> spare_frames_;  // resources awaiting teardown after a resize
    std::uint32_t frame_slot_ = 0;
    std::uint32_t frames_in_flight_ = 2;

    // Per-pass state.
    VkRenderPass active_render_pass_ = VK_NULL_HANDLE;
    VkDescriptorSet pass_texture_set_ = VK_NULL_HANDLE;
    bool pass_open_ = false;
    bool frame_open_ = false;
    std::uint32_t active_image_ = 0;
    FrameContext frame_{};

    // Bound state the encoder tracks so it can rebuild descriptor sets lazily.
    TextureHandle bound_textures_[16]{};
    SamplerHandle bound_sampler_{};
    bool texture_set_dirty_ = false;
    PipelineHandle bound_pipeline_{};
    VkPipeline bound_vk_pipeline_ = VK_NULL_HANDLE;
    BufferHandle bound_vertex_buffer_{};
    std::uint64_t bound_vertex_offset_ = 0;
    BufferHandle bound_index_buffer_{};
    std::uint64_t bound_index_offset_ = 0;
    VkIndexType bound_index_type_ = VK_INDEX_TYPE_UINT32;
    bool uniform_bound_ = false;

    std::unordered_map<std::string, VkFramebuffer> framebuffers_;

    // Offscreen depth target shared by every 3D pass in a frame.
    TextureHandle depth_target_{};

    // Readback staging.
    BufferHandle readback_buffer_{};
    std::string device_name_;
};

}  // namespace obsidian::gpu::vulkan
