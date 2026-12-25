#include "obsidian/world/block.hpp"

namespace obsidian::world {

BlockRegistry::BlockRegistry() {
    unknown_.name = "unknown";
    unknown_.solid = false;
    unknown_.opaque = false;
    unknown_.layer = RenderLayer::Opaque;
    unknown_.light_attenuation = 0;

    const auto define_simple = [this](BlockId id, std::string name, bool solid, bool opaque,
                                      RenderLayer layer, std::int16_t tile) {
        BlockDefinition definition;
        definition.name = std::move(name);
        definition.solid = solid;
        definition.opaque = opaque;
        definition.layer = layer;
        definition.texture_tiles.fill(tile);
        define(id, definition);
    };

    define_simple(kAirBlock, "minecraft:air", false, false, RenderLayer::Opaque, -1);
    definitions_[kAirBlock].light_attenuation = 0;
    define_simple(kStoneBlock, "minecraft:stone", true, true, RenderLayer::Opaque, kTileStone);
    define_simple(kDirtBlock, "minecraft:dirt", true, true, RenderLayer::Opaque, kTileDirt);
    define_simple(kSandBlock, "minecraft:sand", true, true, RenderLayer::Opaque, kTileSand);
    define_simple(kBedrockBlock, "minecraft:bedrock", true, true, RenderLayer::Opaque,
                  kTileBedrock);
    define_simple(kGravelBlock, "minecraft:gravel", true, true, RenderLayer::Opaque, kTileGravel);

    BlockDefinition log;
    log.name = "minecraft:log";
    // Face order is +X, -X, +Y, -Y, +Z, -Z: the bark on the sides, rings on the ends.
    log.texture_tiles = {kTileLogSide, kTileLogSide, kTileLogTop,
                         kTileLogTop,  kTileLogSide, kTileLogSide};
    define(kLogBlock, log);

    BlockDefinition grass;
    grass.name = "minecraft:grass_block";
    grass.texture_tiles = {kTileGrassSide, kTileGrassSide, kTileGrassTop,
                           kTileDirt,     kTileGrassSide, kTileGrassSide};
    grass.tint_group = 1;
    define(kGrassBlock, grass);

    BlockDefinition water;
    water.name = "minecraft:water";
    water.solid = false;
    water.opaque = false;
    water.liquid = true;
    water.layer = RenderLayer::Translucent;
    water.texture_tiles.fill(kTileWater);
    water.tint_group = 2;
    define(kWaterBlock, water);

    BlockDefinition leaves;
    leaves.name = "minecraft:leaves";
    leaves.layer = RenderLayer::Cutout;
    leaves.opaque = false;
    leaves.texture_tiles.fill(kTileLeaves);
    leaves.tint_group = 1;
    define(kLeavesBlock, leaves);

    BlockDefinition glowstone;
    glowstone.name = "minecraft:glowstone";
    glowstone.texture_tiles.fill(kTileGlowstone);
    glowstone.light_emission = 15;
    define(kGlowstoneBlock, glowstone);

    BlockDefinition glass;
    glass.name = "minecraft:glass";
    glass.opaque = false;
    glass.layer = RenderLayer::Cutout;
    glass.culls_same_neighbour = true;
    glass.texture_tiles.fill(kTileGlass);
    define(kGlassBlock, glass);
}

void BlockRegistry::define(BlockId id, BlockDefinition definition) {
    if (id >= definitions_.size()) {
        definitions_.resize(static_cast<std::size_t>(id) + 1u);
    }
    by_name_[definition.name] = id;
    definitions_[id] = std::move(definition);
}

const BlockDefinition& BlockRegistry::find(BlockId id) const noexcept {
    if (id >= definitions_.size() || definitions_[id].name.empty()) {
        return unknown_;
    }
    return definitions_[id];
}

std::int16_t BlockRegistry::tile_for(BlockState state, Face face) const noexcept {
    const BlockDefinition& definition = find(state.id);
    const std::int16_t tile = definition.texture_tiles[face];
    if (tile >= 0) {
        return tile;
    }
    for (std::size_t candidate = 0; candidate < kFaceCount; ++candidate) {
        if (definition.texture_tiles[candidate] >= 0) {
            return definition.texture_tiles[candidate];
        }
    }
    return -1;
}

}  // namespace obsidian::world
