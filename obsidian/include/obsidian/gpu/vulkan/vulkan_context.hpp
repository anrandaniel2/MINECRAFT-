// Shared Vulkan objects and the platform surface description.
//
// One `Context` per process. Everything below (allocator, swapchain, pipelines, descriptor sets,
// command buffers) borrows it, which keeps the API table and the device handle in a single place
// instead of being threaded through every call.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include <vulkan/vulkan.h>

#include "obsidian/base/result.hpp"
#include "obsidian/gpu/types.hpp"
#include "obsidian/gpu/vulkan/loader.hpp"

namespace obsidian::gpu::vulkan {

// How the client presents. Headless mode renders into an offscreen image: it is what the
// screenshot and golden tools use on build machines, and what a device without a surface (for
// example during Android activity recreation) falls back to instead of failing.
struct SurfaceInfo {
    enum class Kind : std::uint8_t { Headless, AndroidNativeWindow, Xlib, Wayland, Win32, Metal };

    Kind kind = Kind::Headless;
    void* display = nullptr;  // xcb connection, wl_display, HINSTANCE, id<MTLDevice>
    void* window = nullptr;   // ANativeWindow*, xcb_window_t, wl_surface*, HWND, CAMetalLayer*
    Extent2D extent{1280, 720};
    // Present mode preference; false keeps FIFO (vsync), which Android compositors expect.
    bool prefer_mailbox = false;
};

struct Context {
    Api api;
    VkInstance instance = VK_NULL_HANDLE;
    VkPhysicalDevice physical_device = VK_NULL_HANDLE;
    VkDevice device = VK_NULL_HANDLE;
    VkSurfaceKHR surface = VK_NULL_HANDLE;

    std::uint32_t graphics_family = 0;
    std::uint32_t present_family = 0;
    VkQueue graphics_queue = VK_NULL_HANDLE;
    VkQueue present_queue = VK_NULL_HANDLE;

    VkPhysicalDeviceProperties properties{};
    VkPhysicalDeviceFeatures features{};
    VkPhysicalDeviceMemoryProperties memory_properties{};

    bool supports_timeline_semaphores = false;
    bool supports_debug_labels = false;
    bool gpu_is_tile_based = false;
    std::uint32_t vendor_id = 0;

    // Memory types by kind, resolved once from the device's memory properties.
    std::uint32_t device_local_type = 0;
    std::uint32_t upload_type = 0;
    std::uint32_t readback_type = 0;

    [[nodiscard]] bool valid() const noexcept { return device != VK_NULL_HANDLE; }
};

// Effectively a no-op in release; enabled through OBSIDIAN_VULKAN_VALIDATION=1.
[[nodiscard]] bool validation_enabled() noexcept;

}  // namespace obsidian::gpu::vulkan
