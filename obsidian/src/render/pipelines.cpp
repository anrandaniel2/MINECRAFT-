#include "obsidian/render/pipelines.hpp"

#include <array>

#include "obsidian/base/log.hpp"
#include "obsidian/gpu/shader.hpp"

namespace obsidian::render {
namespace {

using gpu::BlendMode;
using gpu::CullMode;
using gpu::DepthTest;
using gpu::PipelineDesc;
using gpu::ShadeModel;
using gpu::VertexLayoutKind;

PipelineDesc make(PipelineId id, const char* name, const char* vertex, const char* fragment,
                  VertexLayoutKind layout) {
    PipelineDesc desc;
    desc.name = name;
    desc.vertex_shader = vertex;
    desc.fragment_shader = fragment;
    desc.vertex_layout = layout;
    // Terrain and entities are solid geometry with back faces culled; UI is a flat quad stream
    // with no culling and no depth.
    desc.cull = layout == VertexLayoutKind::Ui || layout == VertexLayoutKind::Sky ? CullMode::None
                                                                                 : CullMode::Back;
    desc.depth_test = layout == VertexLayoutKind::Ui ? DepthTest::Disabled : DepthTest::GreaterEqual;
    desc.depth_write = layout != VertexLayoutKind::Ui;
    desc.blend = layout == VertexLayoutKind::Ui ? BlendMode::PremultipliedAlpha : BlendMode::Opaque;
    switch (id) {
        case PipelineId::TerrainCutout:
            desc.shade = ShadeModel::LitCutout;
            desc.alpha_cutout = 0.5f;
            break;
        case PipelineId::TerrainTranslucent:
            // Water and glass: blended, no depth write so sorting is by draw order.
            desc.blend = BlendMode::AlphaBlend;
            desc.depth_write = false;
            desc.shade = ShadeModel::Lit;
            break;
        case PipelineId::Particle:
            desc.blend = BlendMode::Additive;
            desc.depth_write = false;
            break;
        case PipelineId::Sky:
            desc.depth_test = DepthTest::Disabled;
            desc.depth_write = false;
            break;
        default:
            break;
    }
    return desc;
}

}  // namespace

base::Status PipelineLibrary::build(gpu::Device& device, gpu::Format color_format) {
    color_format_ = color_format;
    descriptions_.clear();
    descriptions_.reserve(static_cast<std::size_t>(PipelineId::Count));
    descriptions_.push_back(make(PipelineId::TerrainOpaque, "terrain.opaque",
                                 std::string(gpu::ShaderLibrary::kTerrainVertex).c_str(),
                                 std::string(gpu::ShaderLibrary::kTerrainFragment).c_str(),
                                 VertexLayoutKind::Terrain));
    descriptions_.push_back(make(PipelineId::TerrainCutout, "terrain.cutout",
                                 std::string(gpu::ShaderLibrary::kTerrainVertex).c_str(),
                                 std::string(gpu::ShaderLibrary::kTerrainFragment).c_str(),
                                 VertexLayoutKind::Terrain));
    descriptions_.push_back(make(PipelineId::TerrainTranslucent, "terrain.translucent",
                                 std::string(gpu::ShaderLibrary::kTerrainVertex).c_str(),
                                 std::string(gpu::ShaderLibrary::kTerrainFragment).c_str(),
                                 VertexLayoutKind::Terrain));
    descriptions_.push_back(make(PipelineId::Entity, "entity.opaque",
                                 std::string(gpu::ShaderLibrary::kEntityVertex).c_str(),
                                 std::string(gpu::ShaderLibrary::kEntityFragment).c_str(),
                                 VertexLayoutKind::Entity));
    descriptions_.push_back(make(PipelineId::Particle, "particle.additive",
                                 std::string(gpu::ShaderLibrary::kParticleVertex).c_str(),
                                 std::string(gpu::ShaderLibrary::kParticleFragment).c_str(),
                                 VertexLayoutKind::Particle));
    descriptions_.push_back(make(PipelineId::UiTextured, "ui.textured",
                                 std::string(gpu::ShaderLibrary::kUiVertex).c_str(),
                                 std::string(gpu::ShaderLibrary::kUiFragment).c_str(),
                                 VertexLayoutKind::Ui));
    descriptions_.push_back(make(PipelineId::UiSolid, "ui.solid",
                                 std::string(gpu::ShaderLibrary::kUiVertex).c_str(),
                                 std::string(gpu::ShaderLibrary::kUiFragment).c_str(),
                                 VertexLayoutKind::Ui));
    descriptions_.push_back(make(PipelineId::Sky, "sky",
                                 std::string(gpu::ShaderLibrary::kSkyVertex).c_str(),
                                 std::string(gpu::ShaderLibrary::kSkyFragment).c_str(),
                                 VertexLayoutKind::Sky));

    handles_.assign(descriptions_.size(), gpu::PipelineHandle{});
    for (std::size_t index = 0; index < descriptions_.size(); ++index) {
        gpu::PipelineDesc& desc = descriptions_[index];
        desc.color_format = color_format;
        auto handle = device.create_pipeline(desc);
        if (!handle) {
            OBS_ERROR("render", "pipeline '%s' failed: %s", desc.name.c_str(),
                      std::string(handle.error().message()).c_str());
            return base::Status{base::ErrorCode::Unsupported,
                               "pipeline '" + desc.name + "' could not be created"};
        }
        handles_[index] = handle.value();
    }
    (void)color_format_;
    stats_.created = static_cast<std::uint32_t>(descriptions_.size());
    ++stats_.rebuilds;
    stats_.push_constant_bytes = 80;
    built_ = true;
    OBS_INFO("render", "%zu pipelines ready for %s", descriptions_.size(),
             std::string(gpu::to_string(color_format)).c_str());
    return base::Status{};
}

gpu::PipelineHandle PipelineLibrary::pipeline(PipelineId id) const {
    const auto index = static_cast<std::size_t>(id);
    return index < handles_.size() ? handles_[index] : gpu::PipelineHandle{};
}

const gpu::PipelineDesc& PipelineLibrary::description(PipelineId id) const {
    const auto index = static_cast<std::size_t>(id);
    static const gpu::PipelineDesc empty;
    return index < descriptions_.size() ? descriptions_[index] : empty;
}

const char* PipelineLibrary::name_of(PipelineId id) noexcept {
    switch (id) {
        case PipelineId::TerrainOpaque: return "terrain.opaque";
        case PipelineId::TerrainCutout: return "terrain.cutout";
        case PipelineId::TerrainTranslucent: return "terrain.translucent";
        case PipelineId::Entity: return "entity.opaque";
        case PipelineId::Particle: return "particle.additive";
        case PipelineId::UiTextured: return "ui.textured";
        case PipelineId::UiSolid: return "ui.solid";
        case PipelineId::Sky: return "sky";
        default: return "unknown";
    }
}

}  // namespace obsidian::render
