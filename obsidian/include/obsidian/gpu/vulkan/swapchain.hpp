// Swapchain and platform surface management.
//
// Mobile surfaces disappear and change size constantly (rotation, split-screen, activity
// recreation, PiP). This class owns the `VkSurfaceKHR`, recreates the swapchain on demand and
// reports `SurfaceLost` rather than crashing when the platform window goes away.
#pragma once

#include <cstdint>
#include <vector>

#include <vulkan/vulkan.h>

#include "obsidian/base/result.hpp"
#include "obsidian/gpu/types.hpp"
#include "obsidian/gpu/vulkan/vulkan_context.hpp"

namespace obsidian::gpu::vulkan {

class Swapchain {
public:
    explicit Swapchain(Context& context, base::Result<Format> preferred_format = base::Result<Format>{Format::Bgra8Unorm});
    ~Swapchain();
    Swapchain(const Swapchain&) = delete;
    Swapchain& operator=(const Swapchain&) = delete;

    // Creates the surface for `info` and the first swapchain. Extent 0,0 means "use the surface's
    // current extent", which is what Android reports before the window is measured.
    [[nodiscard]] base::Status create(const SurfaceInfo& info);
    [[nodiscard]] base::Status recreate(Extent2D requested);
    void destroy();

    [[nodiscard]] bool valid() const noexcept { return swapchain_ != VK_NULL_HANDLE; }
    [[nodiscard]] Extent2D extent() const noexcept { return extent_; }
    [[nodiscard]] Format format() const noexcept { return format_; }
    [[nodiscard]] VkImageView image_view(std::uint32_t index) const;
    [[nodiscard]] std::uint32_t image_count() const noexcept {
        return static_cast<std::uint32_t>(views_.size());
    }
    // Headless mode renders to its own offscreen image and copies the result back on readback.
    [[nodiscard]] bool headless() const noexcept { return headless_; }
    [[nodiscard]] VkImage headless_image() const noexcept { return headless_image_; }
    [[nodiscard]] VkImageView headless_view() const noexcept { return headless_view_; }

    [[nodiscard]] base::Result<std::uint32_t> acquire(VkSemaphore signal);
    [[nodiscard]] base::Status present(VkSemaphore wait, std::uint32_t image_index);

private:
    [[nodiscard]] base::Status create_surface(const SurfaceInfo& info);
    [[nodiscard]] base::Status create_swapchain(Extent2D requested);
    [[nodiscard]] base::Status create_headless_targets(Extent2D requested);
    [[nodiscard]] Format pick_format(const std::vector<VkSurfaceFormatKHR>& formats);
    [[nodiscard]] VkPresentModeKHR pick_present_mode(
        const std::vector<VkPresentModeKHR>& modes) const;

    Context& context_;
    base::Result<Format> preferred_format_;
    SurfaceInfo info_;
    VkSwapchainKHR swapchain_ = VK_NULL_HANDLE;
    std::vector<VkImage> images_;
    std::vector<VkImageView> views_;
    Extent2D extent_{0, 0};
    Format format_ = Format::Bgra8Unorm;
    VkFormat vk_format_ = VK_FORMAT_B8G8R8A8_UNORM;
    bool headless_ = false;
    VkImage headless_image_ = VK_NULL_HANDLE;
    VkImageView headless_view_ = VK_NULL_HANDLE;
    VkDeviceMemory headless_memory_ = VK_NULL_HANDLE;
    bool prefer_mailbox_ = false;
};

}  // namespace obsidian::gpu::vulkan
