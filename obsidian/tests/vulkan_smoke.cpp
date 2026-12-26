#include <array>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <string>
#include <vector>

#include "obsidian/render/pipeline.hpp"

int main(int argc, char** argv) {
  using namespace obsidian::render;
  const std::filesystem::path shaders = argc > 1 ? std::filesystem::path(argv[1]) :
      std::filesystem::path(OBSIDIAN_TEST_SHADER_DIR);
  if (!std::filesystem::exists(shader_source_path(shaders, "terrain.vert")) ||
      !std::filesystem::exists(shader_source_path(shaders, "terrain.frag"))) {
    std::cout << "SKIP: compiled terrain shaders are unavailable; set OBSIDIAN_GLSLANG_VALIDATOR\n";
    return 77;
  }
  VulkanApi api;
  std::string error;
  if (!api.load(error)) {
    std::cout << "SKIP: Vulkan loader is unavailable: " << error << '\n';
    return 77;
  }
  VkApplicationInfo application{};
  application.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
  application.pApplicationName = "Obsidian smoke test";
  application.apiVersion = VK_API_VERSION_1_1;
  VkInstanceCreateInfo instance_info{};
  instance_info.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
  instance_info.pApplicationInfo = &application;
  VkInstance instance = VK_NULL_HANDLE;
  const VkResult instance_result = api.create_instance(&instance_info, nullptr, &instance);
  if (instance_result == VK_ERROR_INCOMPATIBLE_DRIVER) {
    std::cout << "SKIP: no Vulkan ICD is registered\n";
    api.unload();
    return 77;
  }
  if (instance_result != VK_SUCCESS) {
    std::cerr << "Vulkan instance preflight failed: " << vulkan_result_string(instance_result) << '\n';
    api.unload();
    return 1;
  }
  const auto enumerate = api.instance<PFN_vkEnumeratePhysicalDevices>(instance, "vkEnumeratePhysicalDevices");
  const auto destroy = api.instance<PFN_vkDestroyInstance>(instance, "vkDestroyInstance");
  if (enumerate == nullptr || destroy == nullptr) {
    std::cerr << "Vulkan instance entry points are incomplete\n";
    if (destroy != nullptr) destroy(instance, nullptr);
    api.unload();
    return 1;
  }
  std::uint32_t device_count = 0;
  if (enumerate(instance, &device_count, nullptr) != VK_SUCCESS) {
    std::cerr << "Vulkan device enumeration failed\n";
    destroy(instance, nullptr);
    api.unload();
    return 1;
  }
  destroy(instance, nullptr);
  api.unload();
  if (device_count == 0) {
    std::cout << "SKIP: no Vulkan physical device is available\n";
    return 77;
  }

  VulkanRenderer renderer;
  GpuConfiguration configuration;
  configuration.headless = true;
  configuration.capture = true;
  configuration.use_software_adapter = true;
  configuration.extent = {64, 64, 1.0f};
  configuration.shader_directory = shaders;
  if (!renderer.initialize(configuration, error)) {
    std::cerr << "Vulkan initialization failed: " << error << '\n';
    return 1;
  }
  SceneSubmission scene;
  const std::array<std::uint32_t, 4> colors{0xffff0000U, 0xff00ff00U, 0xff0000ffU};
  const std::array<std::array<float, 3>, 3> positions{{
      {-0.8f, -0.8f, 0.0f}, {0.8f, -0.8f, 0.0f}, {0.0f, 0.8f, 0.0f}}};
  for (std::size_t i = 0; i < 3; ++i) {
    Vertex vertex{};
    vertex.position[0] = positions[i][0];
    vertex.position[1] = positions[i][1];
    vertex.position[2] = positions[i][2];
    vertex.normal[2] = 1.0f;
    vertex.color = colors[i];
    scene.vertices.push_back(vertex);
  }
  scene.indices = {0, 1, 2};
  const auto identity = [] {
    std::array<float, 16> result{};
    result[0] = result[5] = result[10] = result[15] = 1.0f;
    return result;
  }();
  if (!renderer.render(scene, identity, error)) {
    std::cerr << "Vulkan render failed: " << error << '\n';
    return 1;
  }
  std::vector<std::uint8_t> pixels;
  if (!renderer.readback_rgba(pixels, error)) {
    std::cerr << "Vulkan readback failed: " << error << '\n';
    return 1;
  }
  if (pixels.size() != 64 * 64 * 4) {
    std::cerr << "unexpected readback size\n";
    return 1;
  }
  const auto changed_pixels = [](const std::vector<std::uint8_t>& rgba) {
    std::size_t changed = 0;
    for (std::size_t i = 0; i < rgba.size(); i += 4) {
      if (rgba[i] > 20 || rgba[i + 1] > 20 || rgba[i + 2] > 40) ++changed;
    }
    return changed;
  };
  const std::size_t changed = changed_pixels(pixels);
  std::cout << "adapter=" << renderer.adapter_name() << " changed_pixels=" << changed << '\n';
  if (changed < 100) {
    std::cerr << "the triangle did not produce the expected rasterized pixels\n";
    return 1;
  }

  // A second pass exercises the transfer-src -> color-attachment layout cycle and
  // reuse of the vertex/index allocations.
  if (!renderer.render(scene, identity, error)) {
    std::cerr << "Vulkan repeated render failed: " << error << '\n';
    return 1;
  }
  std::vector<std::uint8_t> repeated;
  if (!renderer.readback_rgba(repeated, error) || repeated != pixels) {
    std::cerr << "Vulkan repeated readback differs or failed: " << error << '\n';
    return 1;
  }

  RenderExtent resized{32, 32, 1.0f};
  if (!renderer.resize(resized, error) || !renderer.render(scene, identity, error)) {
    std::cerr << "Vulkan resize/render failed: " << error << '\n';
    return 1;
  }
  std::vector<std::uint8_t> resized_pixels;
  if (!renderer.readback_rgba(resized_pixels, error) || resized_pixels.size() != 32 * 32 * 4) {
    std::cerr << "Vulkan resized readback failed: " << error << '\n';
    return 1;
  }
  const std::size_t resized_changed = changed_pixels(resized_pixels);
  std::cout << "resized_changed_pixels=" << resized_changed << '\n';
  if (resized_changed < 25) {
    std::cerr << "the resized triangle did not produce the expected pixels\n";
    return 1;
  }
  renderer.shutdown();
  return 0;
}
