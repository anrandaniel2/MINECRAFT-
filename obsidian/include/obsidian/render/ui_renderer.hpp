// UI renderer: draw list to vertices to screen.
//
// The UI atlas (pack sprites plus the font atlas) is uploaded once. Each frame the renderer expands
// the draw list into 20-byte UiVertex quads, writes them into a per-frame buffer, and issues one
// draw per batch of consecutive commands that share a pipeline and texture page. Batches are
// scissor-clipped per command so nested scroll views and clipped lists cost no extra state beyond a
// scissor change.
#pragma once

#include <cstdint>
#include <vector>

#include "obsidian/assets/font.hpp"
#include "obsidian/gpu/device.hpp"
#include "obsidian/gpu/vertex.hpp"
#include "obsidian/render/draw_list.hpp"
#include "obsidian/render/pipelines.hpp"

namespace obsidian::render {

struct UiRendererStats {
    std::uint32_t draw_calls = 0;
    std::uint32_t vertices = 0;
    std::uint32_t commands = 0;
    std::uint32_t scissor_changes = 0;
    std::uint64_t vertex_bytes = 0;
};

class UiRenderer {
public:
    UiRenderer(gpu::Device& device, const assets::BitmapFont& font);

    // Creates the font texture, the white texture solid quads sample, and the vertex buffers.
    [[nodiscard]] base::Status initialize();

    // Block sprites (hotbar and inventory icons) come from the terrain atlas, which the renderer
    // owns. Without it those icons sample the font atlas, which is what made them look like glyphs.
    void set_sprite_atlas(gpu::TextureHandle texture, gpu::SamplerHandle sampler) noexcept {
        sprite_atlas_ = texture;
        sprite_sampler_ = sampler;
    }

    // Uploads and records the list. `screen_width`/`screen_height` are in pixels.
    void submit(gpu::CommandEncoder& encoder, const DrawList& list, float screen_width,
                float screen_height, gpu::PipelineHandle textured,
                gpu::PipelineHandle solid);

    void release();

    [[nodiscard]] const UiRendererStats& stats() const noexcept { return stats_; }
    [[nodiscard]] const DrawList& last_list() const noexcept { return last_list_; }

private:
    // Which texture a batch samples. Solid quads sample a plain white texel so a rectangle is a
    // rectangle on every backend, block sprites sample the terrain atlas, text samples the font
    // atlas. The UI fragment shader always multiplies by the sampled texel, so a solid quad that
    // sampled the font atlas used to fill whole panels with stretched glyphs.
    enum class TexturePage : std::uint8_t { White = 0, Sprite = 1, Font = 2 };

    struct Batch {
        std::uint32_t first_vertex = 0;
        std::uint32_t vertex_count = 0;
        Rect2 scissor;
        TexturePage page = TexturePage::White;
    };

    void build_vertices(const DrawList& list, float screen_width, float screen_height);
    void append_quad(Rect2 rect, SpriteRect uv, Color color);

    gpu::Device& device_;
    const assets::BitmapFont& font_;
    gpu::TextureHandle font_texture_{};
    gpu::SamplerHandle font_sampler_{};
    gpu::TextureHandle white_texture_{};
    gpu::SamplerHandle white_sampler_{};
    gpu::TextureHandle sprite_atlas_{};
    gpu::SamplerHandle sprite_sampler_{};
    gpu::BufferHandle vertex_buffer_{};
    std::vector<gpu::UiVertex> vertices_;
    std::vector<Batch> batches_;
    DrawList last_list_;
    UiRendererStats stats_;
    std::uint32_t capacity_bytes_ = 0;
};

}  // namespace obsidian::render
