#include <obsidian/render/vulkan.hpp>
#include <algorithm>
#include <array>
#include <cmath>

namespace obsidian::render {
namespace {
constexpr float pi = 3.14159265358979323846f;
using Vec = std::array<float, 3>;
struct Face {
    int index;
    float u, v;
};
Face face(Vec d) {
    auto a = Vec{std::abs(d[0]), std::abs(d[1]), std::abs(d[2])};
    if (a[1] >= a[0] && a[1] >= a[2])
        return d[1] > 0 ? Face{4, d[0] / a[1], -d[2] / a[1]} : Face{5, d[0] / a[1], d[2] / a[1]};
    if (a[0] >= a[2])
        return d[0] > 0 ? Face{1, d[2] / a[0], -d[1] / a[0]} : Face{3, -d[2] / a[0], -d[1] / a[0]};
    return d[2] < 0 ? Face{0, d[0] / a[2], -d[1] / a[2]} : Face{2, -d[0] / a[2], -d[1] / a[2]};
}
Vec direction(int f, float u, float v) {
    switch (f) {
    case 0:
        return {u, -v, -1};
    case 1:
        return {1, -v, u};
    case 2:
        return {-u, -v, 1};
    case 3:
        return {-1, -v, -u};
    case 4:
        return {u, 1, -v};
    default:
        return {u, -1, v};
    }
}
float decode(float n) {
    return n <= .04045f ? n / 12.92f : std::pow((n + .055f) / 1.055f, 2.4f);
}
float encode(float n) {
    n = std::clamp(n, 0.f, 1.f);
    return n <= .0031308f ? n * 12.92f : 1.055f * std::pow(n, 1.f / 2.4f) - .055f;
}
std::array<float, 3> texel(const std::array<assets::Image, 6>& images, int f, int x, int y) {
    auto side = images[f].width;
    if (x < 0 || x >= side || y < 0 || y >= side) {
        float u = 2.f * (x + .5f) / side - 1, v = 2.f * (y + .5f) / side - 1;
        auto n = face(direction(f, u, v));
        f = n.index;
        x = std::clamp(int(std::floor((n.u * .5f + .5f) * side)), 0, side - 1);
        y = std::clamp(int(std::floor((n.v * .5f + .5f) * side)), 0, side - 1);
    }
    const auto& image = images[f];
    const auto pos = static_cast<std::size_t>(y * image.width + x) * 4;
    return {decode(image.rgba[pos] / 255.f), decode(image.rgba[pos + 1] / 255.f),
            decode(image.rgba[pos + 2] / 255.f)};
}
std::array<float, 3> sample(const std::array<assets::Image, 6>& images, Vec d) {
    auto f = face(d);
    float x = (f.u * .5f + .5f) * images[f.index].width - .5f,
          y = (f.v * .5f + .5f) * images[f.index].height - .5f;
    int ix = int(std::floor(x)), iy = int(std::floor(y));
    float fx = x - std::floor(x), fy = y - std::floor(y);
    std::array<float, 3> color{};
    for (int dx = 0; dx < 2; ++dx)
        for (int dy = 0; dy < 2; ++dy) {
            const auto c = texel(images, f.index, ix + dx, iy + dy);
            const float w = (dx ? fx : 1 - fx) * (dy ? fy : 1 - fy);
            for (int i = 0; i < 3; ++i)
                color[i] += c[i] * w;
        }
    return color;
}
} // namespace
assets::Image panorama(int side, float aspect, float seconds) {
    std::array<assets::Image, 6> faces;
    for (int f = 0; f < 6; ++f) {
        const auto path = assets::find("panorama/panorama_" + std::to_string(f) + ".jpg");
        if (!path)
            return {};
        auto image = assets::load_image(*path);
        if (!image)
            return {};
        faces[f] = std::move(*image);
    }
    assets::Image out{side, side,
                      std::vector<std::uint8_t>(static_cast<std::size_t>(side) * side * 4)};
    const float turned = seconds * -2.f;
    const float pitch = 25.f + 5.f * std::sin(std::abs(turned) * .001f);
    const float yaw = turned * pi / 180.f, p = -pitch * pi / 180.f,
                tan = std::tan(85.f * .5f * pi / 180.f), cp = std::cos(p), sp = std::sin(p),
                cy = std::cos(yaw), sy = std::sin(yaw);
    for (int y = 0; y < side; ++y)
        for (int x = 0; x < side; ++x) {
            const float dx = (2.f * (x + .5f) / side - 1) * tan * aspect,
                        dy = (1 - 2.f * (y + .5f) / side) * tan;
            Vec d{dx, dy * cp + sp, dy * sp - cp};
            d = {d[0] * cy - d[2] * sy, d[1], d[0] * sy + d[2] * cy};
            auto c = sample(faces, d);
            const auto offset = static_cast<std::size_t>(y * side + x) * 4;
            for (int i = 0; i < 3; ++i)
                out.rgba[offset + i] = static_cast<std::uint8_t>(std::round(encode(c[i]) * 255.f));
            out.rgba[offset + 3] = 255;
        }
    return out;
}
} // namespace obsidian::render
