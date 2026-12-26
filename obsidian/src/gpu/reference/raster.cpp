#include "obsidian/gpu/reference/raster.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <numeric>

namespace obsidian::gpu::reference {
namespace {

math::Vec4 lerp4(const math::Vec4& a, const math::Vec4& b, float t) noexcept {
    return math::Vec4{a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t,
                      a.w + (b.w - a.w) * t};
}

float edge_function(float ax, float ay, float bx, float by, float px, float py) noexcept {
    return (px - ax) * (by - ay) - (py - ay) * (bx - ax);
}

std::uint8_t to_unorm8(float value) noexcept {
    const float clamped = math::clamp(value, 0.0f, 1.0f);
    return static_cast<std::uint8_t>(clamped * 255.0f + 0.5f);
}

// Sutherland-Hodgman clip against one homogeneous plane; keeps the part where `distance >= 0`.
using VertexList = std::vector<RasterVertex>;

float plane_distance(const RasterVertex& vertex, int plane) noexcept {
    const math::Vec4& clip = vertex.clip;
    switch (plane) {
        case 0:
            return clip.x + clip.w;  // left
        case 1:
            return clip.w - clip.x;  // right
        case 2:
            return clip.y + clip.w;  // bottom
        case 3:
            return clip.w - clip.y;  // top
        case 4:
            return clip.z;           // near ([0,1] depth)
        default:
            return clip.w - clip.z;  // far
    }
}

RasterVertex interpolate(const RasterVertex& a, const RasterVertex& b, float t) noexcept {
    RasterVertex result;
    result.clip = lerp4(a.clip, b.clip, t);
    result.uv = a.uv + (b.uv - a.uv) * t;
    result.color = lerp4(a.color, b.color, t);
    result.sky_light = a.sky_light + (b.sky_light - a.sky_light) * t;
    result.block_light = a.block_light + (b.block_light - a.block_light) * t;
    result.ambient_occlusion =
        a.ambient_occlusion + (b.ambient_occlusion - a.ambient_occlusion) * t;
    result.normal_shade = a.normal_shade + (b.normal_shade - a.normal_shade) * t;
    return result;
}

void clip_against(VertexList& input, VertexList& output, int plane) {
    output.clear();
    if (input.empty()) {
        return;
    }
    for (std::size_t index = 0; index < input.size(); ++index) {
        const RasterVertex& current = input[index];
        const RasterVertex& next = input[(index + 1) % input.size()];
        const float current_distance = plane_distance(current, plane);
        const float next_distance = plane_distance(next, plane);
        if (current_distance >= 0.0f) {
            output.push_back(current);
        }
        if ((current_distance >= 0.0f) != (next_distance >= 0.0f)) {
            const float denominator = current_distance - next_distance;
            if (std::abs(denominator) > 1e-9f) {
                output.push_back(interpolate(current, next, current_distance / denominator));
            }
        }
    }
}

std::uint32_t crc32(const std::uint8_t* data, std::size_t length) noexcept {
    static std::uint32_t table[256]{};
    static bool initialized = false;
    if (!initialized) {
        for (std::uint32_t index = 0; index < 256; ++index) {
            std::uint32_t value = index;
            for (int bit = 0; bit < 8; ++bit) {
                value = (value & 1u) != 0u ? (0xedb88320u ^ (value >> 1u)) : (value >> 1u);
            }
            table[index] = value;
        }
        initialized = true;
    }
    std::uint32_t result = 0xffffffffu;
    for (std::size_t index = 0; index < length; ++index) {
        result = table[(result ^ data[index]) & 0xffu] ^ (result >> 8u);
    }
    return result ^ 0xffffffffu;
}

std::uint32_t adler32(const std::uint8_t* data, std::size_t length) noexcept {
    std::uint32_t a = 1;
    std::uint32_t b = 0;
    for (std::size_t index = 0; index < length; ++index) {
        a = (a + data[index]) % 65521u;
        b = (b + a) % 65521u;
    }
    return (b << 16u) | a;
}

void put_u32(std::vector<std::uint8_t>& out, std::uint32_t value) {
    out.push_back(static_cast<std::uint8_t>((value >> 24u) & 0xffu));
    out.push_back(static_cast<std::uint8_t>((value >> 16u) & 0xffu));
    out.push_back(static_cast<std::uint8_t>((value >> 8u) & 0xffu));
    out.push_back(static_cast<std::uint8_t>(value & 0xffu));
}

void put_chunk(std::vector<std::uint8_t>& out, const char type[4],
               const std::vector<std::uint8_t>& payload) {
    put_u32(out, static_cast<std::uint32_t>(payload.size()));
    const std::size_t start = out.size();
    out.insert(out.end(), type, type + 4);
    out.insert(out.end(), payload.begin(), payload.end());
    put_u32(out, crc32(out.data() + start, out.size() - start));
}

}  // namespace

math::Vec4 blend_pixels(BlendMode mode, const math::Vec4& destination,
                        const math::Vec4& source) noexcept {
    switch (mode) {
        case BlendMode::Opaque:
            return source;
        case BlendMode::AlphaBlend:
        case BlendMode::PremultipliedAlpha: {
            const float alpha = mode == BlendMode::PremultipliedAlpha
                                    ? source.w
                                    : math::clamp(source.w, 0.0f, 1.0f);
            const float source_rgb_r = mode == BlendMode::PremultipliedAlpha
                                           ? source.x
                                           : source.x * alpha;
            const float source_rgb_g = mode == BlendMode::PremultipliedAlpha
                                           ? source.y
                                           : source.y * alpha;
            const float source_rgb_b = mode == BlendMode::PremultipliedAlpha
                                           ? source.z
                                           : source.z * alpha;
            const float inverse = 1.0f - alpha;
            return math::Vec4{source_rgb_r + destination.x * inverse,
                              source_rgb_g + destination.y * inverse,
                              source_rgb_b + destination.z * inverse,
                              alpha + destination.w * inverse};
        }
        case BlendMode::Additive:
            return math::Vec4{destination.x + source.x * source.w,
                              destination.y + source.y * source.w,
                              destination.z + source.z * source.w,
                              math::clamp(destination.w + source.w, 0.0f, 1.0f)};
    }
    return source;
}

void Rasterizer::enable_display_extent(Extent2D display_extent) {
    display_extent_.width = std::max(display_extent.width, 1u);
    display_extent_.height = std::max(display_extent.height, 1u);
    display_color_.assign(static_cast<std::size_t>(display_extent_.width) *
                              static_cast<std::size_t>(display_extent_.height) * 4u,
                          0u);
    promoted_ = false;
}

void Rasterizer::reset_promotion() {
    if (!promoted_) {
        return;
    }
    // Swap the buffers back: the world draws into the small one next frame and the surface-sized
    // one is free to be filled by the next composite.
    color_.swap(display_color_);
    extent_ = draw_extent_;
    viewport_ = Rect2D{Offset2D{0, 0}, extent_};
    scissor_ = viewport_;
    promoted_ = false;
}

void Rasterizer::promote_to_display() {
    if (display_extent_.width == 0u || promoted_) {
        return;
    }
    const std::size_t source_bytes =
        static_cast<std::size_t>(extent_.width) * static_cast<std::size_t>(extent_.height) * 4u;
    if (color_.size() < source_bytes) {
        return;
    }
    draw_extent_ = extent_;
    const std::uint32_t source_width = extent_.width;
    const std::uint32_t source_height = extent_.height;
    const std::uint32_t target_width = display_extent_.width;
    const std::uint32_t target_height = display_extent_.height;

    // Nearest neighbour on rows: expand one source row into a scratch row, then copy it to every
    // destination row that maps to it. Copying whole rows moves four bytes per target pixel through
    // memcpy instead of a division and four stores per pixel, which is what keeps a full-panel
    // composite cheap next to the world itself. Nearest also keeps block edges sharp instead of
    // smearing them across the upscale.
    std::vector<std::uint32_t> columns(target_width);
    for (std::uint32_t x = 0; x < target_width; ++x) {
        columns[x] = std::min(source_width - 1u, (x * source_width) / target_width);
    }
    std::vector<std::uint8_t> row(static_cast<std::size_t>(target_width) * 4u);
    std::uint32_t expanded_row = source_height;  // no source row expanded yet
    for (std::uint32_t y = 0; y < target_height; ++y) {
        const std::uint32_t source_y =
            std::min(source_height - 1u, (y * source_height) / target_height);
        if (source_y != expanded_row) {
            const std::size_t source_base =
                static_cast<std::size_t>(source_y) * source_width * 4u;
            for (std::uint32_t x = 0; x < target_width; ++x) {
                const std::size_t source = source_base + static_cast<std::size_t>(columns[x]) * 4u;
                std::uint8_t* destination = row.data() + static_cast<std::size_t>(x) * 4u;
                destination[0] = color_[source];
                destination[1] = color_[source + 1u];
                destination[2] = color_[source + 2u];
                destination[3] = 0xffu;
            }
            expanded_row = source_y;
        }
        std::memcpy(display_color_.data() + static_cast<std::size_t>(y) * target_width * 4u,
                    row.data(), row.size());
    }
    color_.swap(display_color_);
    extent_ = display_extent_;
    viewport_ = Rect2D{Offset2D{0, 0}, extent_};
    scissor_ = viewport_;
    // The overlay disables the depth test and the depth buffer stays at the world's size: every
    // depth access is bounds-checked, so a depth-tested pass after promotion cannot read past it.
    promoted_ = true;
}

void Rasterizer::resize(Extent2D extent) {
    extent_.width = std::max(extent.width, 1u);
    extent_.height = std::max(extent.height, 1u);
    draw_extent_ = extent_;
    promoted_ = false;
    const std::size_t pixels =
        static_cast<std::size_t>(extent_.width) * static_cast<std::size_t>(extent_.height);
    color_.assign(pixels * 4u, 0u);
    display_color_.clear();
    depth_.assign(pixels, 0.0f);
    viewport_ = Rect2D{Offset2D{0, 0}, extent_};
    scissor_ = viewport_;
    if (display_extent_.width > 0u) {
        // Keep the reserved overlay buffer in step with the surface.
        enable_display_extent(display_extent_);
    }
}

void Rasterizer::clear_color(const ColorClear& clear) {
    const std::size_t pixels =
        static_cast<std::size_t>(extent_.width) * static_cast<std::size_t>(extent_.height);
    const std::uint8_t r = to_unorm8(clear.r);
    const std::uint8_t g = to_unorm8(clear.g);
    const std::uint8_t b = to_unorm8(clear.b);
    const std::uint8_t a = to_unorm8(clear.a);
    for (std::size_t index = 0; index < pixels; ++index) {
        color_[index * 4u] = r;
        color_[index * 4u + 1u] = g;
        color_[index * 4u + 2u] = b;
        color_[index * 4u + 3u] = a;
    }
}

void Rasterizer::clear_depth(float depth) { std::fill(depth_.begin(), depth_.end(), depth); }

void Rasterizer::set_viewport(Rect2D viewport) {
    viewport_ = viewport;
    if (scissor_.extent.width == 0 || scissor_.extent.height == 0) {
        scissor_ = viewport;
    }
}

void Rasterizer::set_scissor(Rect2D scissor) { scissor_ = scissor; }

Rasterizer::ScreenVertex Rasterizer::to_screen(const RasterVertex& vertex) const noexcept {
    ScreenVertex result;
    result.source = vertex;
    const float w = vertex.clip.w == 0.0f ? 1e-6f : vertex.clip.w;
    const float inverse_w = 1.0f / w;
    const float ndc_x = vertex.clip.x * inverse_w;
    const float ndc_y = vertex.clip.y * inverse_w;
    const float ndc_z = vertex.clip.z * inverse_w;
    result.x = static_cast<float>(viewport_.offset.x) +
               (ndc_x * 0.5f + 0.5f) * static_cast<float>(viewport_.extent.width);
    // Vulkan's clip space has Y pointing down, matching the UI's top-left origin.
    result.y = static_cast<float>(viewport_.offset.y) +
               (ndc_y * 0.5f + 0.5f) * static_cast<float>(viewport_.extent.height);
    result.z = ndc_z;
    result.w = w;
    return result;
}

math::Vec4 Rasterizer::sample(const math::Vec2& uv) const noexcept {
    if (!texture_.valid()) {
        return math::Vec4{1.0f, 1.0f, 1.0f, 1.0f};
    }
    const float width = static_cast<float>(texture_.width);
    const float height = static_cast<float>(texture_.height);
    const auto texel = [&](std::int32_t x, std::int32_t y) {
        const std::int32_t wrapped_x = std::clamp(x, 0, static_cast<std::int32_t>(texture_.width) - 1);
        const std::int32_t wrapped_y =
            std::clamp(y, 0, static_cast<std::int32_t>(texture_.height) - 1);
        const std::size_t index =
            (static_cast<std::size_t>(wrapped_y) * texture_.width +
             static_cast<std::size_t>(wrapped_x)) * 4u;
        return math::Vec4{static_cast<float>(texture_.pixels[index]) / 255.0f,
                          static_cast<float>(texture_.pixels[index + 1u]) / 255.0f,
                          static_cast<float>(texture_.pixels[index + 2u]) / 255.0f,
                          static_cast<float>(texture_.pixels[index + 3u]) / 255.0f};
    };

    if (texture_.filter == FilterMode::Nearest) {
        const auto x = static_cast<std::int32_t>(std::floor(uv.x * width));
        const auto y = static_cast<std::int32_t>(std::floor(uv.y * height));
        return texel(x, y);
    }
    const float sample_x = uv.x * width - 0.5f;
    const float sample_y = uv.y * height - 0.5f;
    const auto x0 = static_cast<std::int32_t>(std::floor(sample_x));
    const auto y0 = static_cast<std::int32_t>(std::floor(sample_y));
    const float fx = sample_x - static_cast<float>(x0);
    const float fy = sample_y - static_cast<float>(y0);
    const math::Vec4 top = lerp4(texel(x0, y0), texel(x0 + 1, y0), fx);
    const math::Vec4 bottom = lerp4(texel(x0, y0 + 1), texel(x0 + 1, y0 + 1), fx);
    return lerp4(top, bottom, fy);
}

void Rasterizer::write_fragment(std::int32_t x, std::int32_t y, float depth,
                                const math::Vec4& color) {
    if (x < scissor_.offset.x || y < scissor_.offset.y) {
        return;
    }
    const std::int32_t max_x = scissor_.offset.x + static_cast<std::int32_t>(scissor_.extent.width);
    const std::int32_t max_y = scissor_.offset.y + static_cast<std::int32_t>(scissor_.extent.height);
    if (x >= max_x || y >= max_y) {
        return;
    }
    if (x < 0 || y < 0 || x >= static_cast<std::int32_t>(extent_.width) ||
        y >= static_cast<std::int32_t>(extent_.height)) {
        return;
    }
    const std::size_t pixel =
        static_cast<std::size_t>(y) * extent_.width + static_cast<std::size_t>(x);

    const bool has_depth = pixel < depth_.size();
    bool passes = true;
    switch (depth_test_) {
        case DepthTest::Disabled:
            break;
        case DepthTest::Greater:
            passes = !has_depth || depth > depth_[pixel];
            break;
        case DepthTest::GreaterEqual:
            passes = !has_depth || depth >= depth_[pixel];
            break;
        case DepthTest::Less:
            passes = !has_depth || depth < depth_[pixel];
            break;
        case DepthTest::LessEqual:
            passes = !has_depth || depth <= depth_[pixel];
            break;
    }
    if (!passes) {
        return;
    }
    if (depth_write_ && depth_test_ != DepthTest::Disabled && has_depth) {
        depth_[pixel] = depth;
    }

    math::Vec4 destination{static_cast<float>(color_[pixel * 4u]) / 255.0f,
                           static_cast<float>(color_[pixel * 4u + 1u]) / 255.0f,
                           static_cast<float>(color_[pixel * 4u + 2u]) / 255.0f,
                           static_cast<float>(color_[pixel * 4u + 3u]) / 255.0f};
    const math::Vec4 result =
        blend_ == BlendMode::Opaque ? color : blend_pixels(blend_, destination, color);
    color_[pixel * 4u] = to_unorm8(result.x);
    color_[pixel * 4u + 1u] = to_unorm8(result.y);
    color_[pixel * 4u + 2u] = to_unorm8(result.z);
    color_[pixel * 4u + 3u] = to_unorm8(result.w);
}

void Rasterizer::raster_triangle(const ScreenVertex& a, const ScreenVertex& b,
                                 const ScreenVertex& c) {
    const float area = edge_function(a.x, a.y, b.x, b.y, c.x, c.y);
    if (std::abs(area) < 1e-8f) {
        return;
    }
    if (cull_ != CullMode::None) {
        // edge_function is the negated signed area, so a positive `area` here means the triangle is
        // counter-clockwise in the framebuffer's Y-down coordinates — the front side. That is the
        // convention the pipelines declare to Vulkan (VK_FRONT_FACE_COUNTER_CLOCKWISE); project a
        // block's top face through render::Camera and its signed area comes out negative, which is
        // this same side. Getting it backwards culls every terrain face and leaves only the clear
        // colour, which is what obsidian_render_tests pins.
        const bool front_facing = area > 0.0f;
        if ((cull_ == CullMode::Back && !front_facing) || (cull_ == CullMode::Front && front_facing)) {
            return;
        }
    }

    const float min_x = std::min({a.x, b.x, c.x});
    const float max_x = std::max({a.x, b.x, c.x});
    const float min_y = std::min({a.y, b.y, c.y});
    const float max_y = std::max({a.y, b.y, c.y});

    const std::int32_t start_x = std::max(
        {static_cast<std::int32_t>(std::floor(min_x)), scissor_.offset.x, 0});
    const std::int32_t end_x = std::min(
        {static_cast<std::int32_t>(std::ceil(max_x)) + 1,
         scissor_.offset.x + static_cast<std::int32_t>(scissor_.extent.width),
         static_cast<std::int32_t>(extent_.width)});
    const std::int32_t start_y = std::max(
        {static_cast<std::int32_t>(std::floor(min_y)), scissor_.offset.y, 0});
    const std::int32_t end_y = std::min(
        {static_cast<std::int32_t>(std::ceil(max_y)) + 1,
         scissor_.offset.y + static_cast<std::int32_t>(scissor_.extent.height),
         static_cast<std::int32_t>(extent_.height)});
    if (start_x >= end_x || start_y >= end_y) {
        return;
    }

    const float inverse_area = 1.0f / area;
    ++drawn_triangles_;

    for (std::int32_t y = start_y; y < end_y; ++y) {
        const float py = static_cast<float>(y) + 0.5f;
        for (std::int32_t x = start_x; x < end_x; ++x) {
            const float px = static_cast<float>(x) + 0.5f;
            const float wa = edge_function(b.x, b.y, c.x, c.y, px, py) * inverse_area;
            const float wb = edge_function(c.x, c.y, a.x, a.y, px, py) * inverse_area;
            const float wc = 1.0f - wa - wb;
            if (wa < 0.0f || wb < 0.0f || wc < 0.0f) {
                continue;
            }
            const float depth = wa * a.z + wb * b.z + wc * c.z;
            const math::Vec2 uv{wa * a.source.uv.x + wb * b.source.uv.x + wc * c.source.uv.x,
                                wa * a.source.uv.y + wb * b.source.uv.y + wc * c.source.uv.y};
            const math::Vec4 vertex_color = lerp4(lerp4(a.source.color, b.source.color, wb),
                                                 c.source.color, wc);
            const float sky_light =
                wa * a.source.sky_light + wb * b.source.sky_light + wc * c.source.sky_light;
            const float block_light =
                wa * a.source.block_light + wb * b.source.block_light + wc * c.source.block_light;
            const float occlusion = wa * a.source.ambient_occlusion +
                                    wb * b.source.ambient_occlusion +
                                    wc * c.source.ambient_occlusion;
            const float normal_shade =
                wa * a.source.normal_shade + wb * b.source.normal_shade + wc * c.source.normal_shade;

            math::Vec4 albedo = vertex_color;
            if (fragment_.sample_texture) {
                const math::Vec4 texel = sample(uv);
                albedo = math::Vec4{albedo.x * texel.x, albedo.y * texel.y, albedo.z * texel.z,
                                    albedo.w * texel.w};
            }
            if (fragment_.alpha_cutout && albedo.w < 0.5f) {
                continue;
            }
            // Mirrors shaders/lighting.glsl: light is the max of sky and block contributions,
            // scaled by ambient occlusion and a per-face shade, then the tint multiplies albedo.
            float light = 1.0f;
            if (!fragment_.unlit) {
                const float sky = sky_light / 15.0f * fragment_.sky_light_scale;
                const float block = block_light / 15.0f * fragment_.block_light_scale;
                light = std::max(sky, block);
                light = fragment_.ambient_floor + (1.0f - fragment_.ambient_floor) * light;
                light *= occlusion;
                light *= normal_shade;
            }
            const math::Vec4 color{albedo.x * fragment_.tint.x * light,
                                   albedo.y * fragment_.tint.y * light,
                                   albedo.z * fragment_.tint.z * light,
                                   albedo.w * fragment_.tint.w};
            write_fragment(x, y, depth, color);
        }
    }
}

void Rasterizer::draw_triangles(const RasterVertex* vertices, std::size_t vertex_count,
                                const std::uint32_t* indices, std::size_t index_count) {
    if (vertices == nullptr) {
        return;
    }
    const std::size_t count = indices != nullptr ? index_count : vertex_count;
    if (count < 3) {
        return;
    }

    VertexList input;
    VertexList clipped_a;
    VertexList clipped_b;
    input.reserve(8);
    clipped_a.reserve(8);
    clipped_b.reserve(8);

    for (std::size_t base = 0; base + 2 < count; base += 3) {
        const std::uint32_t i0 = indices != nullptr ? indices[base] : static_cast<std::uint32_t>(base);
        const std::uint32_t i1 =
            indices != nullptr ? indices[base + 1] : static_cast<std::uint32_t>(base + 1);
        const std::uint32_t i2 =
            indices != nullptr ? indices[base + 2] : static_cast<std::uint32_t>(base + 2);
        if (i0 >= vertex_count || i1 >= vertex_count || i2 >= vertex_count) {
            continue;
        }
        input.clear();
        input.push_back(vertices[i0]);
        input.push_back(vertices[i1]);
        input.push_back(vertices[i2]);

        // Clip against every frustum plane so triangles crossing the near plane do not produce
        // inverted projections, which is exactly what a GPU's clipper guarantees.
        VertexList* current = &input;
        VertexList* next = &clipped_a;
        for (int plane = 0; plane < 6 && !current->empty(); ++plane) {
            clip_against(*current, *next, plane);
            std::swap(current, next);
        }
        if (current->size() < 3) {
            continue;
        }
        for (std::size_t fan = 1; fan + 1 < current->size(); ++fan) {
            const ScreenVertex a = to_screen((*current)[0]);
            const ScreenVertex b = to_screen((*current)[fan]);
            const ScreenVertex c = to_screen((*current)[fan + 1]);
            raster_triangle(a, b, c);
        }
        // Keep the buffers in the scratch pool for the next triangle.
        clipped_b.clear();
    }
}

bool write_png(const char* path, Extent2D extent, const std::vector<std::uint8_t>& rgba8) {
    const std::size_t expected = static_cast<std::size_t>(extent.width) * extent.height * 4u;
    if (path == nullptr || extent.width == 0 || extent.height == 0 || rgba8.size() < expected) {
        return false;
    }

    // Raw scanlines: a filter byte (0 = none) followed by RGBA pixels.
    std::vector<std::uint8_t> raw;
    raw.reserve((static_cast<std::size_t>(extent.width) * 4u + 1u) * extent.height);
    for (std::uint32_t row = 0; row < extent.height; ++row) {
        raw.push_back(0u);
        const std::size_t start = static_cast<std::size_t>(row) * extent.width * 4u;
        raw.insert(raw.end(), rgba8.begin() + static_cast<std::ptrdiff_t>(start),
                   rgba8.begin() + static_cast<std::ptrdiff_t>(start + extent.width * 4u));
    }

    // zlib stream with stored deflate blocks: valid, deterministic and dependency-free.
    std::vector<std::uint8_t> zlib;
    zlib.push_back(0x78u);
    zlib.push_back(0x01u);
    constexpr std::size_t kBlockSize = 65535;
    for (std::size_t offset = 0; offset < raw.size(); offset += kBlockSize) {
        const std::size_t length = std::min(kBlockSize, raw.size() - offset);
        const bool last = offset + length >= raw.size();
        zlib.push_back(static_cast<std::uint8_t>(last ? 1u : 0u));
        zlib.push_back(static_cast<std::uint8_t>(length & 0xffu));
        zlib.push_back(static_cast<std::uint8_t>((length >> 8u) & 0xffu));
        const std::uint16_t inverse = static_cast<std::uint16_t>(~length & 0xffffu);
        zlib.push_back(static_cast<std::uint8_t>(inverse & 0xffu));
        zlib.push_back(static_cast<std::uint8_t>((inverse >> 8u) & 0xffu));
        zlib.insert(zlib.end(), raw.begin() + static_cast<std::ptrdiff_t>(offset),
                    raw.begin() + static_cast<std::ptrdiff_t>(offset + length));
    }
    put_u32(zlib, adler32(raw.data(), raw.size()));

    std::vector<std::uint8_t> png{0x89u, 0x50u, 0x4eu, 0x47u, 0x0du, 0x0au, 0x1au, 0x0au};
    std::vector<std::uint8_t> header;
    put_u32(header, extent.width);
    put_u32(header, extent.height);
    header.push_back(8u);  // bit depth
    header.push_back(6u);  // colour type: RGBA
    header.push_back(0u);  // compression: deflate
    header.push_back(0u);  // filter method
    header.push_back(0u);  // no interlacing
    put_chunk(png, "IHDR", header);
    put_chunk(png, "IDAT", zlib);
    put_chunk(png, "IEND", {});

    std::FILE* file = std::fopen(path, "wb");
    if (file == nullptr) {
        return false;
    }
    const std::size_t written = std::fwrite(png.data(), 1, png.size(), file);
    std::fclose(file);
    return written == png.size();
}

bool read_png(const char* path, Extent2D& extent, std::vector<std::uint8_t>& rgba8) {
    std::FILE* file = std::fopen(path, "rb");
    if (file == nullptr) {
        return false;
    }
    std::vector<std::uint8_t> data;
    std::uint8_t buffer[4096];
    std::size_t read = 0;
    while ((read = std::fread(buffer, 1, sizeof(buffer), file)) > 0) {
        data.insert(data.end(), buffer, buffer + read);
    }
    std::fclose(file);

    static constexpr std::uint8_t kSignature[8]{0x89u, 0x50u, 0x4eu, 0x47u,
                                                0x0du, 0x0au, 0x1au, 0x0au};
    if (data.size() < 8 || std::memcmp(data.data(), kSignature, 8) != 0) {
        return false;
    }
    std::size_t offset = 8;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::vector<std::uint8_t> idat;
    while (offset + 8 <= data.size()) {
        const std::uint32_t length = (static_cast<std::uint32_t>(data[offset]) << 24u) |
                                     (static_cast<std::uint32_t>(data[offset + 1]) << 16u) |
                                     (static_cast<std::uint32_t>(data[offset + 2]) << 8u) |
                                     static_cast<std::uint32_t>(data[offset + 3]);
        const char* type = reinterpret_cast<const char*>(data.data() + offset + 4);
        const std::size_t payload = offset + 8;
        if (payload + length + 4 > data.size()) {
            return false;
        }
        if (std::memcmp(type, "IHDR", 4) == 0 && length >= 13) {
            width = (static_cast<std::uint32_t>(data[payload]) << 24u) |
                    (static_cast<std::uint32_t>(data[payload + 1]) << 16u) |
                    (static_cast<std::uint32_t>(data[payload + 2]) << 8u) |
                    static_cast<std::uint32_t>(data[payload + 3]);
            height = (static_cast<std::uint32_t>(data[payload + 4]) << 24u) |
                     (static_cast<std::uint32_t>(data[payload + 5]) << 16u) |
                     (static_cast<std::uint32_t>(data[payload + 6]) << 8u) |
                     static_cast<std::uint32_t>(data[payload + 7]);
            if (data[payload + 8] != 8u || data[payload + 9] != 6u) {
                return false;
            }
        } else if (std::memcmp(type, "IDAT", 4) == 0) {
            idat.insert(idat.end(), data.begin() + static_cast<std::ptrdiff_t>(payload),
                        data.begin() + static_cast<std::ptrdiff_t>(payload + length));
        }
        offset = payload + length + 4;
    }
    if (width == 0 || height == 0 || idat.size() < 6) {
        return false;
    }
    // Only stored deflate blocks, which is what this file writes.
    std::size_t cursor = 2;
    std::vector<std::uint8_t> raw;
    while (cursor + 5 <= idat.size()) {
        const std::uint8_t header = idat[cursor];
        if ((header & 0x06u) != 0u) {
            return false;
        }
        std::size_t length = static_cast<std::size_t>(idat[cursor + 1]) |
                             (static_cast<std::size_t>(idat[cursor + 2]) << 8u);
        cursor += 5;
        if (cursor + length > idat.size()) {
            return false;
        }
        raw.insert(raw.end(), idat.begin() + static_cast<std::ptrdiff_t>(cursor),
                   idat.begin() + static_cast<std::ptrdiff_t>(cursor + length));
        cursor += length;
    }

    const std::size_t stride = static_cast<std::size_t>(width) * 4u;
    if (raw.size() < (stride + 1u) * height) {
        return false;
    }
    rgba8.assign(static_cast<std::size_t>(width) * height * 4u, 0u);
    for (std::uint32_t row = 0; row < height; ++row) {
        const std::size_t source = static_cast<std::size_t>(row) * (stride + 1u) + 1u;
        std::copy_n(raw.begin() + static_cast<std::ptrdiff_t>(source), stride,
                    rgba8.begin() + static_cast<std::ptrdiff_t>(static_cast<std::size_t>(row) * stride));
    }
    extent.width = width;
    extent.height = height;
    return true;
}

}  // namespace obsidian::gpu::reference
