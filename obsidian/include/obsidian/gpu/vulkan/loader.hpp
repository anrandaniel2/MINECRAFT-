// Vulkan entry-point table, resolved at runtime through the platform loader.
//
// The client never links an import library: Android's loader, the desktop ICD loader and the
// MoltenVK dylib are all reached through `dlopen`/`LoadLibrary`, and every entry point comes from
// `vkGetInstanceProcAddr`. That keeps one binary working across vendor loaders, lets the engine
// start and report a clean error on a device without Vulkan, and avoids the link-time dependency
// the Android build would otherwise carry.
#pragma once

#include <string>
#include <string_view>

#include <vulkan/vulkan.h>

#include "obsidian/base/result.hpp"

namespace obsidian::gpu::vulkan {

// Every platform surface factory shares this signature (the info struct differs per platform and
// is reinterpreted at the call site). Vulkan has no generic `PFN_vkCreate*Surface` typedef, so the
// loader keeps its own.
using CreateSurfaceFn = VkResult(VKAPI_CALL*)(VkInstance instance, const void* create_info,
                                              const VkAllocationCallbacks* allocator,
                                              VkSurfaceKHR* surface);

// Version the backend requires: Vulkan 1.1 core (timeline semaphores are optional and probed).
inline constexpr std::uint32_t kRequiredApiVersion = VK_API_VERSION_1_1;

// Function pointers the backend uses. Grouped by object lifetime so a partially loaded table is
// never used: the loader fills instance-level and device-level sets separately.
struct Api {
    PFN_vkGetInstanceProcAddr get_instance_proc_addr = nullptr;

    // --- instance ---
    PFN_vkCreateInstance create_instance = nullptr;
    PFN_vkDestroyInstance destroy_instance = nullptr;
    PFN_vkEnumerateInstanceExtensionProperties enumerate_instance_extension_properties = nullptr;
    PFN_vkEnumerateInstanceLayerProperties enumerate_instance_layer_properties = nullptr;
    PFN_vkEnumeratePhysicalDevices enumerate_physical_devices = nullptr;
    PFN_vkGetPhysicalDeviceProperties get_physical_device_properties = nullptr;
    PFN_vkGetPhysicalDeviceFeatures get_physical_device_features = nullptr;
    PFN_vkGetPhysicalDeviceFeatures2 get_physical_device_features2 = nullptr;
    PFN_vkGetPhysicalDeviceMemoryProperties get_physical_device_memory_properties = nullptr;
    PFN_vkGetPhysicalDeviceQueueFamilyProperties get_physical_device_queue_family_properties = nullptr;
    PFN_vkGetPhysicalDeviceFormatProperties get_physical_device_format_properties = nullptr;
    PFN_vkGetPhysicalDeviceSurfaceCapabilitiesKHR get_physical_device_surface_capabilities = nullptr;
    PFN_vkGetPhysicalDeviceSurfaceFormatsKHR get_physical_device_surface_formats = nullptr;
    PFN_vkGetPhysicalDeviceSurfacePresentModesKHR get_physical_device_surface_present_modes = nullptr;
    PFN_vkGetPhysicalDeviceSurfaceSupportKHR get_physical_device_surface_support = nullptr;
    PFN_vkCreateDevice create_device = nullptr;
    PFN_vkGetDeviceProcAddr get_device_proc_addr = nullptr;

    // --- device ---
    PFN_vkDestroyDevice destroy_device = nullptr;
    PFN_vkGetDeviceQueue get_device_queue = nullptr;
    PFN_vkDeviceWaitIdle device_wait_idle = nullptr;
    PFN_vkQueueSubmit queue_submit = nullptr;
    PFN_vkQueueWaitIdle queue_wait_idle = nullptr;
    PFN_vkQueuePresentKHR queue_present = nullptr;

    PFN_vkCreateSwapchainKHR create_swapchain = nullptr;
    PFN_vkDestroySwapchainKHR destroy_swapchain = nullptr;
    PFN_vkGetSwapchainImagesKHR get_swapchain_images = nullptr;
    PFN_vkAcquireNextImageKHR acquire_next_image = nullptr;
    CreateSurfaceFn create_surface = nullptr;
    PFN_vkDestroySurfaceKHR destroy_surface = nullptr;

    PFN_vkAllocateMemory allocate_memory = nullptr;
    PFN_vkFreeMemory free_memory = nullptr;
    PFN_vkMapMemory map_memory = nullptr;
    PFN_vkUnmapMemory unmap_memory = nullptr;
    PFN_vkCreateBuffer create_buffer = nullptr;
    PFN_vkDestroyBuffer destroy_buffer = nullptr;
    PFN_vkGetBufferMemoryRequirements get_buffer_memory_requirements = nullptr;
    PFN_vkBindBufferMemory bind_buffer_memory = nullptr;
    PFN_vkCreateImage create_image = nullptr;
    PFN_vkDestroyImage destroy_image = nullptr;
    PFN_vkGetImageMemoryRequirements get_image_memory_requirements = nullptr;
    PFN_vkBindImageMemory bind_image_memory = nullptr;
    PFN_vkCreateImageView create_image_view = nullptr;
    PFN_vkDestroyImageView destroy_image_view = nullptr;
    PFN_vkCreateSampler create_sampler = nullptr;
    PFN_vkDestroySampler destroy_sampler = nullptr;
    PFN_vkCreateShaderModule create_shader_module = nullptr;
    PFN_vkDestroyShaderModule destroy_shader_module = nullptr;
    PFN_vkCreatePipelineLayout create_pipeline_layout = nullptr;
    PFN_vkDestroyPipelineLayout destroy_pipeline_layout = nullptr;
    PFN_vkCreateGraphicsPipelines create_graphics_pipelines = nullptr;
    PFN_vkDestroyPipeline destroy_pipeline = nullptr;
    PFN_vkCreateRenderPass create_render_pass = nullptr;
    PFN_vkDestroyRenderPass destroy_render_pass = nullptr;
    PFN_vkCreateFramebuffer create_framebuffer = nullptr;
    PFN_vkDestroyFramebuffer destroy_framebuffer = nullptr;
    PFN_vkCreateDescriptorSetLayout create_descriptor_set_layout = nullptr;
    PFN_vkDestroyDescriptorSetLayout destroy_descriptor_set_layout = nullptr;
    PFN_vkCreateDescriptorPool create_descriptor_pool = nullptr;
    PFN_vkDestroyDescriptorPool destroy_descriptor_pool = nullptr;
    PFN_vkAllocateDescriptorSets allocate_descriptor_sets = nullptr;
    PFN_vkResetDescriptorPool reset_descriptor_pool = nullptr;
    PFN_vkUpdateDescriptorSets update_descriptor_sets = nullptr;
    PFN_vkCreateCommandPool create_command_pool = nullptr;
    PFN_vkDestroyCommandPool destroy_command_pool = nullptr;
    PFN_vkResetCommandPool reset_command_pool = nullptr;
    PFN_vkAllocateCommandBuffers allocate_command_buffers = nullptr;
    PFN_vkFreeCommandBuffers free_command_buffers = nullptr;
    PFN_vkBeginCommandBuffer begin_command_buffer = nullptr;
    PFN_vkEndCommandBuffer end_command_buffer = nullptr;
    PFN_vkResetCommandBuffer reset_command_buffer = nullptr;
    PFN_vkCmdBeginRenderPass cmd_begin_render_pass = nullptr;
    PFN_vkCmdEndRenderPass cmd_end_render_pass = nullptr;
    PFN_vkCmdBindPipeline cmd_bind_pipeline = nullptr;
    PFN_vkCmdBindVertexBuffers cmd_bind_vertex_buffers = nullptr;
    PFN_vkCmdBindIndexBuffer cmd_bind_index_buffer = nullptr;
    PFN_vkCmdBindDescriptorSets cmd_bind_descriptor_sets = nullptr;
    PFN_vkCmdPushConstants cmd_push_constants = nullptr;
    PFN_vkCmdSetViewport cmd_set_viewport = nullptr;
    PFN_vkCmdSetScissor cmd_set_scissor = nullptr;
    PFN_vkCmdDraw cmd_draw = nullptr;
    PFN_vkCmdDrawIndexed cmd_draw_indexed = nullptr;
    PFN_vkCmdCopyBufferToImage cmd_copy_buffer_to_image = nullptr;
    PFN_vkCmdCopyImageToBuffer cmd_copy_image_to_buffer = nullptr;
    PFN_vkCmdPipelineBarrier cmd_pipeline_barrier = nullptr;
    PFN_vkCmdBlitImage cmd_blit_image = nullptr;
    PFN_vkCmdFillBuffer cmd_fill_buffer = nullptr;
    PFN_vkCmdBeginDebugUtilsLabelEXT cmd_begin_debug_label = nullptr;
    PFN_vkCmdEndDebugUtilsLabelEXT cmd_end_debug_label = nullptr;

    // --- synchronization ---
    PFN_vkCreateFence create_fence = nullptr;
    PFN_vkDestroyFence destroy_fence = nullptr;
    PFN_vkWaitForFences wait_for_fences = nullptr;
    PFN_vkResetFences reset_fences = nullptr;
    PFN_vkGetFenceStatus get_fence_status = nullptr;
    PFN_vkCreateSemaphore create_semaphore = nullptr;
    PFN_vkDestroySemaphore destroy_semaphore = nullptr;

    // --- memory ---
    PFN_vkFlushMappedMemoryRanges flush_mapped_memory_ranges = nullptr;
    PFN_vkInvalidateMappedMemoryRanges invalidate_mapped_memory_ranges = nullptr;

    [[nodiscard]] bool has_surface_support() const noexcept {
        return create_surface != nullptr && create_swapchain != nullptr;
    }
};

// Opens the platform Vulkan loader. Returns `Unsupported` with the loader names it tried when
// none is present, which is what a device without Vulkan drivers reports at startup.
[[nodiscard]] base::Result<Api> load_api();

// Fills the instance-level entry points from a live instance.
[[nodiscard]] base::Status load_instance_functions(Api& api, VkInstance instance);

// Fills the device-level entry points. Called after logical device creation.
[[nodiscard]] base::Status load_device_functions(Api& api, VkDevice device);

// Human-readable Vulkan result name for error messages.
[[nodiscard]] std::string_view result_name(VkResult result) noexcept;

// Format a VkResult into a message that names the operation and the loader result.
[[nodiscard]] base::Error error_from(std::string_view operation, VkResult result);

}  // namespace obsidian::gpu::vulkan
