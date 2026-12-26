#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <type_traits>
#include <vector>

#include "obsidian/core/math.hpp"
#include "obsidian/core/world.hpp"

namespace obsidian::core {

struct TerrainVertex {
  Vec3 position{};
  Vec3 normal{};
  Vec2 uv{};
  std::uint32_t color = 0xffffffffU; // packed RGBA8, little-endian byte order
  std::uint32_t material = 0;
  float light = 1.0f;
};
static_assert(std::is_standard_layout_v<TerrainVertex>);

enum class MeshLayer : std::uint8_t { opaque = 0, transparent = 1, liquid = 2, count };

struct MeshGeometry {
  std::vector<TerrainVertex> vertices;
  std::vector<std::uint32_t> indices;
  bool empty() const { return indices.empty(); }
};

struct ChunkMesh {
  SectionCoord coordinate{};
  std::array<MeshGeometry, static_cast<std::size_t>(MeshLayer::count)> layers;
  Aabb bounds{};
  std::uint64_t revision = 0;
  bool valid = false;

  bool empty() const {
    for (const auto& layer : layers) if (!layer.empty()) return false;
    return true;
  }
};

using NeighbourChunks = std::array<const Chunk*, 6>;

// Meshes one section with the same six-face neighbourhood contract as the reference.
// The implementation emits indexed quads, culls hidden faces, merges coplanar runs,
// and keeps opaque, cutout and liquid geometry in separate draw streams.
ChunkMesh mesh_chunk(const Chunk& center, const NeighbourChunks& neighbours,
                     SectionCoord coordinate, std::uint64_t revision = 0);

// Frustum test shared by CPU culling and the render scheduler. The six planes are
// extracted from a column-major view-projection matrix.
std::array<Vec4, 6> frustum_planes(const Mat4& view_projection);
bool aabb_visible(const Aabb& bounds, const std::array<Vec4, 6>& planes);

}  // namespace obsidian::core
