// Block palette and block behaviour flags.
//
// Bedrock's real block registry comes from the installed resource pack (`block_projection` /
// `vanilla-source` carriers in the reference implementation). Obsidian reads the same carriers at
// runtime through `assets`; the small built-in table here is what the engine needs before packs
// are loaded, what dedicated-server-less tests use, and the fallback for unknown block IDs, which
// Bedrock renders as air.
#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "obsidian/math/vec.hpp"

namespace obsidian::world {

using BlockId = std::uint16_t;

// Face order used everywhere: +X, -X, +Y, -Y, +Z, -Z.
enum Face : std::uint8_t { kFacePositiveX = 0, kFaceNegativeX, kFacePositiveY, kFaceNegativeY,
                           kFacePositiveZ, kFaceNegativeZ, kFaceCount };

[[nodiscard]] constexpr math::Vec3i face_normal(Face face) noexcept {
    switch (face) {
        case kFacePositiveX:
            return {1, 0, 0};
        case kFaceNegativeX:
            return {-1, 0, 0};
        case kFacePositiveY:
            return {0, 1, 0};
        case kFaceNegativeY:
            return {0, -1, 0};
        case kFacePositiveZ:
            return {0, 0, 1};
        case kFaceNegativeZ:
            return {0, 0, -1};
        default:
            return {0, 0, 0};
    }
}

enum class RenderLayer : std::uint8_t { Opaque = 0, Cutout, Translucent };

// One block state. Bedrock states carry a property set; the engine keeps the palette index (which
// the pack compiler assigns per distinct state) and the id for gameplay lookups.
struct BlockState {
    BlockId id = 0;
    std::uint16_t palette_index = 0;

    friend constexpr bool operator==(BlockState a, BlockState b) noexcept {
        return a.id == b.id && a.palette_index == b.palette_index;
    }
    friend constexpr bool operator!=(BlockState a, BlockState b) noexcept { return !(a == b); }
};

// Static behaviour the mesher, collider and light solver read.
struct BlockDefinition {
    std::string name;
    bool solid = true;          // participates in collision
    bool opaque = true;         // blocks light and hides neighbouring faces
    bool liquid = false;
    bool culls_same_neighbour = true;  // water hides water faces against water
    RenderLayer layer = RenderLayer::Opaque;
    std::uint8_t light_emission = 0;   // 0..15
    std::uint8_t light_attenuation = 15;
    float collision_height = 1.0f;
    // Atlas tile indices per face; -1 means "use the first texture".
    std::array<std::int16_t, kFaceCount> texture_tiles{-1, -1, -1, -1, -1, -1};
    // Biome tint group: 0 none, 1 grass/foliage, 2 water, 3 dry foliage.
    std::uint8_t tint_group = 0;
    // Faces that receive the per-face shade factor (vanilla shades tops brightest).
    bool shade_faces = true;
};

// Tile indices into the built-in terrain atlas. The order must match the name list in
// obsidian/src/assets/texture_atlas.cpp (assets::builtin_tile_names); obsidian_render_tests checks
// that the two stay in step, because a silent mismatch makes blocks render with another block's
// texture — grass with stone, dirt with grass — which is exactly what a black-looking world is.
enum BuiltinAtlasTile : std::int16_t {
    kTileStone = 0,
    kTileDirt,
    kTileGrassTop,
    kTileGrassSide,
    kTileSand,
    kTileWater,
    kTileLogSide,
    kTileLogTop,
    kTileLeaves,
    kTileGlowstone,
    kTileGlass,
    kTileBedrock,
    kTileGravel,
    kTileCobblestone,
    kTilePlanks,
    kTileSnow,
    kTileCount
};

inline constexpr BlockId kAirBlock = 0;
inline constexpr BlockId kStoneBlock = 1;
inline constexpr BlockId kDirtBlock = 2;
inline constexpr BlockId kGrassBlock = 3;
inline constexpr BlockId kSandBlock = 4;
inline constexpr BlockId kWaterBlock = 5;
inline constexpr BlockId kLogBlock = 6;
inline constexpr BlockId kLeavesBlock = 7;
inline constexpr BlockId kGlowstoneBlock = 8;
inline constexpr BlockId kGlassBlock = 9;
inline constexpr BlockId kBedrockBlock = 10;
inline constexpr BlockId kGravelBlock = 11;

class BlockRegistry {
public:
    BlockRegistry();

    void define(BlockId id, BlockDefinition definition);
    [[nodiscard]] const BlockDefinition& find(BlockId id) const noexcept;
    [[nodiscard]] std::size_t size() const noexcept { return definitions_.size(); }

    [[nodiscard]] bool is_air(BlockState state) const noexcept { return state.id == kAirBlock; }
    [[nodiscard]] bool is_solid(BlockState state) const noexcept {
        return find(state.id).solid;
    }
    [[nodiscard]] bool is_opaque(BlockState state) const noexcept {
        return find(state.id).opaque;
    }
    [[nodiscard]] RenderLayer layer_of(BlockState state) const noexcept {
        return find(state.id).layer;
    }

    // Texture tile for a face, falling back to the first defined tile.
    [[nodiscard]] std::int16_t tile_for(BlockState state, Face face) const noexcept;

private:
    std::vector<BlockDefinition> definitions_;
    std::unordered_map<std::string, BlockId> by_name_;
    BlockDefinition unknown_;
};

}  // namespace obsidian::world
