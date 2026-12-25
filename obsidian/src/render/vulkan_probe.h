// Headless Vulkan capability probe.
//
// Creates a Vulkan 1.1 instance, reads each physical device's properties,
// queue families and feature flags into DeviceInfo, and asks device_selection
// for a choice. The probe does not create a logical device or a surface; the
// present flag is therefore a headless approximation (see probe_devices).
#pragma once

#include <optional>
#include <string>
#include <vector>

#include "render/device_selection.h"

namespace obsidian::render {

struct ProbeResult {
    // Vulkan instance version reported by the loader, or 0 when the loader is too old.
    std::uint32_t loader_api_version = 0;
    std::vector<DeviceInfo> devices;
    std::optional<DeviceChoice> choice;
    // False when the loader found no installed driver (VK_ERROR_INCOMPATIBLE_DRIVER).
    // That is an environment fact, not a failure: the device list is then empty.
    bool driver_present = false;
    // Set when the instance could not be created for another reason, with the VkResult name.
    std::string error;
};

// Probes the installed Vulkan loader and its drivers. Never throws; failures are
// reported in ProbeResult::error.
//
// Headless note: without a surface, `present` is reported as true for every
// graphics family. A windowed client must re-query present support against its
// surface before creating a logical device.
[[nodiscard]] ProbeResult probe_devices();

}  // namespace obsidian::render
