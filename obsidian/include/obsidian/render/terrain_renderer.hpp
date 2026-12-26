// Terrain rendering: per-column GPU mesh cache, streaming updates and culled draws.
//
// Meshes are built on worker threads (the mesher is pure) and uploaded on the frame thread inside a
// bounded budget, so a burst of column arrivals cannot push a frame past its deadline. Each column
// owns one vertex/index pair for opaque geometry and one for translucent geometry; a column whose
// meshes are empty frees its buffers instead of holding zero-length allocations.
#pragma once

#include <cstdint>
#include <memory>
#include <unordered_map>
#include <vector>

#include "obsidian/gpu/device.hpp"
#include "obsidian/math/geom.hpp"
#include "obsidian/meshing/chunk_mesher.hpp"
#include "obsidian/render/camera.hpp"
#include "obsidian/render/pipelines.hpp"
#include "obsidian/world/world.hpp"

namespace obsidian::render {

struct TerrainRendererStats {
    std::uint32_t resident_meshes = 0;
    std::uint32_t opaque_draws = 0;
    std::uint32_t translucent_draws = 0;
    std::uint32_t culled = 0;
    std::uint32_t rebuilt_this_frame = 0;
    std::uint64_t vertex_bytes = 0;
    std::uint64_t index_bytes = 0;
    double last_build_ms = 0.0;
};

class TerrainRenderer {
public:
    TerrainRenderer(gpu::Device& device, const world::BlockRegistry& registry);

    // Marks a column dirty; the next update rebuilds it.
    void invalidate(std::int32_t chunk_x, std::int32_t chunk_z);
    void invalidate_all();

    // Rebuilds up to `budget` dirty columns (nearest first) and uploads their meshes.
    void update(const world::World& world, math::Vec3 camera_position, std::uint32_t budget,
                const meshing::MeshOptions& options);

    // Records the opaque and translucent draws for one pass each. `alpha` interpolates the camera
    // position used for translucent back-to-front ordering.
    void draw_opaque(gpu::CommandEncoder& encoder, const Camera& camera,
                     gpu::PipelineHandle pipeline);
    void draw_translucent(gpu::CommandEncoder& encoder, const Camera& camera,
                          gpu::PipelineHandle pipeline);

    // Releases GPU memory for columns outside `radius` of the camera.
    void evict_far(math::Vec3 camera_position, float radius);

    void release_all();

    [[nodiscard]] const TerrainRendererStats& stats() const noexcept { return stats_; }
    [[nodiscard]] std::uint64_t model_matrix_for(math::Vec3 column_origin, float* out) const;

private:
    struct MeshBuffers {
        gpu::BufferHandle vertices{};
        gpu::BufferHandle indices{};
        std::uint32_t index_count = 0;
    };
    struct ColumnMesh {
        MeshBuffers opaque;
        MeshBuffers translucent;
        math::Aabb bounds = math::Aabb::empty();
        std::uint64_t revision = 0;
        bool empty = true;
    };
    struct DrawItem {
        const ColumnMesh* mesh = nullptr;
        math::Vec3 origin{};
        float distance = 0.0f;
    };

    void upload(const meshing::MeshData& data, math::Vec3 origin, ColumnMesh& target);
    void destroy(ColumnMesh& mesh);

    gpu::Device& device_;
    // Injected into the mesher; held here so the dependency is visible at this seam.
    [[maybe_unused]] const world::BlockRegistry& registry_;
    std::unordered_map<std::uint64_t, ColumnMesh> meshes_;
    std::vector<std::uint64_t> dirty_;
    std::vector<DrawItem> opaque_items_;
    std::vector<DrawItem> translucent_items_;
    TerrainRendererStats stats_;
    meshing::ChunkMesher mesher_;
};

}  // namespace obsidian::render
