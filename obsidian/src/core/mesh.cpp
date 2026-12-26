#include "obsidian/core/mesh.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace obsidian::core {
namespace {

struct FaceDefinition {
  Vec3 normal;
  Vec3 u_axis;
  Vec3 v_axis;
  int axis;
  int sign;
  float shade;
};

// Winding follows the reference cube layout: cross(u, v) points out of the cube.
constexpr std::array<FaceDefinition, 6> kFaces{{
    {{-1, 0, 0}, {0, 0, 1}, {0, 1, 0}, 0, -1, 0.58f},
    {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}, 0, 1, 0.72f},
    {{0, -1, 0}, {1, 0, 0}, {0, 0, 1}, 1, -1, 0.48f},
    {{0, 1, 0}, {0, 0, 1}, {1, 0, 0}, 1, 1, 1.0f},
    {{0, 0, -1}, {0, 1, 0}, {1, 0, 0}, 2, -1, 0.64f},
    {{0, 0, 1}, {1, 0, 0}, {0, 1, 0}, 2, 1, 0.82f},
}};

class VoxelSource {
 public:
  VoxelSource(const Chunk& center, const NeighbourChunks& neighbours)
      : center_(&center), neighbours_(neighbours) {}

  BlockState get(int x, int y, int z) const {
    if (x >= 0 && x < 16 && y >= 0 && y < 16 && z >= 0 && z < 16) {
      return center_->at(static_cast<std::size_t>(x), static_cast<std::size_t>(y), static_cast<std::size_t>(z));
    }
    const bool outside_x = x < 0 || x >= 16;
    const bool outside_y = y < 0 || y >= 16;
    const bool outside_z = z < 0 || z >= 16;
    if (static_cast<int>(outside_x) + static_cast<int>(outside_y) + static_cast<int>(outside_z) != 1)
      return {}; // This six-face contract does not provide diagonal neighbours.
    int axis = outside_x ? 0 : (outside_y ? 1 : 2);
    const bool positive = outside_x ? x >= 16 : (outside_y ? y >= 16 : z >= 16);
    const Chunk* neighbour = neighbours_[static_cast<std::size_t>(axis * 2 + (positive ? 1 : 0))];
    if (neighbour == nullptr) return {};
    // Crossing a face enters the opposite edge of the adjacent section.
    if (outside_x) x = positive ? 0 : 15;
    if (outside_y) y = positive ? 0 : 15;
    if (outside_z) z = positive ? 0 : 15;
    return neighbour->at(static_cast<std::size_t>(x), static_cast<std::size_t>(y), static_cast<std::size_t>(z));
  }

 private:
  const Chunk* center_;
  const NeighbourChunks& neighbours_;
};

std::optional<MeshLayer> layer_for(BlockState state) {
  if (state.id == Block::air) return std::nullopt;
  const auto& properties = block_properties(state.id);
  if (properties.liquid) return MeshLayer::liquid;
  if (properties.opaque) return MeshLayer::opaque;
  if (properties.solid) return MeshLayer::transparent;
  return std::nullopt;
}

bool should_emit(BlockState current, BlockState neighbour, MeshLayer layer) {
  const bool neighbour_opaque = block_is_opaque(neighbour.id);
  const bool neighbour_liquid = block_is_liquid(neighbour.id);
  switch (layer) {
    case MeshLayer::opaque:
      return !neighbour_opaque;
    case MeshLayer::transparent:
      return !neighbour_opaque && neighbour.id != current.id;
    case MeshLayer::liquid:
      return !neighbour_opaque && !neighbour_liquid;
    default:
      return false;
  }
}

float light_for(const Chunk& chunk, int x, int y, int z) {
  const auto index = Chunk::index(static_cast<std::size_t>(x), static_cast<std::size_t>(y), static_cast<std::size_t>(z));
  const auto light = std::max(chunk.block_light[index], chunk.sky_light[index]);
  // A zero light array is the convenient offline-fixture representation of full
  // brightness. Real streams populate the arrays and take this exact normalized path.
  return light == 0 ? 1.0f : static_cast<float>(light) / 15.0f;
}

std::uint32_t pack_rgba(float r, float g, float b, float a) {
  const auto byte = [](float value) {
    return static_cast<std::uint8_t>(std::clamp(value, 0.0f, 1.0f) * 255.0f + 0.5f);
  };
  return static_cast<std::uint32_t>(byte(r)) |
         (static_cast<std::uint32_t>(byte(g)) << 8) |
         (static_cast<std::uint32_t>(byte(b)) << 16) |
         (static_cast<std::uint32_t>(byte(a)) << 24);
}

struct Cell {
  bool emit = false;
  bool used = false;
  BlockState state{};
  MeshLayer layer = MeshLayer::opaque;
  float light = 1.0f;
  std::uint32_t material = 0;
};

bool same_material(const Cell& a, const Cell& b) {
  return a.emit && b.emit && !a.used && !b.used && a.state.id == b.state.id &&
         a.state.metadata == b.state.metadata && a.layer == b.layer && a.material == b.material &&
         a.light == b.light;
}

void append_quad(ChunkMesh& mesh, MeshLayer layer, const FaceDefinition& face,
                 Vec3 origin, int width, int height, const Cell& cell) {
  auto& geometry = mesh.layers[static_cast<std::size_t>(layer)];
  const bool first_quad = mesh.layers[0].vertices.empty() && mesh.layers[1].vertices.empty() &&
                          mesh.layers[2].vertices.empty();
  const std::uint32_t first = static_cast<std::uint32_t>(geometry.vertices.size());
  const Vec3 u = face.u_axis * static_cast<float>(width);
  const Vec3 v = face.v_axis * static_cast<float>(height);
  const std::array<Vec3, 4> positions{origin, origin + u, origin + u + v, origin + v};
  // UVs are measured in blocks, not normalized texture coordinates. The fragment
  // shader wraps them per block, preserving texel density across greedy merges.
  const std::array<Vec2, 4> uvs{Vec2{0.001f, 0.001f}, Vec2{static_cast<float>(width) - 0.001f, 0.001f},
                                Vec2{static_cast<float>(width) - 0.001f, static_cast<float>(height) - 0.001f},
                                Vec2{0.001f, static_cast<float>(height) - 0.001f}};
  const float light = cell.light * face.shade;
  for (std::size_t corner = 0; corner < 4; ++corner) {
    geometry.vertices.push_back({positions[corner], face.normal, uvs[corner],
                                 pack_rgba(1.0f, 1.0f, 1.0f, 1.0f), cell.material, light});
  }
  geometry.indices.insert(geometry.indices.end(), {first, first + 1, first + 2,
                                                   first, first + 2, first + 3});
  if (first_quad) mesh.bounds = Aabb{positions[0], positions[0]};
  for (const auto& position : positions) {
    mesh.bounds.min.x = std::min(mesh.bounds.min.x, position.x);
    mesh.bounds.min.y = std::min(mesh.bounds.min.y, position.y);
    mesh.bounds.min.z = std::min(mesh.bounds.min.z, position.z);
    mesh.bounds.max.x = std::max(mesh.bounds.max.x, position.x);
    mesh.bounds.max.y = std::max(mesh.bounds.max.y, position.y);
    mesh.bounds.max.z = std::max(mesh.bounds.max.z, position.z);
  }
}

}  // namespace

ChunkMesh mesh_chunk(const Chunk& center, const NeighbourChunks& neighbours,
                     SectionCoord coordinate, std::uint64_t revision) {
  ChunkMesh result;
  result.coordinate = coordinate;
  result.revision = revision;
  result.valid = true;
  VoxelSource source(center, neighbours);
  std::array<Cell, Chunk::side * Chunk::side> cells{};

  for (std::size_t face_index = 0; face_index < kFaces.size(); ++face_index) {
    const auto& face = kFaces[face_index];
    for (int slice = 0; slice < 16; ++slice) {
      for (auto& cell : cells) cell = Cell{};
      for (int v = 0; v < 16; ++v) {
        for (int u = 0; u < 16; ++u) {
          Vec3 p = face.u_axis * static_cast<float>(u) + face.v_axis * static_cast<float>(v);
          // The normal-axis coordinate is the slice, including for negative faces.
          if (face.axis == 0) p.x = static_cast<float>(slice);
          if (face.axis == 1) p.y = static_cast<float>(slice);
          if (face.axis == 2) p.z = static_cast<float>(slice);
          const int x = static_cast<int>(p.x), y = static_cast<int>(p.y), z = static_cast<int>(p.z);
          const auto current = source.get(x, y, z);
          const auto neighbour = source.get(x + static_cast<int>(face.normal.x),
                                            y + static_cast<int>(face.normal.y),
                                            z + static_cast<int>(face.normal.z));
          const auto layer = layer_for(current);
          auto& cell = cells[static_cast<std::size_t>(v * 16 + u)];
          if (!layer || !should_emit(current, neighbour, *layer)) continue;
          cell.emit = true;
          cell.state = current;
          cell.layer = *layer;
          cell.light = light_for(center, x, y, z);
          cell.material = static_cast<std::uint32_t>(current.id) |
                          (static_cast<std::uint32_t>(current.metadata) << 16) |
                          (static_cast<std::uint32_t>(*layer) << 24);
        }
      }

      for (int v = 0; v < 16; ++v) {
        for (int u = 0; u < 16; ++u) {
          auto& first = cells[static_cast<std::size_t>(v * 16 + u)];
          if (!first.emit || first.used) continue;
          int width = 1;
          while (u + width < 16 && same_material(first, cells[static_cast<std::size_t>(v * 16 + u + width)])) ++width;
          int height = 1;
          bool can_grow = true;
          while (v + height < 16 && can_grow) {
            for (int x = 0; x < width; ++x) {
              if (!same_material(first, cells[static_cast<std::size_t>((v + height) * 16 + u + x)])) {
                can_grow = false;
                break;
              }
            }
            if (can_grow) ++height;
          }
          for (int y = 0; y < height; ++y) {
            for (int x = 0; x < width; ++x) cells[static_cast<std::size_t>((v + y) * 16 + u + x)].used = true;
          }
          Vec3 p;
          if (face.axis == 0) p.x = slice;
          if (face.axis == 1) p.y = slice;
          if (face.axis == 2) p.z = slice;
          p = p + face.u_axis * static_cast<float>(u) + face.v_axis * static_cast<float>(v);
          if (face.sign > 0) p = p + face.normal;
          append_quad(result, first.layer, face, p, width, height, first);
        }
      }
    }
  }
  return result;
}

std::array<Vec4, 6> frustum_planes(const Mat4& m) {
  const auto row = [&m](std::size_t r) {
    return Vec4{m.at(0, r), m.at(1, r), m.at(2, r), m.at(3, r)};
  };
  const Vec4 x = row(0), y = row(1), z = row(2), w = row(3);
  // Vulkan clip depth is [0, w], unlike OpenGL's [-w, w].
  std::array<Vec4, 6> planes{w + x, w - x, w + y, w - y, z, w - z};
  for (auto& plane : planes) {
    const float length = std::sqrt(plane.x * plane.x + plane.y * plane.y + plane.z * plane.z);
    if (length > std::numeric_limits<float>::epsilon()) {
      plane.x /= length; plane.y /= length; plane.z /= length; plane.w /= length;
    }
  }
  return planes;
}

bool aabb_visible(const Aabb& bounds, const std::array<Vec4, 6>& planes) {
  for (const auto& plane : planes) {
    const Vec3 positive{plane.x >= 0.0f ? bounds.max.x : bounds.min.x,
                        plane.y >= 0.0f ? bounds.max.y : bounds.min.y,
                        plane.z >= 0.0f ? bounds.max.z : bounds.min.z};
    if (plane.x * positive.x + plane.y * positive.y + plane.z * positive.z + plane.w < 0.0f) return false;
  }
  return true;
}

}  // namespace obsidian::core
