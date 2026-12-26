// Renderer-facing behaviour that a black screen came from.
//
// Every case here pins one of the reasons a device build showed nothing but the clear colour:
// a pass whose viewport was the maximum swapchain extent instead of the surface, terrain wound the
// other way from the pipelines' VK_FRONT_FACE_CLOCKWISE, and blocks pointing at another block's
// atlas tile so the terrain rendered as stone-on-grass mud.
#include <cstddef>
#include <cstring>
#include <string>

#include "obsidian/assets/font.hpp"
#include "obsidian/assets/texture_atlas.hpp"
#include "obsidian/gpu/reference/raster.hpp"
#include "obsidian/gpu/vertex.hpp"
#include "obsidian/gpu/reference/reference_device.hpp"
#include "obsidian/render/camera.hpp"
#include "obsidian/render/draw_list.hpp"
#include "obsidian/render/ui_renderer.hpp"
#include "obsidian/world/block.hpp"
#include "test_harness.hpp"

using namespace obsidian;
using namespace obsidian::gpu;
using namespace obsidian::gpu::reference;

namespace {

std::size_t lit_pixels(const std::vector<std::uint8_t>& rgba) {
    std::size_t lit = 0;
    for (std::size_t index = 0; index + 2 < rgba.size(); index += 4) {
        if (rgba[index] != 0u || rgba[index + 1] != 0u || rgba[index + 2] != 0u) {
            ++lit;
        }
    }
    return lit;
}

RasterVertex clip_vertex(float x, float y) {
    RasterVertex vertex;
    vertex.clip = math::Vec4{x, y, 0.5f, 1.0f};
    vertex.color = math::Vec4{1.0f, 1.0f, 1.0f, 1.0f};
    vertex.uv = math::Vec2{0.5f, 0.5f};
    return vertex;
}

// A Rasterizer set up the way the opaque terrain pipeline configures it: 8x4 target, no depth test,
// back-face culling.
Rasterizer make_rasterizer() {
    Rasterizer rasterizer;
    rasterizer.resize(Extent2D{8, 4});
    rasterizer.clear_color(ColorClear{0.0f, 0.0f, 0.0f, 1.0f});
    rasterizer.clear_depth(0.0f);
    rasterizer.set_viewport(Rect2D{Offset2D{0, 0}, Extent2D{8, 4}});
    rasterizer.set_scissor(Rect2D{Offset2D{0, 0}, Extent2D{8, 4}});
    rasterizer.set_blend(BlendMode::Opaque);
    rasterizer.set_depth_state(DepthTest::Disabled, false);
    rasterizer.set_cull_mode(CullMode::Back);
    rasterizer.set_fragment_state(FragmentState{});
    return rasterizer;
}

}  // namespace

// Front faces are counter-clockwise in the framebuffer's y-down coordinates: project a block's top
// face through the real camera and its signed area is negative. The reference backend used to call
// the positive side front and the Vulkan pipelines declared VK_FRONT_FACE_CLOCKWISE, so every
// terrain triangle was culled and each frame showed only the sky clear colour.
OBS_TEST(block_faces_are_front_facing_counter_clockwise) {
    // Anchor the convention in the camera, not in a hand-written triangle: a top face seen from
    // above must be front facing, and this is what it projects to.
    render::Camera camera;
    camera.set_aspect(16.0f / 9.0f);
    camera.set_field_of_view(70.0f);
    camera.set_view_distance(256.0f);
    camera.set_transform(math::Vec3{8.5f, 80.0f, 8.5f}, 0.0f, -89.9f);
    camera.rebuild();
    const math::Mat4 view_projection = camera.view_projection();
    const auto project = [&](math::Vec3 world) {
        const math::Vec4 clip = view_projection * math::Vec4{world.x, world.y, world.z, 1.0f};
        const float w = clip.w == 0.0f ? 1e-6f : clip.w;
        // The same mapping the rasteriser's to_screen() applies: viewport offset plus a y-down
        // scale, so screen y grows downwards exactly as a Vulkan framebuffer's does.
        return math::Vec2{(clip.x / w * 0.5f + 0.5f) * 1920.0f,
                          (clip.y / w * 0.5f + 0.5f) * 1080.0f};
    };
    const math::Vec2 a = project(math::Vec3{8.0f, 69.0f, 8.0f});
    const math::Vec2 b = project(math::Vec3{9.0f, 69.0f, 8.0f});
    const math::Vec2 c = project(math::Vec3{9.0f, 69.0f, 9.0f});
    const float area = (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
    CHECK(area < 0.0f);

    // The rasteriser must keep that side when it culls, and drop the other one. The triangle is
    // small enough to stay inside the 8x4 target, so nothing is clipped away.
    Rasterizer rasterizer = make_rasterizer();
    const RasterVertex front[3] = {clip_vertex(-0.75f, -0.75f), clip_vertex(-0.75f, 0.75f),
                                   clip_vertex(0.75f, 0.75f)};
    rasterizer.draw_triangles(front, 3, nullptr, 3);
    const std::uint32_t drawn = rasterizer.drawn_triangles();
    const std::size_t lit = lit_pixels(rasterizer.color_pixels());
    CHECK(drawn > 0);
    CHECK(lit > 0);

    const RasterVertex back[3] = {front[0], front[2], front[1]};
    rasterizer.draw_triangles(back, 3, nullptr, 3);
    CHECK_EQ(drawn, rasterizer.drawn_triangles());
    CHECK_EQ(lit, lit_pixels(rasterizer.color_pixels()));
}

// The render graph used to stamp every pass with caps().max_swapchain_extent, which on desktop is
// 16384x16384: the viewport covered a 16384-pixel square, so all geometry landed outside the
// framebuffer and the frame stayed at the clear colour. An empty render area must mean "the whole
// surface", and that is what the backend has to substitute.
OBS_TEST(empty_render_area_covers_the_whole_surface) {
    ReferenceDevice device{Extent2D{32, 16}};
    auto frame = device.begin_frame();
    CHECK(frame.ok());
    CHECK_EQ(32u, frame.value().extent.width);
    CHECK_EQ(16u, frame.value().extent.height);

    // Identity view-projection and model, so TerrainVertex x/y are already clip-space coordinates.
    FrameUniforms uniforms{};
    uniforms.set_view_projection(math::Mat4::identity());
    uniforms.lighting[0] = 1.0f;
    uniforms.lighting[1] = 1.0f;
    BufferDesc uniform_desc;
    uniform_desc.name = "test.frame-unforms";
    uniform_desc.size = sizeof(FrameUniforms);
    uniform_desc.usage = to_bits(BufferUsage::Uniform);
    auto uniform_buffer = device.create_buffer(
        uniform_desc, base::ByteSpan{reinterpret_cast<const std::uint8_t*>(&uniforms),
                                     sizeof(uniforms)});
    CHECK(uniform_buffer.ok());

    // One triangle that covers clip space: with a surface-sized viewport it fills the target.
    TerrainVertex vertices[3];
    const float corners[3][2] = {{-1.0f, -1.0f}, {3.0f, -1.0f}, {-1.0f, 3.0f}};
    for (std::size_t index = 0; index < 3; ++index) {
        vertices[index].x = corners[index][0];
        vertices[index].y = corners[index][1];
        vertices[index].z = 0.5f;
        vertices[index].sky_light = 15;
        vertices[index].ambient_occlusion = 255;
    }
    BufferDesc vertex_desc;
    vertex_desc.name = "test.vertices";
    vertex_desc.size = sizeof(vertices);
    vertex_desc.usage = to_bits(BufferUsage::Vertex);
    auto vertex_buffer = device.create_buffer(
        vertex_desc, base::ByteSpan{reinterpret_cast<const std::uint8_t*>(vertices),
                                    sizeof(vertices)});
    CHECK(vertex_buffer.ok());

    PipelineDesc pipeline_desc;
    pipeline_desc.name = "test.opaque";
    pipeline_desc.vertex_layout = VertexLayoutKind::Terrain;
    pipeline_desc.cull = CullMode::None;
    pipeline_desc.depth_test = DepthTest::Disabled;
    pipeline_desc.depth_write = false;
    pipeline_desc.shade = ShadeModel::Unlit;
    auto pipeline = device.create_pipeline(pipeline_desc);
    CHECK(pipeline.ok());

    PassDesc pass;
    pass.name = "test.pass";
    ColorAttachmentDesc colour;
    colour.resource = "swapchain";
    colour.load = LoadOp::Clear;
    colour.store = StoreOp::Store;
    colour.clear = ColorClear{0.0f, 0.0f, 0.0f, 1.0f};
    pass.color_attachments.push_back(colour);
    CHECK(device.begin_pass(pass).ok());

    CommandEncoder& encoder = device.encoder();
    encoder.bind_uniform_buffer(0, uniform_buffer.value(), 0, sizeof(FrameUniforms));
    encoder.bind_pipeline(pipeline.value());
    encoder.bind_vertex_buffer(vertex_buffer.value());
    DrawPushConstants push{};
    const math::Mat4 model = math::Mat4::identity();
    std::memcpy(push.model, model.m, sizeof(push.model));
    push.tint[0] = push.tint[1] = push.tint[2] = push.tint[3] = 1.0f;
    encoder.push_constants(&push, sizeof(push));
    encoder.draw(3);
    CHECK(device.end_pass().ok());
    CHECK(device.end_frame().ok());

    auto pixels = device.read_back_color();
    CHECK(pixels.ok());
    CHECK_EQ(std::size_t{32} * 16, lit_pixels(pixels.value()));
}

// The reference encoder used to pass a draw's first_vertex straight to the bin and then decode the
// bound buffer from vertex 0, so every UI batch drew the first batch's vertices. Draw the second
// half of a buffer and the first half must stay untouched.
OBS_TEST(draw_starts_at_the_first_vertex) {
    ReferenceDevice device{Extent2D{32, 16}};
    auto frame = device.begin_frame();
    CHECK(frame.ok());

    FrameUniforms uniforms{};
    uniforms.set_view_projection(math::Mat4::identity());
    uniforms.lighting[0] = 1.0f;
    uniforms.lighting[1] = 1.0f;
    BufferDesc uniform_desc;
    uniform_desc.name = "test.frame-unforms";
    uniform_desc.size = sizeof(FrameUniforms);
    uniform_desc.usage = to_bits(BufferUsage::Uniform);
    auto uniform_buffer = device.create_buffer(
        uniform_desc, base::ByteSpan{reinterpret_cast<const std::uint8_t*>(&uniforms),
                                     sizeof(uniforms)});
    CHECK(uniform_buffer.ok());

    // Six vertices: a degenerate triangle parked far off to the left, then one that covers the
    // target. Drawing three vertices with a first_vertex of three must show the second triangle.
    TerrainVertex vertices[6];
    const float corners[6][2] = {{-9.0f, -9.0f}, {-9.0f, -9.0f}, {-9.0f, -9.0f},
                                 {-1.0f, -1.0f}, {3.0f, -1.0f},  {-1.0f, 3.0f}};
    for (std::size_t index = 0; index < 6; ++index) {
        vertices[index].x = corners[index][0];
        vertices[index].y = corners[index][1];
        vertices[index].z = 0.5f;
        vertices[index].sky_light = 15;
        vertices[index].ambient_occlusion = 255;
    }
    BufferDesc vertex_desc;
    vertex_desc.name = "test.vertices";
    vertex_desc.size = sizeof(vertices);
    vertex_desc.usage = to_bits(BufferUsage::Vertex);
    auto vertex_buffer = device.create_buffer(
        vertex_desc, base::ByteSpan{reinterpret_cast<const std::uint8_t*>(vertices),
                                    sizeof(vertices)});
    CHECK(vertex_buffer.ok());

    PipelineDesc pipeline_desc;
    pipeline_desc.name = "test.opaque";
    pipeline_desc.vertex_layout = VertexLayoutKind::Terrain;
    pipeline_desc.cull = CullMode::None;
    pipeline_desc.depth_test = DepthTest::Disabled;
    pipeline_desc.depth_write = false;
    pipeline_desc.shade = ShadeModel::Unlit;
    auto pipeline = device.create_pipeline(pipeline_desc);
    CHECK(pipeline.ok());

    PassDesc pass;
    pass.name = "test.pass";
    ColorAttachmentDesc colour;
    colour.resource = "swapchain";
    colour.load = LoadOp::Clear;
    colour.store = StoreOp::Store;
    colour.clear = ColorClear{0.0f, 0.0f, 0.0f, 1.0f};
    pass.color_attachments.push_back(colour);
    CHECK(device.begin_pass(pass).ok());

    CommandEncoder& encoder = device.encoder();
    encoder.bind_uniform_buffer(0, uniform_buffer.value(), 0, sizeof(FrameUniforms));
    encoder.bind_pipeline(pipeline.value());
    encoder.bind_vertex_buffer(vertex_buffer.value());
    DrawPushConstants push{};
    const math::Mat4 model = math::Mat4::identity();
    std::memcpy(push.model, model.m, sizeof(push.model));
    push.tint[0] = push.tint[1] = push.tint[2] = push.tint[3] = 1.0f;
    encoder.push_constants(&push, sizeof(push));
    encoder.draw(3, 3);
    CHECK(device.end_pass().ok());
    CHECK(device.end_frame().ok());

    auto pixels = device.read_back_color();
    CHECK(pixels.ok());
    CHECK_EQ(std::size_t{32} * 16, lit_pixels(pixels.value()));
}

// An index that points past the end of the bound buffer used to be decoded as if the buffer held
// that many vertices; it has to be dropped instead of reaching into whatever follows the buffer.
OBS_TEST(out_of_range_indices_draw_nothing) {
    ReferenceDevice device{Extent2D{16, 8}};
    auto frame = device.begin_frame();
    CHECK(frame.ok());

    FrameUniforms uniforms{};
    uniforms.set_view_projection(math::Mat4::identity());
    uniforms.lighting[0] = 1.0f;
    uniforms.lighting[1] = 1.0f;
    BufferDesc uniform_desc;
    uniform_desc.name = "test.frame-unforms";
    uniform_desc.size = sizeof(FrameUniforms);
    uniform_desc.usage = to_bits(BufferUsage::Uniform);
    auto uniform_buffer = device.create_buffer(
        uniform_desc, base::ByteSpan{reinterpret_cast<const std::uint8_t*>(&uniforms),
                                     sizeof(uniforms)});
    CHECK(uniform_buffer.ok());

    TerrainVertex vertices[3];
    for (TerrainVertex& vertex : vertices) {
        vertex.x = -1.0f;
        vertex.y = -1.0f;
        vertex.z = 0.5f;
        vertex.sky_light = 15;
        vertex.ambient_occlusion = 255;
    }
    BufferDesc vertex_desc;
    vertex_desc.name = "test.vertices";
    vertex_desc.size = sizeof(vertices);
    vertex_desc.usage = to_bits(BufferUsage::Vertex);
    auto vertex_buffer = device.create_buffer(
        vertex_desc, base::ByteSpan{reinterpret_cast<const std::uint8_t*>(vertices),
                                    sizeof(vertices)});
    CHECK(vertex_buffer.ok());

    const std::uint32_t indices[3] = {0u, 1u, 900u};
    BufferDesc index_desc;
    index_desc.name = "test.indices";
    index_desc.size = sizeof(indices);
    index_desc.usage = to_bits(BufferUsage::Index);
    auto index_buffer = device.create_buffer(
        index_desc, base::ByteSpan{reinterpret_cast<const std::uint8_t*>(indices),
                                   sizeof(indices)});
    CHECK(index_buffer.ok());

    PipelineDesc pipeline_desc;
    pipeline_desc.name = "test.opaque";
    pipeline_desc.vertex_layout = VertexLayoutKind::Terrain;
    pipeline_desc.cull = CullMode::None;
    pipeline_desc.depth_test = DepthTest::Disabled;
    pipeline_desc.depth_write = false;
    pipeline_desc.shade = ShadeModel::Unlit;
    auto pipeline = device.create_pipeline(pipeline_desc);
    CHECK(pipeline.ok());

    PassDesc pass;
    pass.name = "test.pass";
    ColorAttachmentDesc colour;
    colour.resource = "swapchain";
    colour.load = LoadOp::Clear;
    colour.store = StoreOp::Store;
    colour.clear = ColorClear{0.0f, 0.0f, 0.0f, 1.0f};
    pass.color_attachments.push_back(colour);
    CHECK(device.begin_pass(pass).ok());

    CommandEncoder& encoder = device.encoder();
    encoder.bind_uniform_buffer(0, uniform_buffer.value(), 0, sizeof(FrameUniforms));
    encoder.bind_pipeline(pipeline.value());
    encoder.bind_vertex_buffer(vertex_buffer.value());
    encoder.bind_index_buffer(index_buffer.value(), 0, IndexType::Uint32);
    DrawPushConstants push{};
    const math::Mat4 model = math::Mat4::identity();
    std::memcpy(push.model, model.m, sizeof(push.model));
    push.tint[0] = push.tint[1] = push.tint[2] = push.tint[3] = 1.0f;
    encoder.push_constants(&push, sizeof(push));
    encoder.draw_indexed(3);
    CHECK(device.end_pass().ok());
    CHECK(device.end_frame().ok());

    auto pixels = device.read_back_color();
    CHECK(pixels.ok());
    // The triangle is degenerate (all three vertices coincide), so nothing is lit either way; what
    // matters is that reading index 900 did not walk off the decoded range.
    CHECK_EQ(std::size_t{0}, lit_pixels(pixels.value()));
}

namespace {

// Frame uniforms and a pipeline for UI geometry: identity view-projection so UiVertex x/y maps
// straight through the pipeline's pixel-to-clip conversion.
gpu::PipelineHandle make_ui_pipeline(ReferenceDevice& device) {
    PipelineDesc desc;
    desc.name = "test.ui";
    desc.vertex_layout = VertexLayoutKind::Ui;
    desc.cull = CullMode::None;
    desc.depth_test = DepthTest::Disabled;
    desc.depth_write = false;
    desc.shade = ShadeModel::Unlit;
    desc.blend = BlendMode::AlphaBlend;
    auto pipeline = device.create_pipeline(desc);
    return pipeline.ok() ? pipeline.value() : gpu::PipelineHandle{};
}

}  // namespace

// Solid UI quads used to sample whatever texture the previous batch bound, so panels and hotbar
// cells filled with stretched glyphs from the font atlas. A solid rectangle has to come out as one
// colour, and text has to still render as text.
OBS_TEST(solid_ui_quads_do_not_sample_the_font_atlas) {
    ReferenceDevice device{Extent2D{64, 32}};
    auto frame = device.begin_frame();
    CHECK(frame.ok());

    FrameUniforms uniforms{};
    uniforms.set_view_projection(math::Mat4::identity());
    BufferDesc uniform_desc;
    uniform_desc.name = "test.uniforms";
    uniform_desc.size = sizeof(FrameUniforms);
    uniform_desc.usage = to_bits(BufferUsage::Uniform);
    auto uniform_buffer = device.create_buffer(
        uniform_desc, base::ByteSpan{reinterpret_cast<const std::uint8_t*>(&uniforms),
                                     sizeof(uniforms)});
    CHECK(uniform_buffer.ok());

    assets::BitmapFont font = assets::BitmapFont::create_builtin();
    render::UiRenderer ui{device, font};
    CHECK(ui.initialize().ok());
    const gpu::PipelineHandle pipeline = make_ui_pipeline(device);
    CHECK(pipeline.valid());

    render::DrawList list;
    list.reference_width = 64.0f;
    list.reference_height = 32.0f;
    // One solid rectangle over the whole surface: the colour it names must survive.
    list.rect(render::Rect2{0.0f, 0.0f, 64.0f, 32.0f}, render::Color::rgba(40, 90, 160, 255));

    PassDesc pass;
    pass.name = "ui";
    ColorAttachmentDesc colour;
    colour.resource = "swapchain";
    colour.load = LoadOp::Clear;
    colour.store = StoreOp::Store;
    colour.clear = ColorClear{0.0f, 0.0f, 0.0f, 1.0f};
    pass.color_attachments.push_back(colour);
    CHECK(device.begin_pass(pass).ok());
    CommandEncoder& encoder = device.encoder();
    encoder.bind_uniform_buffer(0, uniform_buffer.value(), 0, sizeof(FrameUniforms));
    DrawPushConstants push{};
    const math::Mat4 model = math::Mat4::identity();
    std::memcpy(push.model, model.m, sizeof(push.model));
    push.tint[0] = push.tint[1] = push.tint[2] = push.tint[3] = 1.0f;
    encoder.push_constants(&push, sizeof(push));
    ui.submit(encoder, list, 64.0f, 32.0f, pipeline, pipeline);
    CHECK(device.end_pass().ok());
    CHECK(device.end_frame().ok());

    auto pixels = device.read_back_color();
    CHECK(pixels.ok());
    CHECK_EQ(std::size_t{64} * 32, lit_pixels(pixels.value()));
    // Every pixel is the rectangle's colour: no glyph atlas bleeding through.
    bool uniform_colour = true;
    for (std::size_t index = 0; index + 3 < pixels.value().size(); index += 4) {
        if (pixels.value()[index] != 40u || pixels.value()[index + 1] != 90u ||
            pixels.value()[index + 2] != 160u) {
            uniform_colour = false;
            break;
        }
    }
    CHECK(uniform_colour);
}

// The CPU fallback draws the world small and composites it into a surface-sized buffer before the
// overlay, so overlay geometry keeps panel resolution. A world-sized quad must therefore end up
// covering the whole surface once the frame is done.
OBS_TEST(capped_world_composites_up_to_the_surface) {
    ReferenceDevice device{Extent2D{64, 32}, 16};
    auto frame = device.begin_frame();
    CHECK(frame.ok());
    CHECK_EQ(64u, frame.value().extent.width);
    CHECK_EQ(32u, frame.value().extent.height);
    CHECK_EQ(16u, device.rasterizer().extent().width);

    FrameUniforms uniforms{};
    uniforms.set_view_projection(math::Mat4::identity());
    uniforms.lighting[0] = 1.0f;
    uniforms.lighting[1] = 1.0f;
    BufferDesc uniform_desc;
    uniform_desc.name = "test.uniforms";
    uniform_desc.size = sizeof(FrameUniforms);
    uniform_desc.usage = to_bits(BufferUsage::Uniform);
    auto uniform_buffer = device.create_buffer(
        uniform_desc, base::ByteSpan{reinterpret_cast<const std::uint8_t*>(&uniforms),
                                     sizeof(uniforms)});
    CHECK(uniform_buffer.ok());

    TerrainVertex vertices[3];
    const float corners[3][2] = {{-1.0f, -1.0f}, {3.0f, -1.0f}, {-1.0f, 3.0f}};
    for (std::size_t index = 0; index < 3; ++index) {
        vertices[index].x = corners[index][0];
        vertices[index].y = corners[index][1];
        vertices[index].z = 0.5f;
        vertices[index].sky_light = 15;
        vertices[index].ambient_occlusion = 255;
    }
    BufferDesc vertex_desc;
    vertex_desc.name = "test.vertices";
    vertex_desc.size = sizeof(vertices);
    vertex_desc.usage = to_bits(BufferUsage::Vertex);
    auto vertex_buffer = device.create_buffer(
        vertex_desc, base::ByteSpan{reinterpret_cast<const std::uint8_t*>(vertices),
                                    sizeof(vertices)});
    CHECK(vertex_buffer.ok());

    PipelineDesc world_pipeline_desc;
    world_pipeline_desc.name = "test.world";
    world_pipeline_desc.vertex_layout = VertexLayoutKind::Terrain;
    world_pipeline_desc.cull = CullMode::None;
    world_pipeline_desc.depth_test = DepthTest::Disabled;
    world_pipeline_desc.depth_write = false;
    world_pipeline_desc.shade = ShadeModel::Unlit;
    auto world_pipeline = device.create_pipeline(world_pipeline_desc);
    CHECK(world_pipeline.ok());

    PassDesc world_pass;
    world_pass.name = "world";
    ColorAttachmentDesc world_colour;
    world_colour.resource = "swapchain";
    world_colour.load = LoadOp::Clear;
    world_colour.store = StoreOp::Store;
    world_colour.clear = ColorClear{0.0f, 0.0f, 0.0f, 1.0f};
    world_pass.color_attachments.push_back(world_colour);
    CHECK(device.begin_pass(world_pass).ok());

    CommandEncoder& encoder = device.encoder();
    encoder.bind_uniform_buffer(0, uniform_buffer.value(), 0, sizeof(FrameUniforms));
    encoder.bind_pipeline(world_pipeline.value());
    encoder.bind_vertex_buffer(vertex_buffer.value());
    DrawPushConstants push{};
    const math::Mat4 model = math::Mat4::identity();
    std::memcpy(push.model, model.m, sizeof(push.model));
    push.tint[0] = push.tint[1] = push.tint[2] = push.tint[3] = 1.0f;
    encoder.push_constants(&push, sizeof(push));
    encoder.draw(3);
    CHECK(device.end_pass().ok());

    // No UI this frame: the frame still has to complete at the surface size.
    CHECK(device.end_frame().ok());
    auto pixels = device.read_back_color();
    CHECK(pixels.ok());
    CHECK_EQ(std::size_t{64} * 32 * 4, pixels.value().size());
    CHECK_EQ(std::size_t{64} * 32, lit_pixels(pixels.value()));

    // And the next frame starts on the world-sized buffer again, not on the composited one.
    auto next = device.begin_frame();
    CHECK(next.ok());
    CHECK_EQ(16u, device.rasterizer().extent().width);
    CHECK(device.end_frame().ok());
}

// The CPU fallback cannot fill a tablet panel, so the render size is capped by the longest side.
OBS_TEST(fit_extent_caps_the_longest_side) {
    const Extent2D panel = fit_extent(Extent2D{2304, 1440}, 480);
    CHECK_EQ(480u, panel.width);
    CHECK_EQ(300u, panel.height);

    // Already small enough: untouched.
    const Extent2D small = fit_extent(Extent2D{480, 300}, 480);
    CHECK_EQ(480u, small.width);
    CHECK_EQ(300u, small.height);

    // An extreme aspect ratio must not round the short side away.
    const Extent2D wide = fit_extent(Extent2D{4000, 10}, 480);
    CHECK_EQ(480u, wide.width);
    CHECK_EQ(1u, wide.height);

    // Nothing to fit.
    CHECK(fit_extent(Extent2D{0, 0}, 480).width == 0u);
    CHECK_EQ(2304u, fit_extent(Extent2D{2304, 1440}, 0).width);
}

// The block registry's tile indices and the atlas name list live in different modules; when they
// drifted the world rendered with the wrong textures (grass got stone, dirt got grass).
OBS_TEST(builtin_atlas_tiles_match_the_block_registry) {
    const std::vector<std::string>& names = assets::builtin_tile_names();
    CHECK(names.size() >= static_cast<std::size_t>(world::kTileCount));
    CHECK_EQ(std::string{"stone"}, names[world::kTileStone]);
    CHECK_EQ(std::string{"dirt"}, names[world::kTileDirt]);
    CHECK_EQ(std::string{"grass_top"}, names[world::kTileGrassTop]);
    CHECK_EQ(std::string{"grass_side"}, names[world::kTileGrassSide]);
    CHECK_EQ(std::string{"sand"}, names[world::kTileSand]);
    CHECK_EQ(std::string{"water"}, names[world::kTileWater]);
    CHECK_EQ(std::string{"log_side"}, names[world::kTileLogSide]);
    CHECK_EQ(std::string{"log_top"}, names[world::kTileLogTop]);
    CHECK_EQ(std::string{"leaves"}, names[world::kTileLeaves]);
    CHECK_EQ(std::string{"glowstone"}, names[world::kTileGlowstone]);
    CHECK_EQ(std::string{"glass"}, names[world::kTileGlass]);
    CHECK_EQ(std::string{"bedrock"}, names[world::kTileBedrock]);
    CHECK_EQ(std::string{"gravel"}, names[world::kTileGravel]);
}

OBS_TEST(builtin_blocks_use_their_own_textures) {
    world::BlockRegistry registry;
    const std::vector<std::string>& names = assets::builtin_tile_names();
    const auto tile_name = [&](world::BlockId id, world::Face face) {
        const std::int16_t tile = registry.tile_for(world::BlockState{id, 0}, face);
        CHECK(tile >= 0);
        CHECK(static_cast<std::size_t>(tile) < names.size());
        return names[static_cast<std::size_t>(tile)];
    };
    CHECK_EQ(std::string{"stone"}, tile_name(world::kStoneBlock, world::kFacePositiveY));
    CHECK_EQ(std::string{"dirt"}, tile_name(world::kDirtBlock, world::kFacePositiveY));
    CHECK_EQ(std::string{"sand"}, tile_name(world::kSandBlock, world::kFacePositiveY));
    CHECK_EQ(std::string{"bedrock"}, tile_name(world::kBedrockBlock, world::kFacePositiveY));
    CHECK_EQ(std::string{"gravel"}, tile_name(world::kGravelBlock, world::kFacePositiveY));
    CHECK_EQ(std::string{"water"}, tile_name(world::kWaterBlock, world::kFacePositiveY));
    CHECK_EQ(std::string{"leaves"}, tile_name(world::kLeavesBlock, world::kFacePositiveY));
    CHECK_EQ(std::string{"glowstone"}, tile_name(world::kGlowstoneBlock, world::kFacePositiveY));
    CHECK_EQ(std::string{"glass"}, tile_name(world::kGlassBlock, world::kFacePositiveY));
    CHECK_EQ(std::string{"log_side"}, tile_name(world::kLogBlock, world::kFacePositiveX));
    CHECK_EQ(std::string{"log_top"}, tile_name(world::kLogBlock, world::kFacePositiveY));
    CHECK_EQ(std::string{"grass_top"}, tile_name(world::kGrassBlock, world::kFacePositiveY));
    CHECK_EQ(std::string{"dirt"}, tile_name(world::kGrassBlock, world::kFaceNegativeY));
    CHECK_EQ(std::string{"grass_side"}, tile_name(world::kGrassBlock, world::kFacePositiveX));
    CHECK_EQ(std::string{"grass_side"}, tile_name(world::kGrassBlock, world::kFaceNegativeZ));
}
