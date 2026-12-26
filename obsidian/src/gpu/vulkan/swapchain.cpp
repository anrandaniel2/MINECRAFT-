#include "obsidian/gpu/vulkan/swapchain.hpp"

#include <algorithm>

#include "obsidian/base/log.hpp"

namespace obsidian::gpu::vulkan {
namespace {

VkFormat to_vk_format(Format format) {
    switch (format) {
        case Format::Rgba8Unorm:
            return VK_FORMAT_R8G8B8A8_UNORM;
        case Format::Rgba8Srgb:
            return VK_FORMAT_R8G8B8A8_SRGB;
        case Format::Bgra8Srgb:
            return VK_FORMAT_B8G8R8A8_SRGB;
        case Format::Rgba16Float:
            return VK_FORMAT_R16G16B16A16_SFLOAT;
        case Format::Bgra8Unorm:
        case Format::R8Unorm:
        case Format::Depth32Float:
        case Format::Depth24UnormStencil8:
        case Format::Undefined:
            break;
    }
    return VK_FORMAT_B8G8R8A8_UNORM;
}

}  // namespace

Swapchain::Swapchain(Context& context, base::Result<Format> preferred_format)
    : context_(context), preferred_format_(preferred_format) {}

Swapchain::~Swapchain() { destroy(); }

void Swapchain::destroy() {
    if (context_.device != VK_NULL_HANDLE) {
        for (VkImageView view : views_) {
            context_.api.destroy_image_view(context_.device, view, nullptr);
        }
        if (swapchain_ != VK_NULL_HANDLE) {
            context_.api.destroy_swapchain(context_.device, swapchain_, nullptr);
        }
        if (headless_view_ != VK_NULL_HANDLE) {
            context_.api.destroy_image_view(context_.device, headless_view_, nullptr);
        }
        if (headless_image_ != VK_NULL_HANDLE) {
            context_.api.destroy_image(context_.device, headless_image_, nullptr);
        }
        if (headless_memory_ != VK_NULL_HANDLE) {
            context_.api.free_memory(context_.device, headless_memory_, nullptr);
        }
    }
    if (context_.surface != VK_NULL_HANDLE && context_.api.destroy_surface != nullptr) {
        context_.api.destroy_surface(context_.instance, context_.surface, nullptr);
    }
    context_.surface = VK_NULL_HANDLE;
    views_.clear();
    images_.clear();
    swapchain_ = VK_NULL_HANDLE;
    headless_image_ = VK_NULL_HANDLE;
    headless_view_ = VK_NULL_HANDLE;
    headless_memory_ = VK_NULL_HANDLE;
    extent_ = Extent2D{0, 0};
}

base::Status Swapchain::create(const SurfaceInfo& info) {
    info_ = info;
    prefer_mailbox_ = info.prefer_mailbox;
    headless_ = info.kind == SurfaceInfo::Kind::Headless || !context_.api.has_surface_support() ||
                context_.api.create_surface == nullptr;
    if (headless_) {
        OBS_INFO("vulkan", "no presentable surface: rendering offscreen at %ux%u",
                 info.extent.width, info.extent.height);
        return create_headless_targets(info.extent);
    }
    if (auto status = create_surface(info); !status.ok()) {
        return status;
    }
    return create_swapchain(info.extent);
}

base::Status Swapchain::create_surface(const SurfaceInfo& info) {
    if (context_.api.create_surface == nullptr) {
        return base::Error{base::ErrorCode::Unsupported, "no platform surface factory loaded"};
    }
    // The generic `VkXxxSurfaceCreateInfo` structs share a two-field prefix (sType/pNext); the
    // concrete info is filled per platform and dispatched through the entry point that the
    // loader resolved for this surface kind.
    switch (info.kind) {
        case SurfaceInfo::Kind::AndroidNativeWindow: {
#if defined(VK_USE_PLATFORM_ANDROID_KHR)
            VkAndroidSurfaceCreateInfoKHR create{};
            create.sType = VK_STRUCTURE_TYPE_ANDROID_SURFACE_CREATE_INFO_KHR;
            create.window = static_cast<ANativeWindow*>(info.window);
            const auto factory = reinterpret_cast<PFN_vkCreateAndroidSurfaceKHR>(
                context_.api.get_instance_proc_addr(context_.instance, "vkCreateAndroidSurfaceKHR"));
            if (factory == nullptr) {
                return base::Error{base::ErrorCode::Unsupported,
                                   "vkCreateAndroidSurfaceKHR missing from the loader"};
            }
            if (const VkResult result =
                    factory(context_.instance, &create, nullptr, &context_.surface);
                result != VK_SUCCESS) {
                return error_from("vkCreateAndroidSurfaceKHR", result);
            }
            return {};
#else
            (void)info;
            return base::Error{base::ErrorCode::Unsupported,
                               "Android surface support is not compiled in"};
#endif
        }
        case SurfaceInfo::Kind::Xlib: {
#if defined(VK_USE_PLATFORM_XLIB_KHR)
            VkXlibSurfaceCreateInfoKHR create{};
            create.sType = VK_STRUCTURE_TYPE_XLIB_SURFACE_CREATE_INFO_KHR;
            create.dpy = static_cast<Display*>(info.display);
            create.window = static_cast<Window>(reinterpret_cast<std::uintptr_t>(info.window));
            const auto factory = reinterpret_cast<PFN_vkCreateXlibSurfaceKHR>(
                context_.api.get_instance_proc_addr(context_.instance, "vkCreateXlibSurfaceKHR"));
            if (factory == nullptr) {
                return base::Error{base::ErrorCode::Unsupported,
                                   "vkCreateXlibSurfaceKHR missing from the loader"};
            }
            if (const VkResult result =
                    factory(context_.instance, &create, nullptr, &context_.surface);
                result != VK_SUCCESS) {
                return error_from("vkCreateXlibSurfaceKHR", result);
            }
            return {};
#else
            return base::Error{base::ErrorCode::Unsupported, "Xlib surfaces are not compiled in"};
#endif
        }
        case SurfaceInfo::Kind::Headless:
            headless_ = true;
            return create_headless_targets(info.extent);
        default:
            return base::Error{base::ErrorCode::Unsupported,
                               "this surface kind is not available on this platform"};
    }
}

Format Swapchain::pick_format(const std::vector<VkSurfaceFormatKHR>& formats) {
    if (formats.size() == 1 && formats[0].format == VK_FORMAT_UNDEFINED) {
        // The surface has no preference: pick the Android default that matches the reference
        // backend's byte order so golden comparisons are direct.
        return Format::Rgba8Unorm;
    }
    if (preferred_format_.ok()) {
        const VkFormat wanted = to_vk_format(preferred_format_.value());
        for (const VkSurfaceFormatKHR& candidate : formats) {
            if (candidate.format == wanted) {
                vk_format_ = candidate.format;
                return Format::Bgra8Unorm;
            }
        }
    }
    // Prefer 8-bit unorm non-sRGB: the engine performs its own gamma handling, and Android's
    // compositor is banding-free doing so at 8 bits.
    for (const VkSurfaceFormatKHR& candidate : formats) {
        if (candidate.format == VK_FORMAT_R8G8B8A8_UNORM) {
            vk_format_ = candidate.format;
            return Format::Rgba8Unorm;
        }
    }
    for (const VkSurfaceFormatKHR& candidate : formats) {
        if (candidate.format == VK_FORMAT_B8G8R8A8_UNORM) {
            vk_format_ = candidate.format;
            return Format::Bgra8Unorm;
        }
    }
    vk_format_ = formats.front().format;
    return Format::Bgra8Unorm;
}

VkPresentModeKHR Swapchain::pick_present_mode(const std::vector<VkPresentModeKHR>& modes) const {
    // FIFO is always available and gives Android's scheduler a stable cadence; MAILBOX is used
    // only when the player asked for uncapped presentation and the driver offers it.
    if (prefer_mailbox_) {
        for (VkPresentModeKHR mode : modes) {
            if (mode == VK_PRESENT_MODE_MAILBOX_KHR) {
                return mode;
            }
        }
    }
    return VK_PRESENT_MODE_FIFO_KHR;
}

base::Status Swapchain::create_swapchain(Extent2D requested) {
    VkSurfaceCapabilitiesKHR capabilities{};
    if (const VkResult result = context_.api.get_physical_device_surface_capabilities(
            context_.physical_device, context_.surface, &capabilities);
        result != VK_SUCCESS) {
        return error_from("vkGetPhysicalDeviceSurfaceCapabilitiesKHR", result);
    }

    Extent2D extent = requested;
    if (capabilities.currentExtent.width != 0xffffffffu) {
        extent.width = capabilities.currentExtent.width;
        extent.height = capabilities.currentExtent.height;
    } else {
        extent.width = std::clamp(requested.width, capabilities.minImageExtent.width,
                                  capabilities.maxImageExtent.width);
        extent.height = std::clamp(requested.height, capabilities.minImageExtent.height,
                                   capabilities.maxImageExtent.height);
    }
    extent.width = std::max(extent.width, 1u);
    extent.height = std::max(extent.height, 1u);

    std::uint32_t format_count = 0;
    if (const VkResult result = context_.api.get_physical_device_surface_formats(
            context_.physical_device, context_.surface, &format_count, nullptr);
        result != VK_SUCCESS) {
        return error_from("vkGetPhysicalDeviceSurfaceFormatsKHR", result);
    }
    std::vector<VkSurfaceFormatKHR> formats(format_count);
    if (format_count > 0) {
        if (const VkResult result = context_.api.get_physical_device_surface_formats(
                context_.physical_device, context_.surface, &format_count, formats.data());
            result != VK_SUCCESS) {
            return error_from("vkGetPhysicalDeviceSurfaceFormatsKHR", result);
        }
    }
    if (formats.empty()) {
        return base::Error{base::ErrorCode::Unsupported, "surface reports no formats"};
    }
    format_ = pick_format(formats);

    std::uint32_t mode_count = 0;
    (void)context_.api.get_physical_device_surface_present_modes(
        context_.physical_device, context_.surface, &mode_count, nullptr);
    std::vector<VkPresentModeKHR> modes(mode_count);
    if (mode_count > 0) {
        (void)context_.api.get_physical_device_surface_present_modes(
            context_.physical_device, context_.surface, &mode_count, modes.data());
    }

    // Queue families must match or the swapchain needs concurrent sharing.
    std::uint32_t family_count = 2;
    const std::uint32_t families[2] = {context_.graphics_family, context_.present_family};
    const bool exclusive = context_.graphics_family == context_.present_family;

    // Triple buffering costs latency on mobile compositors; two images plus a fence is the
    // default and only grows when the surface demands it.
    std::uint32_t image_count = capabilities.minImageCount + 1;
    if (capabilities.maxImageCount > 0 && image_count > capabilities.maxImageCount) {
        image_count = capabilities.maxImageCount;
    }

    VkSwapchainCreateInfoKHR info{};
    info.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
    info.surface = context_.surface;
    info.minImageCount = image_count;
    info.imageFormat = vk_format_;
    info.imageColorSpace = formats.front().colorSpace;
    for (const VkSurfaceFormatKHR& candidate : formats) {
        if (candidate.format == vk_format_) {
            info.imageColorSpace = candidate.colorSpace;
            break;
        }
    }
    info.imageExtent = VkExtent2D{extent.width, extent.height};
    info.imageArrayLayers = 1;
    info.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    info.preTransform = capabilities.currentTransform;
    // Android composites our surface itself; OPAQUE is what it offers, but a driver that only
    // advertises INHERIT must not fail the whole swapchain.
    info.compositeAlpha = (capabilities.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR)
                              ? VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR
                              : VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR;
    info.presentMode = pick_present_mode(modes);
    info.clipped = VK_TRUE;
    info.oldSwapchain = swapchain_ == VK_NULL_HANDLE ? VK_NULL_HANDLE : swapchain_;
    if (exclusive) {
        info.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    } else {
        info.imageSharingMode = VK_SHARING_MODE_CONCURRENT;
        info.queueFamilyIndexCount = family_count;
        info.pQueueFamilyIndices = families;
    }

    VkSwapchainKHR new_swapchain = VK_NULL_HANDLE;
    if (const VkResult result =
            context_.api.create_swapchain(context_.device, &info, nullptr, &new_swapchain);
        result != VK_SUCCESS) {
        return error_from("vkCreateSwapchainKHR", result);
    }

    for (VkImageView view : views_) {
        context_.api.destroy_image_view(context_.device, view, nullptr);
    }
    views_.clear();
    if (swapchain_ != VK_NULL_HANDLE) {
        context_.api.destroy_swapchain(context_.device, swapchain_, nullptr);
    }
    swapchain_ = new_swapchain;
    extent_ = extent;

    std::uint32_t actual_count = 0;
    (void)context_.api.get_swapchain_images(context_.device, swapchain_, &actual_count, nullptr);
    images_.resize(actual_count);
    if (actual_count > 0) {
        (void)context_.api.get_swapchain_images(context_.device, swapchain_, &actual_count,
                                                images_.data());
    }
    views_.resize(images_.size());
    for (std::size_t index = 0; index < images_.size(); ++index) {
        VkImageViewCreateInfo view_info{};
        view_info.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        view_info.image = images_[index];
        view_info.viewType = VK_IMAGE_VIEW_TYPE_2D;
        view_info.format = vk_format_;
        view_info.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        view_info.subresourceRange.levelCount = 1;
        view_info.subresourceRange.layerCount = 1;
        if (const VkResult result = context_.api.create_image_view(context_.device, &view_info,
                                                                  nullptr, &views_[index]);
            result != VK_SUCCESS) {
            return error_from("vkCreateImageView(swapchain)", result);
        }
    }
    OBS_INFO("vulkan", "swapchain %ux%u, %zu images, format %s", extent.width, extent.height,
             images_.size(), std::string{to_string(format_)}.c_str());
    return {};
}

base::Status Swapchain::create_headless_targets(Extent2D requested) {
    extent_.width = std::max(requested.width, 1u);
    extent_.height = std::max(requested.height, 1u);
    headless_ = true;
    format_ = preferred_format_.ok() ? preferred_format_.value() : Format::Rgba8Unorm;
    vk_format_ = to_vk_format(format_);

    VkImageCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    info.imageType = VK_IMAGE_TYPE_2D;
    info.format = vk_format_;
    info.extent = VkExtent3D{extent_.width, extent_.height, 1};
    info.mipLevels = 1;
    info.arrayLayers = 1;
    info.samples = VK_SAMPLE_COUNT_1_BIT;
    info.tiling = VK_IMAGE_TILING_OPTIMAL;
    info.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (const VkResult result =
            context_.api.create_image(context_.device, &info, nullptr, &headless_image_);
        result != VK_SUCCESS) {
        return error_from("vkCreateImage(headless)", result);
    }
    VkMemoryRequirements requirements{};
    context_.api.get_image_memory_requirements(context_.device, headless_image_, &requirements);
    VkMemoryAllocateInfo allocate{};
    allocate.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    allocate.allocationSize = requirements.size;
    allocate.memoryTypeIndex = context_.device_local_type;
    if (const VkResult result =
            context_.api.allocate_memory(context_.device, &allocate, nullptr, &headless_memory_);
        result != VK_SUCCESS) {
        return error_from("vkAllocateMemory(headless)", result);
    }
    if (const VkResult result = context_.api.bind_image_memory(context_.device, headless_image_,
                                                               headless_memory_, 0);
        result != VK_SUCCESS) {
        return error_from("vkBindImageMemory(headless)", result);
    }
    VkImageViewCreateInfo view_info{};
    view_info.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    view_info.image = headless_image_;
    view_info.viewType = VK_IMAGE_VIEW_TYPE_2D;
    view_info.format = vk_format_;
    view_info.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    view_info.subresourceRange.levelCount = 1;
    view_info.subresourceRange.layerCount = 1;
    if (const VkResult result = context_.api.create_image_view(context_.device, &view_info,
                                                              nullptr, &headless_view_);
        result != VK_SUCCESS) {
        return error_from("vkCreateImageView(headless)", result);
    }
    return {};
}

base::Status Swapchain::recreate(Extent2D requested) {
    if (headless_) {
        if (headless_view_ != VK_NULL_HANDLE) {
            context_.api.destroy_image_view(context_.device, headless_view_, nullptr);
            headless_view_ = VK_NULL_HANDLE;
        }
        if (headless_image_ != VK_NULL_HANDLE) {
            context_.api.destroy_image(context_.device, headless_image_, nullptr);
            headless_image_ = VK_NULL_HANDLE;
        }
        if (headless_memory_ != VK_NULL_HANDLE) {
            context_.api.free_memory(context_.device, headless_memory_, nullptr);
            headless_memory_ = VK_NULL_HANDLE;
        }
        return create_headless_targets(requested);
    }
    return create_swapchain(requested);
}

VkImageView Swapchain::image_view(std::uint32_t index) const {
    if (headless_ || index >= views_.size()) {
        return headless_view_;
    }
    return views_[index];
}

base::Result<std::uint32_t> Swapchain::acquire(VkSemaphore signal) {
    if (headless_) {
        return 0u;
    }
    std::uint32_t index = 0;
    const VkResult result = context_.api.acquire_next_image(
        context_.device, swapchain_, UINT64_MAX, signal, VK_NULL_HANDLE, &index);
    if (result == VK_ERROR_OUT_OF_DATE_KHR) {
        return base::Error{base::ErrorCode::SurfaceLost, "swapchain out of date"};
    }
    if (result == VK_ERROR_SURFACE_LOST_KHR) {
        return base::Error{base::ErrorCode::SurfaceLost, "surface lost"};
    }
    if (result != VK_SUCCESS && result != VK_SUBOPTIMAL_KHR) {
        return error_from("vkAcquireNextImageKHR", result);
    }
    return index;
}

base::Status Swapchain::present(VkSemaphore wait, std::uint32_t image_index) {
    if (headless_) {
        return {};
    }
    VkPresentInfoKHR info{};
    info.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
    info.waitSemaphoreCount = 1;
    info.pWaitSemaphores = &wait;
    info.swapchainCount = 1;
    info.pSwapchains = &swapchain_;
    info.pImageIndices = &image_index;
    const VkResult result = context_.api.queue_present(context_.present_queue, &info);
    if (result == VK_ERROR_OUT_OF_DATE_KHR || result == VK_ERROR_SURFACE_LOST_KHR) {
        return base::Error{base::ErrorCode::SurfaceLost, "present needs a new swapchain"};
    }
    if (result != VK_SUCCESS && result != VK_SUBOPTIMAL_KHR) {
        return error_from("vkQueuePresentKHR", result);
    }
    return {};
}

}  // namespace obsidian::gpu::vulkan
