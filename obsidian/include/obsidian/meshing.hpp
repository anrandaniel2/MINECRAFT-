// CPU terrain meshing: builds expanded vertex/index streams per sub-chunk
// from committed world blocks. Faces are culled against opaque neighbours,
// per-vertex ambient occlusion follows the standard voxel side/corner rule,
// and light is baked from a caller sampler (block + sky light query) so the
// mesher stays independent of the lighting model. Output streams feed the
// Vulkan terrain pipelines directly (one draw per stream per chunk).
#pragma once

#include "obsidian/core.hpp"
#include "obsidian/world.hpp"

#include <functional>
#include <vector>

namespace obsidian::meshing {

inline constexpr std::array<float, 6> kFaceShade = {0.5F, 1.0F, 0.8F, 0.8F, 0.6F, 0.6F};
// Face order: 0 down(-Y), 1 up(+Y), 2 north(-Z), 3 south(+Z), 4 west(-X), 5 east(+X)
inline constexpr std::array<std::array<int, 3>, 6> kFaceNormal = {{
    {0, -1, 0}, {0, 1, 0}, {0, 0, -1}, {0, 0, 1}, {-1, 0, 0}, {1, 0, 0},
}};

struct Vertex {
    float x = 0, y = 0, z = 0;
    float u = 0, v = 0;
    float light = 1.0F;      // baked (face shade x light level), 0..1
    uint8_t face = 0;
    uint8_t pad[3] = {0, 0, 0};
};
static_assert(sizeof(Vertex) == 28, "terrain vertex layout is a GPU contract");

struct Streams {
    std::vector<Vertex> opaqueVertices;
    std::vector<uint32_t> opaqueIndices;
    std::vector<Vertex> cutoutVertices;
    std::vector<uint32_t> cutoutIndices;
    std::vector<Vertex> translucentVertices;
    std::vector<uint32_t> translucentIndices;
    [[nodiscard]] bool empty() const { return opaqueVertices.empty() && cutoutVertices.empty() && translucentVertices.empty(); }
    [[nodiscard]] size_t triangleCount() const {
        return (opaqueIndices.size() + cutoutIndices.size() + translucentIndices.size()) / 3;
    }
    [[nodiscard]] size_t byteSize() const {
        return (opaqueVertices.size() + cutoutVertices.size() + translucentVertices.size()) * sizeof(Vertex) +
               (opaqueIndices.size() + cutoutIndices.size() + translucentIndices.size()) * 4;
    }
};

// Packed quad record compatibility with the reference mesher's public type
// (two u32 words). Obsidian's GPU path consumes the expanded streams above;
// this packing exists for parity tooling and tests. Layout: geometry packs
// signed biased origin (10 bits/axis, +512), face (3 bits), layer (1 bit);
// material packs texture index (16 bits) and block runtime id (16 bits).
struct PackedQuad {
    uint32_t geometry = 0;
    uint32_t material = 0;
};
[[nodiscard]] PackedQuad packQuad(int x, int y, int z, uint8_t face, uint8_t layer,
                                  uint16_t textureIndex, uint16_t blockId);

struct MeshContext {
    // World-space block query (runtime id). Must answer for neighbours
    // outside the sub-chunk being meshed.
    std::function<uint32_t(int wx, int wy, int wz)> blockAt;
    const world::BlockRegistry* registry = nullptr;
    uint32_t airId = 0;
    // Combined light 0..15 at a block position (block light merged with
    // sky light by the caller). Empty = full bright.
    std::function<uint8_t(int wx, int wy, int wz)> lightAt;
    // Atlas grid: textures are laid out in 16 columns of equal cells.
    int atlasColumns = 16;
    int atlasRows = 16;
};

// Meshes the sub-chunk whose minimum corner is (originX, originY, originZ),
// emitting world-space geometry.
[[nodiscard]] Streams meshSubChunk(const MeshContext& ctx, int originX, int originY, int originZ);

// Cheap change test used by the chunk scheduler: comparing the block layer
// identity of a sub-chunk before/after edits avoids remeshing on no-ops.
[[nodiscard]] uint64_t subChunkIdentity(const world::SubChunk& subChunk);

} // namespace obsidian::meshing
