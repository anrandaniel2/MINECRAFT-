// Chunk geometry generation.
//
// Produces the two vertex streams the terrain renderer submits: opaque (single layer, front to
// back) and translucent (sorted by distance at draw time). Faces hidden by a neighbouring opaque
// block are skipped, identical neighbour blocks of a culling kind hide each other, and every
// vertex carries ambient occlusion and light so the fragment stage does no neighbour lookups.
//
// Deliberate deviation from the reference client's mesher, recorded in docs/parity.md: lighting is
// flat per face with per-vertex ambient occlusion instead of full smooth lighting. It is the
// cheaper of the two on a phone GPU (four light fetches per quad instead of twelve, one light
// interpolation instead of two) and is what Bedrock itself does with smooth lighting off.
#pragma once

#include <cstdint>
#include <vector>

#include "obsidian/gpu/vertex.hpp"
#include "obsidian/math/geom.hpp"
#include "obsidian/world/block.hpp"
#include "obsidian/world/world.hpp"

namespace obsidian::meshing {

// Atlas layout the mesher writes texel coordinates against.
struct AtlasLayout {
    std::uint32_t tile_size = 16;      // pixels per tile
    std::uint32_t tiles_per_row = 16;  // atlas is tiles_per_row x tiles_per_row tiles
    std::uint32_t tile_count = 256;
};

struct MeshData {
    std::vector<gpu::TerrainVertex> opaque_vertices;
    std::vector<std::uint32_t> opaque_indices;
    std::vector<gpu::TerrainVertex> transparent_vertices;
    std::vector<std::uint32_t> transparent_indices;
    math::Aabb bounds = math::Aabb::empty();
    std::uint32_t opaque_quads = 0;
    std::uint32_t transparent_quads = 0;

    [[nodiscard]] bool empty() const noexcept {
        return opaque_indices.empty() && transparent_indices.empty();
    }
    [[nodiscard]] std::size_t vertex_bytes() const noexcept {
        return (opaque_vertices.size() + transparent_vertices.size()) * sizeof(gpu::TerrainVertex) +
               (opaque_indices.size() + transparent_indices.size()) * sizeof(std::uint32_t);
    }
};

struct MeshOptions {
    AtlasLayout atlas;
    // Biome tint applied to tinted blocks. The streamer fills this from the biome of the column
    // centre; the mesher never reads the biome lattice itself.
    std::uint8_t grass_tint[3] = {124, 189, 74};
    std::uint8_t water_tint[3] = {58, 118, 214};
    bool generate_ao = true;
};

class ChunkMesher {
public:
    explicit ChunkMesher(const world::BlockRegistry& registry) : registry_(registry) {}

    // Builds geometry for one column. `world` supplies neighbour blocks across column borders, so
    // a column can be rebuilt independently of its neighbours' meshes.
    [[nodiscard]] MeshData build(const world::World& world, const world::ChunkColumn& column,
                                 const MeshOptions& options) const;

    // Builds one section only; the streamer meshes per section so a single block change costs a
    // 16^3 rebuild instead of a whole column.
    void build_section(const world::World& world, const world::ChunkColumn& column,
                       std::int32_t section_index, const MeshOptions& options,
                       MeshData& output) const;

private:
    void emit_face(const world::World& world, const world::ChunkColumn& column,
                   const math::Vec3i& local_position, std::int32_t world_y, world::Face face,
                   world::BlockState state, const MeshOptions& options, MeshData& output) const;

    const world::BlockRegistry& registry_;
};

}  // namespace obsidian::meshing
