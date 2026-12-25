#include "render/device_selection.h"

namespace obsidian::render {
namespace {

// The present family is the graphics family when it can present; otherwise the
// first family that can. Returns nullopt when no family can present.
std::optional<std::uint32_t> present_family_for(const DeviceInfo& device, std::uint32_t graphics) {
    for (const auto& family : device.queue_families) {
        if (family.index == graphics && family.present) {
            return graphics;
        }
    }
    for (const auto& family : device.queue_families) {
        if (family.present && family.queue_count > 0) {
            return family.index;
        }
    }
    return std::nullopt;
}

std::optional<std::uint32_t> graphics_family(const DeviceInfo& device) {
    for (const auto& family : device.queue_families) {
        if (family.graphics && family.queue_count > 0) {
            return family.index;
        }
    }
    return std::nullopt;
}

int rank(GpuClass gpu) noexcept {
    switch (gpu) {
        case GpuClass::Integrated:
            return 3;
        case GpuClass::Discrete:
            return 2;
        case GpuClass::Other:
            return 1;
        case GpuClass::Virtual:
        case GpuClass::Cpu:
            return 0;
    }
    return 0;
}

}  // namespace

bool is_usable(const DeviceInfo& device) noexcept {
    if (device.api_version < kRequiredApiVersion) {
        return false;
    }
    if (!device.supports_timeline_semaphores) {
        return false;
    }
    const auto graphics = graphics_family(device);
    return graphics && present_family_for(device, *graphics);
}

std::optional<DeviceChoice> select_device(const std::vector<DeviceInfo>& devices) {
    std::optional<DeviceChoice> best;
    int best_rank = -1;
    for (std::size_t i = 0; i < devices.size(); ++i) {
        const auto& device = devices[i];
        if (!is_usable(device)) {
            continue;
        }
        const auto graphics = *graphics_family(device);
        const auto present = *present_family_for(device, graphics);
        const int score = rank(device.gpu_class);
        if (score <= best_rank) {
            continue;
        }
        best_rank = score;
        best = DeviceChoice{
            .device_index = i,
            .graphics_family = graphics,
            .present_family = present,
            .separate_present_family = present != graphics,
        };
    }
    return best;
}

}  // namespace obsidian::render
