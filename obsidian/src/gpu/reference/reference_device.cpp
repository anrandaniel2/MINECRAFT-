#include "obsidian/gpu/reference/reference_device.hpp"

#include <algorithm>
#include <cstring>

#include "obsidian/base/log.hpp"

namespace obsidian::gpu::reference {
namespace {

constexpr std::int32_t kMaxBoundTextures = 16;

math::Vec4 read_tint(const DrawPushConstants& constants) noexcept {
    return math::Vec4{constants.tint[0], constants.tint[1], constants.tint[2], constants.tint[3]};
}

math::Mat4 read_model(const DrawPushConstants& constants) noexcept {
    math::Mat4 model;
    std::memcpy(model.m, constants.model, sizeof(float) * 16u);
    return model;
}

std::size_t vertex_stride(VertexLayoutKind layout) noexcept {
    switch (layout) {
        case VertexLayoutKind::Terrain: return sizeof(TerrainVertex);
        case VertexLayoutKind::Entity: return sizeof(EntityVertex);
        case VertexLayoutKind::Ui: return sizeof(UiVertex);
        case VertexLayoutKind::Particle: return sizeof(ParticleVertex);
        case VertexLayoutKind::Sky: break;  // generated in clip space, no source vertices
    }
    return 0u;
}

FragmentState fragment_state_for(const PipelineDesc& pipeline, const DrawPushConstants& push) {
    FragmentState state;
    state.tint = read_tint(push);
    state.unlit = pipeline.shade == ShadeModel::Unlit || pipeline.shade == ShadeModel::Sky;
    state.alpha_cutout = pipeline.shade == ShadeModel::LitCutout;
    state.sample_texture = pipeline.shade != ShadeModel::Sky;
    return state;
}

}  // namespace

// -------------------------------------------------------------------------------------------
// Encoder: turns the command stream into rasteriser calls. Every draw decodes the bound vertex
// buffer with the pipeline's layout, applies the model matrix from push constants and the view
// projection from the frame uniform block, and rasterises.
// -------------------------------------------------------------------------------------------
class ReferenceDevice::Encoder final : public CommandEncoder {
public:
    explicit Encoder(ReferenceDevice& device) : device_(device) {}

    void set_viewport(Rect2D viewport) override { device_.rasterizer_.set_viewport(viewport); }

    void set_scissor(Rect2D scissor) override { device_.rasterizer_.set_scissor(scissor); }

    void bind_pipeline(PipelineHandle pipeline) override {
        device_.bound_pipeline_ = pipeline;
        const PipelineResource* resource = device_.pipelines_.get(pipeline);
        if (resource == nullptr) {
            OBS_ERROR("gpu.reference", "bind_pipeline with an invalid handle");
            return;
        }
        device_.rasterizer_.set_blend(resource->desc.blend);
        device_.rasterizer_.set_depth_state(resource->desc.depth_test, resource->desc.depth_write);
        device_.rasterizer_.set_cull_mode(resource->desc.cull);
    }

    void bind_vertex_buffer(BufferHandle buffer, std::uint64_t offset) override {
        device_.bound_vertex_buffer_ = buffer;
        device_.bound_vertex_offset_ = offset;
    }

    void bind_index_buffer(BufferHandle buffer, std::uint64_t offset, IndexType type) override {
        device_.bound_index_buffer_ = buffer;
        device_.bound_index_offset_ = offset;
        device_.bound_index_type_ = type;
    }

    void bind_uniform_buffer(std::uint32_t slot, BufferHandle buffer, std::uint64_t offset,
                             std::uint64_t size) override {
        if (slot != 0) {
            OBS_WARN("gpu.reference", "uniform slot %u ignored; slot 0 holds frame uniforms",
                     slot);
            return;
        }
        const BufferResource* resource = device_.buffers_.get(buffer);
        if (resource == nullptr || offset + sizeof(FrameUniforms) > resource->data.size() ||
            size < sizeof(FrameUniforms)) {
            OBS_ERROR("gpu.reference", "frame uniform block binding is undersized");
            return;
        }
        std::memcpy(&device_.frame_uniforms_, resource->data.data() + offset,
                    sizeof(FrameUniforms));
        device_.frame_uniforms_valid_ = true;
    }

    void bind_texture(std::uint32_t slot, TextureHandle texture, SamplerHandle sampler) override {
        if (slot >= static_cast<std::uint32_t>(kMaxBoundTextures)) {
            return;
        }
        device_.bound_textures_[slot] = texture;
        device_.bound_samplers_[slot] = sampler;
        if (slot == 0) {
            SampledTexture sampled;
            if (const TextureResource* resource = device_.textures_.get(texture)) {
                sampled.pixels = resource->mip0.data();
                sampled.width = resource->desc.width;
                sampled.height = resource->desc.height;
            }
            if (const SamplerResource* sampler_resource = device_.samplers_.get(sampler)) {
                sampled.filter = sampler_resource->desc.mag_filter;
            }
            device_.bound_atlas_ = sampled;
            device_.rasterizer_.set_texture(sampled);
        }
    }

    void push_constants(const void* data, std::size_t size) override {
        if (data == nullptr || size > sizeof(DrawPushConstants)) {
            OBS_ERROR("gpu.reference", "push constant size %zu exceeds the pipeline layout", size);
            return;
        }
        std::memset(&push_, 0, sizeof(push_));
        std::memcpy(&push_, data, size);
        if (const PipelineResource* pipeline = device_.pipelines_.get(device_.bound_pipeline_)) {
            device_.rasterizer_.set_fragment_state(fragment_state_for(pipeline->desc, push_));
        }
    }

    void draw(std::uint32_t vertex_count, std::uint32_t first_vertex,
              std::uint32_t instance_count) override {
        draw_common(vertex_count, first_vertex, nullptr, 0, instance_count);
    }

    void draw_indexed(std::uint32_t index_count, std::uint32_t first_index,
                      std::int32_t vertex_offset, std::uint32_t instance_count) override {
        const BufferResource* indices = device_.buffers_.get(device_.bound_index_buffer_);
        if (indices == nullptr) {
            OBS_ERROR("gpu.reference", "draw_indexed without an index buffer");
            return;
        }
        const std::uint32_t stride = device_.bound_index_type_ == IndexType::Uint16 ? 2u : 4u;
        const std::uint64_t start =
            device_.bound_index_offset_ + static_cast<std::uint64_t>(first_index) * stride;
        const std::uint64_t needed = start + static_cast<std::uint64_t>(index_count) * stride;
        if (needed > indices->data.size()) {
            OBS_ERROR("gpu.reference", "draw_indexed reads past the index buffer");
            return;
        }
        draw_common(0, static_cast<std::uint32_t>(vertex_offset), indices->data.data() + start,
                    index_count, instance_count);
    }

    [[nodiscard]] const DrawPushConstants& push_constants_state() const noexcept { return push_; }

private:
    void draw_common(std::uint32_t vertex_count, std::uint32_t first_vertex,
                     const std::uint8_t* index_bytes, std::uint32_t index_count,
                     std::uint32_t instance_count) {
        if (!device_.in_pass_) {
            OBS_ERROR("gpu.reference", "draw outside a render pass");
            return;
        }
        const PipelineResource* pipeline = device_.pipelines_.get(device_.bound_pipeline_);
        if (pipeline == nullptr) {
            OBS_ERROR("gpu.reference", "draw without a pipeline");
            return;
        }
        if (pipeline->desc.vertex_layout == VertexLayoutKind::Ui) {
            // Overlay geometry: scale the world up first so the UI lands on the surface-sized
            // buffer at native resolution instead of being drawn small and scaled with the world.
            device_.promote_for_overlay();
        }
        const BufferResource* vertices = device_.buffers_.get(device_.bound_vertex_buffer_);
        if (vertices == nullptr) {
            OBS_ERROR("gpu.reference", "draw without a vertex buffer");
            return;
        }
        if (instance_count == 0) {
            return;
        }

        for (std::uint32_t instance = 0; instance < instance_count; ++instance) {
            // A stale offset would otherwise underflow the byte count into a huge span, which the
            // vertex decode below turns into an impossible allocation.
            if (device_.bound_vertex_offset_ > vertices->data.size()) {
                OBS_ERROR("gpu.reference", "vertex buffer offset past the end of the buffer");
                return;
            }
            base::ByteSpan vertex_bytes{vertices->data.data() + device_.bound_vertex_offset_,
                                        vertices->data.size() - device_.bound_vertex_offset_};
            if (index_bytes != nullptr) {
                // Convert to 32-bit indices once; the rasteriser only consumes uint32.
                const std::uint32_t stride = device_.bound_index_type_ == IndexType::Uint16 ? 2u : 4u;
                index_scratch_.clear();
                index_scratch_.reserve(index_count);
                for (std::uint32_t index = 0; index < index_count; ++index) {
                    std::uint32_t value = 0;
                    if (stride == 2u) {
                        std::uint16_t small = 0;
                        std::memcpy(&small, index_bytes + static_cast<std::size_t>(index) * stride,
                                    sizeof(small));
                        value = small;
                    } else {
                        std::memcpy(&value, index_bytes + static_cast<std::size_t>(index) * stride,
                                    sizeof(value));
                    }
                    index_scratch_.push_back(value + first_vertex);
                }
                device_.draw_vertices(pipeline->desc.vertex_layout, vertex_bytes,
                                      index_scratch_.data(), index_scratch_.size(), 0);
            } else {
                device_.draw_vertices(pipeline->desc.vertex_layout, vertex_bytes, nullptr, 0,
                                      vertex_count, first_vertex);
            }
            device_.stats_.draw_calls += 1;
        }
    }

    ReferenceDevice& device_;
    DrawPushConstants push_{};
    std::vector<std::uint32_t> index_scratch_;
};

// -------------------------------------------------------------------------------------------

ReferenceDevice::ReferenceDevice(Extent2D initial_extent, std::uint32_t max_draw_side)
    : extent_(initial_extent), draw_extent_(initial_extent), max_draw_side_(max_draw_side) {
    caps_.device_name = "Obsidian reference rasteriser";
    caps_.driver_version = "cpu";
    caps_.family = GpuFamily::ImmediateMode;
    caps_.tile_based = false;
    caps_.limits.max_texture_dimension = 16384;
    caps_.limits.max_texture_array_layers = 2048;
    caps_.limits.max_push_constant_bytes = 128;
    caps_.limits.max_framebuffer_width = 16384;
    caps_.limits.max_framebuffer_height = 16384;
    caps_.limits.max_msaa_samples = 1;
    caps_.memory_budget_bytes = 1024ull * 1024ull * 1024ull;
    caps_.preferred_frames_in_flight = 1;
    caps_.max_swapchain_extent = Extent2D{16384, 16384};
    configure_extents();
    encoder_ = std::make_unique<Encoder>(*this);
    std::fill(std::begin(bound_textures_), std::end(bound_textures_), TextureHandle{});
    std::fill(std::begin(bound_samplers_), std::end(bound_samplers_), SamplerHandle{});
}

ReferenceDevice::~ReferenceDevice() = default;

base::Result<BufferHandle> ReferenceDevice::create_buffer(const BufferDesc& desc,
                                                          base::ByteSpan initial) {
    if (desc.size == 0) {
        return base::Error{base::ErrorCode::InvalidArgument, "buffer with zero size"};
    }
    if (initial.size() > desc.size) {
        return base::Error{base::ErrorCode::InvalidArgument,
                           "initial data exceeds the declared buffer size"};
    }
    BufferResource resource;
    resource.desc = desc;
    resource.data.assign(static_cast<std::size_t>(desc.size), 0u);
    if (!initial.empty()) {
        std::memcpy(resource.data.data(), initial.data(), initial.size());
    }
    stats_.buffer_bytes += desc.size;
    return buffers_.insert(std::move(resource));
}

void ReferenceDevice::destroy_buffer(BufferHandle buffer) {
    if (const BufferResource* resource = buffers_.get(buffer)) {
        stats_.buffer_bytes -= resource->desc.size;
        (void)buffers_.erase(buffer);
    }
}

base::Status ReferenceDevice::write_buffer(BufferHandle buffer, std::uint64_t offset,
                                           base::ByteSpan data) {
    BufferResource* resource = buffers_.get(buffer);
    if (resource == nullptr) {
        return base::Error{base::ErrorCode::InvalidArgument, "write to an invalid buffer"};
    }
    if (offset + data.size() > resource->data.size()) {
        return base::Error{base::ErrorCode::InvalidArgument, "write past the buffer end"};
    }
    std::memcpy(resource->data.data() + offset, data.data(), data.size());
    return {};
}

base::Result<TextureHandle> ReferenceDevice::create_texture(const TextureDesc& desc) {
    if (desc.width == 0 || desc.height == 0 || desc.depth == 0) {
        return base::Error{base::ErrorCode::InvalidArgument, "texture with a zero dimension"};
    }
    TextureResource resource;
    resource.desc = desc;
    const std::size_t pixels =
        static_cast<std::size_t>(desc.width) * desc.height * desc.depth;
    resource.mip0.assign(pixels * format_bytes_per_pixel(desc.format), 0u);
    stats_.texture_bytes += resource.mip0.size();
    return textures_.insert(std::move(resource));
}

base::Status ReferenceDevice::upload_texture(TextureHandle texture, base::ByteSpan pixels,
                                             std::uint32_t mip, std::uint32_t layer) {
    TextureResource* resource = textures_.get(texture);
    if (resource == nullptr) {
        return base::Error{base::ErrorCode::InvalidArgument, "upload to an invalid texture"};
    }
    if (mip != 0 || layer != 0) {
        return base::Error{base::ErrorCode::Unsupported,
                           "the reference backend keeps only mip 0, layer 0"};
    }
    const std::size_t expected = static_cast<std::size_t>(resource->desc.width) *
                                 resource->desc.height * resource->desc.depth *
                                 format_bytes_per_pixel(resource->desc.format);
    if (pixels.size() != expected) {
        return base::Error{base::ErrorCode::InvalidArgument,
                           "upload size does not match the texture description"};
    }
    std::memcpy(resource->mip0.data(), pixels.data(), pixels.size());
    return {};
}

void ReferenceDevice::destroy_texture(TextureHandle texture) {
    if (const TextureResource* resource = textures_.get(texture)) {
        stats_.texture_bytes -= resource->mip0.size();
        (void)textures_.erase(texture);
    }
}

base::Result<SamplerHandle> ReferenceDevice::create_sampler(const SamplerDesc& desc) {
    return samplers_.insert(SamplerResource{desc});
}

base::Result<PipelineHandle> ReferenceDevice::create_pipeline(const PipelineDesc& desc) {
    if (pipelines_.size() >= 4096) {
        return base::Error{base::ErrorCode::BudgetExceeded, "pipeline table is full"};
    }
    stats_.pipeline_count += 1;
    return pipelines_.insert(PipelineResource{desc});
}

void ReferenceDevice::set_color_format(Format format) {
    (void)format;
}

void ReferenceDevice::configure_extents() {
    extent_.width = std::max(extent_.width, 1u);
    extent_.height = std::max(extent_.height, 1u);
    draw_extent_ = max_draw_side_ > 0u ? fit_extent(extent_, max_draw_side_) : extent_;
    if (draw_extent_ == extent_) {
        rasterizer_.resize(draw_extent_);
        return;
    }
    rasterizer_.resize(draw_extent_);
    rasterizer_.enable_display_extent(extent_);
    OBS_INFO("gpu.reference", "world %ux%u, overlay %ux%u", draw_extent_.width,
             draw_extent_.height, extent_.width, extent_.height);
}

void ReferenceDevice::promote_for_overlay() {
    if (promoted_this_frame_ || !rasterizer_.has_display_extent() || rasterizer_.promoted()) {
        return;
    }
    rasterizer_.promote_to_display();
    promoted_this_frame_ = true;
}

base::Result<FrameContext> ReferenceDevice::begin_frame() {
    if (in_frame_) {
        return base::Error{base::ErrorCode::InvalidState, "begin_frame called twice"};
    }
    in_frame_ = true;
    frame_.slot = 0;
    frame_.number += 1;
    frame_.extent = extent_;
    frame_.image_index = 0;
    // A frame always starts with the world buffer: the overlay is composited on top of it once the
    // UI geometry arrives, so a frame without UI still presents at the surface size.
    promoted_this_frame_ = false;
    rasterizer_.reset_promotion();
    rasterizer_.set_viewport(Rect2D{Offset2D{0, 0}, draw_extent_});
    rasterizer_.set_scissor(Rect2D{Offset2D{0, 0}, draw_extent_});
    return frame_;
}

base::Status ReferenceDevice::begin_pass(const PassDesc& desc) {
    if (!in_frame_) {
        return base::Error{base::ErrorCode::InvalidState, "begin_pass outside a frame"};
    }
    if (in_pass_) {
        return base::Error{base::ErrorCode::InvalidState, "pass already open"};
    }
    if (desc.color_attachments.empty()) {
        return base::Error{base::ErrorCode::InvalidArgument, "pass without a colour attachment"};
    }
    current_pass_ = desc;
    in_pass_ = true;
    ++passes_recorded_;
    stats_.render_passes += 1;
    apply_pass_state();
    return {};
}

void ReferenceDevice::apply_pass_state() {
    for (const ColorAttachmentDesc& attachment : current_pass_.color_attachments) {
        if (attachment.load == LoadOp::Clear) {
            rasterizer_.clear_color(attachment.clear);
        }
    }
    if (current_pass_.depth_attachment.has_value()) {
        const DepthAttachmentDesc& depth = *current_pass_.depth_attachment;
        if (depth.load == LoadOp::Clear) {
            rasterizer_.clear_depth(depth.clear.depth);
        }
    }
    const Extent2D target_extent = rasterizer_.extent();
    const Rect2D area = current_pass_.render_area.extent.width == 0
                            ? Rect2D{Offset2D{0, 0}, target_extent}
                            : current_pass_.render_area;
    rasterizer_.set_viewport(area);
    rasterizer_.set_scissor(area);
}

base::Status ReferenceDevice::end_pass() {
    if (!in_pass_) {
        return base::Error{base::ErrorCode::InvalidState, "end_pass without a pass"};
    }
    in_pass_ = false;
    return {};
}

base::Status ReferenceDevice::end_frame() {
    if (in_pass_) {
        return base::Error{base::ErrorCode::InvalidState, "end_frame with an open pass"};
    }
    if (!in_frame_) {
        return base::Error{base::ErrorCode::InvalidState, "end_frame without a frame"};
    }
    // No UI was drawn this frame: the world still has to reach the surface-sized buffer the window
    // and the capture read from.
    promote_for_overlay();
    in_frame_ = false;
    return {};
}

base::Status ReferenceDevice::resize(Extent2D extent) {
    extent_ = extent;
    configure_extents();
    return {};
}

base::Result<std::vector<std::uint8_t>> ReferenceDevice::read_back_color() {
    return rasterizer_.color_pixels();
}

CommandEncoder& ReferenceDevice::encoder() { return *encoder_; }

void ReferenceDevice::draw_vertices(VertexLayoutKind layout, base::ByteSpan vertex_bytes,
                                    const std::uint32_t* indices, std::size_t index_count,
                                    std::size_t vertex_count, std::size_t first_vertex) {
    const Encoder& encoder = *encoder_;
    const math::Mat4 model = read_model(encoder.push_constants_state());
    const math::Mat4 view_projection = [this] {
        math::Mat4 matrix;
        std::memcpy(matrix.m, frame_uniforms_.view_projection, sizeof(float) * 16u);
        return matrix;
    }();
    const math::Mat4 model_view_projection = view_projection * model;

    std::vector<RasterVertex> decoded;
    // Atlas texel to normalised UV, exactly as shaders/terrain.vert does with textureSize().
    const float atlas_width =
        bound_atlas_.valid() ? static_cast<float>(bound_atlas_.width) : 256.0f;
    const float atlas_height =
        bound_atlas_.valid() ? static_cast<float>(bound_atlas_.height) : 256.0f;
    const auto shade_terrain = [atlas_width, atlas_height](const TerrainVertex& vertex) {
        RasterVertex result;
        result.uv = math::Vec2{(static_cast<float>(vertex.u) + 0.5f) / atlas_width,
                               (static_cast<float>(vertex.v) + 0.5f) / atlas_height};
        result.color = math::Vec4{static_cast<float>(vertex.tint_r) / 255.0f,
                                  static_cast<float>(vertex.tint_g) / 255.0f,
                                  static_cast<float>(vertex.tint_b) / 255.0f,
                                  static_cast<float>(vertex.tint_a) / 255.0f};
        result.sky_light = static_cast<float>(vertex.sky_light);
        result.block_light = static_cast<float>(vertex.block_light);
        result.ambient_occlusion = static_cast<float>(vertex.ambient_occlusion) / 255.0f;
        result.normal_shade = 1.0f;
        return result;
    };
    const auto shade_ui = [](const UiVertex& vertex) {
        RasterVertex result;
        result.color = math::Vec4{static_cast<float>(vertex.r) / 255.0f,
                                  static_cast<float>(vertex.g) / 255.0f,
                                  static_cast<float>(vertex.b) / 255.0f,
                                  static_cast<float>(vertex.a) / 255.0f};
        result.uv = math::Vec2{vertex.u, vertex.v};
        result.normal_shade = 1.0f;
        return result;
    };

    if (layout == VertexLayoutKind::Sky) {
        // Generated full-screen triangle in clip space.
        decoded.resize(3);
        decoded[0].clip = math::Vec4{-1.0f, -1.0f, 0.0f, 1.0f};
        decoded[1].clip = math::Vec4{3.0f, -1.0f, 0.0f, 1.0f};
        decoded[2].clip = math::Vec4{-1.0f, 3.0f, 0.0f, 1.0f};
        decoded[0].uv = math::Vec2{0.0f, 0.0f};
        decoded[1].uv = math::Vec2{2.0f, 0.0f};
        decoded[2].uv = math::Vec2{0.0f, 2.0f};
        for (RasterVertex& vertex : decoded) {
            vertex.sky_light = 15.0f;
        }
        rasterizer_.draw_triangles(decoded.data(), decoded.size(), nullptr, 3);
        return;
    }

    const std::size_t stride = vertex_stride(layout);
    if (stride == 0u) {
        return;
    }
    const std::size_t available = vertex_bytes.size() / stride;

    // Decode only the vertices this draw reads, not the rest of the bound buffer. A mesh buffer
    // holds every column of terrain and a RasterVertex is many times larger than a source vertex,
    // so decoding the whole buffer allocated tens of megabytes per draw call: on a device that is
    // most of a frame and enough heap churn to matter. `decoded[0]` is source vertex `first`.
    std::vector<std::uint32_t> rebased_indices;
    const std::uint32_t* draw_indices = indices;
    std::size_t draw_index_count = indices != nullptr ? index_count : 0u;
    std::size_t first = 0;
    std::size_t count = 0;
    if (indices != nullptr && index_count > 0u) {
        std::size_t lowest = available;
        std::size_t highest = 0;
        bool used = false;
        for (std::size_t index = 0; index < index_count; ++index) {
            if (indices[index] >= available) {
                continue;
            }
            lowest = std::min(lowest, static_cast<std::size_t>(indices[index]));
            highest = std::max(highest, static_cast<std::size_t>(indices[index]));
            used = true;
        }
        if (!used) {
            return;
        }
        // Indices are re-based onto the decoded range; a dangling one collapses onto vertex 0 of
        // the range where the rasteriser drops the resulting degenerate triangle.
        rebased_indices.resize(index_count);
        for (std::size_t index = 0; index < index_count; ++index) {
            rebased_indices[index] = indices[index] >= available
                                         ? 0u
                                         : static_cast<std::uint32_t>(indices[index] - lowest);
        }
        draw_indices = rebased_indices.data();
        first = lowest;
        count = highest - lowest + 1u;
    } else {
        first = std::min(first_vertex, available);
        const std::size_t remaining = available - first;
        count = vertex_count > 0 ? std::min(vertex_count, remaining) : remaining;
    }
    if (count == 0u) {
        return;
    }
    decoded.resize(count);

    switch (layout) {
        case VertexLayoutKind::Terrain: {
            const auto* source = reinterpret_cast<const TerrainVertex*>(vertex_bytes.data());
            for (std::size_t index = 0; index < count; ++index) {
                const TerrainVertex& vertex = source[first + index];
                RasterVertex& target = decoded[index];
                target = shade_terrain(vertex);
                target.clip = model_view_projection *
                              math::Vec4{vertex.x, vertex.y, vertex.z, 1.0f};
            }
            break;
        }
        case VertexLayoutKind::Entity: {
            const auto* source = reinterpret_cast<const EntityVertex*>(vertex_bytes.data());
            for (std::size_t index = 0; index < count; ++index) {
                const EntityVertex& vertex = source[first + index];
                RasterVertex target;
                target.clip =
                    model_view_projection * math::Vec4{vertex.x, vertex.y, vertex.z, 1.0f};
                target.uv = math::Vec2{static_cast<float>(vertex.u) / 65535.0f,
                                       static_cast<float>(vertex.v) / 65535.0f};
                target.color = math::Vec4{static_cast<float>(vertex.r) / 255.0f,
                                          static_cast<float>(vertex.g) / 255.0f,
                                          static_cast<float>(vertex.b) / 255.0f,
                                          static_cast<float>(vertex.a) / 255.0f};
                target.sky_light = 15.0f;
                decoded[index] = target;
            }
            break;
        }
        case VertexLayoutKind::Ui: {
            const auto* source = reinterpret_cast<const UiVertex*>(vertex_bytes.data());
            const Extent2D overlay_extent = rasterizer_.extent();
            const float width =
                static_cast<float>(overlay_extent.width == 0 ? 1u : overlay_extent.width);
            const float height =
                static_cast<float>(overlay_extent.height == 0 ? 1u : overlay_extent.height);
            for (std::size_t index = 0; index < count; ++index) {
                const UiVertex& vertex = source[first + index];
                RasterVertex target = shade_ui(vertex);
                // Pixel coordinates to clip space, matching shaders/ui.vert.
                target.clip = math::Vec4{(vertex.x / width) * 2.0f - 1.0f,
                                         (vertex.y / height) * 2.0f - 1.0f, 0.0f, 1.0f};
                decoded[index] = target;
            }
            break;
        }
        case VertexLayoutKind::Particle: {
            const auto* source = reinterpret_cast<const ParticleVertex*>(vertex_bytes.data());
            for (std::size_t index = 0; index < count; ++index) {
                const ParticleVertex& vertex = source[first + index];
                RasterVertex target;
                target.clip = view_projection * math::Vec4{vertex.x, vertex.y, vertex.z, 1.0f};
                target.uv = math::Vec2{vertex.u, vertex.v};
                target.color = math::Vec4{static_cast<float>(vertex.r) / 255.0f,
                                          static_cast<float>(vertex.g) / 255.0f,
                                          static_cast<float>(vertex.b) / 255.0f,
                                          static_cast<float>(vertex.a) / 255.0f};
                target.sky_light = 15.0f;
                decoded[index] = target;
            }
            break;
        }
        case VertexLayoutKind::Sky:
            break;
    }

    if (draw_indices != nullptr && draw_index_count > 0u) {
        rasterizer_.draw_triangles(decoded.data(), decoded.size(), draw_indices,
                                   draw_index_count);
    } else {
        rasterizer_.draw_triangles(decoded.data(), decoded.size(), nullptr, decoded.size());
    }
}

}  // namespace obsidian::gpu::reference
