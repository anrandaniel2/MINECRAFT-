#include "obsidian/render/ui_renderer.hpp"

#include <algorithm>
#include <cstring>

#include "obsidian/base/log.hpp"

namespace obsidian::render {
namespace {

// Font atlas tile geometry, matching assets::BitmapFont::create_builtin.
constexpr float kGlyphCellWidth = 6.0f;
constexpr float kGlyphCellHeight = 8.0f;
constexpr float kGlyphInkWidth = 5.0f;
constexpr float kGlyphInkHeight = 7.0f;

}  // namespace

UiRenderer::UiRenderer(gpu::Device& device, const assets::BitmapFont& font)
    : device_(device), font_(font) {}

base::Status UiRenderer::initialize() {
    const assets::Image& atlas = font_.atlas();
    if (atlas.empty()) {
        return base::Status{base::ErrorCode::InvalidArgument, "font atlas is empty"};
    }
    gpu::TextureDesc desc;
    desc.name = "ui.font";
    desc.width = atlas.width;
    desc.height = atlas.height;
    desc.format = gpu::Format::Rgba8Unorm;
    desc.usage = gpu::to_bits(gpu::TextureUsage::Sampled) |
                 gpu::to_bits(gpu::TextureUsage::TransferDestination);
    auto texture = device_.create_texture(desc);
    if (!texture) {
        return base::Status{texture.error()};
    }
    font_texture_ = texture.value();
    auto uploaded = device_.upload_texture(font_texture_,
                                           base::ByteSpan{atlas.pixels.data(), atlas.pixels.size()});
    if (!uploaded.ok()) {
        return uploaded;
    }
    gpu::SamplerDesc sampler_desc;
    sampler_desc.min_filter = gpu::FilterMode::Nearest;
    sampler_desc.mag_filter = gpu::FilterMode::Nearest;
    auto sampler = device_.create_sampler(sampler_desc);
    if (sampler) {
        font_sampler_ = sampler.value();
    }
    // A single white texel for solid quads: the UI fragment shader multiplies by the sampled
    // texel, so binding the font atlas for a rectangle stretched glyphs across whole panels.
    gpu::TextureDesc white_desc;
    white_desc.name = "ui.white";
    white_desc.width = 1;
    white_desc.height = 1;
    white_desc.format = gpu::Format::Rgba8Unorm;
    white_desc.usage = gpu::to_bits(gpu::TextureUsage::Sampled) |
                       gpu::to_bits(gpu::TextureUsage::TransferDestination);
    auto white = device_.create_texture(white_desc);
    if (!white) {
        return base::Status{white.error()};
    }
    white_texture_ = white.value();
    const std::uint8_t white_texel[4] = {0xffu, 0xffu, 0xffu, 0xffu};
    auto white_uploaded = device_.upload_texture(
        white_texture_, base::ByteSpan{white_texel, sizeof(white_texel)});
    if (!white_uploaded.ok()) {
        return white_uploaded;
    }
    white_sampler_ = font_sampler_;
    OBS_INFO("render", "ui font atlas %ux%u uploaded", atlas.width, atlas.height);
    return base::Status{};
}

void UiRenderer::append_quad(Rect2 rect, SpriteRect uv, Color color) {
    const auto base_index = static_cast<std::uint32_t>(vertices_.size());
    const auto make = [&](float x, float y, float u, float v) {
        gpu::UiVertex vertex;
        vertex.x = x;
        vertex.y = y;
        vertex.u = u;
        vertex.v = v;
        vertex.r = color.r;
        vertex.g = color.g;
        vertex.b = color.b;
        vertex.a = color.a;
        vertices_.push_back(vertex);
    };
    make(rect.x, rect.y, uv.u0, uv.v0);
    make(rect.right(), rect.y, uv.u1, uv.v0);
    make(rect.right(), rect.bottom(), uv.u1, uv.v1);
    make(rect.x, rect.y, uv.u0, uv.v0);
    make(rect.right(), rect.bottom(), uv.u1, uv.v1);
    make(rect.x, rect.bottom(), uv.u0, uv.v1);
    (void)base_index;
}

void UiRenderer::build_vertices(const DrawList& list, float screen_width, float screen_height) {
    vertices_.clear();
    batches_.clear();
    // The list is authored against a reference resolution; one uniform scale keeps the layout
    // proportional on every device and matches OreUI's design-size scaling behaviour.
    const float scale_x = screen_width / std::max(list.reference_width, 1.0f);
    const float scale_y = screen_height / std::max(list.reference_height, 1.0f);
    const float scale = std::min(scale_x, scale_y);
    const float offset_x = (screen_width - list.reference_width * scale) * 0.5f;
    const float offset_y = (screen_height - list.reference_height * scale) * 0.5f;

    const float atlas_width = static_cast<float>(font_.atlas().width);
    const float atlas_height = static_cast<float>(font_.atlas().height);

    Batch current;
    bool has_batch = false;
    auto flush = [&]() {
        if (has_batch && current.vertex_count > 0) {
            batches_.push_back(current);
        }
        has_batch = false;
    };

    for (const DrawCommand& command : list.commands) {
        TexturePage page = TexturePage::White;
        if (command.kind == DrawKind::Text) {
            page = TexturePage::Font;
        } else if (command.kind == DrawKind::Sprite) {
            page = TexturePage::Sprite;
        }
        if (!has_batch || current.page != page || current.scissor.x != list.scissor.x ||
            current.scissor.y != list.scissor.y) {
            flush();
            current = Batch{};
            current.first_vertex = static_cast<std::uint32_t>(vertices_.size());
            current.page = page;
            current.scissor = list.scissor;
            has_batch = true;
        }
        const auto start_vertex = static_cast<std::uint32_t>(vertices_.size());
        if (command.kind == DrawKind::Solid) {
            append_quad(Rect2{offset_x + command.rect.x * scale, offset_y + command.rect.y * scale,
                              command.rect.width * scale, command.rect.height * scale},
                        SpriteRect{0.0f, 0.0f, 1.0f, 1.0f}, command.color);
        } else if (command.kind == DrawKind::Sprite) {
            append_quad(Rect2{offset_x + command.rect.x * scale, offset_y + command.rect.y * scale,
                              command.rect.width * scale, command.rect.height * scale},
                        command.sprite, command.color);
        } else {
            float pen_x = command.rect.x;
            const float pen_y = command.rect.y;
            // A glyph is 6x8 px with 5x7 of ink, so `text_scale` means "one font pixel is
            // text_scale screen pixels". Every caller measures text as
            // `length * 6 * text_scale`, and this used to halve the drawn size, which left labels
            // tiny in their buttons and titles off-centre against their own centring maths.
            const float glyph_scale = command.text_scale * scale;
            if (command.shadow) {
                // OreUI text uses a one-pixel drop shadow at the same scale.
                float shadow_x = command.rect.x + 1.0f;
                for (const char c : command.text) {
                    const assets::GlyphMetrics& metric = font_.glyph(c);
                    if (c != ' ' && metric.covered) {
                        const float cell_x =
                            static_cast<float>(metric.index % font_.columns()) * kGlyphCellWidth;
                        const float cell_y =
                            static_cast<float>(metric.index / font_.columns()) * kGlyphCellHeight;
                        append_quad(
                            Rect2{offset_x + (shadow_x) * scale,
                                  offset_y + (pen_y + 1.0f) * scale, kGlyphInkWidth * glyph_scale,
                                  kGlyphInkHeight * glyph_scale},
                            SpriteRect{cell_x / atlas_width, cell_y / atlas_height,
                                       (cell_x + kGlyphInkWidth) / atlas_width,
                                       (cell_y + kGlyphInkHeight) / atlas_height},
                            Color::rgba(24, 24, 24, command.color.a));
                    }
                    shadow_x += static_cast<float>(metric.advance) * glyph_scale;
                }
            }
            for (const char c : command.text) {
                const assets::GlyphMetrics& metric = font_.glyph(c);
                if (c != ' ' && metric.covered) {
                    const float cell_x =
                        static_cast<float>(metric.index % font_.columns()) * kGlyphCellWidth;
                    const float cell_y =
                        static_cast<float>(metric.index / font_.columns()) * kGlyphCellHeight;
                    append_quad(Rect2{offset_x + pen_x * scale, offset_y + pen_y * scale,
                                      kGlyphInkWidth * glyph_scale, kGlyphInkHeight * glyph_scale},
                                SpriteRect{cell_x / atlas_width, cell_y / atlas_height,
                                           (cell_x + kGlyphInkWidth) / atlas_width,
                                           (cell_y + kGlyphInkHeight) / atlas_height},
                                command.color);
                }
                pen_x += static_cast<float>(metric.advance) * glyph_scale;
            }
        }
        current.vertex_count += static_cast<std::uint32_t>(vertices_.size()) - start_vertex;
    }
    flush();
    stats_.vertices = static_cast<std::uint32_t>(vertices_.size());
    stats_.commands = static_cast<std::uint32_t>(list.commands.size());
}

void UiRenderer::submit(gpu::CommandEncoder& encoder, const DrawList& list, float screen_width,
                        float screen_height, gpu::PipelineHandle textured_pipeline,
                        gpu::PipelineHandle solid_pipeline) {
    stats_.draw_calls = 0;
    stats_.scissor_changes = 0;
    last_list_ = list;
    if (list.empty()) {
        return;
    }
    build_vertices(list, screen_width, screen_height);
    if (vertices_.empty()) {
        return;
    }
    const std::uint64_t bytes = vertices_.size() * sizeof(gpu::UiVertex);
    if (!vertex_buffer_.valid() || bytes > capacity_bytes_) {
        if (vertex_buffer_.valid()) {
            device_.destroy_buffer(vertex_buffer_);
        }
        gpu::BufferDesc desc;
        desc.name = "ui.vertices";
        desc.size = std::max<std::uint64_t>(bytes * 2u, 64u * 1024u);
        desc.usage = gpu::to_bits(gpu::BufferUsage::Vertex);
        desc.memory = gpu::MemoryKind::Upload;
        desc.persistent = false;
        auto buffer = device_.create_buffer(desc);
        if (!buffer) {
            OBS_WARN("render", "ui vertex buffer failed: %s",
                     std::string(buffer.error().message()).c_str());
            return;
        }
        vertex_buffer_ = buffer.value();
        capacity_bytes_ = static_cast<std::uint32_t>(desc.size);
    }
    const base::ByteSpan span{reinterpret_cast<const std::uint8_t*>(vertices_.data()),
                              static_cast<std::size_t>(bytes)};
    const auto written = device_.write_buffer(vertex_buffer_, 0, span);
    if (!written.ok()) {
        OBS_WARN("render", "ui vertex write failed");
        return;
    }
    stats_.vertex_bytes = bytes;

    for (const Batch& batch : batches_) {
        if (batch.vertex_count == 0) {
            continue;
        }
        if (batch.scissor.width > 0.0f && batch.scissor.height > 0.0f) {
            gpu::Rect2D scissor;
            scissor.offset.x = static_cast<std::int32_t>(batch.scissor.x);
            scissor.offset.y = static_cast<std::int32_t>(batch.scissor.y);
            scissor.extent.width = static_cast<std::uint32_t>(std::max(batch.scissor.width, 1.0f));
            scissor.extent.height = static_cast<std::uint32_t>(std::max(batch.scissor.height, 1.0f));
            encoder.set_scissor(scissor);
            ++stats_.scissor_changes;
        }
        encoder.bind_vertex_buffer(vertex_buffer_);
        switch (batch.page) {
            case TexturePage::Font:
                encoder.bind_pipeline(textured_pipeline);
                encoder.bind_texture(0, font_texture_, font_sampler_);
                break;
            case TexturePage::Sprite:
                // Without the block atlas the icons would sample glyphs, which is worse than a
                // flat tint, so only bind the sprite texture when the renderer supplied it.
                if (sprite_atlas_.valid()) {
                    encoder.bind_pipeline(textured_pipeline);
                    encoder.bind_texture(0, sprite_atlas_, sprite_sampler_);
                } else {
                    encoder.bind_pipeline(solid_pipeline);
                    encoder.bind_texture(0, white_texture_, white_sampler_);
                }
                break;
            case TexturePage::White:
            default:
                encoder.bind_pipeline(solid_pipeline);
                encoder.bind_texture(0, white_texture_, white_sampler_);
                break;
        }
        encoder.draw(batch.vertex_count, batch.first_vertex);
        ++stats_.draw_calls;
    }
}

void UiRenderer::release() {
    if (vertex_buffer_.valid()) {
        device_.destroy_buffer(vertex_buffer_);
        vertex_buffer_ = {};
    }
    if (font_texture_.valid()) {
        device_.destroy_texture(font_texture_);
        font_texture_ = {};
    }
    capacity_bytes_ = 0;
    vertices_.clear();
    batches_.clear();
}

}  // namespace obsidian::render
