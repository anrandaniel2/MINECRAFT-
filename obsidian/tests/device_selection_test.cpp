// Device selection policy tests; uses synthetic device descriptions only.
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include "render/device_selection.h"

namespace {

using obsidian::render::DeviceInfo;
using obsidian::render::GpuClass;
using obsidian::render::kRequiredApiVersion;
using obsidian::render::QueueFamilyInfo;

int failures = 0;

void check(bool condition, const char* what) {
    if (!condition) {
        std::fprintf(stderr, "FAILED: %s\n", what);
        ++failures;
    }
}

DeviceInfo make_device(std::string name, GpuClass gpu_class, bool present_on_graphics = true) {
    DeviceInfo device;
    device.name = std::move(name);
    device.gpu_class = gpu_class;
    device.api_version = kRequiredApiVersion;
    device.supports_timeline_semaphores = true;
    device.queue_families = {
        QueueFamilyInfo{.index = 0, .queue_count = 4, .graphics = true, .compute = true,
                        .transfer = true, .present = present_on_graphics},
    };
    return device;
}

void rejects_old_api_version() {
    auto device = make_device("old", GpuClass::Discrete);
    device.api_version = (1u << 22) | (0u << 12);  // Vulkan 1.0
    check(!obsidian::render::is_usable(device), "Vulkan 1.0 device is unusable");
}

void requires_timeline_semaphores() {
    auto device = make_device("no-timeline", GpuClass::Discrete);
    device.supports_timeline_semaphores = false;
    check(!obsidian::render::is_usable(device), "device without timeline semaphores is unusable");
}

void requires_graphics_queue() {
    auto device = make_device("compute-only", GpuClass::Discrete);
    device.queue_families[0].graphics = false;
    check(!obsidian::render::is_usable(device), "device without graphics queue is unusable");
}

void prefers_integrated_over_discrete() {
    const std::vector<DeviceInfo> devices = {
        make_device("discrete", GpuClass::Discrete),
        make_device("mobile", GpuClass::Integrated),
    };
    const auto choice = obsidian::render::select_device(devices);
    check(choice.has_value(), "a device is chosen");
    check(choice && choice->device_index == 1, "integrated GPU is preferred");
}

void skips_software_devices() {
    const std::vector<DeviceInfo> devices = {make_device("llvmpipe", GpuClass::Cpu)};
    const auto choice = obsidian::render::select_device(devices);
    check(choice.has_value(), "software device is still usable when it is the only one");
}

void selects_separate_present_family() {
    auto device = make_device("split", GpuClass::Integrated, false);
    device.queue_families.push_back(QueueFamilyInfo{.index = 1, .queue_count = 1, .present = true});
    const auto choice = obsidian::render::select_device({device});
    check(choice.has_value(), "device with separate present family is chosen");
    check(choice && choice->separate_present_family, "separate present family is reported");
    check(choice && choice->present_family == 1, "present family is the one that can present");
}

void returns_nothing_without_usable_device() {
    auto device = make_device("no-present", GpuClass::Integrated, false);
    const auto choice = obsidian::render::select_device({device});
    check(!choice.has_value(), "no device chosen when none can present");
}

}  // namespace

int main() {
    rejects_old_api_version();
    requires_timeline_semaphores();
    requires_graphics_queue();
    prefers_integrated_over_discrete();
    skips_software_devices();
    selects_separate_present_family();
    returns_nothing_without_usable_device();
    if (failures != 0) {
        std::fprintf(stderr, "%d check(s) failed\n", failures);
        return EXIT_FAILURE;
    }
    std::puts("device_selection_test: all checks passed");
    return EXIT_SUCCESS;
}
