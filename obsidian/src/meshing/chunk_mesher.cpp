#include "obsidian/meshing/chunk_mesher.hpp"

#include <array>

namespace obsidian::meshing {
namespace {

// Face corner offsets in block-local space, counter-clockwise seen from outside the block.
struct FaceCorners {
    std::array<math::Vec3, 4> positions;
    std::array<std::pair<float, float>, 4> uvs;
};

// Corners are ordered so that (0,1,2) and (0,2,3) wind clockwise seen from outside, matching the
// backend's clockwise front face.
constexpr FaceCorners make_face(std::array<math::Vec3, 4> positions,
                                std::array<std::pair<float, float>, 4> uvs) {
    return FaceCorners{positions, uvs};
}

constexpr std::array<FaceCorners, world::kFaceCount> kFaceCorners{{
    make_face(std::array<math::Vec3, 4>{
                  math::Vec3{1.0f, 0.0f, 1.0f}, math::Vec3{1.0f, 0.0f, 0.0f},
                  math::Vec3{1.0f, 1.0f, 0.0f}, math::Vec3{1.0f, 1.0f, 1.0f}},
              std::array<std::pair<float, float>, 4>{
                  std::pair{0.0f, 1.0f}, std::pair{1.0f, 1.0f}, std::pair{1.0f, 0.0f},
                  std::pair{0.0f, 0.0f}}),
    make_face(std::array<math::Vec3, 4>{
                  math::Vec3{0.0f, 0.0f, 0.0f}, math::Vec3{0.0f, 0.0f, 1.0f},
                  math::Vec3{0.0f, 1.0f, 1.0f}, math::Vec3{0.0f, 1.0f, 0.0f}},
              std::array<std::pair<float, float>, 4>{
                  std::pair{0.0f, 1.0f}, std::pair{1.0f, 1.0f}, std::pair{1.0f, 0.0f},
                  std::pair{0.0f, 0.0f}}),
    make_face(std::array<math::Vec3, 4>{
                  math::Vec3{1.0f, 1.0f, 0.0f}, math::Vec3{0.0f, 1.0f, 0.0f},
                  math::Vec3{0.0f, 1.0f, 1.0f}, math::Vec3{1.0f, 1.0f, 1.0f}},
              std::array<std::pair<float, float>, 4>{
                  std::pair{0.0f, 0.0f}, std::pair{1.0f, 0.0f}, std::pair{1.0f, 1.0f},
                  std::pair{0.0f, 1.0f}}),
    make_face(std::array<math::Vec3, 4>{
                  math::Vec3{1.0f, 0.0f, 1.0f}, math::Vec3{0.0f, 0.0f, 1.0f},
                  math::Vec3{0.0f, 0.0f, 0.0f}, math::Vec3{1.0f, 0.0f, 0.0f}},
              std::array<std::pair<float, float>, 4>{
                  std::pair{0.0f, 1.0f}, std::pair{1.0f, 1.0f}, std::pair{1.0f, 0.0f},
                  std::pair{0.0f, 0.0f}}),
    make_face(std::array<math::Vec3, 4>{
                  math::Vec3{0.0f, 0.0f, 1.0f}, math::Vec3{1.0f, 0.0f, 1.0f},
                  math::Vec3{1.0f, 1.0f, 1.0f}, math::Vec3{0.0f, 1.0f, 1.0f}},
              std::array<std::pair<float, float>, 4>{
                  std::pair{0.0f, 1.0f}, std::pair{1.0f, 1.0f}, std::pair{1.0f, 0.0f},
                  std::pair{0.0f, 0.0f}}),
    make_face(std::array<math::Vec3, 4>{
                  math::Vec3{1.0f, 0.0f, 0.0f}, math::Vec3{0.0f, 0.0f, 0.0f},
                  math::Vec3{0.0f, 1.0f, 0.0f}, math::Vec3{1.0f, 1.0f, 0.0f}},
              std::array<std::pair<float, float>, 4>{
                  std::pair{0.0f, 1.0f}, std::pair{1.0f, 1.0f}, std::pair{1.0f, 0.0f},
                  std::pair{0.0f, 0.0f}}),
}};

// Vanilla's per-face shade factors: tops are brightest, bottoms darkest, Z faces darker than X.
constexpr std::array<float, world::kFaceCount> kFaceShade{0.86f, 0.86f, 1.0f, 0.5f, 0.76f, 0.76f};

constexpr std::array<std::array<math::Vec3i, 3>, world::kFaceCount> kAoNeighbours{{
    // +X: side1, side2, corner
    {{{1, -1, 0}, {1, 0, 1}, {1, -1, 1}}},
    {{{-1, -1, 0}, {-1, 0, 1}, {-1, -1, 1}}},
    {{{0, 1, -1}, {1, 1, 0}, {1, 1, -1}}},
    {{{0, -1, -1}, {1, -1, 0}, {1, -1, -1}}},
    {{{1, 0, 1}, {0, -1, 1}, {1, -1, 1}}},
    {{{1, 0, -1}, {0, -1, -1}, {1, -1, -1}}},
}};

constexpr std::array<float, 4> kAoStrength{0.45f, 0.62f, 0.8f, 1.0f};

std::uint8_t shade_to_u8(float value) {
    const float clamped = value < 0.0f ? 0.0f : (value > 1.0f ? 1.0f : value);
    return static_cast<std::uint8_t>(clamped * 255.0f + 0.5f);
}

}  // namespace

void ChunkMesher::build_section(const world::World& world, const world::ChunkColumn& column,
                                std::int32_t section_index, const MeshOptions& options,
                                MeshData& output) const {
    const world::ChunkSection* section = column.section(section_index);
    if (section == nullptr || section->empty()) {
        return;
    }
    const math::Vec3i base = column.position();
    const std::int32_t world_base_y = (section_index + world::kMinSectionY) * world::kSectionSize;

    for (std::int32_t y = 0; y < world::kSectionSize; ++y) {
        for (std::int32_t z = 0; z < world::kSectionSize; ++z) {
            for (std::int32_t x = 0; x < world::kSectionSize; ++x) {
                const world::BlockState state = section->get(x, y, z);
                if (state.id == world::kAirBlock) {
                    continue;
                }
                const math::Vec3i local{x, y, z};
                const std::int32_t world_y = world_base_y + y;
                for (std::size_t face_index = 0; face_index < world::kFaceCount; ++face_index) {
                    const auto face = static_cast<world::Face>(face_index);
                    const math::Vec3i normal = world::face_normal(face);
                    const math::Vec3i neighbour_world{base.x + x + normal.x, world_y + normal.y,
                                                      base.z + z + normal.z};
                    const world::BlockState neighbour = world.block(neighbour_world);
                    const world::BlockDefinition& neighbour_definition =
                        registry_.find(neighbour.id);
                    const world::BlockDefinition& definition = registry_.find(state.id);

                    if (neighbour_definition.opaque) {
                        continue;
                    }
                    if (definition.culls_same_neighbour && neighbour.id == state.id) {
                        continue;
                    }
                    if (definition.liquid && neighbour_definition.liquid) {
                        continue;
                    }
                    emit_face(world, column, local, world_y, face, state, options, output);
                }
            }
        }
    }
}

void ChunkMesher::emit_face(const world::World& world, const world::ChunkColumn& column,
                            const math::Vec3i& local_position, std::int32_t world_y,
                            world::Face face, world::BlockState state, const MeshOptions& options,
                            MeshData& output) const {
    const math::Vec3i base = column.position();
    const world::BlockDefinition& definition = registry_.find(state.id);
    const FaceCorners& corners = kFaceCorners[face];
    const math::Vec3i normal = world::face_normal(face);
    const math::Vec3i face_neighbour{base.x + local_position.x + normal.x,
                                     world_y + normal.y,
                                     base.z + local_position.z + normal.z};

    // Flat face light from the block in front of the face, exactly what Bedrock's non-smooth
    // lighting path samples.
    const std::uint8_t sky = world.sky_light(face_neighbour);
    const std::uint8_t block_light = world.block_light(face_neighbour);
    const float shade = definition.shade_faces ? kFaceShade[face] : 1.0f;

    std::int16_t tile = registry_.tile_for(state, face);
    if (tile < 0) {
        return;
    }
    if (tile >= static_cast<std::int16_t>(options.atlas.tile_count)) {
        tile = 0;
    }
    const std::uint32_t tiles_per_row = options.atlas.tiles_per_row;
    const std::uint32_t tile_x = static_cast<std::uint32_t>(tile) % tiles_per_row;
    const std::uint32_t tile_y = static_cast<std::uint32_t>(tile) / tiles_per_row;
    const float tile_size = static_cast<float>(options.atlas.tile_size);

    std::uint8_t tint_r = 255;
    std::uint8_t tint_g = 255;
    std::uint8_t tint_b = 255;
    switch (definition.tint_group) {
        case 1:
            tint_r = options.grass_tint[0];
            tint_g = options.grass_tint[1];
            tint_b = options.grass_tint[2];
            break;
        case 2:
            tint_r = options.water_tint[0];
            tint_g = options.water_tint[1];
            tint_b = options.water_tint[2];
            break;
        default:
            break;
    }
    // Grass/foliage tint applies to the top and side faces only, as in vanilla.
    if (definition.tint_group == 1 && face == world::kFaceNegativeY) {
        tint_r = tint_g = tint_b = 255;
    }

    const bool transparent = definition.layer == world::RenderLayer::Translucent;
    std::vector<gpu::TerrainVertex>& vertices =
        transparent ? output.transparent_vertices : output.opaque_vertices;
    std::vector<std::uint32_t>& indices =
        transparent ? output.transparent_indices : output.opaque_indices;
    const auto vertex_base = static_cast<std::uint32_t>(vertices.size());

    for (int corner = 0; corner < 4; ++corner) {
        const math::Vec3& offset = corners.positions[static_cast<std::size_t>(corner)];
        gpu::TerrainVertex vertex;
        vertex.x = static_cast<float>(local_position.x) + offset.x;
        vertex.y = static_cast<float>(world_y - (world_y / world::kSectionSize) * world::kSectionSize) +
                   offset.y;
        vertex.z = static_cast<float>(local_position.z) + offset.z;
        // World Y within the column, so the vertex data stays column-local and the model matrix
        // places it.
        vertex.y = static_cast<float>(world_y) + offset.y;
        const auto uv = corners.uvs[static_cast<std::size_t>(corner)];
        const float texel_u = static_cast<float>(tile_x) * tile_size + uv.first * tile_size;
        const float texel_v = static_cast<float>(tile_y) * tile_size + uv.second * tile_size;
        vertex.u = static_cast<std::uint16_t>(texel_u);
        vertex.v = static_cast<std::uint16_t>(texel_v);
        vertex.sky_light = sky;
        vertex.block_light = block_light;

        float occlusion = 1.0f;
        if (options.generate_ao && !transparent) {
            const auto& neighbours = kAoNeighbours[face];
            int occluders = 0;
            for (const math::Vec3i& offset_neighbour : neighbours) {
                const math::Vec3i sample{base.x + local_position.x + offset_neighbour.x,
                                         world_y + offset_neighbour.y,
                                         base.z + local_position.z + offset_neighbour.z};
                if (registry_.is_opaque(world.block(sample))) {
                    ++occluders;
                }
            }
            occlusion = kAoStrength[static_cast<std::size_t>(3 - occluders)];
        }
        vertex.ambient_occlusion = shade_to_u8(occlusion * shade);
        std::uint8_t flags = 0;
        if (definition.liquid) {
            flags = static_cast<std::uint8_t>(flags | gpu::kTerrainFlagWater);
        }
        if (definition.tint_group == 1) {
            flags = static_cast<std::uint8_t>(flags | gpu::kTerrainFlagSway);
        }
        if (definition.light_emission > 0) {
            flags = static_cast<std::uint8_t>(flags | gpu::kTerrainFlagEmissive);
        }
        vertex.flags = flags;
        vertex.tint_r = tint_r;
        vertex.tint_g = tint_g;
        vertex.tint_b = tint_b;
        vertex.tint_a = static_cast<std::uint8_t>(definition.liquid ? 170 : 255);
        vertices.push_back(vertex);
    }

    // Winding for the (+X, -X, ...) corner order above. A face seen from outside comes out
    // counter-clockwise in the framebuffer's y-down coordinates: that is the front side both
    // backends cull against, so flipping this order swaps front and back for every block.
    indices.push_back(vertex_base + 0);
    indices.push_back(vertex_base + 1);
    indices.push_back(vertex_base + 2);
    indices.push_back(vertex_base + 0);
    indices.push_back(vertex_base + 2);
    indices.push_back(vertex_base + 3);

    if (transparent) {
        ++output.transparent_quads;
    } else {
        ++output.opaque_quads;
    }

    for (int corner = 0; corner < 4; ++corner) {
        const math::Vec3& offset = corners.positions[static_cast<std::size_t>(corner)];
        output.bounds.expand(
            math::Vec3{static_cast<float>(base.x) + static_cast<float>(local_position.x) + offset.x,
                       static_cast<float>(world_y) + offset.y,
                       static_cast<float>(base.z) + static_cast<float>(local_position.z) + offset.z});
    }
}

MeshData ChunkMesher::build(const world::World& world, const world::ChunkColumn& column,
                            const MeshOptions& options) const {
    MeshData output;
    for (std::int32_t index = 0; index < world::kSectionCount; ++index) {
        build_section(world, column, index, options, output);
    }
    return output;
}

}  // namespace obsidian::meshing
