// Renderer abstraction and scene submission structures.
//
// Obsidian ships two implementations behind IRenderer:
//   * VulkanRenderer   - the production mobile-first Vulkan engine
//                        (src/vulkan_renderer.cpp)
//   * NullRenderer     - headless counter used by tests/CI without a GPU
// The scene structs are plain data produced by the runtime/mesher each
// frame; no Vulkan types leak across this boundary.
#pragma once

#include "obsidian/core.hpp"
#include "obsidian/meshing.hpp"
#include "obsidian/ui.hpp"

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace obsidian::render {

enum class GpuTier : uint8_t { Unknown, MaliMid, Adreno6, Adreno7, Apple, Desktop, Software };

struct Capabilities {
    bool vulkanAvailable = false;
    std::string driverInfo;
    std::string deviceName;
    uint32_t apiVersion = 0;
    GpuTier tier = GpuTier::Unknown;
    bool dynamicRendering = false;
    bool timelineSemaphores = false;
    bool geometryShader = false;
    uint64_t vramBytes = 0;
    uint32_t maxImageDimension = 0;
    uint32_t framesInFlight = 2;
    std::string unavailableReason;
};

struct RendererConfig {
    int width = 1280;
    int height = 720;
    bool vsync = true;
    bool offscreen = false;       // render without surface (tests/screenshots)
    uint32_t framesInFlight = 0;  // 0 = pick by tier
    float targetFps = 60.0F;
    bool dynamicResolution = true;
    bool validate = false;
    // Points to platform::SurfaceInfo when a native surface exists.
    const void* platformSurfaceInfo = nullptr;
};

struct FrameStats {
    double cpuMs = 0.0;
    double gpuMs = 0.0;
    double fps = 0.0;
    uint32_t drawCalls = 0;
    uint32_t triangles = 0;
    float renderScale = 1.0F;
};

struct ChunkDraw {
    const meshing::Streams* streams = nullptr;
    uint64_t identity = 0; // content hash; drives GPU buffer reuse
    int originX = 0, originY = 0, originZ = 0;
};

struct EntityDraw {
    Mat4 model = Mat4::identity();
    Vec4 tint{1, 1, 1, 1};
    uint32_t textureIndex = 0;
    float yawRad = 0.0F;
};

struct ParticleDraw {
    Vec3 position{};
    Vec3 velocity{};
    float size = 0.1F;
    Vec4 color{1, 1, 1, 1};
};

struct SceneFrame {
    Mat4 viewProj = Mat4::identity();
    Vec3 cameraPos{};
    Vec3 cameraRight{1, 0, 0};
    Vec3 cameraUp{0, 1, 0};
    Vec3 sunDirection{0.3F, 0.8F, 0.2F};
    Vec3 fogColor{0.7F, 0.8F, 0.9F};
    float fogNear = 64.0F;
    float fogFar = 320.0F;
    float timeSeconds = 0.0F;
    float dayTime = 0.35F; // 0..1, 0.25 ~ noon
    Vec3 skyZenith{0.25F, 0.45F, 0.85F};
    Vec3 skyHorizon{0.65F, 0.78F, 0.95F};
    const ui::DrawList* ui = nullptr;
    std::vector<ChunkDraw> chunks;
    std::vector<EntityDraw> entities;
    std::vector<ParticleDraw> particles;
    // Atlas image (RGBA8) uploaded when `atlasRevision` changes.
    const uint8_t* atlasPixels = nullptr;
    int atlasWidth = 0, atlasHeight = 0;
    uint64_t atlasRevision = 0;
    // UI texture pages (RGBA8): page 0 glyphs handled separately; page 1
    // white, page 2+ pack atlases.
    std::vector<std::pair<const uint8_t*, std::pair<int, int>>> uiPages;
};

// Frustum extracted from a view-projection matrix (Gribb-Hartmann).
struct Frustum {
    std::array<std::array<float, 4>, 6> planes{};
    static Frustum fromViewProj(const Mat4& m);
    // Conservative AABB test (p-vertex).
    [[nodiscard]] bool intersectsAabb(float minX, float minY, float minZ, float maxX, float maxY, float maxZ) const;
};

class IRenderer {
public:
    virtual ~IRenderer() = default;
    virtual bool init(const RendererConfig& config) = 0;
    virtual void shutdown() = 0;
    [[nodiscard]] virtual const Capabilities& capabilities() const = 0;
    virtual void resize(int width, int height) = 0;
    // Records and submits one frame. Returns false when the surface/device
    // needs recreation (caller may retry after resize()).
    virtual bool drawFrame(const SceneFrame& scene, FrameStats& stats) = 0;
    // Offscreen readback (RGBA8, row-major) when supported; empty otherwise.
    [[nodiscard]] virtual std::vector<uint8_t> readbackFrame() const = 0;
    [[nodiscard]] virtual bool isOffscreen() const { return false; }
};

[[nodiscard]] std::unique_ptr<IRenderer> createVulkanRenderer();
[[nodiscard]] std::unique_ptr<IRenderer> createNullRenderer();

} // namespace obsidian::render
