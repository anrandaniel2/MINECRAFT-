// Deterministic CPU rasteriser behind the reference backend.
//
// It implements the same fixed-function state the Vulkan backend configures (viewport, scissor,
// blending, reversed-Z depth, cull mode, nearest/linear sampling) and the same fragment maths the
// GLSL shaders use, so a golden image produced here matches what a phone renders.
//
// This is not a fallback for shipping on devices: it is the verification path for CI, golden
// image regression, and agents or phones without a Vulkan surface.
#pragma once

#include <cstdint>
#include <vector>

#include "obsidian/gpu/types.hpp"
#include "obsidian/gpu/vertex.hpp"
#include "obsidian/math/vec.hpp"

namespace obsidian::gpu::reference {

// A vertex after the vertex shader stage: clip-space position plus fragment inputs.
struct RasterVertex {
    math::Vec4 clip;
    math::Vec2 uv;
    math::Vec4 color;
    // Interpolated lighting terms. Terrain fills sky/block light; other pipelines leave them at
    // 15/0 so the same fragment path lights everything correctly.
    float sky_light = 15.0f;
    float block_light = 0.0f;
    float ambient_occlusion = 1.0f;
    float normal_shade = 1.0f;
};

// What the fragment stage needs from the frame/pipeline state.
struct FragmentState {
    math::Vec4 tint{1.0f, 1.0f, 1.0f, 1.0f};
    float sky_light_scale = 1.0f;
    float block_light_scale = 1.0f;
    float ambient_floor = 0.06f;
    bool unlit = false;        // UI, sky and emissive quads skip lighting
    bool alpha_cutout = false; // foliage/leaves: discard below 0.5 alpha
    bool sample_texture = true;
};

struct SampledTexture {
    const std::uint8_t* pixels = nullptr;  // RGBA8, tightly packed
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    FilterMode filter = FilterMode::Nearest;

    [[nodiscard]] bool valid() const noexcept { return pixels != nullptr && width > 0 && height > 0; }
};

class Rasterizer {
public:
    void resize(Extent2D extent);
    [[nodiscard]] Extent2D extent() const noexcept { return extent_; }

    // Two-resolution rendering. The fallback draws the world at a size the CPU can carry and the
    // overlay (UI, chat, hotbar) at the surface size on top of it: text and buttons stay crisp on a
    // tablet panel while the terrain is scaled up. `enable_display_extent` reserves the full-size
    // buffer; `promote_to_display` scales the world into it once and continues drawing there.
    void enable_display_extent(Extent2D display_extent);
    void promote_to_display();
    [[nodiscard]] bool has_display_extent() const noexcept { return display_extent_.width > 0u; }
    [[nodiscard]] bool promoted() const noexcept { return promoted_; }
    // Returns the rasteriser to the world-sized buffer at the start of a frame, so the next world
    // pass draws small again and the overlay is composited once more.
    void reset_promotion();

    void clear_color(const ColorClear& clear);
    void clear_depth(float depth);

    void set_viewport(Rect2D viewport);
    void set_scissor(Rect2D scissor);
    void set_blend(BlendMode blend) noexcept { blend_ = blend; }
    void set_depth_state(DepthTest test, bool write) noexcept {
        depth_test_ = test;
        depth_write_ = write;
    }
    void set_cull_mode(CullMode cull) noexcept { cull_ = cull; }
    void set_texture(SampledTexture texture) noexcept { texture_ = texture; }
    void set_fragment_state(const FragmentState& state) noexcept { fragment_ = state; }

    // Rasterises a triangle list. Vertices are referenced in order; `indices` may be null, in
    // which case the vertices are consumed sequentially.
    void draw_triangles(const RasterVertex* vertices, std::size_t vertex_count,
                        const std::uint32_t* indices, std::size_t index_count);

    [[nodiscard]] const std::vector<std::uint8_t>& color_pixels() const noexcept { return color_; }
    [[nodiscard]] std::uint32_t drawn_triangles() const noexcept { return drawn_triangles_; }

private:
    struct ScreenVertex {
        float x = 0.0f;
        float y = 0.0f;
        float z = 0.0f;         // reversed-Z: 0 far, 1 near
        float w = 1.0f;
        RasterVertex source;
    };

    [[nodiscard]] ScreenVertex to_screen(const RasterVertex& vertex) const noexcept;
    void raster_triangle(const ScreenVertex& a, const ScreenVertex& b, const ScreenVertex& c);
    [[nodiscard]] math::Vec4 sample(const math::Vec2& uv) const noexcept;
    void write_fragment(std::int32_t x, std::int32_t y, float depth, const math::Vec4& color);

    Extent2D extent_{1, 1};
    Extent2D draw_extent_{1, 1};   // size the world is rasterised at while compositing
    Extent2D display_extent_{0, 0};  // surface size of the overlay; 0 disables compositing
    bool promoted_ = false;
    std::vector<std::uint8_t> color_;
    std::vector<std::uint8_t> display_color_;
    std::vector<float> depth_;
    std::vector<RasterVertex> scratch_;

    Rect2D viewport_{};
    Rect2D scissor_{};
    BlendMode blend_ = BlendMode::Opaque;
    DepthTest depth_test_ = DepthTest::GreaterEqual;
    bool depth_write_ = true;
    CullMode cull_ = CullMode::Back;
    SampledTexture texture_{};
    FragmentState fragment_{};
    std::uint32_t drawn_triangles_ = 0;
};

// Blends `source` over `destination` using the pipeline's blend mode; exposed for tests.
[[nodiscard]] math::Vec4 blend_pixels(BlendMode mode, const math::Vec4& destination,
                                      const math::Vec4& source) noexcept;

// Writes an RGBA8 image as a PNG with stored (uncompressed) deflate blocks. Goldens stay
// human-readable and diffable in a browser without pulling a compression dependency into the
// engine.
[[nodiscard]] bool write_png(const char* path, Extent2D extent,
                             const std::vector<std::uint8_t>& rgba8);

// Reads a PNG written by `write_png`. Any other PNG encoding is rejected, which keeps golden
// verification self-contained.
[[nodiscard]] bool read_png(const char* path, Extent2D& extent, std::vector<std::uint8_t>& rgba8);

}  // namespace obsidian::gpu::reference
