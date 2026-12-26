#include "tests.hpp"

#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <vector>

#include "obsidian/core/assets.hpp"
#include "obsidian/core/audio.hpp"
#include "obsidian/core/input.hpp"
#include "obsidian/core/math.hpp"
#include "obsidian/core/mesh.hpp"
#include "obsidian/core/physics.hpp"
#include "obsidian/core/ui.hpp"
#include "obsidian/core/world.hpp"

namespace obsidian::tests {
namespace {
using namespace obsidian::core;

class FloorWorld final : public CollisionWorld {
 public:
  bool solid(int, int y, int) const override { return y < 0; }
  bool liquid(int, int, int) const override { return false; }
};

class CountingSink final : public AudioSink {
 public:
  bool write(const float*, std::size_t, std::uint16_t, std::uint32_t) override {
    ++writes;
    return true;
  }
  std::size_t writes = 0;
};

std::vector<std::uint8_t> pcm16_wav() {
  const std::array<std::uint8_t, 44> header{
      'R','I','F','F', 40, 0, 0, 0, 'W','A','V','E',
      'f','m','t',' ', 16,0,0,0, 1,0, 1,0, 0x40,0x1f,0,0,
      0x80,0x3e,0,0, 2,0, 16,0, 'd','a','t','a', 4,0,0,0};
  const std::array<std::uint8_t, 4> data{0x00, 0x80, 0x00, 0x00}; // -32768, 0
  std::vector<std::uint8_t> bytes;
  bytes.reserve(header.size() + data.size());
  for (const auto byte : header) bytes.push_back(byte);
  for (const auto byte : data) bytes.push_back(byte);
  return bytes;
}

void test_math_and_world() {
  const Mat4 t = translation({2.0f, 3.0f, 4.0f});
  const Vec3 p = transform_point(t, {1.0f, 1.0f, 1.0f});
  OBSIDIAN_CHECK_NEAR(p.x, 3.0f, 1.0e-6f);
  OBSIDIAN_CHECK_NEAR(p.y, 4.0f, 1.0e-6f);
  OBSIDIAN_CHECK_NEAR(p.z, 5.0f, 1.0e-6f);
  const Mat4 projection = perspective(radians(70.0f), 16.0f / 9.0f, 0.1f, 100.0f);
  const auto planes = frustum_planes(projection);
  OBSIDIAN_CHECK(aabb_visible({{-1.0f, -1.0f, -2.0f}, {1.0f, 1.0f, -1.0f}}, planes));
  OBSIDIAN_CHECK(!aabb_visible({{-0.001f, -0.001f, -0.091f}, {0.001f, 0.001f, -0.089f}}, planes));

  World world;
  OBSIDIAN_CHECK(world.set_block(-1, -1, -1, make_block(Block::stone)));
  const auto block = world.get_block(-1, -1, -1);
  OBSIDIAN_CHECK(block.loaded && block.state.id == Block::stone);
  OBSIDIAN_CHECK(world.is_solid(-1, -1, -1));
  const auto snapshot = world.snapshot();
  OBSIDIAN_CHECK(snapshot.size() == 1);
  OBSIDIAN_CHECK(world.revision() > 0);
  const int extreme = std::numeric_limits<int>::max();
  OBSIDIAN_CHECK(world.set_block(extreme, std::numeric_limits<int>::min(), extreme,
                                 make_block(Block::stone)));
  const auto extreme_block = world.get_block(extreme, std::numeric_limits<int>::min(), extreme);
  OBSIDIAN_CHECK(extreme_block.loaded && extreme_block.state.id == Block::stone);
  const float nan = std::numeric_limits<float>::quiet_NaN();
  const float infinity = std::numeric_limits<float>::infinity();
  OBSIDIAN_CHECK(!world.get_block(Vec3{nan, 0.0f, 0.0f}).loaded);
  OBSIDIAN_CHECK(!world.get_block(Vec3{infinity, 0.0f, 0.0f}).loaded);
  OBSIDIAN_CHECK(!world.set_block(Vec3{1.0e30f, 0.0f, 0.0f}, make_block(Block::stone)));
  OBSIDIAN_CHECK(!world.set_block(Vec3{nan, 0.0f, 0.0f}, make_block(Block::stone)));
}

void test_mesh() {
  Chunk chunk;
  chunk.at(0, 0, 0) = make_block(Block::stone);
  NeighbourChunks neighbours{};
  const auto mesh = mesh_chunk(chunk, neighbours, {0, 0, 0}, 7);
  OBSIDIAN_CHECK(mesh.valid && mesh.revision == 7);
  OBSIDIAN_CHECK(mesh.layers[0].vertices.size() == 24);
  OBSIDIAN_CHECK(mesh.layers[0].indices.size() == 36);
  OBSIDIAN_CHECK(mesh.layers[1].empty() && mesh.layers[2].empty());
  OBSIDIAN_CHECK((mesh.bounds.min == Vec3{0.0f, 0.0f, 0.0f}));
  OBSIDIAN_CHECK((mesh.bounds.max == Vec3{1.0f, 1.0f, 1.0f}));

  Chunk two;
  two.at(0, 0, 0) = make_block(Block::stone);
  two.at(1, 0, 0) = make_block(Block::stone);
  const auto culled = mesh_chunk(two, neighbours, {0, 0, 0});
  bool has_internal_x_face = false;
  for (const auto& vertex : culled.layers[0].vertices) {
    if (vertex.position.x == 1.0f && std::abs(vertex.normal.x) == 1.0f) has_internal_x_face = true;
  }
  OBSIDIAN_CHECK(!has_internal_x_face);
  OBSIDIAN_CHECK((culled.bounds.max == Vec3{2.0f, 1.0f, 1.0f}));

  Chunk edge;
  edge.at(15, 0, 0) = make_block(Block::stone);
  Chunk positive_x;
  positive_x.at(0, 0, 0) = make_block(Block::stone);
  NeighbourChunks with_neighbour{};
  with_neighbour[1] = &positive_x;
  const auto boundary = mesh_chunk(edge, with_neighbour, {0, 0, 0});
  bool has_unculled_boundary_face = false;
  for (const auto& vertex : boundary.layers[0].vertices) {
    if (vertex.position.x == 16.0f && vertex.normal.x == 1.0f) has_unculled_boundary_face = true;
  }
  OBSIDIAN_CHECK(!has_unculled_boundary_face);
}

void test_assets_and_audio() {
  Image image;
  image.width = image.height = 2;
  image.channels = 4;
  image.rgba = {255,0,0,255, 0,255,0,255, 0,0,255,255, 255,255,255,255};
  TextureAtlas atlas(8, 8 * 8 * 4);
  AtlasRect rect;
  OBSIDIAN_CHECK(atlas.add(image, rect, 1));
  OBSIDIAN_CHECK_NEAR(rect.uv_min.x, 1.5f / 8.0f, 1.0e-6f);
  OBSIDIAN_CHECK_NEAR(rect.uv_max.y, 2.5f / 8.0f, 1.0e-6f);
  OBSIDIAN_CHECK(atlas.image().rgba[(1 * 8 + 1) * 4] == 255);
  TextureAtlas tiny(2, 2 * 2 * 4);
  OBSIDIAN_CHECK(!tiny.add(image, rect));
  OBSIDIAN_CHECK_THROWS(TextureAtlas(8, 8));

  const auto wav = pcm16_wav();
  const auto audio = decode_wav(wav);
  OBSIDIAN_CHECK(audio.valid());
  OBSIDIAN_CHECK(audio.sample_rate == 8000 && audio.channels == 1 && audio.samples.size() == 2);
  OBSIDIAN_CHECK_NEAR(audio.samples[0], -1.0f, 1.0e-6f);
  OBSIDIAN_CHECK_NEAR(audio.samples[1], 0.0f, 1.0e-6f);
  auto bad_rate = wav;
  bad_rate[24] = 0xe7; bad_rate[25] = 0x03; // 999 Hz
  OBSIDIAN_CHECK(!decode_wav(bad_rate).valid());
  auto bad_channels = wav;
  bad_channels[22] = 3;
  OBSIDIAN_CHECK(!decode_wav(bad_channels).valid());
  auto partial = wav;
  partial[40] = 5; // one byte beyond a complete mono frame
  partial.push_back(0x7f);
  const auto truncated_frame = decode_wav(partial);
  OBSIDIAN_CHECK(truncated_frame.valid() && truncated_frame.samples.size() == 2);
  auto sink = std::make_shared<CountingSink>();
  AudioEngine engine(sink);
  AudioBuffer buffer;
  buffer.sample_rate = 8000;
  buffer.channels = 1;
  buffer.samples = {0.0f};
  for (std::size_t i = 0; i < 16; ++i) OBSIDIAN_CHECK(engine.play(buffer));
  OBSIDIAN_CHECK(!engine.play(buffer) && engine.queued() == 16);
  engine.complete(16);
  OBSIDIAN_CHECK(engine.queued() == 0 && engine.play(buffer));
  engine.clear();
  OBSIDIAN_CHECK(sink->writes == 17);

  const auto root = std::filesystem::temp_directory_path() / "obsidian-core-test-assets";
  std::filesystem::create_directories(root);
  {
    std::ofstream output(root / "value.txt", std::ios::binary);
    output << "ok";
  }
  AssetManager assets(root);
  OBSIDIAN_CHECK(assets.read_text("value.txt") == "ok");
  OBSIDIAN_CHECK(assets.resolve("../secret").empty());
  std::filesystem::remove_all(root);
}

void test_input_ui_and_physics() {
  InputFrame input;
  input.begin_frame();
  input.key(Key::w, true);
  OBSIDIAN_CHECK(input.key_pressed(Key::w));
  input.begin_frame();
  OBSIDIAN_CHECK(!input.key_pressed(Key::w) && input.key_down(Key::w));
  input.touch(4, {10.0f, 20.0f}, true);
  OBSIDIAN_CHECK(input.touch_pointer(4) != nullptr && input.touch_pointer(4)->pressed);

  UiSceneBuilder builder({320, 180});
  builder.quad({0, 0}, {20, 10}, {0, 0}, {1, 1});
  builder.quad({20, 0}, {20, 10}, {0, 0}, {1, 1});
  const auto ui = builder.finish(3);
  OBSIDIAN_CHECK(ui.validate() == UiRenderError::none);
  OBSIDIAN_CHECK(ui.batches.size() == 1 && ui.indices.size() == 12);
  OBSIDIAN_CHECK(safe_scissor({320, 180}, {10, 20, 30, 40})->x == 10);
  OBSIDIAN_CHECK(!safe_scissor({20, 20}, {10, 0, 10, 0}));
  auto invalid = ui;
  invalid.indices[0] = 999;
  OBSIDIAN_CHECK(invalid.validate() == UiRenderError::vertex_index_out_of_bounds);
  auto filtered = ui;
  filtered.batches[0].filter_group = 7;
  filtered.batches[0].world_projection = 1;
  OBSIDIAN_CHECK(filtered.validate() == UiRenderError::unsupported_blend);
  auto filtered_depth = ui;
  filtered_depth.batches[0].filter_group = 7;
  filtered_depth.batches[0].depth_test = 2;
  OBSIDIAN_CHECK(filtered_depth.validate() == UiRenderError::unsupported_depth);
  auto isolated_filter_depth = ui;
  isolated_filter_depth.batches[0].filter_group = 7;
  isolated_filter_depth.batches[0].depth_test = 1;
  isolated_filter_depth.batches[0].depth_write = 1;
  isolated_filter_depth.batches[0].isolated_depth_scope = 1;
  OBSIDIAN_CHECK(isolated_filter_depth.validate() == UiRenderError::none);

  FloorWorld floor;
  PlayerState player;
  player.position = {0.5f, 0.01f, 0.5f};
  PhysicsController physics;
  MovementInput movement;
  const auto result = physics.tick(player, movement, floor);
  OBSIDIAN_CHECK(result.collided_y);
  OBSIDIAN_CHECK_NEAR(player.position.y, 0.0f, 1.0e-4f);
  OBSIDIAN_CHECK(player.on_ground);
}

}  // namespace

void run_core_tests() {
  test_math_and_world();
  test_mesh();
  test_assets_and_audio();
  test_input_ui_and_physics();
}

}  // namespace obsidian::tests
