#include "obsidian/gpu/vulkan/loader.hpp"

#include <array>
#include <cstring>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace obsidian::gpu::vulkan {
namespace {

#if defined(_WIN32)
using LibraryHandle = HMODULE;
#else
using LibraryHandle = void*;
#endif

LibraryHandle open_library(const char* name) {
#if defined(_WIN32)
    return LoadLibraryA(name);
#else
    return ::dlopen(name, RTLD_NOW | RTLD_LOCAL);
#endif
}

void* library_symbol(LibraryHandle library, const char* name) {
#if defined(_WIN32)
    return reinterpret_cast<void*>(GetProcAddress(library, name));
#else
    return ::dlsym(library, name);
#endif
}

// The loader keeps its own reference forever: a device outlives every translation unit's static
// destructors and unloading the driver under Vulkan is never safe.
LibraryHandle& loader_handle() {
    static LibraryHandle handle = nullptr;
    return handle;
}

base::Result<LibraryHandle> open_loader() {
#if defined(_WIN32)
    static constexpr std::array<const char*, 1> names{"vulkan-1.dll"};
#elif defined(__APPLE__)
    static constexpr std::array<const char*, 3> names{"libvulkan.1.dylib", "libMoltenVK.dylib",
                                                      "libvulkan.dylib"};
#elif defined(__ANDROID__)
    static constexpr std::array<const char*, 2> names{"libvulkan.so", "libvulkan.so.1"};
#else
    static constexpr std::array<const char*, 2> names{"libvulkan.so.1", "libvulkan.so"};
#endif
    std::string tried;
    for (const char* name : names) {
        if (LibraryHandle handle = open_library(name); handle != nullptr) {
            loader_handle() = handle;
            return handle;
        }
        if (!tried.empty()) {
            tried += ", ";
        }
        tried += name;
    }
    return base::Error{base::ErrorCode::Unsupported,
                       "no Vulkan loader found (tried " + tried + ")"};
}

}  // namespace

std::string_view result_name(VkResult result) noexcept {
    switch (result) {
        case VK_SUCCESS:
            return "VK_SUCCESS";
        case VK_NOT_READY:
            return "VK_NOT_READY";
        case VK_TIMEOUT:
            return "VK_TIMEOUT";
        case VK_EVENT_SET:
            return "VK_EVENT_SET";
        case VK_EVENT_RESET:
            return "VK_EVENT_RESET";
        case VK_INCOMPLETE:
            return "VK_INCOMPLETE";
        case VK_ERROR_OUT_OF_HOST_MEMORY:
            return "VK_ERROR_OUT_OF_HOST_MEMORY";
        case VK_ERROR_OUT_OF_DEVICE_MEMORY:
            return "VK_ERROR_OUT_OF_DEVICE_MEMORY";
        case VK_ERROR_INITIALIZATION_FAILED:
            return "VK_ERROR_INITIALIZATION_FAILED";
        case VK_ERROR_DEVICE_LOST:
            return "VK_ERROR_DEVICE_LOST";
        case VK_ERROR_MEMORY_MAP_FAILED:
            return "VK_ERROR_MEMORY_MAP_FAILED";
        case VK_ERROR_LAYER_NOT_PRESENT:
            return "VK_ERROR_LAYER_NOT_PRESENT";
        case VK_ERROR_EXTENSION_NOT_PRESENT:
            return "VK_ERROR_EXTENSION_NOT_PRESENT";
        case VK_ERROR_FEATURE_NOT_PRESENT:
            return "VK_ERROR_FEATURE_NOT_PRESENT";
        case VK_ERROR_INCOMPATIBLE_DRIVER:
            return "VK_ERROR_INCOMPATIBLE_DRIVER";
        case VK_ERROR_TOO_MANY_OBJECTS:
            return "VK_ERROR_TOO_MANY_OBJECTS";
        case VK_ERROR_FORMAT_NOT_SUPPORTED:
            return "VK_ERROR_FORMAT_NOT_SUPPORTED";
        case VK_ERROR_SURFACE_LOST_KHR:
            return "VK_ERROR_SURFACE_LOST_KHR";
        case VK_ERROR_OUT_OF_DATE_KHR:
            return "VK_ERROR_OUT_OF_DATE_KHR";
        case VK_SUBOPTIMAL_KHR:
            return "VK_SUBOPTIMAL_KHR";
        default:
            return "VK_ERROR_UNKNOWN";
    }
}

base::Error error_from(std::string_view operation, VkResult result) {
    const base::ErrorCode code = result == VK_ERROR_DEVICE_LOST
                                     ? base::ErrorCode::DeviceLost
                                     : (result == VK_ERROR_SURFACE_LOST_KHR ||
                                        result == VK_ERROR_OUT_OF_DATE_KHR)
                                           ? base::ErrorCode::SurfaceLost
                                           : base::ErrorCode::VulkanFailure;
    return base::Error{code,
                       std::string{operation} + " failed: " + std::string{result_name(result)}};
}

base::Result<Api> load_api() {
    const auto handle = open_loader();
    if (!handle.ok()) {
        return handle.error();
    }
    auto get_proc = reinterpret_cast<PFN_vkGetInstanceProcAddr>(
        library_symbol(handle.value(), "vkGetInstanceProcAddr"));
    if (get_proc == nullptr) {
        return base::Error{base::ErrorCode::Unsupported,
                           "Vulkan loader exposes no vkGetInstanceProcAddr"};
    }
    Api api;
    api.get_instance_proc_addr = get_proc;
    if (api.get_instance_proc_addr(nullptr, "vkCreateInstance") == nullptr ||
        api.get_instance_proc_addr(nullptr, "vkEnumerateInstanceExtensionProperties") == nullptr) {
        return base::Error{base::ErrorCode::Unsupported,
                           "Vulkan loader does not export the instance entry points"};
    }

    const auto instance_proc = [&api](const char* name) {
        return api.get_instance_proc_addr(nullptr, name);
    };
    api.create_instance =
        reinterpret_cast<PFN_vkCreateInstance>(instance_proc("vkCreateInstance"));
    api.enumerate_instance_extension_properties =
        reinterpret_cast<PFN_vkEnumerateInstanceExtensionProperties>(
            instance_proc("vkEnumerateInstanceExtensionProperties"));
    api.enumerate_instance_layer_properties = reinterpret_cast<PFN_vkEnumerateInstanceLayerProperties>(
        instance_proc("vkEnumerateInstanceLayerProperties"));
    return api;
}

base::Status load_instance_functions(Api& api, VkInstance instance) {
    const auto proc = [&api, instance](const char* name) -> PFN_vkVoidFunction {
        return api.get_instance_proc_addr(instance, name);
    };

    // Core entry points: a loader that cannot provide any of these cannot run the backend.
#define OBS_REQUIRED(target, field, name)                                            \
    target.field = reinterpret_cast<PFN_##name>(proc(#name));                        \
    if (target.field == nullptr) {                                                   \
        return base::Error{base::ErrorCode::Unsupported, "Vulkan is missing " #name}; \
    }

    OBS_REQUIRED(api, destroy_instance, vkDestroyInstance)
    OBS_REQUIRED(api, enumerate_physical_devices, vkEnumeratePhysicalDevices)
    OBS_REQUIRED(api, get_physical_device_properties, vkGetPhysicalDeviceProperties)
    OBS_REQUIRED(api, get_physical_device_features, vkGetPhysicalDeviceFeatures)
    OBS_REQUIRED(api, get_physical_device_features2, vkGetPhysicalDeviceFeatures2)
    OBS_REQUIRED(api, get_physical_device_memory_properties, vkGetPhysicalDeviceMemoryProperties)
    OBS_REQUIRED(api, get_physical_device_queue_family_properties,
                 vkGetPhysicalDeviceQueueFamilyProperties)
    OBS_REQUIRED(api, get_physical_device_format_properties, vkGetPhysicalDeviceFormatProperties)
    OBS_REQUIRED(api, create_device, vkCreateDevice)
    OBS_REQUIRED(api, get_device_proc_addr, vkGetDeviceProcAddr)
#undef OBS_REQUIRED

    // Surface and swapchain entry points are optional: a headless device renders offscreen and
    // the client reports the missing capability instead of failing to start.
    api.get_physical_device_surface_capabilities =
        reinterpret_cast<PFN_vkGetPhysicalDeviceSurfaceCapabilitiesKHR>(
            proc("vkGetPhysicalDeviceSurfaceCapabilitiesKHR"));
    api.get_physical_device_surface_formats =
        reinterpret_cast<PFN_vkGetPhysicalDeviceSurfaceFormatsKHR>(
            proc("vkGetPhysicalDeviceSurfaceFormatsKHR"));
    api.get_physical_device_surface_present_modes =
        reinterpret_cast<PFN_vkGetPhysicalDeviceSurfacePresentModesKHR>(
            proc("vkGetPhysicalDeviceSurfacePresentModesKHR"));
    api.get_physical_device_surface_support =
        reinterpret_cast<PFN_vkGetPhysicalDeviceSurfaceSupportKHR>(
            proc("vkGetPhysicalDeviceSurfaceSupportKHR"));
    api.destroy_surface = reinterpret_cast<PFN_vkDestroySurfaceKHR>(proc("vkDestroySurfaceKHR"));
    // Platform surface factories: the device asks for the one matching its surface kind.
    api.create_surface = reinterpret_cast<CreateSurfaceFn>(proc("vkCreateAndroidSurfaceKHR"));
    if (api.create_surface == nullptr) {
        api.create_surface = reinterpret_cast<CreateSurfaceFn>(proc("vkCreateXlibSurfaceKHR"));
    }
    if (api.create_surface == nullptr) {
        api.create_surface =
            reinterpret_cast<CreateSurfaceFn>(proc("vkCreateWaylandSurfaceKHR"));
    }
    if (api.create_surface == nullptr) {
        api.create_surface = reinterpret_cast<CreateSurfaceFn>(proc("vkCreateWin32SurfaceKHR"));
    }
    if (api.create_surface == nullptr) {
        api.create_surface = reinterpret_cast<CreateSurfaceFn>(proc("vkCreateMetalSurfaceEXT"));
    }
    api.cmd_begin_debug_label = reinterpret_cast<PFN_vkCmdBeginDebugUtilsLabelEXT>(
        proc("vkCmdBeginDebugUtilsLabelEXT"));
    api.cmd_end_debug_label =
        reinterpret_cast<PFN_vkCmdEndDebugUtilsLabelEXT>(proc("vkCmdEndDebugUtilsLabelEXT"));
    return {};
}

base::Status load_device_functions(Api& api, VkDevice device) {
    const auto proc = [&api, device](const char* name) -> PFN_vkVoidFunction {
        return api.get_device_proc_addr(device, name);
    };

#define OBS_REQUIRED(target, field, name)                                            \
    target.field = reinterpret_cast<PFN_##name>(proc(#name));                        \
    if (target.field == nullptr) {                                                   \
        return base::Error{base::ErrorCode::Unsupported, "Vulkan is missing " #name}; \
    }

    OBS_REQUIRED(api, destroy_device, vkDestroyDevice)
    OBS_REQUIRED(api, get_device_queue, vkGetDeviceQueue)
    OBS_REQUIRED(api, device_wait_idle, vkDeviceWaitIdle)
    OBS_REQUIRED(api, queue_submit, vkQueueSubmit)
    OBS_REQUIRED(api, queue_present, vkQueuePresentKHR)
    OBS_REQUIRED(api, create_swapchain, vkCreateSwapchainKHR)
    OBS_REQUIRED(api, destroy_swapchain, vkDestroySwapchainKHR)
    OBS_REQUIRED(api, get_swapchain_images, vkGetSwapchainImagesKHR)
    OBS_REQUIRED(api, acquire_next_image, vkAcquireNextImageKHR)
    OBS_REQUIRED(api, allocate_memory, vkAllocateMemory)
    OBS_REQUIRED(api, free_memory, vkFreeMemory)
    OBS_REQUIRED(api, map_memory, vkMapMemory)
    OBS_REQUIRED(api, unmap_memory, vkUnmapMemory)
    OBS_REQUIRED(api, create_buffer, vkCreateBuffer)
    OBS_REQUIRED(api, destroy_buffer, vkDestroyBuffer)
    OBS_REQUIRED(api, get_buffer_memory_requirements, vkGetBufferMemoryRequirements)
    OBS_REQUIRED(api, bind_buffer_memory, vkBindBufferMemory)
    OBS_REQUIRED(api, create_image, vkCreateImage)
    OBS_REQUIRED(api, destroy_image, vkDestroyImage)
    OBS_REQUIRED(api, get_image_memory_requirements, vkGetImageMemoryRequirements)
    OBS_REQUIRED(api, bind_image_memory, vkBindImageMemory)
    OBS_REQUIRED(api, create_image_view, vkCreateImageView)
    OBS_REQUIRED(api, destroy_image_view, vkDestroyImageView)
    OBS_REQUIRED(api, create_sampler, vkCreateSampler)
    OBS_REQUIRED(api, destroy_sampler, vkDestroySampler)
    OBS_REQUIRED(api, create_shader_module, vkCreateShaderModule)
    OBS_REQUIRED(api, destroy_shader_module, vkDestroyShaderModule)
    OBS_REQUIRED(api, create_pipeline_layout, vkCreatePipelineLayout)
    OBS_REQUIRED(api, destroy_pipeline_layout, vkDestroyPipelineLayout)
    OBS_REQUIRED(api, create_graphics_pipelines, vkCreateGraphicsPipelines)
    OBS_REQUIRED(api, destroy_pipeline, vkDestroyPipeline)
    OBS_REQUIRED(api, create_render_pass, vkCreateRenderPass)
    OBS_REQUIRED(api, destroy_render_pass, vkDestroyRenderPass)
    OBS_REQUIRED(api, create_framebuffer, vkCreateFramebuffer)
    OBS_REQUIRED(api, destroy_framebuffer, vkDestroyFramebuffer)
    OBS_REQUIRED(api, create_descriptor_set_layout, vkCreateDescriptorSetLayout)
    OBS_REQUIRED(api, destroy_descriptor_set_layout, vkDestroyDescriptorSetLayout)
    OBS_REQUIRED(api, create_descriptor_pool, vkCreateDescriptorPool)
    OBS_REQUIRED(api, destroy_descriptor_pool, vkDestroyDescriptorPool)
    OBS_REQUIRED(api, allocate_descriptor_sets, vkAllocateDescriptorSets)
    OBS_REQUIRED(api, reset_descriptor_pool, vkResetDescriptorPool)
    OBS_REQUIRED(api, update_descriptor_sets, vkUpdateDescriptorSets)
    OBS_REQUIRED(api, create_command_pool, vkCreateCommandPool)
    OBS_REQUIRED(api, destroy_command_pool, vkDestroyCommandPool)
    OBS_REQUIRED(api, reset_command_pool, vkResetCommandPool)
    OBS_REQUIRED(api, allocate_command_buffers, vkAllocateCommandBuffers)
    OBS_REQUIRED(api, free_command_buffers, vkFreeCommandBuffers)
    OBS_REQUIRED(api, begin_command_buffer, vkBeginCommandBuffer)
    OBS_REQUIRED(api, end_command_buffer, vkEndCommandBuffer)
    OBS_REQUIRED(api, reset_command_buffer, vkResetCommandBuffer)
    OBS_REQUIRED(api, cmd_begin_render_pass, vkCmdBeginRenderPass)
    OBS_REQUIRED(api, cmd_end_render_pass, vkCmdEndRenderPass)
    OBS_REQUIRED(api, cmd_bind_pipeline, vkCmdBindPipeline)
    OBS_REQUIRED(api, cmd_bind_vertex_buffers, vkCmdBindVertexBuffers)
    OBS_REQUIRED(api, cmd_bind_index_buffer, vkCmdBindIndexBuffer)
    OBS_REQUIRED(api, cmd_bind_descriptor_sets, vkCmdBindDescriptorSets)
    OBS_REQUIRED(api, cmd_push_constants, vkCmdPushConstants)
    OBS_REQUIRED(api, cmd_set_viewport, vkCmdSetViewport)
    OBS_REQUIRED(api, cmd_set_scissor, vkCmdSetScissor)
    OBS_REQUIRED(api, cmd_draw, vkCmdDraw)
    OBS_REQUIRED(api, cmd_draw_indexed, vkCmdDrawIndexed)
    OBS_REQUIRED(api, cmd_copy_buffer_to_image, vkCmdCopyBufferToImage)
    OBS_REQUIRED(api, cmd_copy_image_to_buffer, vkCmdCopyImageToBuffer)
    OBS_REQUIRED(api, cmd_pipeline_barrier, vkCmdPipelineBarrier)
    OBS_REQUIRED(api, cmd_blit_image, vkCmdBlitImage)
    OBS_REQUIRED(api, cmd_fill_buffer, vkCmdFillBuffer)
    OBS_REQUIRED(api, create_fence, vkCreateFence)
    OBS_REQUIRED(api, destroy_fence, vkDestroyFence)
    OBS_REQUIRED(api, wait_for_fences, vkWaitForFences)
    OBS_REQUIRED(api, reset_fences, vkResetFences)
    OBS_REQUIRED(api, get_fence_status, vkGetFenceStatus)
    OBS_REQUIRED(api, create_semaphore, vkCreateSemaphore)
    OBS_REQUIRED(api, destroy_semaphore, vkDestroySemaphore)
    OBS_REQUIRED(api, flush_mapped_memory_ranges, vkFlushMappedMemoryRanges)
    OBS_REQUIRED(api, invalidate_mapped_memory_ranges, vkInvalidateMappedMemoryRanges)
#undef OBS_REQUIRED
    return {};
}

}  // namespace obsidian::gpu::vulkan
