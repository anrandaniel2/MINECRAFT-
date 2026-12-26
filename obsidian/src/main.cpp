#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

#include "obsidian/bridge/client.hpp"
#include "obsidian/core/math.hpp"
#include "obsidian/core/mesh.hpp"
#include "obsidian/render/pipeline.hpp"

namespace {

struct Options {
  bool headless = false;
  bool status = false;
  bool help = false;
  std::filesystem::path socket_directory;
  std::filesystem::path shader_directory = OBSIDIAN_DEFAULT_SHADER_DIR;
  std::filesystem::path output;
  std::uint32_t width = 640;
  std::uint32_t height = 360;
  std::uint32_t frames = 1;
};

void usage() {
  std::cout << "Obsidian native renderer (controlled migration build)\n"
            << "  --headless --shader-dir DIR [--width N] [--height N] [--frames N] [--output frame.ppm]\n"
            << "  --status --socket-dir DIR\n"
            << "Windowed presentation is not available in this migration slice.\n";
}

bool positive(const std::string& text, std::uint32_t& value) {
  try {
    std::size_t used = 0;
    const auto parsed = std::stoul(text, &used);
    if (used != text.size() || parsed == 0 || parsed > 16384) return false;
    value = static_cast<std::uint32_t>(parsed);
    return true;
  } catch (...) { return false; }
}

bool parse(int argc, char** argv, Options& options) {
  for (int i = 1; i < argc; ++i) {
    const std::string argument = argv[i];
    auto next = [&](std::string& value) {
      if (i + 1 >= argc) return false;
      value = argv[++i];
      return true;
    };
    if (argument == "--help" || argument == "-h") options.help = true;
    else if (argument == "--headless") options.headless = true;
    else if (argument == "--status") options.status = true;
    else if (argument == "--socket-dir") { std::string value; if (!next(value)) return false; options.socket_directory = value; }
    else if (argument == "--shader-dir") { std::string value; if (!next(value)) return false; options.shader_directory = value; }
    else if (argument == "--output") { std::string value; if (!next(value)) return false; options.output = value; }
    else if (argument == "--width") { std::string value; if (!next(value) || !positive(value, options.width)) return false; }
    else if (argument == "--height") { std::string value; if (!next(value) || !positive(value, options.height)) return false; }
    else if (argument == "--frames") { std::string value; if (!next(value) || !positive(value, options.frames)) return false; }
    else return false;
  }
  return true;
}

obsidian::render::SceneSubmission cube_scene() {
  using namespace obsidian::core;
  Chunk chunk;
  chunk.at(0, 0, 0) = make_block(Block::stone);
  NeighbourChunks neighbours{};
  const auto mesh = mesh_chunk(chunk, neighbours, {0, 0, 0});
  obsidian::render::SceneSubmission scene;
  for (const auto& layer : mesh.layers) {
    const auto first = static_cast<std::uint32_t>(scene.vertices.size());
    for (const auto& source : layer.vertices) {
      obsidian::render::Vertex vertex{};
      vertex.position[0] = source.position.x;
      vertex.position[1] = source.position.y;
      vertex.position[2] = source.position.z;
      vertex.normal[0] = source.normal.x;
      vertex.normal[1] = source.normal.y;
      vertex.normal[2] = source.normal.z;
      vertex.uv[0] = source.uv.x;
      vertex.uv[1] = source.uv.y;
      vertex.material = source.material;
      const auto channel = [&](std::uint32_t shift) {
        const auto value = static_cast<std::uint8_t>((source.color >> shift) & 0xffU);
        return static_cast<std::uint8_t>(value * source.light);
      };
      vertex.color = static_cast<std::uint32_t>(channel(0)) |
                     (static_cast<std::uint32_t>(channel(8)) << 8) |
                     (static_cast<std::uint32_t>(channel(16)) << 16) |
                     (source.color & 0xff000000U);
      scene.vertices.push_back(vertex);
    }
    for (const auto index : layer.indices) scene.indices.push_back(first + index);
  }
  return scene;
}

bool write_ppm(const std::filesystem::path& path, const std::vector<std::uint8_t>& rgba,
               std::uint32_t width, std::uint32_t height) {
  std::ofstream output(path, std::ios::binary);
  if (!output) return false;
  output << "P6\n" << width << ' ' << height << "\n255\n";
  for (std::uint32_t y = 0; y < height; ++y) {
    const auto source_row = height - 1 - y;
    for (std::uint32_t x = 0; x < width; ++x) {
      const auto offset = (static_cast<std::size_t>(source_row) * width + x) * 4;
      output.put(static_cast<char>(rgba[offset]));
      output.put(static_cast<char>(rgba[offset + 1]));
      output.put(static_cast<char>(rgba[offset + 2]));
    }
  }
  return static_cast<bool>(output);
}

int render_headless(const Options& options) {
  using namespace obsidian;
  render::VulkanRenderer renderer;
  render::GpuConfiguration configuration;
  configuration.headless = true;
  configuration.capture = true;
  configuration.extent = {options.width, options.height, 1.0f};
  configuration.shader_directory = options.shader_directory;
  std::string error;
  if (!renderer.initialize(configuration, error)) {
    std::cerr << "OBSIDIAN renderer initialization failed: " << error << '\n';
    return 1;
  }
  const auto scene = cube_scene();
  const auto view = core::look_at({3.0f, 2.0f, 4.0f}, {0.5f, 0.5f, 0.5f});
  const auto projection = core::perspective(core::radians(70.0f),
      static_cast<float>(options.width) / options.height, core::kNearPlane, 1024.0f);
  const auto matrix = projection * view;
  for (std::uint32_t frame = 0; frame < options.frames; ++frame) {
    if (!renderer.render(scene, matrix.m, error)) {
      std::cerr << "OBSIDIAN frame " << frame << " failed: " << error << '\n';
      return 1;
    }
  }
  std::vector<std::uint8_t> pixels;
  if (!renderer.readback_rgba(pixels, error)) {
    std::cerr << "OBSIDIAN readback failed: " << error << '\n';
    return 1;
  }
  if (!options.output.empty() && !write_ppm(options.output, pixels, options.width, options.height)) {
    std::cerr << "could not write " << options.output << '\n';
    return 1;
  }
  std::cout << "adapter=" << renderer.adapter_name() << " frames=" << options.frames
            << " rgba_bytes=" << pixels.size() << '\n';
  if (!options.output.empty()) std::cout << "output=" << options.output << '\n';
  return 0;
}

}  // namespace

int main(int argc, char** argv) {
  Options options;
  if (!parse(argc, argv, options)) {
    usage();
    return 2;
  }
  if (options.help) { usage(); return 0; }
  if (options.status) {
    if (options.socket_directory.empty()) {
      std::cerr << "--status requires --socket-dir\n";
      return 2;
    }
    try {
      const auto result = obsidian::bridge::ControlClient(options.socket_directory).status();
      std::cout << result.dump(2) << '\n';
      return 0;
    } catch (const std::exception& error) {
      std::cerr << "Go core status request failed: " << error.what() << '\n';
      return 1;
    }
  }
  if (!options.headless) {
    std::cerr << "Windowed presentation is not implemented; use --headless or --status.\n";
    usage();
    return 2;
  }
  return render_headless(options);
}
