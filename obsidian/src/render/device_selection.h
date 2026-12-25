// Pure GPU device and queue selection, independent of the Vulkan loader.
//
// The Vulkan probe reads the driver's properties into these plain structs and
// asks this module for a decision, so the policy is unit-testable on any host.
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace obsidian::render {

enum class GpuClass {
    Integrated,  // Mobile and integrated GPUs, including tile-based designs.
    Discrete,
    Virtual,
    Cpu,
    Other,
};

struct QueueFamilyInfo {
    std::uint32_t index = 0;
    std::uint32_t queue_count = 0;
    bool graphics = false;
    bool compute = false;
    bool transfer = false;
    bool present = false;  // Filled in after querying surface support.
};

struct DeviceInfo {
    std::string name;
    GpuClass gpu_class = GpuClass::Other;
    std::uint32_t api_version = 0;
    std::vector<QueueFamilyInfo> queue_families;
    // Vulkan 1.1 is the baseline the renderer assumes; see docs/ for the rationale.
    bool supports_timeline_semaphores = false;
    bool supports_synchronization2 = false;
    bool supports_dynamic_rendering = false;
};

struct DeviceChoice {
    std::size_t device_index = 0;
    std::uint32_t graphics_family = 0;
    std::uint32_t present_family = 0;
    bool separate_present_family = false;
};

// Minimum Vulkan API version the renderer requires (1.1 encoded as Vulkan's packed version).
inline constexpr std::uint32_t kRequiredApiVersion = (1u << 22) | (1u << 12);

// True when the device meets every hard requirement: API version, graphics queue,
// present support on the chosen family and timeline semaphores.
[[nodiscard]] bool is_usable(const DeviceInfo& device) noexcept;

// Chooses a device, preferring a usable integrated GPU when both exist, because
// the mobile target is the primary design point. Returns nullopt when none fits.
[[nodiscard]] std::optional<DeviceChoice> select_device(const std::vector<DeviceInfo>& devices);

}  // namespace obsidian::render
