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
    define_simple(kStoneBlock, "minecraft:stone", true, true, RenderLayer::Opaque, 1);
    define_simple(kDirtBlock, "minecraft:dirt", true, true, RenderLayer::Opaque, 2);
    define_simple(kSandBlock, "minecraft:sand", true, true, RenderLayer::Opaque, 3);
    define_simple(kLogBlock, "minecraft:log", true, true, RenderLayer::Opaque, 4);
    define_simple(kBedrockBlock, "minecraft:bedrock", true, true, RenderLayer::Opaque, 5);
    define_simple(kGravelBlock, "minecraft:gravel", true, true, RenderLayer::Opaque, 6);

    BlockDefinition grass;
    grass.name = "minecraft:grass_block";
    grass.texture_tiles = {7, 7, 0, 2, 7, 7};  // top, bottom, sides
    grass.tint_group = 1;
    define(kGrassBlock, grass);

    BlockDefinition water;
    water.name = "minecraft:water";
    water.solid = false;
    water.opaque = false;
    water.liquid = true;
    water.layer = RenderLayer::Translucent;
    water.texture_tiles.fill(8);
    water.tint_group = 2;
    define(kWaterBlock, water);

    BlockDefinition leaves;
    leaves.name = "minecraft:leaves";
    leaves.layer = RenderLayer::Cutout;
    leaves.opaque = false;
    leaves.texture_tiles.fill(9);
    leaves.tint_group = 1;
    define(kLeavesBlock, leaves);

    BlockDefinition glowstone;
    glowstone.name = "minecraft:glowstone";
    glowstone.texture_tiles.fill(10);
    glowstone.light_emission = 15;
    define(kGlowstoneBlock, glowstone);

    BlockDefinition glass;
    glass.name = "minecraft:glass";
    glass.opaque = false;
    glass.layer = RenderLayer::Cutout;
    glass.culls_same_neighbour = true;
    glass.texture_tiles.fill(11);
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
