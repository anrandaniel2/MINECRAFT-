// Terrain texture atlas.
//
// The terrain renderer binds one texture array slice per atlas page and indexes texels with 16-bit
// coordinates, so every block face in the world draws with a single draw call. The atlas is built
// once at start-up from whichever textures the pack provides; tiles the pack does not provide get a
// deterministic procedural stand-in so a missing pack degrades to *visible, labelled* textures
// rather than black or white blocks.
#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

#include "obsidian/assets/image.hpp"

namespace obsidian::assets {

struct AtlasTile {
    std::string name;
    std::uint32_t index = 0;
    // True when the tile came from the pack, false when it is the procedural fallback.
    bool from_pack = false;
};

struct AtlasBuildResult {
    Image image;
    std::vector<AtlasTile> tiles;
    std::uint32_t tile_size = 16;
    std::uint32_t tiles_per_row = 16;
    std::uint32_t fallback_tiles = 0;

    [[nodiscard]] std::int32_t tile_index(std::string_view name) const;
};

// Builds a square atlas of `tile_size` pixels per tile. `textures` maps tile names (for example
// "stone", "grass_top") to decoded images. Missing tiles get a procedural pattern keyed by name.
[[nodiscard]] AtlasBuildResult build_atlas(
    const std::unordered_map<std::string, Image>& textures, std::uint32_t tile_size = 16);

// Deterministic procedural texture for a name; also the stand-in used when no pack is installed.
[[nodiscard]] Image procedural_tile(std::string_view name, std::uint32_t size);

// Generates the built-in atlas without any pack (used by tests, CI captures and a first run).
[[nodiscard]] AtlasBuildResult builtin_atlas(std::uint32_t tile_size = 16);

// Names the built-in block registry references, in atlas order.
[[nodiscard]] const std::vector<std::string>& builtin_tile_names();

}  // namespace obsidian::assets
