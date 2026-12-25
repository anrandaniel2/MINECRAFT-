// Pipeline set and draw-time state.
//
// Every pipeline the client needs is declared once, with the mobile-first defaults from
// gpu::PipelineDesc: reversed-Z, clockwise front faces, nearest filtering, no MSAA. The library
// rebuilds all pipelines when the surface colour format changes (rotation, HDR surface) and keeps
// the names stable so caches keyed by pipeline name stay valid.
#pragma once

#include <string>
#include <unordered_map>
#include <vector>

#include "obsidian/gpu/device.hpp"
#include "obsidian/gpu/types.hpp"

namespace obsidian::render {

enum class PipelineId : std::uint8_t {
    TerrainOpaque = 0,
    TerrainCutout,
    TerrainTranslucent,
    Entity,
    Particle,
    UiTextured,
    UiSolid,
    Sky,
    Count
};

struct PipelineSetStats {
    std::uint32_t created = 0;
    std::uint32_t rebuilds = 0;
    std::uint64_t push_constant_bytes = 0;
};

class PipelineLibrary {
public:
    // Creates (or recreates) every pipeline for `color_format`. Missing shader modules are
    // reported per pipeline; the caller decides whether that is fatal.
    [[nodiscard]] base::Status build(gpu::Device& device, gpu::Format color_format);

    [[nodiscard]] gpu::PipelineHandle pipeline(PipelineId id) const;
    [[nodiscard]] const gpu::PipelineDesc& description(PipelineId id) const;
    [[nodiscard]] const PipelineSetStats& stats() const noexcept { return stats_; }
    [[nodiscard]] bool ready() const noexcept { return built_; }
    [[nodiscard]] static const char* name_of(PipelineId id) noexcept;

private:
    std::vector<gpu::PipelineDesc> descriptions_;
    std::vector<gpu::PipelineHandle> handles_;
    PipelineSetStats stats_;
    gpu::Format color_format_ = gpu::Format::Rgba8Unorm;
    bool built_ = false;
};

}  // namespace obsidian::render
