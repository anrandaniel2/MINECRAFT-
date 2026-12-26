#include "obsidian/render/renderer.hpp"

#if defined(OBSIDIAN_HAS_EMBEDDED_SHADERS)
#include "obsidian_shaders_embedded.hpp"
#endif

#include <algorithm>
#include <array>
#include <cstring>

#include "obsidian/base/log.hpp"
#include "obsidian/base/time.hpp"
#include "obsidian/gpu/reference/raster.hpp"

namespace obsidian::render {

Renderer::Renderer(gpu::Device& device, const assets::AssetManager& assets,
                   const world::BlockRegistry& registry)
    : device_(device),
      assets_(assets),
      registry_(registry),
      terrain_(device, registry),
      ui_(device, assets.font()) {}

Renderer::~Renderer() { release(); }

base::Status Renderer::initialize(const std::string& shader_directory) {
    // Shaders are loaded from a directory when one is provided (dev builds and the shader check
    // tool); the embedded library is what a shipped build uses.
    if (!shader_directory.empty()) {
        auto loaded = shaders_.load_from_directory(shader_directory);
        if (!loaded.ok()) {
            OBS_WARN("render", "shader directory '%s' unusable, using embedded modules",
                     shader_directory.c_str());
        }
    }
#if defined(OBSIDIAN_HAS_EMBEDDED_SHADERS)
    if (shaders_.size() == 0) {
        // Shipped builds have no shader directory: the SPIR-V is compiled into the binary.
        embedded_shaders::load(shaders_);
        OBS_INFO("render", "using %zu embedded shader modules", shaders_.size());
    }
#endif
    OBS_INFO("render", "%zu shader modules available", shaders_.size());

    auto pipelines = pipelines_.build(device_, device_.caps().tile_based
                                                   ? gpu::Format::Rgba8Unorm
                                                   : gpu::Format::Bgra8Unorm);
    if (!pipelines.ok()) {
        return pipelines;
    }

    // Terrain atlas: one RGBA texture, nearest sampling, no mips (pixel art).
    const assets::Image& atlas = assets_.terrain_atlas_image();
    gpu::TextureDesc atlas_desc;
    atlas_desc.name = "terrain.atlas";
    atlas_desc.width = atlas.width;
    atlas_desc.height = atlas.height;
    atlas_desc.format = gpu::Format::Rgba8Unorm;
    atlas_desc.usage = gpu::to_bits(gpu::TextureUsage::Sampled) |
                       gpu::to_bits(gpu::TextureUsage::TransferDestination);
    auto texture = device_.create_texture(atlas_desc);
    if (!texture) {
        return base::Status{texture.error()};
    }
    terrain_atlas_ = texture.value();
    auto uploaded = device_.upload_texture(
        terrain_atlas_, base::ByteSpan{atlas.pixels.data(), atlas.pixels.size()});
    if (!uploaded.ok()) {
        return uploaded;
    }
    gpu::SamplerDesc sampler_desc;
    sampler_desc.min_filter = gpu::FilterMode::Nearest;
    sampler_desc.mag_filter = gpu::FilterMode::Nearest;
    sampler_desc.address_u = gpu::AddressMode::ClampToEdge;
    sampler_desc.address_v = gpu::AddressMode::ClampToEdge;
    auto sampler = device_.create_sampler(sampler_desc);
    if (sampler) {
        terrain_sampler_ = sampler.value();
    }

    gpu::BufferDesc uniform_desc;
    uniform_desc.name = "frame.uniforms";
    uniform_desc.size = sizeof(gpu::FrameUniforms);
    uniform_desc.usage = gpu::to_bits(gpu::BufferUsage::Uniform);
    uniform_desc.memory = gpu::MemoryKind::Upload;
    uniform_desc.persistent = true;
    auto uniform_buffer = device_.create_buffer(uniform_desc);
    if (!uniform_buffer) {
        return base::Status{uniform_buffer.error()};
    }
    uniform_buffer_ = uniform_buffer.value();

    struct SkyVertex {
        float x;
        float y;
        float z;
    };
    const std::array<SkyVertex, 3> sky_vertices{{{0.0f, 0.0f, 0.0f},
                                                 {1.0f, 0.0f, 0.0f},
                                                 {0.0f, 1.0f, 0.0f}}};
    gpu::BufferDesc sky_desc;
    sky_desc.name = "sky.vertices";
    sky_desc.size = sizeof(sky_vertices);
    sky_desc.usage = gpu::to_bits(gpu::BufferUsage::Vertex);
    sky_desc.memory = gpu::MemoryKind::Upload;
    sky_desc.persistent = true;
    auto sky_buffer = device_.create_buffer(
        sky_desc, base::ByteSpan{reinterpret_cast<const std::uint8_t*>(sky_vertices.data()),
                                 sizeof(sky_vertices)});
    if (sky_buffer) {
        sky_vertices_ = sky_buffer.value();
    }

    ui_.set_sprite_atlas(terrain_atlas_, terrain_sampler_);
    auto ui_status = ui_.initialize();
    if (!ui_status.ok()) {
        return ui_status;
    }
    initialized_ = true;
    OBS_INFO("render", "renderer ready on '%s' (tile-based=%s)", std::string(device_.backend_name()).c_str(),
             device_.caps().tile_based ? "yes" : "no");
    return base::Status{};
}

void Renderer::release() {
    if (!initialized_) {
        return;
    }
    device_.wait_idle();
    terrain_.release_all();
    ui_.release();
    if (uniform_buffer_.valid()) {
        device_.destroy_buffer(uniform_buffer_);
        uniform_buffer_ = {};
    }
    if (terrain_atlas_.valid()) {
        device_.destroy_texture(terrain_atlas_);
        terrain_atlas_ = {};
    }
    if (sky_vertices_.valid()) {
        device_.destroy_buffer(sky_vertices_);
        sky_vertices_ = {};
    }
    initialized_ = false;
}

void Renderer::set_camera_settings(const CameraSettings& settings) {
    camera_settings_ = settings;
    camera_.set_field_of_view(settings.field_of_view_degrees);
    camera_.set_view_distance(settings.view_distance_blocks);
    camera_.set_aspect(settings.aspect);
}

base::Status Renderer::notify_surface_changed(gpu::Format color_format) {
    return pipelines_.build(device_, color_format);
}

void Renderer::update_frame_uniforms(const Scene& scene, gpu::Extent2D extent, float aspect) {
    camera_settings_.aspect = aspect;
    camera_.set_aspect(aspect);
    camera_.set_field_of_view(scene.field_of_view);
    camera_.set_view_distance(scene.view_distance);
    camera_.set_transform(scene.camera_position, scene.yaw, scene.pitch);

    // The view used for rendering sits at the eye; fog runs from `fog_start` to `min(view, fog_end)`
    // so the horizon fades exactly at the streaming edge.
    uniforms_.set_view(camera_.view());
    uniforms_.set_projection(camera_.projection());
    uniforms_.set_view_projection(camera_.view_projection());
    uniforms_.set_shadow_view_projection(camera_.view_projection());
    uniforms_.camera_position[0] = scene.camera_position.x;
    uniforms_.camera_position[1] = scene.camera_position.y;
    uniforms_.camera_position[2] = scene.camera_position.z;
    uniforms_.camera_position[3] = scene.elapsed_seconds;
    uniforms_.fog[0] = scene.fog_start;
    uniforms_.fog[1] = std::min(scene.fog_end, scene.view_distance);
    uniforms_.fog[2] = 1.6f;
    uniforms_.fog[3] = 1.0f;
    uniforms_.lighting[0] = scene.sky_light_scale;
    uniforms_.lighting[1] = scene.block_light_scale;
    uniforms_.lighting[2] = 0.06f + 0.94f * std::clamp(scene.daylight, 0.0f, 1.0f);
    uniforms_.lighting[3] = 1.0f;
    const float width = static_cast<float>(std::max(extent.width, 1u));
    const float height = static_cast<float>(std::max(extent.height, 1u));
    uniforms_.screen[0] = width;
    uniforms_.screen[1] = height;
    uniforms_.screen[2] = 1.0f / width;
    uniforms_.screen[3] = 1.0f / height;
    const math::Vec3 sun = math::normalize(scene.sun_direction);
    uniforms_.sun[0] = sun.x;
    uniforms_.sun[1] = sun.y;
    uniforms_.sun[2] = sun.z;
    uniforms_.sun[3] = std::clamp(scene.daylight, 0.0f, 1.0f);
    uniforms_.ui[0] = 1.0f;
    uniforms_.ui[1] = 1.0f;
    uniforms_.ui[2] = 2.2f;  // output gamma
    uniforms_.ui[3] = 0.0f;

    (void)device_.write_buffer(
        uniform_buffer_, 0,
        base::ByteSpan{reinterpret_cast<const std::uint8_t*>(&uniforms_), sizeof(uniforms_)});
}

void Renderer::record_sky(gpu::CommandEncoder& encoder) {
    const auto pipeline = pipelines_.pipeline(PipelineId::Sky);
    if (!pipeline.valid()) {
        return;
    }
    encoder.bind_pipeline(pipeline);
    if (sky_vertices_.valid()) {
        encoder.bind_vertex_buffer(sky_vertices_);
    }
    encoder.draw(3);
    ++stats_.draw_calls;
    stats_.triangles += 1;
}

base::Status Renderer::render(const Scene& scene) {
    if (!initialized_) {
        return base::Status{base::ErrorCode::InvalidState, "renderer not initialized"};
    }
    const double start = base::monotonic_seconds();
    auto frame = device_.begin_frame();
    if (!frame) {
        return base::Status{frame.error()};
    }
    const gpu::Extent2D extent = frame.value().extent;
    const float aspect = extent.aspect();
    update_frame_uniforms(scene, extent, aspect);

    if (scene.world != nullptr && scene.draw_world) {
        terrain_.update(*scene.world, scene.camera_position, scene.mesh_budget, scene.mesh_options);
    }

    graph_.reset();
    // Imported resources: the swapchain image and the shared depth target. Transients would be
    // created here too if a pass needed an offscreen buffer; the graph aliases those automatically.
    graph_.import_texture("swapchain", gpu::TextureHandle{});
    graph_.import_texture("depth", gpu::TextureHandle{});

    gpu::ColorAttachmentDesc colour;
    colour.resource = "swapchain";
    colour.load = gpu::LoadOp::Clear;
    colour.store = gpu::StoreOp::Store;
    colour.clear = gpu::ColorClear{0.62f, 0.76f, 0.90f, 1.0f};
    // Sky colour is the clear colour of the opaque pass; see the note above.

    gpu::ColorAttachmentDesc colour_load = colour;
    colour_load.load = gpu::LoadOp::Load;
    colour_load.clear = gpu::ColorClear{};

    gpu::DepthAttachmentDesc depth;
    depth.resource = "depth";
    depth.load = gpu::LoadOp::Clear;
    depth.store = gpu::StoreOp::DontCare;
    depth.clear = gpu::DepthClear{0.0f, 0};
    depth.read_only = false;

    gpu::DepthAttachmentDesc depth_load = depth;
    depth_load.load = gpu::LoadOp::Load;
    depth_load.read_only = true;

    graph::PassInfo sky_pass;
    sky_pass.name = "sky";
    sky_pass.color_attachments = {colour};
    sky_pass.has_depth_attachment = false;
    sky_pass.cull = false;

    graph::PassInfo opaque_pass;
    opaque_pass.name = "terrain.opaque";
    opaque_pass.color_attachments = {colour};  // this pass owns the colour and depth clear
    opaque_pass.has_depth_attachment = true;
    opaque_pass.depth_attachment = depth;
    opaque_pass.cull = false;

    graph::PassInfo translucent_pass;
    translucent_pass.name = "terrain.translucent";
    translucent_pass.color_attachments = {colour_load};
    translucent_pass.has_depth_attachment = true;
    translucent_pass.depth_attachment = depth_load;
    translucent_pass.cull = false;

    // The sky gradient is drawn as a full-screen triangle inside the opaque pass, before terrain,
    // so one pass owns the colour clear and the depth clear and the graph cannot reorder them.
    (void)sky_pass;
    graph_.add_raster_pass(opaque_pass, [this](gpu::CommandEncoder& encoder) {
        encoder.bind_uniform_buffer(0, uniform_buffer_, 0, sizeof(gpu::FrameUniforms));
        encoder.bind_texture(0, terrain_atlas_, terrain_sampler_);
        terrain_.draw_opaque(encoder, camera_, pipelines_.pipeline(PipelineId::TerrainOpaque));
        terrain_.draw_opaque(encoder, camera_, pipelines_.pipeline(PipelineId::TerrainCutout));
        stats_.draw_calls += terrain_.stats().opaque_draws;
    });

    graph_.add_raster_pass(translucent_pass, [this](gpu::CommandEncoder& encoder) {
        encoder.bind_uniform_buffer(0, uniform_buffer_, 0, sizeof(gpu::FrameUniforms));
        encoder.bind_texture(0, terrain_atlas_, terrain_sampler_);
        terrain_.draw_translucent(encoder, camera_,
                                  pipelines_.pipeline(PipelineId::TerrainTranslucent));
        stats_.draw_calls += terrain_.stats().translucent_draws;
    });

    if (scene.ui != nullptr && !scene.ui->empty()) {
        graph::PassInfo ui_pass;
        ui_pass.name = "ui";
        ui_pass.color_attachments = {colour_load};
        ui_pass.has_depth_attachment = false;
        ui_pass.cull = false;
        graph_.add_raster_pass(ui_pass, [this, &scene, extent](gpu::CommandEncoder& encoder) {
            encoder.bind_uniform_buffer(0, uniform_buffer_, 0, sizeof(gpu::FrameUniforms));
            ui_.submit(encoder, *scene.ui, static_cast<float>(extent.width),
                       static_cast<float>(extent.height),
                       pipelines_.pipeline(PipelineId::UiTextured),
                       pipelines_.pipeline(PipelineId::UiSolid));
            stats_.draw_calls += ui_.stats().draw_calls;
        });
    }

    graph_.set_output("swapchain");
    auto compiled = graph_.compile();
    if (!compiled.ok()) {
        return compiled;
    }
    graph_stats_ = graph_.stats();
    auto executed = graph_.execute(device_);
    if (!executed.ok()) {
        return executed;
    }
    auto presented = device_.end_frame();
    if (!presented.ok()) {
        return presented;
    }

    ++stats_.frames;
    stats_.passes = graph_stats_.passes_executed;
    stats_.passes_culled = graph_stats_.passes_culled;
    stats_.graph_transient_bytes = graph_stats_.transient_bytes;
    const gpu::DeviceStatistics device_stats = device_.statistics();
    stats_.gpu_buffer_bytes = device_stats.buffer_bytes;
    stats_.gpu_texture_bytes = device_stats.texture_bytes;
    stats_.last_cpu_ms = (base::monotonic_seconds() - start) * 1000.0;
    stats_.average_cpu_ms =
        stats_.average_cpu_ms + (stats_.last_cpu_ms - stats_.average_cpu_ms) / 60.0;
    return base::Status{};
}

base::Result<std::vector<std::uint8_t>> Renderer::capture_frame() {
    return device_.read_back_color();
}

}  // namespace obsidian::render
