// Obsidian client entry point.
//
// Modes:
//   (default)            X11 window when a display exists, else offscreen.
//   --headless           never open a window; render offscreen (or Null).
//   --frames N           run N frames then exit (default: until close).
//   --screenshot FILE.ppm  write an offscreen PPM after the final frame.
//   --null               force the NullRenderer (CI without a GPU).
//
// The default scene is a small procedural demo world (flat grass/dirt/
// stone with a few structures) so the client is runnable before a server
// session exists; connecting to the Go core uses the bridge session pump
// in game::Runtime::pollSession once a control connection is established.
#include "obsidian/core.hpp"
#include "obsidian/game.hpp"
#include "obsidian/meshing.hpp"
#include "obsidian/platform.hpp"
#include "obsidian/render.hpp"
#include "obsidian/world.hpp"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace {

struct Args {
    bool headless = false;
    bool forceNull = false;
    int frames = 0; // 0 = until window closes
    std::string screenshot;
    int width = 1280;
    int height = 720;
};

Args parseArgs(int argc, char** argv) {
    Args args;
    for (int i = 1; i < argc; ++i) {
        const char* a = argv[i];
        if (std::strcmp(a, "--headless") == 0) args.headless = true;
        else if (std::strcmp(a, "--null") == 0) args.forceNull = true;
        else if (std::strcmp(a, "--frames") == 0 && i + 1 < argc) args.frames = std::atoi(argv[++i]);
        else if (std::strcmp(a, "--screenshot") == 0 && i + 1 < argc) args.screenshot = argv[++i];
        else if (std::strcmp(a, "--width") == 0 && i + 1 < argc) args.width = std::atoi(argv[++i]);
        else if (std::strcmp(a, "--height") == 0 && i + 1 < argc) args.height = std::atoi(argv[++i]);
    }
    return args;
}

// Procedural demo terrain in the runtime's world: flat ground with a small
// house and a glass/leaves cluster so all three material streams appear.
void buildDemoWorld(obsidian::game::Runtime& runtime) {
    obsidian::world::World& world = runtime.world();
    const auto& registry = runtime.registry();
    const uint32_t air = registry.at(0).id;
    (void)air;
    // Registry defaults: 0 air, then stone/dirt/grass/... (see world.cpp).
    constexpr uint32_t kStone = 1, kDirt = 2, kGrass = 3, kPlanks = 4, kGlass = 5, kLeaves = 6;
    for (int x = -32; x < 32; ++x) {
        for (int z = -32; z < 32; ++z) {
            world.setBlock(x, 0, z, kStone, 0);
            world.setBlock(x, 1, z, kDirt, 0);
            world.setBlock(x, 2, z, kGrass, 0);
        }
    }
    // House: planks walls 8x6x5 with a glass window band.
    for (int x = 2; x < 10; ++x) {
        for (int z = 2; z < 8; ++z) {
            for (int y = 3; y <= 5; ++y) {
                bool wall = x == 2 || x == 9 || z == 2 || z == 7;
                if (!wall) continue;
                uint32_t block = (y == 4 && (x == 5 || x == 6) && z == 7) ? kGlass : kPlanks;
                world.setBlock(x, y, z, block, 0);
            }
        }
    }
    for (int x = 1; x <= 10; ++x)
        for (int z = 1; z <= 8; ++z) world.setBlock(x, 6, z, kStone, 0);
    // Tree.
    for (int y = 3; y <= 6; ++y) world.setBlock(-6, y, -4, kPlanks, 0);
    for (int dx = -2; dx <= 2; ++dx)
        for (int dz = -2; dz <= 2; ++dz)
            for (int dy = 0; dy <= 1; ++dy) {
                if (std::abs(dx) == 2 && std::abs(dz) == 2 && dy == 1) continue;
                world.setBlock(-6 + dx, 7 + dy, -4 + dz, kLeaves, 0);
            }
}

struct DemoScene {
    std::vector<obsidian::meshing::Streams> streams; // owned; stable after build
    std::vector<obsidian::render::ChunkDraw> draws;
};

DemoScene buildDemoScene(obsidian::game::Runtime& runtime) {
    DemoScene scene;
    const auto& registry = runtime.registry();
    obsidian::meshing::MeshContext ctx;
    ctx.registry = &registry;
    ctx.airId = registry.at(0).id;
    ctx.blockAt = [&runtime](int x, int y, int z) { return runtime.world().block(x, y, z); };
    for (int cx = -2; cx < 2; ++cx) {
        for (int cz = -2; cz < 2; ++cz) {
            scene.streams.push_back(obsidian::meshing::meshSubChunk(ctx, cx * 16, 0, cz * 16));
            obsidian::render::ChunkDraw draw;
            draw.streams = &scene.streams.back();
            draw.originX = cx * 16;
            draw.originY = 0;
            draw.originZ = cz * 16;
            draw.identity = 1 + scene.draws.size();
            scene.draws.push_back(draw);
        }
    }
    return scene;
}

bool writePpm(const std::string& path, const std::vector<uint8_t>& rgba, int w, int h) {
    std::FILE* f = std::fopen(path.c_str(), "wb");
    if (f == nullptr) return false;
    std::fprintf(f, "P6\n%d %d\n255\n", w, h);
    for (int i = 0; i < w * h; ++i) {
        const uint8_t* p = &rgba[size_t(i) * 4];
        std::fputc(p[0], f);
        std::fputc(p[1], f);
        std::fputc(p[2], f);
    }
    std::fclose(f);
    return true;
}

} // namespace

int main(int argc, char** argv) {
    Args args = parseArgs(argc, argv);
    using namespace obsidian;

    game::Runtime runtime;
    buildDemoWorld(runtime);
    DemoScene demo = buildDemoScene(runtime);

    // Window (desktop) unless headless requested.
    std::unique_ptr<platform::Window> window;
    std::string windowError;
    if (!args.headless) {
        window = platform::createDesktopWindow(args.width, args.height, "Obsidian", windowError);
        if (window == nullptr) {
            std::fprintf(stderr, "obsidian: no window (%s); falling back to offscreen\n", windowError.c_str());
        }
    }
    const bool offscreen = window == nullptr;

    // Renderer selection: Vulkan first, Null fallback.
    std::unique_ptr<render::IRenderer> renderer;
    render::RendererConfig config;
    config.width = args.width;
    config.height = args.height;
    config.offscreen = offscreen;
    if (window != nullptr) config.platformSurfaceInfo = &window->surfaceInfo();

    if (!args.forceNull) {
#ifdef OBSIDIAN_HAS_VULKAN
        renderer = render::createVulkanRenderer();
        if (!renderer->init(config)) {
            const auto& caps = renderer->capabilities();
            std::fprintf(stderr, "obsidian: Vulkan unavailable (%s: %s); using NullRenderer\n",
                         caps.deviceName.c_str(), caps.unavailableReason.c_str());
            renderer.reset();
        }
#endif
    }
    if (renderer == nullptr) {
        renderer = render::createNullRenderer();
        config.offscreen = true;
        config.platformSurfaceInfo = nullptr;
        if (!renderer->init(config)) {
            std::fprintf(stderr, "obsidian: renderer init failed\n");
            return 1;
        }
    }
    renderer->resize(args.width, args.height);
    {
        const auto& caps = renderer->capabilities();
        std::printf("obsidian: renderer device='%s' tier=%d vulkan=%d offscreen=%d\n",
                    caps.deviceName.c_str(), static_cast<int>(caps.tier), caps.vulkanAvailable ? 1 : 0,
                    renderer->isOffscreen() ? 1 : 0);
    }

    game::Camera camera;
    camera.position = Vec3{16.0F, 7.0F, 16.0F};
    camera.yawRad = 2.35619F; // forward toward the house near the origin
    camera.pitchRad = -0.28F;

    const int maxFrames = args.frames > 0 ? args.frames : 1 << 30;
    int frame = 0;
    double totalCpuMs = 0.0;
    auto lastTick = std::chrono::steady_clock::now();

    while (frame < maxFrames) {
        if (window != nullptr) {
            platform::Event event;
            while (window->nextEvent(event)) {
                if (event.type == platform::EventType::Close) window->requestClose();
                if (event.type == platform::EventType::Resize && event.width > 0 && event.height > 0) {
                    renderer->resize(event.width, event.height);
                }
            }
            if (window->shouldClose()) break;
        }

        auto now = std::chrono::steady_clock::now();
        double dt = std::chrono::duration<double>(now - lastTick).count();
        lastTick = now;
        game::InputFrame input;
        runtime.advance(std::min(dt, 0.25), input);

        render::SceneFrame scene;
        const float aspect = float(args.width) / float(args.height);
        scene.viewProj = camera.viewProjection(aspect);
        scene.cameraPos = camera.position;
        scene.cameraRight = camera.right();
        scene.cameraUp = camera.up();
        scene.timeSeconds = float(frame) / 60.0F;
        scene.chunks = demo.draws;

        render::FrameStats stats;
        if (!renderer->drawFrame(scene, stats)) {
            renderer->resize(args.width, args.height);
        }
        totalCpuMs += stats.cpuMs;
        ++frame;
        if (args.frames == 0 && offscreen) break; // headless default: one frame
    }

    if (!args.screenshot.empty() && renderer->isOffscreen()) {
        std::vector<uint8_t> pixels = renderer->readbackFrame();
        if (!pixels.empty()) {
            if (writePpm(args.screenshot, pixels, args.width, args.height)) {
                std::printf("obsidian: wrote %s (%dx%d)\n", args.screenshot.c_str(), args.width, args.height);
            } else {
                std::fprintf(stderr, "obsidian: could not write %s\n", args.screenshot.c_str());
            }
        } else {
            std::fprintf(stderr, "obsidian: readback unavailable (NullRenderer?)\n");
        }
    }

    std::printf("obsidian: frames=%d ticks=%llu totalCpuMs=%.2f\n", frame,
                static_cast<unsigned long long>(runtime.tickCount()), totalCpuMs);
    renderer->shutdown();
    return 0;
}
