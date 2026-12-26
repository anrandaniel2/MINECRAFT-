#include "obsidian/core/app.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <chrono>
#include <cstdlib>
#include <thread>

#include "obsidian/base/log.hpp"
#include "obsidian/base/time.hpp"
#include "obsidian/gpu/reference/reference_device.hpp"
#include "obsidian/net/login_claims.hpp"
#include "obsidian/platform/filesystem.hpp"
#include "obsidian/sim/interaction.hpp"

#if defined(__ANDROID__)
#include "obsidian/platform/android.hpp"
#endif

#if OBSIDIAN_HAS_VULKAN && OBSIDIAN_VULKAN_BACKEND
#include "obsidian/gpu/vulkan/device.hpp"
#include "obsidian/gpu/vulkan/vulkan_context.hpp"
#endif

namespace obsidian::core {
namespace {

// Screenshots are captured after the streaming pipeline has had time to fill the view, so a capture
// shows terrain rather than the startup screen.
constexpr std::uint64_t kScreenshotWarmupFrames = 90;
constexpr float kSpawnX = 8.0f;
constexpr float kSpawnZ = 8.0f;
// A frame this slow already blocks Android's input dispatch long enough to be blamed for an ANR.
constexpr double kSlowFrameWarningMs = 250.0;
// Longest side the CPU rasteriser draws the world at. A full tablet panel costs about a second per
// frame, which is exactly the "stopped responding" the device reported; a fraction of it keeps the
// fallback playable, and the overlay is composited at the surface size on top of the world either
// way. The reference backend is the CI/golden path on desktop, so it draws at full size there.
#if defined(__ANDROID__)
constexpr std::uint32_t kCpuCapDefault = 768;
#else
constexpr std::uint32_t kCpuCapDefault = 0;
#endif

#if defined(__ANDROID__)
// Appended copy of the log. Android's own exit report for the app says "No client log was written"
// when it kills a non-responding process, and a logcat session has to be running beforehand, so the
// engine keeps the same lines in a file the user can pull afterwards.
void write_log_file(const base::LogRecord& record) {
    static std::FILE* file = nullptr;
    static bool attempted = false;
    if (file == nullptr && !attempted) {
        const std::string& dir = platform::android::files_dir();
        if (!dir.empty()) {
            attempted = true;
            const std::string path = platform::join_path(dir, "obsidian.log");
            file = std::fopen(path.c_str(), "a");
        }
    }
    if (file == nullptr) {
        return;
    }
    std::fprintf(file, "[%8.3f] %-5s %-11s %.*s\n", record.timestamp_seconds,
                 std::string(to_string(record.level)).c_str(),
                 std::string(record.category).c_str(),
                 static_cast<int>(record.message.size()), record.message.data());
    // Flushed per record: the process may be killed by the system with no chance to clean up.
    std::fflush(file);
}
#endif

void log_sink(const base::LogRecord& record) {
    // logcat on Android (plus the file above), stderr elsewhere.
    base::write_platform(record);
#if defined(__ANDROID__)
    write_log_file(record);
#endif
}

// Minecraft's GUI scale: the largest integer that keeps the interface at least 320x240 units, so
// the HUD and the menus occupy the same fraction of the screen on a phone as on a tablet panel.
// `settings.ui_scale` multiplies it, so an explicit player preference still applies.
float gui_scale_for(gpu::Extent2D surface, float preference) {
    constexpr float kMinWidth = 320.0f;
    constexpr float kMinHeight = 240.0f;
    const float width_units = static_cast<float>(surface.width) / kMinWidth;
    const float height_units = static_cast<float>(surface.height) / kMinHeight;
    const float automatic = std::clamp(std::floor(std::min(width_units, height_units)), 1.0f, 12.0f);
    return std::max(1.0f, automatic * std::max(preference, 0.1f));
}

float tick_alpha(float accumulator) {
    return std::clamp(accumulator / sim::kTickSeconds, 0.0f, 1.0f);
}

}  // namespace

App::App() = default;
App::~App() { shutdown(); }

std::string App::parse_arguments(int argc, char** argv) {
    std::string usage =
        "usage: obsidian [options]\n"
        "  --headless / --windowed        run without a window (default headless)\n"
        "  --backend=auto|vulkan|reference\n"
        "  --benchmark --benchmark-frames=N\n"
        "  --screenshot=PATH              render one frame and write a PNG\n"
        "  --shader-dir=PATH              directory of .spv modules\n"
        "  --socket-dir=PATH              directory of the core's control/session sockets\n"
        "  --server=HOST:PORT             join a server through the control channel\n"
        "  --pack=PATH                    resource pack root\n"
        "  --width=N --height=N           surface size\n"
        "  --cpu-cap=N                   cap the CPU rasteriser's world resolution (0 = default)\n"
        "  --set key=value                any settings key, e.g. --set fov=80\n"
        "  --help\n";
    for (int index = 1; index < argc; ++index) {
        const std::string argument = argv[index];
        auto value_of = [&argument](std::string_view prefix) {
            return argument.substr(prefix.size());
        };
        if (argument == "--help" || argument == "-h") {
            return usage;
        }
        if (argument == "--headless") {
            options_.headless = true;
            options_.window.headless = true;
        } else if (argument == "--windowed") {
            options_.headless = false;
            options_.window.headless = false;
        } else if (argument.rfind("--backend=", 0) == 0) {
            options_.settings.backend = value_of("--backend=");
        } else if (argument == "--benchmark") {
            options_.benchmark = true;
            options_.settings.benchmark_mode = true;
            options_.headless = true;
            options_.window.headless = true;
        } else if (argument.rfind("--benchmark-frames=", 0) == 0) {
            options_.settings.benchmark_frames = std::stoi(value_of("--benchmark-frames="));
            overrides_.emplace_back("benchmark-frames", value_of("--benchmark-frames="));
        } else if (argument.rfind("--screenshot=", 0) == 0) {
            options_.screenshot_path = value_of("--screenshot=");
            options_.settings.screenshot_path = options_.screenshot_path;
            options_.headless = true;
            options_.window.headless = true;
        } else if (argument.rfind("--shader-dir=", 0) == 0) {
            options_.shader_directory = value_of("--shader-dir=");
        } else if (argument.rfind("--socket-dir=", 0) == 0) {
            options_.socket_directory = value_of("--socket-dir=");
        } else if (argument.rfind("--server=", 0) == 0) {
            options_.settings.last_server = value_of("--server=");
        } else if (argument.rfind("--pack=", 0) == 0) {
            options_.settings.resource_pack_path = value_of("--pack=");
        } else if (argument.rfind("--width=", 0) == 0) {
            options_.window.width = static_cast<std::uint32_t>(std::stoi(value_of("--width=")));
        } else if (argument.rfind("--cpu-cap=", 0) == 0) {
            options_.cpu_cap = static_cast<std::uint32_t>(std::stoi(value_of("--cpu-cap=")));
        } else if (argument.rfind("--height=", 0) == 0) {
            options_.window.height = static_cast<std::uint32_t>(std::stoi(value_of("--height=")));
        } else if (argument.rfind("--set=", 0) == 0) {
            const std::string pair = value_of("--set=");
            const std::size_t equals = pair.find('=');
            if (equals != std::string::npos) {
                overrides_.emplace_back(pair.substr(0, equals), pair.substr(equals + 1));
                (void)options_.settings.apply_override(overrides_.back().first,
                                                       overrides_.back().second);
            }
        }
    }
    return {};
}

std::string App::resolve_shader_directory() const {
    if (!options_.shader_directory.empty()) {
        return options_.shader_directory;
    }
    if (const char* environment = std::getenv("OBSIDIAN_SHADER_DIR"); environment != nullptr) {
        return environment;
    }
    // Installed builds keep `shaders/` next to the binary; dev builds run from a build directory.
    for (const char* candidate :
         {"shaders/spirv", "../shaders/spirv", "obsidian/shaders/spirv",
          "../obsidian/shaders/spirv", "../../obsidian/shaders/spirv",
          "assets/../shaders/spirv"}) {
        if (platform::directory_exists(candidate)) {
            return candidate;
        }
    }
    return "shaders/spirv";
}

void App::load_shaders() {
    const std::string directory = resolve_shader_directory();
    static constexpr const char* kModules[] = {"terrain.vert", "terrain.frag", "entity.vert",
                                               "entity.frag", "ui.vert",      "ui.frag",
                                               "particle.vert", "particle.frag", "sky.vert",
                                               "sky.frag"};
    for (const char* module : kModules) {
        const std::string path = platform::join_path(directory, std::string(module) + ".spv");
        auto bytes = platform::read_binary_file(path);
        if (!bytes) {
            OBS_WARN("app", "shader module missing: %s", path.c_str());
            continue;
        }
        (void)shaders_.load(module, base::ByteSpan{bytes.value().data(), bytes.value().size()});
    }
    OBS_INFO("app", "loaded %zu shader modules from %s", shaders_.size(), directory.c_str());
}

base::Status App::create_device() {
    const std::string backend = options_.settings.backend;
    if (backend != "reference") {
#if defined(__ANDROID__)
#include "obsidian/platform/android.hpp"
#endif

#if OBSIDIAN_HAS_VULKAN && OBSIDIAN_VULKAN_BACKEND
        gpu::vulkan::VulkanDeviceOptions vulkan_options;
        vulkan_options.surface.extent = gpu::Extent2D{window_->width(), window_->height()};
        const platform::SurfaceTarget target = window_->surface_target();
        switch (target.kind) {
            case platform::SurfaceKind::AndroidNativeWindow:
                vulkan_options.surface.kind = gpu::vulkan::SurfaceInfo::Kind::AndroidNativeWindow;
                break;
            case platform::SurfaceKind::Xcb:
                vulkan_options.surface.kind = gpu::vulkan::SurfaceInfo::Kind::Xlib;
                break;
            case platform::SurfaceKind::Wayland:
                vulkan_options.surface.kind = gpu::vulkan::SurfaceInfo::Kind::Wayland;
                break;
            case platform::SurfaceKind::Win32:
                vulkan_options.surface.kind = gpu::vulkan::SurfaceInfo::Kind::Win32;
                break;
            case platform::SurfaceKind::MetalLayer:
                vulkan_options.surface.kind = gpu::vulkan::SurfaceInfo::Kind::Metal;
                break;
            case platform::SurfaceKind::None:
            default:
                vulkan_options.surface.kind = gpu::vulkan::SurfaceInfo::Kind::Headless;
                break;
        }
        vulkan_options.surface.window = target.handle;
        auto created = gpu::vulkan::VulkanDevice::create(vulkan_options, shaders_);
        if (created) {
            device_ = std::move(created.value());
            OBS_INFO("app", "vulkan device: %s", device_->caps().device_name.c_str());
            return base::Status{};
        }
        // Loud on purpose: the CPU rasteriser is a fallback for a broken driver, not a way to play.
        fallback_reason_ = std::string(created.error().message());
        OBS_ERROR("app", "Vulkan unavailable (%s); falling back to the CPU rasteriser",
                  fallback_reason_.c_str());
#else
        OBS_WARN("app", "Vulkan backend not compiled in; using the reference rasteriser");
#endif
    }
    // The fallback draws the world small on purpose: it is here so a broken driver still shows the
    // world, and a full tablet panel costs about a second per frame. The overlay is drawn at the
    // surface size, so text and buttons stay sharp.
    const std::uint32_t cpu_cap = options_.cpu_cap != 0u ? options_.cpu_cap : kCpuCapDefault;
    device_ = std::make_unique<gpu::reference::ReferenceDevice>(
        gpu::Extent2D{window_->width(), window_->height()}, cpu_cap);
    OBS_INFO("app", "reference device (CPU rasteriser) at %ux%u surface, world capped at %u",
             window_->width(), window_->height(), cpu_cap);
    return base::Status{};
}

base::Status App::initialize() {
    base::Log::set_sink(log_sink, base::LogLevel::Info);
    paths_ = platform::Paths::resolve();
    (void)options_.settings.load(platform::join_path(paths_.config_dir, "settings.json"));
    // Command-line values win over the file: re-apply them after the load.
    for (const auto& [key, value] : overrides_) {
        (void)options_.settings.apply_override(key, value);
    }

    auto window = platform::Window::create(options_.window);
    if (!window) {
        return base::Status{window.error()};
    }
    window_ = std::make_unique<platform::Window>(std::move(window.value()));

    if (options_.settings.benchmark_mode) {
        // Deterministic camera path and world so two runs measure the same workload.
        options_.benchmark = true;
    }

    assets_ = std::make_unique<assets::AssetManager>();
    const auto assets_status = assets_->initialize(paths_, options_.settings.resource_pack_path);
    if (!assets_status.ok()) {
        return assets_status;
    }

    pool_ = std::make_unique<base::ThreadPool>(0, "obsidian-stream");
    world_ = std::make_unique<world::World>(registry_);
    generator_ = std::make_unique<world::TerrainGenerator>(0x0b51d1a4ull);
    streamer_ = std::make_unique<world::ChunkStreamer>(*world_, *pool_);
    ui::Theme theme = ui::Theme::builtin();
    if (const base::JsonValue* theme_json = assets_->ui_json("oreui_theme"); theme_json != nullptr) {
        theme.apply_json(*theme_json);
    }
    screens_ = std::make_unique<ui::ScreenRenderer>(*assets_, theme);
    ui_runtime_.set_ui_scale(gui_scale_for(gpu::Extent2D{window_->width(), window_->height()},
                                          options_.settings.ui_scale));
    ui_runtime_.set_screen(ui::ScreenId::Startup);
    // Captures and benchmarks need gameplay, not the menu: start straight into the world.
    if (!options_.screenshot_path.empty() || options_.benchmark) {
        ui_runtime_.set_screen(ui::ScreenId::Playing);
    }
    hud_.show_debug = options_.settings.show_debug;
    hud_.touch_controls = options_.settings.touch_controls;

    load_shaders();
    auto device_status = create_device();
    if (!device_status.ok()) {
        return device_status;
    }

    renderer_ = std::make_unique<render::Renderer>(*device_, *assets_, registry_);
    auto renderer_status = renderer_->initialize(resolve_shader_directory());
    if (!renderer_status.ok()) {
        OBS_WARN("app", "renderer initialisation incomplete: %s",
                 std::string(renderer_status.error().message()).c_str());
    }
    render::CameraSettings camera_settings;
    camera_settings.field_of_view_degrees = options_.settings.field_of_view;
    camera_settings.view_distance_blocks = options_.settings.view_distance_blocks();
    camera_settings.aspect = static_cast<float>(window_->width()) /
                             static_cast<float>(std::max(window_->height(), 1u));
    renderer_->set_camera_settings(camera_settings);

    // Producing a column is the streamer's job; the generator is the local-world producer.
    streamer_->set_producer([this](std::int32_t chunk_x, std::int32_t chunk_z,
                                   world::ChunkColumn& column) {
        (void)chunk_x;
        (void)chunk_z;
        // Runs on a streamer worker: only the column is ours to touch.
        generator_->populate(column);
    });
    streamer_->set_publish_callback([this](world::ChunkColumn& column) {
        // Published columns arrive on the frame thread, which is what the light engine requires:
        // its propagation queues are shared state, and seeding them from workers corrupted the
        // heap (Scudo "invalid chunk state when deallocating" inside initialize_column).
        world_->light().initialize_column(*world_, column);
        renderer_->terrain().invalidate(column.position().x / world::kSectionSize,
                                        column.position().z / world::kSectionSize);
    });
    streamer_->set_view(0, 0, options_.settings.render_distance_chunks);
    streamer_->update(64);
    // Place the player on the terrain before the first frame so the camera is never underground.
    (void)streamer_->update(64);
    sim::PlayerState spawn;
    // Placeholder until the spawn column exists (see run()): the top of the world is empty space,
    // so the camera cannot start inside rock while the streamer is still producing.
    spawn.position = math::Vec3{kSpawnX, static_cast<float>(world::kMaxWorldY), kSpawnZ};
    player_ = spawn;
    player_.flying = false;

    if (!options_.socket_directory.empty()) {
        if (auto control_path = net::discover_control_socket(options_.socket_directory);
            control_path) {
            control_ = std::make_unique<net::ControlClient>(control_path.value());
        }
    }
    initialized_ = true;
    OBS_INFO("app", "initialised: backend=%s pack=%s world=%zu columns",
             std::string(device_->backend_name()).c_str(),
             assets_->using_pack() ? assets_->pack().name.c_str() : "builtin",
             world_->column_count());
    return base::Status{};
}

void App::pump_network() {
    if (!session_.connected()) {
        return;
    }
    std::vector<net::CoreMessage> messages;
    const auto status = session_.poll(messages);
    if (!status.ok() && status.code() != base::ErrorCode::Disconnected) {
        OBS_WARN("app", "session poll: %s", std::string(status.error().message()).c_str());
    }
    for (const net::CoreMessage& message : messages) {
        switch (message.kind) {
            case net::MessageKind::Disconnect:
                joined_ = false;
                ui_runtime_.options().disconnect_reason =
                    message.disconnect.reason.empty() ? message.disconnect.message
                                                      : message.disconnect.reason;
                ui_runtime_.set_screen(ui::ScreenId::Disconnected);
                break;
            case net::MessageKind::Transfer:
                OBS_INFO("app", "server transfer to %s:%u", message.transfer.host.c_str(),
                         static_cast<unsigned>(message.transfer.port));
                break;
            case net::MessageKind::Batch:
                // Packets are forwarded to the game once gameplay decoding lands; the transport and
                // batching above are already the core's own format.
                break;
            default:
                break;
        }
    }
    if (!session_.flush().ok()) {
        OBS_DEBUG("app", "session flush incomplete");
    }
}

base::Status App::join_server(const std::string& address) {
    if (options_.socket_directory.empty()) {
        return base::Status{base::ErrorCode::InvalidArgument, "no --socket-dir given"};
    }
    if (control_ == nullptr) {
        return base::Status{base::ErrorCode::NotFound, "control socket not available"};
    }
    auto status = control_->status();
    if (status) {
        OBS_INFO("app", "core lifecycle=%s account=%s", status.value().lifecycle.c_str(),
                 status.value().account_state.c_str());
    }
    auto connected = control_->connect_raknet(address);
    if (!connected.ok()) {
        return connected;
    }
    auto socket = net::discover_session_socket(options_.socket_directory);
    if (!socket) {
        return base::Status{socket.error()};
    }
    auto session_status = session_.connect(socket.value().socket_path);
    if (!session_status.ok()) {
        return session_status;
    }
    net::ClientIdentity identity;
    identity.display_name = options_.settings.display_name;
    net::ConnectRequest request;
    request.client_data = net::build_client_data(identity);
    request.client_cache = true;
    auto sent = session_.send_connect(request);
    if (!sent.ok()) {
        return sent;
    }
    joined_ = true;
    ui_runtime_.set_screen(ui::ScreenId::Playing);
    return base::Status{};
}

void App::refresh_hud() {
    hud_.health = 20.0f;
    hud_.food = 20.0f;
    hud_.show_debug = debug_overlay_ || options_.settings.show_debug;
    hud_.touch_controls = options_.settings.touch_controls;
    for (std::size_t index = 0; index < hud_.hotbar.size(); ++index) {
        hud_.hotbar[index].selected = static_cast<std::uint8_t>(index) == hud_.selected_slot;
    }
    char line[160];
    const auto summary = frame_history_.summary();
    std::snprintf(line, sizeof(line), "fps %.1f  frame %.2f ms  backend %s",
                  smoothed_fps_.value(), frame_history_.last_ms(),
                  std::string(device_ ? device_->backend_name() : "none").c_str());
    hud_.debug_lines = {
        line,
        "xyz " + std::to_string(static_cast<int>(player_.position.x)) + " " +
            std::to_string(static_cast<int>(player_.position.y)) + " " +
            std::to_string(static_cast<int>(player_.position.z)),
        "chunks " + std::to_string(world_->column_count()) + "  draws " +
            std::to_string(renderer_ ? renderer_->stats().draw_calls : 0),
        "seed 0x0b51d1a4  time " + std::to_string(static_cast<int>(elapsed_)) + "s",
    };
    (void)summary;
}

void App::step_tick(float delta_seconds) {
    (void)delta_seconds;
    sim::PlayerInput input;
    input.yaw = player_.yaw;
    input.pitch = player_.pitch;
    input.sneak = ui_runtime_.touch_controls().sneak;
    input.jump = ui_runtime_.touch_controls().jump;
    input.sprint = ui_runtime_.touch_controls().sprint;
    input.forward = ui_runtime_.touch_controls().move_y;
    input.strafe = ui_runtime_.touch_controls().move_x;
    if (input.forward == 0.0f && input.strafe == 0.0f && options_.benchmark &&
        options_.screenshot_path.empty()) {
        // The benchmark walks forward so its numbers include streaming new columns. Captures must
        // not: a capture walks off the terrain it is supposed to show, and on a device with no
        // touch input this made the player walk into the void unaided.
        input.forward = 0.35f;
    }
    // Physics stays parked until the spawn column has placed the player on the surface, otherwise
    // gravity carries the camera down through terrain that has not streamed in yet.
    if (spawned_) {
        controller_.step(*world_, player_, input);
    }
    // Lighting flood is bounded per tick so a large edit cannot stall the frame that follows it.
    world_->light().process(*world_, 2048);
    // Light arrives after a column is first meshed; rebuild the meshes it changed so the new
    // light is actually visible instead of leaving those sections black.
    for (const math::Vec3i& column : world_->light().take_dirty_columns()) {
        renderer_->terrain().invalidate(column.x, column.z);
    }
}

void App::handle_ui_event(const ui::UiEvent& event) {
    switch (event.action) {
        case ui::UiAction::StartGame:
            ui_runtime_.set_screen(ui::ScreenId::Playing);
            break;
        case ui::UiAction::Quit:
        case ui::UiAction::BackToTitle:
            quit_ = true;
            break;
        case ui::UiAction::ToggleDebug:
            debug_overlay_ = !debug_overlay_;
            break;
        case ui::UiAction::HotbarSelect:
            hud_.selected_slot = static_cast<std::uint8_t>(event.index % 9);
            break;
        case ui::UiAction::OpenChat:
            chat_draft_.clear();
            break;
        case ui::UiAction::SendChat:
            if (!event.text.empty()) {
                hud_.chat_lines.push_back(event.text);
                if (hud_.chat_lines.size() > 100) {
                    hud_.chat_lines.erase(hud_.chat_lines.begin());
                }
            }
            break;
        case ui::UiAction::SettingsChanged:
            if (!event.button_id.empty()) {
                (void)options_.settings.apply_override(event.button_id, std::to_string(event.value));
            }
            break;
        default:
            break;
    }
}

void App::build_scene(render::Scene& scene, float frame_alpha) {
    scene.world = world_.get();
    scene.mesh_options.grass_tint[0] = 124;
    scene.mesh_options.grass_tint[1] = 189;
    scene.mesh_options.grass_tint[2] = 74;
    scene.mesh_options.generate_ao = options_.settings.smooth_lighting;
    const math::Vec3 eye = player_.render_position(frame_alpha);
    scene.camera_position = math::Vec3{eye.x, eye.y + player_.eye_height(), eye.z};
    scene.yaw = player_.yaw;
    scene.pitch = player_.pitch;
    scene.field_of_view = options_.settings.field_of_view;
    scene.view_distance = options_.settings.view_distance_blocks();
    scene.elapsed_seconds = static_cast<float>(elapsed_);
    scene.daylight = 1.0f;
    scene.fog_start = options_.settings.view_distance_blocks() * 0.55f;
    scene.fog_end = options_.settings.view_distance_blocks();
    scene.mesh_budget = 2;
    scene.ui = &screen_output_.draw;
}

void App::present_if_cpu_backend() {
#if defined(__ANDROID__)
    const gpu::Device* device = device_.get();
    const std::vector<std::uint8_t>* pixels =
        device == nullptr ? nullptr : device->cpu_color_buffer();
    if (pixels == nullptr || pixels->empty()) {
        return;
    }
    if (!platform::android::present_cpu_frame(pixels->data(), surface_extent_.width,
                                              surface_extent_.height)) {
        // Once per process: a window that refuses every frame would otherwise fill logcat.
        static bool reported = false;
        if (!reported) {
            reported = true;
            OBS_WARN("app", "the CPU fallback could not present %ux%u into the window",
                     surface_extent_.width, surface_extent_.height);
        }
    }
#endif
}

base::Status App::run(std::int32_t max_frames) {
    if (!initialized_) {
        return base::Status{base::ErrorCode::InvalidState, "app not initialised"};
    }
    // Desktop and headless builds present at the window size; on Android the surface callbacks
    // replace this as soon as the system hands the window over.
    surface_extent_ = gpu::Extent2D{window_->width(), window_->height()};
    const std::int32_t frame_limit =
        max_frames > 0 ? max_frames
                       : (options_.benchmark ? options_.settings.benchmark_frames : 0);
    double previous = base::monotonic_seconds();
    while (!quit_) {
#if defined(__ANDROID__)
        // Android owns the surface lifecycle: while the activity is paused there is no window to
        // present to, so the loop idles instead of submitting frames.
        if (platform::android::exit_requested()) {
            quit_ = true;
            break;
        }
        if (platform::android::paused()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(16));
            previous = base::monotonic_seconds();
            continue;
        }
        if (platform::android::window_attached()) {
            const gpu::Extent2D extent{platform::android::current_width(),
                                       platform::android::current_height()};
            if (extent.width > 0 && extent.height > 0 && !(extent == surface_extent_)) {
                surface_extent_ = extent;
                if (device_) {
                    (void)device_->resize(extent);
                }
            }
        }
#endif
        const double now = base::monotonic_seconds();
        const float delta = static_cast<float>(std::min(now - previous, 0.25));
        previous = now;
        elapsed_ += static_cast<double>(delta);
        accumulator_ += delta;

        events_.clear();
        window_->poll(events_);
        for (const platform::InputEvent& event : events_) {
            const ui::UiEvent action = ui_runtime_.handle_event(event, screen_output_);
            if (action.action != ui::UiAction::None) {
                handle_ui_event(action);
            }
            if (event.type == platform::InputEventType::TextInput && event.codepoint < 128u) {
                ui_runtime_.append_chat_character(static_cast<char>(event.codepoint));
            }
        }
        if (window_->close_requested()) {
            quit_ = true;
        }
        ui_runtime_.update_touch(screen_output_, static_cast<float>(window_->width()),
                                static_cast<float>(window_->height()));
        if (ui_runtime_.active_screen() != ui::ScreenId::Startup &&
            ui_runtime_.active_screen() != ui::ScreenId::Title) {
            const auto& touch = ui_runtime_.touch_controls();
            player_.yaw -= touch.look_dx * 57.2958f;
            player_.pitch = std::clamp(player_.pitch - touch.look_dy * 57.2958f, -90.0f, 90.0f);
        }

        while (accumulator_ >= sim::kTickSeconds) {
            step_tick(sim::kTickSeconds);
            accumulator_ -= sim::kTickSeconds;
        }
        (void)streamer_->update(4);
        if (!spawned_ && world_->column_count() > 0) {
            // Retry until the spawn column is present: at startup the columns the streamer was
            // asked for may still be in flight, and placing the player on empty ground dropped
            // the camera into the void (the world scrolled away and only the sky was left).
            sim::PlayerState candidate = player_;
            controller_.place_on_surface(*world_, candidate, kSpawnX, kSpawnZ);
            if (candidate.on_ground) {
                player_ = candidate;
                spawned_ = true;
            }
        }
        pump_network();

        // The GUI scale follows the surface, not the world's raster size: the overlay is always
        // drawn at surface resolution (see ReferenceDevice::configure_extents).
        const float gui_scale = gui_scale_for(surface_extent_, options_.settings.ui_scale);
        if (ui_runtime_.active_screen() == ui::ScreenId::Startup) {
            const float progress = std::clamp(
                static_cast<float>(world_->column_count()) /
                    static_cast<float>(std::max(1, options_.settings.render_distance_chunks * 4)),
                0.0f, 1.0f);
            ui_runtime_.options().loading_progress = progress;
            ui_runtime_.options().width = static_cast<float>(window_->width());
            ui_runtime_.options().height = static_cast<float>(window_->height());
            ui_runtime_.options().ui_scale = gui_scale;
            if (progress >= 1.0f) {
                ui_runtime_.set_screen(ui::ScreenId::Title);
            }
        }

        refresh_hud();
        if (!fallback_reason_.empty() && elapsed_ < 20.0) {
            // On-screen because a device report has no logcat: this is the line that says which
            // Vulkan call failed, in the only place a player can read it without a computer.
            hud_.action_bar = "CPU fallback - Vulkan: " + fallback_reason_.substr(0, 48);
        }
        ui_runtime_.options().width = static_cast<float>(window_->width());
        ui_runtime_.options().height = static_cast<float>(window_->height());
        ui_runtime_.options().ui_scale = gui_scale;
        screen_output_ = screens_->build(ui_runtime_.active_screen(), hud_, ui_runtime_.options());

        render::Scene scene;
        build_scene(scene, tick_alpha(accumulator_));
        const double frame_start = base::monotonic_seconds();
        auto rendered = renderer_->render(scene);
        if (!rendered.ok()) {
            OBS_WARN("app", "frame failed: %s", std::string(rendered.error().message()).c_str());
        }
        if (rendered.ok()) {
            present_if_cpu_backend();
        }
        const double frame_ms = (base::monotonic_seconds() - frame_start) * 1000.0;
        frame_history_.record(frame_ms);
        if (frame_ms > kSlowFrameWarningMs && frame_number_ % 30u == 0u) {
            // Android blames the app for a frame that blocks long enough, and its exit report does
            // not carry our log lines, so say it here: logcat then shows which backend and size is
            // struggling instead of only "app stopped responding".
            OBS_WARN("app", "slow frame %.0f ms on %s at %ux%u", frame_ms,
                     std::string(device_->backend_name()).c_str(), surface_extent_.width,
                     surface_extent_.height);
        }
        smoothed_fps_.push(frame_ms > 0.0 ? 1000.0 / frame_ms : 0.0);
        ++frame_number_;
#if defined(__ANDROID__)
        if (!ready_reported_ && rendered.ok()) {
            // The activity's startup overlay covers the surface until the engine has drawn a frame.
            ready_reported_ = true;
            platform::android::report_ready();
        }
#endif

        if (!options_.screenshot_path.empty() && frame_number_ >= kScreenshotWarmupFrames) {
            auto capture = renderer_->capture_frame();
            if (capture) {
                // Both backends present at the surface size: the CPU fallback composites its
                // small world frame up to it before the overlay.
                auto png = assets::encode_png(assets::Image{
                    surface_extent_.width, surface_extent_.height, std::move(capture.value())});
                const auto written = platform::write_binary_file(
                    options_.screenshot_path, png.data(), png.size());
                OBS_INFO("app", "screenshot %s (%zu bytes)", options_.screenshot_path.c_str(),
                         png.size());
                (void)written;
            }
            options_.screenshot_path.clear();
            quit_ = true;
        }
        if (frame_limit > 0 && frame_number_ >= static_cast<std::uint64_t>(frame_limit)) {
            quit_ = true;
        }
        if (!options_.window.headless) {
            window_->wait_frame(options_.settings.vsync ? std::max(0.0, 1.0 / 60.0 - frame_ms / 1000.0)
                                                        : 0.0);
        }
    }

    const FrameSummary summary = frame_history_.summary();
    benchmark_report_ = format_summary(summary);
    if (options_.benchmark) {
        OBS_INFO("app", "benchmark %s", benchmark_report_.c_str());
        OBS_INFO("app",
                 "workload backend=%s device=%s resolution=%ux%u render_distance=%d fov=%.0f",
                 std::string(device_->backend_name()).c_str(), device_->caps().device_name.c_str(),
                 window_->width(), window_->height(), options_.settings.render_distance_chunks,
                 static_cast<double>(options_.settings.field_of_view));
        OBS_INFO("app", "world columns=%zu draws=%llu passes=%u culled=%u", world_->column_count(),
                 static_cast<unsigned long long>(renderer_->stats().draw_calls),
                 renderer_->graph_stats().passes_executed, renderer_->graph_stats().passes_culled);
    }
    (void)options_.settings.save(platform::join_path(paths_.config_dir, "settings.json"));
    return base::Status{};
}

base::Status App::capture_screenshot(const std::string& path) {
    options_.screenshot_path = path;
    return run();
}

const AppStatistics& App::statistics() const {
    static AppStatistics cached;
    cached.frames = frame_history_.summary();
    cached.chunks_resident = static_cast<std::uint32_t>(world_ ? world_->column_count() : 0);
    cached.backend = device_ ? std::string(device_->backend_name()) : "none";
    cached.device_name = device_ ? device_->caps().device_name : "none";
    if (renderer_ != nullptr) {
        cached.draw_calls = static_cast<std::uint32_t>(renderer_->stats().draw_calls);
        cached.triangles = static_cast<std::uint32_t>(renderer_->stats().triangles);
        cached.gpu_buffer_bytes = renderer_->stats().gpu_buffer_bytes;
        cached.gpu_texture_bytes = renderer_->stats().gpu_texture_bytes;
    }
    return cached;
}

void App::shutdown() {
    if (!initialized_) {
        return;
    }
    session_.disconnect();
    if (renderer_ != nullptr) {
        renderer_->release();
    }
    renderer_.reset();
    device_.reset();
    streamer_.reset();
    pool_.reset();
    world_.reset();
    initialized_ = false;
}

}  // namespace obsidian::core
