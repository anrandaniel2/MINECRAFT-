#include <algorithm>
#include <cctype>
#include <string>

#include "obsidian/gpu/types.hpp"

namespace obsidian::gpu {

bool is_depth_format(Format format) noexcept {
    return format == Format::Depth32Float || format == Format::Depth24UnormStencil8;
}

bool is_srgb_format(Format format) noexcept {
    return format == Format::Rgba8Srgb || format == Format::Bgra8Srgb;
}

std::uint32_t format_bytes_per_pixel(Format format) noexcept {
    switch (format) {
        case Format::Undefined:
            return 0;
        case Format::Rgba8Unorm:
        case Format::Rgba8Srgb:
        case Format::Bgra8Unorm:
        case Format::Bgra8Srgb:
        case Format::Depth32Float:
        case Format::Depth24UnormStencil8:
            return 4;
        case Format::Rgba16Float:
            return 8;
        case Format::R8Unorm:
            return 1;
    }
    return 0;
}

std::string_view to_string(Format format) noexcept {
    switch (format) {
        case Format::Undefined:
            return "undefined";
        case Format::Rgba8Unorm:
            return "rgba8_unorm";
        case Format::Rgba8Srgb:
            return "rgba8_srgb";
        case Format::Bgra8Unorm:
            return "bgra8_unorm";
        case Format::Bgra8Srgb:
            return "bgra8_srgb";
        case Format::Rgba16Float:
            return "rgba16_float";
        case Format::R8Unorm:
            return "r8_unorm";
        case Format::Depth32Float:
            return "d32_float";
        case Format::Depth24UnormStencil8:
            return "d24_unorm_s8";
    }
    return "unknown";
}

std::string_view to_string(GpuFamily family) noexcept {
    switch (family) {
        case GpuFamily::Unknown:
            return "unknown";
        case GpuFamily::TileBasedAdreno:
            return "tile-based (Adreno)";
        case GpuFamily::TileBasedMali:
            return "tile-based (Mali)";
        case GpuFamily::TileBasedPowerVr:
            return "tile-based (PowerVR)";
        case GpuFamily::TileBasedApple:
            return "tile-based (Apple)";
        case GpuFamily::TileBasedOther:
            return "tile-based";
        case GpuFamily::ImmediateMode:
            return "immediate-mode";
    }
    return "unknown";
}

namespace {

std::string lower(std::string_view text) {
    std::string result{text};
    std::transform(result.begin(), result.end(), result.begin(), [](unsigned char character) {
        return static_cast<char>(std::tolower(character));
    });
    return result;
}

bool contains(const std::string& haystack, std::string_view needle) {
    return haystack.find(needle) != std::string::npos;
}

}  // namespace

GpuFamily classify_gpu(std::string_view vendor, std::string_view renderer) noexcept {
    const std::string v = lower(vendor);
    const std::string r = lower(renderer);

    // Every modern mobile GPU is tile-based, including Apple's. The distinction that matters for
    // scheduling is whether the driver resolves in tile memory (all of these do) or writes
    // straight to system memory (desktop immediate-mode parts).
    if (contains(v, "qualcomm") || contains(r, "adreno")) {
        return GpuFamily::TileBasedAdreno;
    }
    if (contains(v, "arm") || contains(r, "mali")) {
        return GpuFamily::TileBasedMali;
    }
    if (contains(v, "imagination") || contains(r, "powervr")) {
        return GpuFamily::TileBasedPowerVr;
    }
    if (contains(v, "apple") || contains(r, "apple")) {
        return GpuFamily::TileBasedApple;
    }
    if (contains(r, "mali") || contains(r, "adreno") || contains(r, "tile")) {
        return GpuFamily::TileBasedOther;
    }
    return GpuFamily::ImmediateMode;
}

bool operator==(const PipelineDesc& a, const PipelineDesc& b) noexcept {
    return a.name == b.name && a.vertex_shader == b.vertex_shader &&
           a.fragment_shader == b.fragment_shader && a.vertex_layout == b.vertex_layout &&
           a.topology == b.topology && a.cull == b.cull && a.depth_test == b.depth_test &&
           a.depth_write == b.depth_write && a.blend == b.blend &&
           a.color_format == b.color_format && a.depth_format == b.depth_format &&
           a.push_constant_bytes == b.push_constant_bytes &&
           a.uses_texture_array == b.uses_texture_array && a.shade == b.shade &&
           a.alpha_cutout == b.alpha_cutout;
}

}  // namespace obsidian::gpu
