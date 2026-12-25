#include "render/vulkan_probe.h"

#include <vulkan/vulkan.h>

namespace obsidian::render {
namespace {

const char* result_name(VkResult result) {
    switch (result) {
        case VK_ERROR_OUT_OF_HOST_MEMORY:
            return "VK_ERROR_OUT_OF_HOST_MEMORY";
        case VK_ERROR_OUT_OF_DEVICE_MEMORY:
            return "VK_ERROR_OUT_OF_DEVICE_MEMORY";
        case VK_ERROR_INITIALIZATION_FAILED:
            return "VK_ERROR_INITIALIZATION_FAILED";
        case VK_ERROR_INCOMPATIBLE_DRIVER:
            return "VK_ERROR_INCOMPATIBLE_DRIVER";
        case VK_ERROR_LAYER_NOT_PRESENT:
            return "VK_ERROR_LAYER_NOT_PRESENT";
        case VK_ERROR_EXTENSION_NOT_PRESENT:
            return "VK_ERROR_EXTENSION_NOT_PRESENT";
        default:
            return "VkResult error";
    }
}

GpuClass classify(VkPhysicalDeviceType type) {
    switch (type) {
        case VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU:
            return GpuClass::Integrated;
        case VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU:
            return GpuClass::Discrete;
        case VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU:
            return GpuClass::Virtual;
        case VK_PHYSICAL_DEVICE_TYPE_CPU:
            return GpuClass::Cpu;
        default:
            return GpuClass::Other;
    }
}

DeviceInfo describe_device(VkPhysicalDevice device) {
    VkPhysicalDeviceProperties properties{};
    vkGetPhysicalDeviceProperties(device, &properties);

    DeviceInfo info;
    info.name = properties.deviceName;
    info.gpu_class = classify(properties.deviceType);
    info.api_version = properties.apiVersion;

    std::uint32_t family_count = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(device, &family_count, nullptr);
    std::vector<VkQueueFamilyProperties> families(family_count);
    vkGetPhysicalDeviceQueueFamilyProperties(device, &family_count, families.data());
    for (std::uint32_t i = 0; i < family_count; ++i) {
        const auto& flags = families[i].queueFlags;
        info.queue_families.push_back(QueueFamilyInfo{
            .index = i,
            .queue_count = families[i].queueCount,
            .graphics = (flags & VK_QUEUE_GRAPHICS_BIT) != 0,
            .compute = (flags & VK_QUEUE_COMPUTE_BIT) != 0,
            .transfer = (flags & VK_QUEUE_TRANSFER_BIT) != 0,
            .present = (flags & VK_QUEUE_GRAPHICS_BIT) != 0,  // Headless approximation.
        });
    }

    // Feature structs exist only from Vulkan 1.2/1.3; a device below that version
    // reports them as unsupported and is rejected by the selection policy.
    VkPhysicalDeviceTimelineSemaphoreFeatures timeline{
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TIMELINE_SEMAPHORE_FEATURES};
    VkPhysicalDeviceSynchronization2Features sync2{
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SYNCHRONIZATION_2_FEATURES};
    VkPhysicalDeviceDynamicRenderingFeatures dynamic{
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DYNAMIC_RENDERING_FEATURES};
    timeline.pNext = &sync2;
    sync2.pNext = &dynamic;
    VkPhysicalDeviceFeatures2 features{.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2,
                                       .pNext = &timeline};
    vkGetPhysicalDeviceFeatures2(device, &features);
    info.supports_timeline_semaphores = timeline.timelineSemaphore == VK_TRUE;
    info.supports_synchronization2 = sync2.synchronization2 == VK_TRUE;
    info.supports_dynamic_rendering = dynamic.dynamicRendering == VK_TRUE;
    return info;
}

}  // namespace

ProbeResult probe_devices() {
    ProbeResult result;

    std::uint32_t loader_version = 0;
    if (vkEnumerateInstanceVersion(&loader_version) == VK_SUCCESS) {
        result.loader_api_version = loader_version;
    }

    const VkApplicationInfo app{
        .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO,
        .pApplicationName = "Obsidian",
        .applicationVersion = VK_MAKE_VERSION(0, 1, 0),
        .pEngineName = "Obsidian",
        .engineVersion = VK_MAKE_VERSION(0, 1, 0),
        .apiVersion = VK_API_VERSION_1_1,
    };
    const VkInstanceCreateInfo create{
        .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,
        .pApplicationInfo = &app,
    };
    VkInstance instance = VK_NULL_HANDLE;
    const VkResult created = vkCreateInstance(&create, nullptr, &instance);
    if (created == VK_ERROR_INCOMPATIBLE_DRIVER) {
        return result;
    }
    if (created != VK_SUCCESS) {
        result.error = result_name(created);
        return result;
    }
    result.driver_present = true;

    std::uint32_t count = 0;
    VkResult enumerated = vkEnumeratePhysicalDevices(instance, &count, nullptr);
    if (enumerated == VK_SUCCESS && count > 0) {
        std::vector<VkPhysicalDevice> handles(count);
        enumerated = vkEnumeratePhysicalDevices(instance, &count, handles.data());
        if (enumerated == VK_SUCCESS) {
            for (auto handle : handles) {
                result.devices.push_back(describe_device(handle));
            }
        }
    }
    if (enumerated != VK_SUCCESS) {
        result.error = result_name(enumerated);
    }

    vkDestroyInstance(instance, nullptr);
    result.choice = select_device(result.devices);
    return result;
}

}  // namespace obsidian::render
