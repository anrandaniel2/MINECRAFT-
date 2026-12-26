#include "obsidian/render.hpp"

#include <chrono>
#include <cmath>

namespace obsidian::render {

// ---- Frustum ----------------------------------------------------------------

Frustum Frustum::fromViewProj(const Mat4& m) {
    Frustum f;
    auto row = [&](int r) {
        return std::array<float, 4>{m.m[r], m.m[4 + r], m.m[8 + r], m.m[12 + r]};
    };
    std::array<float, 4> r0 = row(0), r1 = row(1), r2 = row(2), r3 = row(3);
    auto add = [](const std::array<float, 4>& a, const std::array<float, 4>& b, int sign) {
        return std::array<float, 4>{a[0] + sign * b[0], a[1] + sign * b[1], a[2] + sign * b[2],
                                    a[3] + sign * b[3]};
    };
    f.planes[0] = add(r3, r0, +1); // left
    f.planes[1] = add(r3, r0, -1); // right
    f.planes[2] = add(r3, r1, +1); // bottom
    f.planes[3] = add(r3, r1, -1); // top
    f.planes[4] = r2;              // near (Vulkan depth [0,1])
    f.planes[5] = add(r3, r2, -1); // far
    for (auto& plane : f.planes) {
        float len = std::sqrt(plane[0] * plane[0] + plane[1] * plane[1] + plane[2] * plane[2]);
        if (len > 1e-9F) {
            plane[0] /= len; plane[1] /= len; plane[2] /= len; plane[3] /= len;
        }
    }
    return f;
}

bool Frustum::intersectsAabb(float minX, float minY, float minZ, float maxX, float maxY, float maxZ) const {
    for (const auto& plane : planes) {
        float px = plane[0] >= 0.0F ? maxX : minX;
        float py = plane[1] >= 0.0F ? maxY : minY;
        float pz = plane[2] >= 0.0F ? maxZ : minZ;
        if (plane[0] * px + plane[1] * py + plane[2] * pz + plane[3] < 0.0F) return false;
    }
    return true;
}

// ---- Null renderer ----------------------------------------------------------

namespace {

class NullRenderer final : public IRenderer {
public:
    bool init(const RendererConfig& config) override {
        config_ = config;
        caps_.vulkanAvailable = false;
        caps_.unavailableReason = "null renderer (headless)";
        return true;
    }
    void shutdown() override {}
    [[nodiscard]] const Capabilities& capabilities() const override { return caps_; }
    void resize(int width, int height) override { config_.width = width; config_.height = height; }
    bool drawFrame(const SceneFrame& scene, FrameStats& stats) override {
        auto start = std::chrono::steady_clock::now();
        stats.drawCalls = uint32_t(scene.chunks.size() * 3 + scene.entities.size() + (scene.ui ? 1 : 0));
        stats.triangles = 0;
        for (const auto& chunk : scene.chunks)
            if (chunk.streams != nullptr) stats.triangles += uint32_t(chunk.streams->triangleCount());
        auto end = std::chrono::steady_clock::now();
        stats.cpuMs = std::chrono::duration<double, std::milli>(end - start).count();
        stats.gpuMs = 0.0;
        stats.fps = stats.cpuMs > 0.0 ? 1000.0 / std::max(0.001, stats.cpuMs) : 0.0;
        stats.renderScale = 1.0F;
        ++frames_;
        return true;
    }
    [[nodiscard]] std::vector<uint8_t> readbackFrame() const override { return {}; }
    [[nodiscard]] bool isOffscreen() const override { return true; }

private:
    RendererConfig config_{};
    Capabilities caps_{};
    uint64_t frames_ = 0;
};

} // namespace

std::unique_ptr<IRenderer> createNullRenderer() { return std::make_unique<NullRenderer>(); }

} // namespace obsidian::render
