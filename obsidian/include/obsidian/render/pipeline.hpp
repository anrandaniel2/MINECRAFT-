#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

#include "obsidian/render/vulkan.hpp"

namespace obsidian::render {

struct RenderExtent {
  std::uint32_t width = 1280;
  std::uint32_t height = 720;
  float dpi_scale = 1.0f;
};

struct Vertex {
  float position[3];
  float normal[3];
  float uv[2];
  std::uint32_t color;
  std::uint32_t material;
};
static_assert(sizeof(Vertex) == 40, "Vertex must match the native shader layout");

struct DrawCommand {
  std::uint32_t first_index = 0;
  std::uint32_t index_count = 0;
  std::uint32_t first_instance = 0;
  std::uint32_t instance_count = 1;
  std::uint32_t material = 0;
};

struct SceneSubmission {
  std::vector<Vertex> vertices;
  std::vector<std::uint32_t> indices;
  std::vector<DrawCommand> draws;
};

struct GpuConfiguration {
  bool headless = true;
  bool validate = false;
  bool use_software_adapter = false;
  bool capture = false;
  std::uint32_t frames_in_flight = 2;
  RenderExtent extent{};
  std::filesystem::path shader_directory;
};

class VulkanRenderer {
 public:
  VulkanRenderer();
  ~VulkanRenderer();
  VulkanRenderer(const VulkanRenderer&) = delete;
  VulkanRenderer& operator=(const VulkanRenderer&) = delete;

  bool initialize(const GpuConfiguration& configuration, std::string& error);
  // Android native-window presentation: call this before initialize with an
  // ANativeWindow pointer. The renderer then creates the Vulkan surface and
  // swapchain during initialization. Desktop windowed presentation remains
  // intentionally unsupported.
  bool create_surface(void* native_window, std::string& error);
  bool resize(RenderExtent extent, std::string& error);
  bool render(const SceneSubmission& scene, const std::array<float, 16>& view_projection,
              std::string& error);
  bool wait_idle(std::string& error);
  void shutdown();

  // Offscreen smoke-test output, tightly packed RGBA8 rows. This is not a
  // presentation surface and is only available for headless render targets.
  bool readback_rgba(std::vector<std::uint8_t>& pixels, std::string& error);
  RenderExtent extent() const { return extent_; }
  std::string adapter_name() const;

 private:
  struct Impl;
  Impl* impl_ = nullptr; // pImpl keeps public headers independent of platform window types.
  RenderExtent extent_{};
};

std::string shader_source_path(const std::filesystem::path& shader_directory, const char* name);
bool validate_spirv(const std::vector<std::uint8_t>& bytes, std::string& error);
std::vector<std::uint8_t> read_file(const std::filesystem::path& path);

}  // namespace obsidian::render
