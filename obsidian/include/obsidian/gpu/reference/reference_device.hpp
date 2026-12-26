// The reference (CPU) graphics device.
//
// It owns real resource lifetimes and a real command stream: buffers, textures, samplers,
// pipelines, passes with explicit load/store, viewport/scissor, blending and depth. Recording a
// frame through it produces the same pixels the Vulkan backend does for the shader maths the
// engine uses, which is why the golden-image suite runs against it.
#pragma once

#include <memory>
#include <vector>

#include "obsidian/base/handle.hpp"
#include "obsidian/gpu/device.hpp"
#include "obsidian/gpu/reference/raster.hpp"

namespace obsidian::gpu::reference {

class ReferenceDevice final : public Device {
public:
    // `max_draw_side` caps the size the world is rasterised at (0 = render at the surface size).
    // When it caps, the world is scaled up into a surface-sized buffer before the overlay is drawn,
    // so UI text and buttons are still native resolution on a tablet panel.
    explicit ReferenceDevice(Extent2D initial_extent = Extent2D{1280, 720},
                             std::uint32_t max_draw_side = 0);
    ~ReferenceDevice() override;

    [[nodiscard]] std::string_view backend_name() const noexcept override { return "reference"; }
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
    void wait_idle() override {}
    [[nodiscard]] base::Status resize(Extent2D extent) override;

    [[nodiscard]] base::Result<std::vector<std::uint8_t>> read_back_color() override;
    [[nodiscard]] const std::vector<std::uint8_t>* cpu_color_buffer() const noexcept override {
        return &rasterizer_.color_pixels();
    }
    [[nodiscard]] CommandEncoder& encoder() override;

    // Test and tooling accessors.
    [[nodiscard]] const Rasterizer& rasterizer() const noexcept { return rasterizer_; }
    [[nodiscard]] const PassDesc* current_pass() const noexcept {
        return in_pass_ ? &current_pass_ : nullptr;
    }
    [[nodiscard]] std::size_t passes_recorded() const noexcept { return passes_recorded_; }

private:
    class Encoder;

    struct BufferResource {
        BufferDesc desc;
        std::vector<std::uint8_t> data;
    };
    struct TextureResource {
        TextureDesc desc;
        std::vector<std::uint8_t> mip0;
    };
    struct SamplerResource {
        SamplerDesc desc;
    };
    struct PipelineResource {
        PipelineDesc desc;
    };

    friend class Encoder;

    // Decodes only the vertices the draw reads: [first_vertex, first_vertex + vertex_count) for a
    // non-indexed draw, or the range the indices reference for an indexed one.
    void draw_vertices(VertexLayoutKind layout, base::ByteSpan vertex_bytes,
                       const std::uint32_t* indices, std::size_t index_count,
                       std::size_t vertex_count, std::size_t first_vertex = 0);
    void apply_pass_state();

    base::Pool<BufferResource, base::BufferTag> buffers_;
    base::Pool<TextureResource, base::TextureTag> textures_;
    base::Pool<SamplerResource, base::SamplerTag> samplers_;
    base::Pool<PipelineResource, base::PipelineTag> pipelines_;

    DeviceCaps caps_;
    DeviceStatistics stats_;
    Rasterizer rasterizer_;
    std::unique_ptr<Encoder> encoder_;

    BufferHandle bound_vertex_buffer_;
    std::uint64_t bound_vertex_offset_ = 0;
    BufferHandle bound_index_buffer_;
    std::uint64_t bound_index_offset_ = 0;
    IndexType bound_index_type_ = IndexType::Uint32;
    PipelineHandle bound_pipeline_;
    TextureHandle bound_textures_[16];
    SamplerHandle bound_samplers_[16];
    SampledTexture bound_atlas_{};
    FrameUniforms frame_uniforms_{};
    bool frame_uniforms_valid_ = false;

    // Sets the world/overlay split from the surface extent and the configured cap.
    void configure_extents();
    // Scales the world into the surface-sized buffer once per frame, before overlay geometry.
    void promote_for_overlay();

    FrameContext frame_;
    PassDesc current_pass_;
    Extent2D extent_;       // surface extent: what begin_frame reports and what the overlay uses
    Extent2D draw_extent_;  // extent the world is rasterised at
    std::uint32_t max_draw_side_ = 0;
    bool promoted_this_frame_ = false;
    bool in_frame_ = false;
    bool in_pass_ = false;
    std::size_t passes_recorded_ = 0;
};

}  // namespace obsidian::gpu::reference
