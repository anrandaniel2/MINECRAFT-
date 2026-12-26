// The graphics device interface every backend implements.
//
// Two backends exist and both are first-class:
//
//   * `vulkan::VulkanDevice` - the shipped renderer, written directly against Vulkan 1.1+ core
//     with mobile extension use gated at runtime.
//   * `reference::ReferenceDevice` - a deterministic CPU rasteriser. It is not a stub: it
//     implements the same command stream, so UI screens, terrain meshes and particle batches
//     can be rendered and compared pixel by pixel in CI on machines without a GPU (and on
//     agents, phones without a surface, and in screenshot regression tests).
//
// Command recording is explicit and immutable-once-submitted. A frame is: begin_frame ->
// (begin_pass -> record -> end_pass)* -> end_frame. The graph in `obsidian/graph` drives that
// sequence; renderers never touch the device directly.
#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "obsidian/base/bytes.hpp"
#include "obsidian/base/handle.hpp"
#include "obsidian/base/result.hpp"
#include "obsidian/gpu/types.hpp"

namespace obsidian::gpu {

using base::BufferHandle;
using base::PipelineHandle;
using base::SamplerHandle;
using base::TextureHandle;

// Identifies the frame currently being recorded. Backends keep `frames_in_flight` slots; a
// renderer may only touch resources owned by the frame it is recording.
struct FrameContext {
    std::uint32_t slot = 0;         // frame-in-flight index
    std::uint64_t number = 0;       // monotonically increasing frame number
    Extent2D extent;                // swapchain extent for this frame
    std::uint32_t image_index = 0;  // swapchain image being written (0 for offscreen)
};

struct PassDesc {
    std::string name;
    std::vector<ColorAttachmentDesc> color_attachments;
    std::optional<DepthAttachmentDesc> depth_attachment;
    Rect2D render_area;
    // Debug label colour, used by GPU capture tools and the reference backend's pass trace.
    std::uint32_t marker_color = 0xff808080u;
};

// Records one pass's draw stream. Implementations validate state (every draw must have a
// pipeline, a vertex buffer and matching push-constant size) and report violations through the
// device's error channel rather than silently drawing nothing.
class CommandEncoder {
public:
    CommandEncoder() = default;
    virtual ~CommandEncoder() = default;
    CommandEncoder(const CommandEncoder&) = delete;
    CommandEncoder& operator=(const CommandEncoder&) = delete;

    virtual void set_viewport(Rect2D viewport) = 0;
    virtual void set_scissor(Rect2D scissor) = 0;
    virtual void bind_pipeline(PipelineHandle pipeline) = 0;
    virtual void bind_vertex_buffer(BufferHandle buffer, std::uint64_t offset = 0) = 0;
    virtual void bind_index_buffer(BufferHandle buffer, std::uint64_t offset = 0,
                                   IndexType type = IndexType::Uint32) = 0;
    virtual void bind_uniform_buffer(std::uint32_t slot, BufferHandle buffer,
                                     std::uint64_t offset, std::uint64_t size) = 0;
    virtual void bind_texture(std::uint32_t slot, TextureHandle texture,
                              SamplerHandle sampler) = 0;
    virtual void push_constants(const void* data, std::size_t size) = 0;
    virtual void draw(std::uint32_t vertex_count, std::uint32_t first_vertex = 0,
                      std::uint32_t instance_count = 1) = 0;
    virtual void draw_indexed(std::uint32_t index_count, std::uint32_t first_index = 0,
                              std::int32_t vertex_offset = 0,
                              std::uint32_t instance_count = 1) = 0;
};

class Device {
public:
    Device() = default;
    virtual ~Device() = default;
    Device(const Device&) = delete;
    Device& operator=(const Device&) = delete;

    [[nodiscard]] virtual std::string_view backend_name() const noexcept = 0;
    [[nodiscard]] virtual const DeviceCaps& caps() const noexcept = 0;
    [[nodiscard]] virtual DeviceStatistics statistics() const noexcept = 0;

    // --- resources -----------------------------------------------------------------------
    [[nodiscard]] virtual base::Result<BufferHandle> create_buffer(const BufferDesc& desc,
                                                                   base::ByteSpan initial = {}) = 0;
    virtual void destroy_buffer(BufferHandle buffer) = 0;
    [[nodiscard]] virtual base::Status write_buffer(BufferHandle buffer, std::uint64_t offset,
                                                    base::ByteSpan data) = 0;

    [[nodiscard]] virtual base::Result<TextureHandle> create_texture(const TextureDesc& desc) = 0;
    [[nodiscard]] virtual base::Status upload_texture(TextureHandle texture, base::ByteSpan pixels,
                                                      std::uint32_t mip = 0,
                                                      std::uint32_t layer = 0) = 0;
    virtual void destroy_texture(TextureHandle texture) = 0;

    [[nodiscard]] virtual base::Result<SamplerHandle> create_sampler(const SamplerDesc& desc) = 0;
    [[nodiscard]] virtual base::Result<PipelineHandle> create_pipeline(
        const PipelineDesc& desc) = 0;
    // Recreates every pipeline for a new colour format (surface change). Pipelines keyed by
    // name survive; their VkPipeline objects are rebuilt.
    virtual void set_color_format(Format format) = 0;

    // --- frame lifecycle -------------------------------------------------------------------
    [[nodiscard]] virtual base::Result<FrameContext> begin_frame() = 0;
    [[nodiscard]] virtual base::Status begin_pass(const PassDesc& desc) = 0;
    [[nodiscard]] virtual base::Status end_pass() = 0;
    // Submits the recorded frame and presents it. Returns `SurfaceLost` when the swapchain must
    // be recreated, which the caller handles by calling `resize` and continuing.
    [[nodiscard]] virtual base::Status end_frame() = 0;
    virtual void wait_idle() = 0;
    [[nodiscard]] virtual base::Status resize(Extent2D extent) = 0;

    // --- readback ---------------------------------------------------------------------------
    // Copies the current frame's final colour attachment into RGBA8. The reference backend
    // implements it exactly; the Vulkan backend reads the presented image back through a staging
    // buffer, which is what screenshot regression tests use on device.
    [[nodiscard]] virtual base::Result<std::vector<std::uint8_t>> read_back_color() = 0;

    // The last frame's RGBA8 pixels, borrowed rather than copied, for backends that draw on the CPU
    // and therefore have to hand the frame to the platform themselves. Null on a GPU backend, which
    // presents through its swapchain.
    [[nodiscard]] virtual const std::vector<std::uint8_t>* cpu_color_buffer() const noexcept {
        return nullptr;
    }

    [[nodiscard]] virtual CommandEncoder& encoder() = 0;
};

// Convenience: a device-agnostic way to know whether a device is a null/reference device, used
// to decide whether a benchmark run is a hardware measurement or a CPU-path measurement.
[[nodiscard]] inline bool is_reference_backend(const Device& device) noexcept {
    return device.backend_name() == "reference";
}

}  // namespace obsidian::gpu
