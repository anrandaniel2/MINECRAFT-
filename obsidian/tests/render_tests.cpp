#include "tests.hpp"

#include "obsidian/render/pipeline.hpp"
#include "obsidian/render/vulkan.hpp"

namespace obsidian::tests {

void run_render_tests() {
  OBSIDIAN_CHECK(sizeof(obsidian::render::Vertex) == 40);
  obsidian::render::VulkanApi api;
  std::string error;
  // Loading is deliberately best-effort in the unit binary. The dedicated smoke
  // test reports a named skip when no Vulkan ICD is installed.
  const bool loaded = api.load(error);
  OBSIDIAN_CHECK(loaded || !error.empty());
  api.unload();
}

}  // namespace obsidian::tests
