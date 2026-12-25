#include "obsidian/assets/texture_atlas.hpp"

#include <algorithm>
#include <array>
#include <cmath>

namespace obsidian::assets {
namespace {

std::uint32_t hash_name(std::string_view name) {
    std::uint32_t hash = 2166136261u;
    for (const char c : name) {
        hash ^= static_cast<std::uint8_t>(c);
        hash *= 16777619u;
    }
    return hash;
}

// A tile name is a hint for the fallback: grass reads green, sand reads yellow. This keeps the
// fallback legible in screenshots instead of a field of identical grey squares.
std::array<std::uint8_t, 4> fallback_colour(std::string_view name) {
    const std::uint32_t hash = hash_name(name);
    auto contains = [name](std::string_view needle) {
        return name.find(needle) != std::string_view::npos;
    };
    if (contains("grass") || contains("leaves") || contains("foliage") || contains("cactus")) {
        return {static_cast<std::uint8_t>(70u + (hash % 40u)),
                static_cast<std::uint8_t>(130u + (hash % 60u)),
                static_cast<std::uint8_t>(50u + (hash % 30u)), 255};
    }
    if (contains("sand") || contains("gold") || contains("wood") || contains("plank")) {
        return {static_cast<std::uint8_t>(190u + (hash % 30u)),
                static_cast<std::uint8_t>(160u + (hash % 40u)),
                static_cast<std::uint8_t>(90u + (hash % 30u)), 255};
    }
    if (contains("water") || contains("ice")) {
        return {static_cast<std::uint8_t>(50u + (hash % 30u)),
                static_cast<std::uint8_t>(110u + (hash % 40u)),
                static_cast<std::uint8_t>(200u + (hash % 40u)), 200};
    }
    if (contains("glow") || contains("lamp") || contains("torch") || contains("fire")) {
        return {255, static_cast<std::uint8_t>(210u + (hash % 40u)), 120, 255};
    }
    if (contains("dirt")) {
        return {static_cast<std::uint8_t>(120u + (hash % 30u)),
                static_cast<std::uint8_t>(85u + (hash % 20u)),
                static_cast<std::uint8_t>(60u + (hash % 20u)), 255};
    }
    if (contains("glass")) {
        return {200, 220, 230, 96};
    }
    const auto base = static_cast<std::uint8_t>(110u + (hash % 60u));
    return {base, static_cast<std::uint8_t>(base - 10u), static_cast<std::uint8_t>(base - 20u),
            255};
}

}  // namespace

std::int32_t AtlasBuildResult::tile_index(std::string_view name) const {
    for (const AtlasTile& tile : tiles) {
        if (tile.name == name) {
            return static_cast<std::int32_t>(tile.index);
        }
    }
    return -1;
}

Image procedural_tile(std::string_view name, std::uint32_t size) {
    const std::uint32_t hash = hash_name(name);
    const auto colour = fallback_colour(name);
    const bool translucent = colour[3] < 255u;
    Image tile = create_image(size, size,
                             (static_cast<std::uint32_t>(colour[0]) << 24u) |
                                 (static_cast<std::uint32_t>(colour[1]) << 16u) |
                                 (static_cast<std::uint32_t>(colour[2]) << 8u) |
                                 static_cast<std::uint32_t>(colour[3]));

    // A deterministic two-tone noise keeps a tile from reading as a flat colour while staying
    // identical on every platform and every run.
    std::uint32_t state = hash | 1u;
    for (std::uint32_t y = 0; y < size; ++y) {
        for (std::uint32_t x = 0; x < size; ++x) {
            state ^= state << 13u;
            state ^= state >> 17u;
            state ^= state << 5u;
            const int noise = static_cast<int>((state >> 8u) & 0x1fu) - 16;
            std::uint8_t* texel = tile.at(x, y);
            for (int channel = 0; channel < 3; ++channel) {
                const int value = static_cast<int>(texel[channel]) + noise;
                texel[channel] = static_cast<std::uint8_t>(std::clamp(value, 0, 255));
            }
            if (translucent) {
                // A glass-like border makes the fallback for transparent blocks obvious.
                const bool border = x == 0 || y == 0 || x + 1 == size || y + 1 == size;
                texel[3] = border ? 220 : 90;
            }
        }
    }
    return tile;
}

const std::vector<std::string>& builtin_tile_names() {
    static const std::vector<std::string> names{
        "stone",   "dirt",        "grass_top", "grass_side", "sand",   "water",
        "log_side", "log_top",    "leaves",    "glowstone",  "glass",  "bedrock",
        "gravel",  "cobblestone", "planks",    "snow",
    };
    return names;
}

AtlasBuildResult build_atlas(const std::unordered_map<std::string, Image>& textures,
                             std::uint32_t tile_size) {
    AtlasBuildResult result;
    result.tile_size = std::max(tile_size, 1u);
    // Start from the built-in names so the atlas indices are stable across builds, then append any
    // extra tiles the pack provides in sorted order.
    std::vector<std::string> names = builtin_tile_names();
    std::unordered_map<std::string, Image> source;
    for (const std::string& name : names) {
        const auto found = textures.find(name);
        if (found != textures.end() && !found->second.empty()) {
            source[name] = found->second;
        } else {
            source[name] = procedural_tile(name, result.tile_size);
            ++result.fallback_tiles;
        }
    }
    std::vector<std::string> extra;
    extra.reserve(textures.size());
    for (const auto& entry : textures) {
        if (std::find(names.begin(), names.end(), entry.first) == names.end()) {
            extra.push_back(entry.first);
        }
    }
    std::sort(extra.begin(), extra.end());
    for (const std::string& name : extra) {
        names.push_back(name);
        source[name] = textures.at(name);
    }

    const auto tile_count = static_cast<std::uint32_t>(names.size());
    result.tiles_per_row = static_cast<std::uint32_t>(
        std::ceil(std::sqrt(static_cast<double>(std::max(tile_count, 1u)))));
    // The terrain shader assumes a power-of-two grid so tile rects divide evenly.
    std::uint32_t row = 1;
    while (row < result.tiles_per_row) {
        row <<= 1u;
    }
    result.tiles_per_row = row;
    const std::uint32_t extent = row * result.tile_size;
    result.image = create_image(extent, extent, 0x00000000u);

    for (std::uint32_t index = 0; index < tile_count; ++index) {
        const std::string& name = names[index];
        Image tile = source[name];
        if (tile.width != result.tile_size || tile.height != result.tile_size) {
            tile = resize_bilinear(tile, result.tile_size, result.tile_size);
        }
        const std::uint32_t cell_x = index % row;
        const std::uint32_t cell_y = index / row;
        blit(result.image, tile, cell_x * result.tile_size, cell_y * result.tile_size);
        result.tiles.push_back(AtlasTile{name, index, textures.count(name) != 0u});
    }
    return result;
}

AtlasBuildResult builtin_atlas(std::uint32_t tile_size) {
    return build_atlas({}, tile_size);
}

}  // namespace obsidian::assets
