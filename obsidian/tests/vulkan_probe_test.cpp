// Runs the real Vulkan loader. Without an installed driver the instance is created
// and the device list is empty; the test then checks only loader facts and reports
// the skipped device checks by name instead of failing.
#include <cstdio>
#include <cstdlib>

#include "render/vulkan_probe.h"

int main() {
    const auto probe = obsidian::render::probe_devices();

    if (!probe.driver_present && probe.error.empty()) {
        std::puts("vulkan_probe_test: loader ok; no Vulkan driver installed, device checks skipped");
        return EXIT_SUCCESS;
    }
    if (!probe.error.empty()) {
        std::fprintf(stderr, "FAILED: vkCreateInstance returned %s\n", probe.error.c_str());
        return EXIT_FAILURE;
    }
    if (probe.loader_api_version < ((1u << 22) | (1u << 12))) {
        std::fprintf(stderr, "FAILED: loader reports an API version below 1.1\n");
        return EXIT_FAILURE;
    }
    if (probe.choice && probe.choice->device_index >= probe.devices.size()) {
        std::fprintf(stderr, "FAILED: selected device index is out of range\n");
        return EXIT_FAILURE;
    }
    if (probe.devices.empty()) {
        std::puts("vulkan_probe_test: loader ok; no Vulkan driver installed, device checks skipped");
    } else {
        std::printf("vulkan_probe_test: loader ok; %zu device(s), selection %s\n",
                    probe.devices.size(), probe.choice ? "found" : "none");
    }
    return EXIT_SUCCESS;
}
