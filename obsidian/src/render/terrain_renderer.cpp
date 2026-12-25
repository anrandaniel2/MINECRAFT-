#include "obsidian/render/terrain_renderer.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "obsidian/base/log.hpp"
#include "obsidian/base/time.hpp"
#include "obsidian/math/mat.hpp"

namespace obsidian::render {
namespace {

// 80-byte push constant block: model matrix (64) + tint (16). Matches gpu::PipelineDesc.
struct PushConstants {
    float model[16];
    float tint[4];
};
static_assert(sizeof(PushConstants) == 80, "push constant layout must match the pipeline");

void write_model(float* out, math::Vec3 translation) {
    std::memset(out, 0, sizeof(float) * 16);
    out[0] = 1.0f;
    out[5] = 1.0f;
    out[10] = 1.0f;
    out[15] = 1.0f;
    out[12] = translation.x;
    out[13] = translation.y;
    out[14] = translation.z;
}

}  // namespace

TerrainRenderer::TerrainRenderer(gpu::Device& device, const world::BlockRegistry& registry)
    : device_(device), registry_(registry), mesher_(registry) {}

void TerrainRenderer::invalidate(std::int32_t chunk_x, std::int32_t chunk_z) {
    const std::uint64_t key = world::column_key(chunk_x, chunk_z);
    if (std::find(dirty_.begin(), dirty_.end(), key) == dirty_.end()) {
        dirty_.push_back(key);
    }
}

void TerrainRenderer::invalidate_all() {
    dirty_.clear();
    dirty_.reserve(meshes_.size());
    for (const auto& entry : meshes_) {
        dirty_.push_back(entry.first);
    }
}

void TerrainRenderer::upload(const meshing::MeshData& data, math::Vec3 origin,
                             ColumnMesh& target) {
    destroy(target);
    const auto upload_stream = [&](const std::vector<gpu::TerrainVertex>& vertices,
                                   const std::vector<std::uint32_t>& indices, MeshBuffers& out) {
        if (indices.empty()) {
            return;
        }
        gpu::BufferDesc vertex_desc;
        vertex_desc.name = "terrain.vertices";
        vertex_desc.size = vertices.size() * sizeof(gpu::TerrainVertex);
        vertex_desc.usage = gpu::to_bits(gpu::BufferUsage::Vertex);
        vertex_desc.memory = gpu::MemoryKind::DeviceLocalGpuOnly;
        auto vertex_buffer = device_.create_buffer(
            vertex_desc, base::ByteSpan{reinterpret_cast<const std::uint8_t*>(vertices.data()),
                                        vertex_desc.size});
        if (!vertex_buffer) {
            OBS_WARN("render", "vertex upload failed: %s",
                     std::string(vertex_buffer.error().message()).c_str());
            return;
        }
        gpu::BufferDesc index_desc;
        index_desc.name = "terrain.indices";
        index_desc.size = indices.size() * sizeof(std::uint32_t);
        index_desc.usage = gpu::to_bits(gpu::BufferUsage::Index);
        index_desc.memory = gpu::MemoryKind::DeviceLocalGpuOnly;
        auto index_buffer = device_.create_buffer(
            index_desc, base::ByteSpan{reinterpret_cast<const std::uint8_t*>(indices.data()),
                                       index_desc.size});
        if (!index_buffer) {
            device_.destroy_buffer(vertex_buffer.value());
            return;
        }
        out.vertices = vertex_buffer.value();
        out.indices = index_buffer.value();
        out.index_count = static_cast<std::uint32_t>(indices.size());
        stats_.vertex_bytes += vertex_desc.size;
        stats_.index_bytes += index_desc.size;
    };
    upload_stream(data.opaque_vertices, data.opaque_indices, target.opaque);
    upload_stream(data.transparent_vertices, data.transparent_indices, target.translucent);
    target.bounds = data.bounds;
    target.empty = data.empty();
    (void)origin;
}

void TerrainRenderer::destroy(ColumnMesh& mesh) {
    if (mesh.opaque.vertices.valid()) {
        stats_.vertex_bytes -= mesh.opaque.index_count == 0
                                   ? 0
                                   : 0;  // counters are recomputed on release_all
        device_.destroy_buffer(mesh.opaque.vertices);
        mesh.opaque.vertices = {};
    }
    if (mesh.opaque.indices.valid()) {
        device_.destroy_buffer(mesh.opaque.indices);
        mesh.opaque.indices = {};
    }
    if (mesh.translucent.vertices.valid()) {
        device_.destroy_buffer(mesh.translucent.vertices);
        mesh.translucent.vertices = {};
    }
    if (mesh.translucent.indices.valid()) {
        device_.destroy_buffer(mesh.translucent.indices);
        mesh.translucent.indices = {};
    }
    mesh.opaque.index_count = 0;
    mesh.translucent.index_count = 0;
}

void TerrainRenderer::update(const world::World& world, math::Vec3 camera_position,
                             std::uint32_t budget, const meshing::MeshOptions& options) {
    stats_.rebuilt_this_frame = 0;
    if (dirty_.empty()) {
        return;
    }
    // Nearest-first rebuild order: the column under the player's feet is what a stutter is felt in.
    std::sort(dirty_.begin(), dirty_.end(),
              [&](std::uint64_t a, std::uint64_t b) {
                  auto distance = [&](std::uint64_t key) {
                      const auto x = static_cast<std::int32_t>(key >> 32u) * world::kSectionSize +
                                     world::kSectionSize / 2;
                      const auto z = static_cast<std::int32_t>(key & 0xffffffffu) *
                                         world::kSectionSize +
                                     world::kSectionSize / 2;
                      const float dx = static_cast<float>(x) - camera_position.x;
                      const float dz = static_cast<float>(z) - camera_position.z;
                      return dx * dx + dz * dz;
                  };
                  return distance(a) < distance(b);
              });

    const double start = base::monotonic_seconds();
    std::uint32_t built = 0;
    while (!dirty_.empty() && built < budget) {
        const std::uint64_t key = dirty_.front();
        dirty_.erase(dirty_.begin());
        const auto x = static_cast<std::int32_t>(key >> 32u);
        const auto z = static_cast<std::int32_t>(key & 0xffffffffu);
        const world::ChunkColumn* column = world.column(x, z);
        if (column == nullptr) {
            auto found = meshes_.find(key);
            if (found != meshes_.end()) {
                destroy(found->second);
                meshes_.erase(found);
            }
            continue;
        }
        meshing::MeshData data = mesher_.build(world, *column, options);
        ColumnMesh& target = meshes_[key];
        upload(data, math::Vec3{static_cast<float>(column->position().x), 0.0f,
                                static_cast<float>(column->position().z)},
               target);
        target.revision = world.revision();
        if (target.empty) {
            destroy(target);
        }
        ++built;
    }
    stats_.last_build_ms = (base::monotonic_seconds() - start) * 1000.0;
    stats_.rebuilt_this_frame = built;
    stats_.resident_meshes = static_cast<std::uint32_t>(meshes_.size());
}

void TerrainRenderer::draw_opaque(gpu::CommandEncoder& encoder, const Camera& camera,
                                  gpu::PipelineHandle pipeline) {
    if (!pipeline.valid()) {
        return;
    }
    opaque_items_.clear();
    stats_.culled = 0;
    for (const auto& entry : meshes_) {
        const ColumnMesh& mesh = entry.second;
        if (!mesh.opaque.vertices.valid() || mesh.empty) {
            continue;
        }
        if (!camera.visible(mesh.bounds)) {
            ++stats_.culled;
            continue;
        }
        const math::Vec3 origin{static_cast<float>(static_cast<std::int32_t>(entry.first >> 32u) *
                                                   world::kSectionSize),
                                0.0f,
                                static_cast<float>(static_cast<std::int32_t>(entry.first & 0xffffffffu) *
                                                   world::kSectionSize)};
        opaque_items_.push_back(DrawItem{&mesh, origin,
                                        math::length(mesh.bounds.center() - camera.position())});
    }
    // Front-to-back for opaque geometry: early-Z then rejects the rest of the tile's fragments.
    std::sort(opaque_items_.begin(), opaque_items_.end(),
              [](const DrawItem& a, const DrawItem& b) { return a.distance < b.distance; });

    encoder.bind_pipeline(pipeline);
    for (const DrawItem& item : opaque_items_) {
        PushConstants constants{};
        write_model(constants.model, item.origin);
        constants.tint[0] = constants.tint[1] = constants.tint[2] = constants.tint[3] = 1.0f;
        encoder.bind_vertex_buffer(item.mesh->opaque.vertices);
        encoder.bind_index_buffer(item.mesh->opaque.indices);
        encoder.push_constants(&constants, sizeof(constants));
        encoder.draw_indexed(item.mesh->opaque.index_count);
    }
    stats_.opaque_draws = static_cast<std::uint32_t>(opaque_items_.size());
}

void TerrainRenderer::draw_translucent(gpu::CommandEncoder& encoder, const Camera& camera,
                                       gpu::PipelineHandle pipeline) {
    if (!pipeline.valid()) {
        return;
    }
    translucent_items_.clear();
    for (const auto& entry : meshes_) {
        const ColumnMesh& mesh = entry.second;
        if (!mesh.translucent.vertices.valid()) {
            continue;
        }
        if (!camera.visible(mesh.bounds)) {
            ++stats_.culled;
            continue;
        }
        const math::Vec3 origin{static_cast<float>(static_cast<std::int32_t>(entry.first >> 32u) *
                                                   world::kSectionSize),
                                0.0f,
                                static_cast<float>(static_cast<std::int32_t>(entry.first & 0xffffffffu) *
                                                   world::kSectionSize)};
        translucent_items_.push_back(
            DrawItem{&mesh, origin, math::length(mesh.bounds.center() - camera.position())});
    }
    // Back-to-front, because translucent geometry is blended without depth writes.
    std::sort(translucent_items_.begin(), translucent_items_.end(),
              [](const DrawItem& a, const DrawItem& b) { return a.distance > b.distance; });

    encoder.bind_pipeline(pipeline);
    for (const DrawItem& item : translucent_items_) {
        PushConstants constants{};
        write_model(constants.model, item.origin);
        constants.tint[0] = constants.tint[1] = constants.tint[2] = constants.tint[3] = 1.0f;
        encoder.bind_vertex_buffer(item.mesh->translucent.vertices);
        encoder.bind_index_buffer(item.mesh->translucent.indices);
        encoder.push_constants(&constants, sizeof(constants));
        encoder.draw_indexed(item.mesh->translucent.index_count);
    }
    stats_.translucent_draws = static_cast<std::uint32_t>(translucent_items_.size());
}

void TerrainRenderer::evict_far(math::Vec3 camera_position, float radius) {
    std::vector<std::uint64_t> evict;
    for (const auto& entry : meshes_) {
        const auto x = static_cast<std::int32_t>(entry.first >> 32u) * world::kSectionSize +
                       world::kSectionSize / 2;
        const auto z = static_cast<std::int32_t>(entry.first & 0xffffffffu) * world::kSectionSize +
                       world::kSectionSize / 2;
        const float dx = static_cast<float>(x) - camera_position.x;
        const float dz = static_cast<float>(z) - camera_position.z;
        if (std::sqrt(dx * dx + dz * dz) > radius) {
            evict.push_back(entry.first);
        }
    }
    for (const std::uint64_t key : evict) {
        auto found = meshes_.find(key);
        if (found != meshes_.end()) {
            destroy(found->second);
            meshes_.erase(found);
        }
    }
    stats_.resident_meshes = static_cast<std::uint32_t>(meshes_.size());
}

void TerrainRenderer::release_all() {
    for (auto& entry : meshes_) {
        destroy(entry.second);
    }
    meshes_.clear();
    dirty_.clear();
    stats_ = TerrainRendererStats{};
}

std::uint64_t TerrainRenderer::model_matrix_for(math::Vec3 column_origin, float* out) const {
    write_model(out, column_origin);
    return 16;
}

}  // namespace obsidian::render
