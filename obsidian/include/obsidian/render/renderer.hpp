// Frame renderer: the object the game calls once per frame.
//
// Each frame builds a fresh render graph (sky -> terrain opaque -> terrain translucent -> entities
// -> UI), lets the graph order and cull the passes, and executes it against the device. The graph
// is rebuilt rather than mutated because it is cheap (a handful of string-keyed nodes) and because a
// per-frame graph cannot leak state between frames.
#pragma once

#include <vector>

#include "obsidian/assets/asset_manager.hpp"
#include "obsidian/gpu/device.hpp"
#include "obsidian/gpu/shader.hpp"
#include "obsidian/gpu/vertex.hpp"
#include "obsidian/graph/render_graph.hpp"
#include "obsidian/meshing/chunk_mesher.hpp"
#include "obsidian/render/camera.hpp"
#include "obsidian/render/draw_list.hpp"
#include "obsidian/render/pipelines.hpp"
#include "obsidian/render/terrain_renderer.hpp"
#include "obsidian/render/ui_renderer.hpp"
#include "obsidian/world/world.hpp"

namespace obsidian::render {

// Everything the renderer needs about the current frame. Pointers are non-owning and only valid
// for the duration of the call.
struct Scene {
    const world::World* world = nullptr;
    meshing::MeshOptions mesh_options{};
    math::Vec3 camera_position{};
    float yaw = 0.0f;
    float pitch = 0.0f;
    float field_of_view = 70.0f;
    float view_distance = 256.0f;
    float elapsed_seconds = 0.0f;
    float daylight = 1.0f;
    float sky_light_scale = 1.0f;
    float block_light_scale = 1.0f;
    math::Vec3 sun_direction{0.35f, 0.9f, 0.25f};
    Color fog_color = Color::from_hex(0x9fc4e8);
    float fog_start = 96.0f;
    float fog_end = 240.0f;
    bool draw_world = true;
    const DrawList* ui = nullptr;
    // Mesh budget for this frame: how many dirty columns may be rebuilt.
    std::uint32_t mesh_budget = 2;
};

struct RendererStats {
    std::uint64_t frames = 0;
    double last_cpu_ms = 0.0;
    double average_cpu_ms = 0.0;
    std::uint32_t passes = 0;
    std::uint32_t passes_culled = 0;
    std::uint64_t draw_calls = 0;
    std::uint64_t triangles = 0;
    std::uint64_t graph_transient_bytes = 0;
    std::uint64_t gpu_buffer_bytes = 0;
    std::uint64_t gpu_texture_bytes = 0;
};

class Renderer {
public:
    Renderer(gpu::Device& device, const assets::AssetManager& assets,
             const world::BlockRegistry& registry);
    ~Renderer();

    // Loads shaders (from the shader directory or an embedded library), creates pipelines, the
    // terrain atlas texture, the UI renderer and the frame uniform buffer.
    [[nodiscard]] base::Status initialize(const std::string& shader_directory = {});
    void release();

    [[nodiscard]] base::Status render(const Scene& scene);

    void set_camera_settings(const CameraSettings& settings);
    [[nodiscard]] const Camera& camera() const noexcept { return camera_; }
    [[nodiscard]] TerrainRenderer& terrain() noexcept { return terrain_; }
    [[nodiscard]] UiRenderer& ui() noexcept { return ui_; }
    [[nodiscard]] const RendererStats& stats() const noexcept { return stats_; }
    [[nodiscard]] const graph::GraphStats& graph_stats() const noexcept { return graph_stats_; }
    [[nodiscard]] const PipelineLibrary& pipelines() const noexcept { return pipelines_; }
    // Rebuilds pipelines after a surface format change and drops cached state that depended on it.
    [[nodiscard]] base::Status notify_surface_changed(gpu::Format color_format);
    // Reads the last frame's colour target as RGBA8 (screenshots, golden tests).
    [[nodiscard]] base::Result<std::vector<std::uint8_t>> capture_frame();

private:
    void update_frame_uniforms(const Scene& scene, gpu::Extent2D extent, float aspect);
    void record_sky(gpu::CommandEncoder& encoder);

    gpu::Device& device_;
    const assets::AssetManager& assets_;
    // Injected with the terrain renderer so the block registry outlives it.
    [[maybe_unused]] const world::BlockRegistry& registry_;
    gpu::ShaderLibrary shaders_;
    PipelineLibrary pipelines_;
    TerrainRenderer terrain_;
    UiRenderer ui_;
    Camera camera_;
    CameraSettings camera_settings_{};
    graph::RenderGraph graph_;
    graph::GraphStats graph_stats_{};
    gpu::FrameUniforms uniforms_{};
    gpu::BufferHandle uniform_buffer_{};
    gpu::TextureHandle terrain_atlas_{};
    // Three generated vertices so the sky pass is a normal draw on every backend (some drivers and
    // the reference rasteriser reject a draw with no vertex stream bound).
    gpu::BufferHandle sky_vertices_{};
    gpu::SamplerHandle terrain_sampler_{};
    RendererStats stats_;
    bool initialized_ = false;
};

}  // namespace obsidian::render
