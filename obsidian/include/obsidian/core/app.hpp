// Application: the object that ties the modules together and owns the frame loop.
//
// Responsibilities are deliberately narrow: read settings, create the platform surface and a
// graphics device (Vulkan when a driver is present, the reference rasteriser otherwise), build the
// world and streamer, route input, run the fixed-tick simulation, ask the renderer for a frame, and
// record timings. Gameplay rules live in `sim`, drawing in `render`, screens in `ui`.
#pragma once

#include <memory>
#include <utility>
#include <string>
#include <vector>

#include "obsidian/assets/asset_manager.hpp"
#include "obsidian/base/thread_pool.hpp"
#include "obsidian/core/frame_stats.hpp"
#include "obsidian/core/settings.hpp"
#include "obsidian/gpu/device.hpp"
#include "obsidian/net/control_client.hpp"
#include "obsidian/net/session_client.hpp"
#include "obsidian/platform/platform.hpp"
#include "obsidian/render/renderer.hpp"
#include "obsidian/sim/player.hpp"
#include "obsidian/ui/ui_runtime.hpp"
#include "obsidian/world/streaming.hpp"
#include "obsidian/world/world.hpp"

namespace obsidian::core {

struct AppOptions {
    Settings settings;
    platform::WindowDesc window;
    std::string socket_directory;
    std::string shader_directory;
    // When set, the app renders `benchmark_frames` frames, writes the report and exits.
    bool benchmark = false;
    // When set, the app renders one frame, writes a PNG and exits.
    std::string screenshot_path;
    // Longest side the CPU rasteriser draws the world at (0 = the platform default: capped on
    // Android so the fallback keeps up with the panel, uncapped elsewhere, where it is a test path).
    std::uint32_t cpu_cap = 0;
    bool headless = true;
};

struct AppStatistics {
    FrameSummary frames;
    std::uint64_t ticks = 0;
    std::uint32_t chunks_resident = 0;
    std::uint64_t gpu_buffer_bytes = 0;
    std::uint64_t gpu_texture_bytes = 0;
    std::string backend;
    std::string device_name;
    std::uint32_t draw_calls = 0;
    std::uint32_t triangles = 0;
};

class App {
public:
    App();
    ~App();
    App(const App&) = delete;
    App& operator=(const App&) = delete;

    [[nodiscard]] std::string parse_arguments(int argc, char** argv);
    [[nodiscard]] base::Status initialize();
    // Runs until the window closes, the benchmark finishes or `frames` frames are produced.
    [[nodiscard]] base::Status run(std::int32_t max_frames = 0);
    void shutdown();

    [[nodiscard]] bool quit_requested() const noexcept { return quit_; }
    void request_quit() noexcept { quit_ = true; }

    [[nodiscard]] const AppStatistics& statistics() const;
    [[nodiscard]] const Settings& settings() const noexcept { return options_.settings; }
    [[nodiscard]] Settings& settings() noexcept { return options_.settings; }
    [[nodiscard]] world::World& world() noexcept { return *world_; }
    [[nodiscard]] sim::PlayerState& player() noexcept { return player_; }
    [[nodiscard]] ui::UiRuntime& ui() noexcept { return ui_runtime_; }
    [[nodiscard]] render::Renderer* renderer() noexcept { return renderer_.get(); }
    [[nodiscard]] const std::string& benchmark_report() const noexcept { return benchmark_report_; }
    // Runs the session against a core socket, or reports why it cannot.
    [[nodiscard]] base::Status join_server(const std::string& address);
    [[nodiscard]] base::Status capture_screenshot(const std::string& path);

private:
    void step_tick(float delta_seconds);
    void build_scene(render::Scene& scene, float frame_alpha);
    void handle_ui_event(const ui::UiEvent& event);
    void refresh_hud();
    void load_shaders();
    [[nodiscard]] std::string resolve_shader_directory() const;
    [[nodiscard]] base::Status create_device();
    void pump_network();

    AppOptions options_;
    platform::Paths paths_;
    std::unique_ptr<platform::Window> window_;
    std::unique_ptr<gpu::Device> device_;
    std::unique_ptr<assets::AssetManager> assets_;
    std::unique_ptr<render::Renderer> renderer_;
    world::BlockRegistry registry_;
    std::unique_ptr<world::World> world_;
    std::unique_ptr<world::TerrainGenerator> generator_;
    std::unique_ptr<world::ChunkStreamer> streamer_;
    std::unique_ptr<base::ThreadPool> pool_;
    sim::PlayerController controller_;
    sim::PlayerState player_;
    std::unique_ptr<ui::ScreenRenderer> screens_;
    ui::UiRuntime ui_runtime_;
    ui::HudState hud_;
    ui::ScreenOutput screen_output_;
    FrameHistory frame_history_;
    SmoothedValue smoothed_fps_{0.08};
    net::SessionClient session_;
    std::unique_ptr<net::ControlClient> control_;
    gpu::ShaderLibrary shaders_;
    std::string benchmark_report_;
    std::vector<platform::InputEvent> events_;
    // CLI `--set` overrides, re-applied after the settings file loads.
    std::vector<std::pair<std::string, std::string>> overrides_;
    float accumulator_ = 0.0f;
    double elapsed_ = 0.0;
    std::uint64_t frame_number_ = 0;
    bool initialized_ = false;
    bool quit_ = false;
    // The spawn column streams in after initialisation, so the player is only placed on the
    // surface once the world actually has one; before that highest_block() is empty and the
    // player would spawn at the bottom of the world and fall into the void.
    bool spawned_ = false;
    bool debug_overlay_ = false;
    bool joined_ = false;
    std::string chat_draft_;
#if defined(__ANDROID__)
    // True once the Android shell has been told the first frame was presented.
    bool ready_reported_ = false;
#endif
    // Surface size the device currently renders at; Android changes it on rotation and resize.
    gpu::Extent2D surface_extent_{};
    // Why the CPU fallback is running, shown on screen for the first seconds and in the log, so a
    // device report does not need adb to say what the Vulkan driver refused.
    std::string fallback_reason_;
    // Presents a CPU-rasterised frame into the Android window. No-op for a GPU backend, which
    // presents through its own swapchain, and on builds without a window.
    void present_if_cpu_backend();
};

}  // namespace obsidian::core
