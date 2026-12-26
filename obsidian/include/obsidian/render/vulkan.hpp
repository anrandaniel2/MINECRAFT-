#pragma once

#include <string>

#ifndef VK_NO_PROTOTYPES
#define VK_NO_PROTOTYPES
#endif
#if defined(__ANDROID__) && !defined(VK_USE_PLATFORM_ANDROID_KHR)
#define VK_USE_PLATFORM_ANDROID_KHR
#endif
#include <vulkan/vulkan.h>

namespace obsidian::render {

class VulkanApi {
 public:
  VulkanApi() = default;
  ~VulkanApi();
  VulkanApi(const VulkanApi&) = delete;
  VulkanApi& operator=(const VulkanApi&) = delete;

  bool load(std::string& error);
  void unload();
  bool loaded() const { return library_ != nullptr; }

  template <typename T>
  T instance(VkInstance handle, const char* name) const {
    return get_instance_proc_addr == nullptr ? nullptr :
        reinterpret_cast<T>(get_instance_proc_addr(handle, name));
  }
  template <typename T>
  T device(VkDevice handle, const char* name) const {
    return get_device_proc_addr == nullptr ? nullptr :
        reinterpret_cast<T>(get_device_proc_addr(handle, name));
  }

  PFN_vkGetInstanceProcAddr get_instance_proc_addr = nullptr;
  PFN_vkGetDeviceProcAddr get_device_proc_addr = nullptr;
  PFN_vkCreateInstance create_instance = nullptr;
  PFN_vkEnumerateInstanceExtensionProperties enumerate_instance_extension_properties = nullptr;
  PFN_vkEnumerateInstanceLayerProperties enumerate_instance_layer_properties = nullptr;

 private:
  void* library_ = nullptr;
};

#define OBSIDIAN_VULKAN_INSTANCE_FUNCTIONS(X) \
  X(vkDestroyInstance) \
  X(vkEnumeratePhysicalDevices) \
  X(vkEnumerateDeviceExtensionProperties) \
  X(vkGetPhysicalDeviceProperties) \
  X(vkGetPhysicalDeviceFeatures) \
  X(vkGetPhysicalDeviceMemoryProperties) \
  X(vkGetPhysicalDeviceQueueFamilyProperties) \
  X(vkCreateDevice)

struct VulkanInstanceFunctions {
#define OBSIDIAN_VULKAN_DECLARE_INSTANCE_FUNCTION(name) PFN_##name name = nullptr;
  OBSIDIAN_VULKAN_INSTANCE_FUNCTIONS(OBSIDIAN_VULKAN_DECLARE_INSTANCE_FUNCTION)
#undef OBSIDIAN_VULKAN_DECLARE_INSTANCE_FUNCTION

  // WSI entry points are optional on desktop and are resolved only when a
  // native window is requested. Android's surface creation entry point is
  // platform-specific; the remaining surface entry points are core KHR WSI.
  PFN_vkGetPhysicalDeviceSurfaceSupportKHR vkGetPhysicalDeviceSurfaceSupportKHR = nullptr;
  PFN_vkGetPhysicalDeviceSurfaceCapabilitiesKHR vkGetPhysicalDeviceSurfaceCapabilitiesKHR = nullptr;
  PFN_vkGetPhysicalDeviceSurfaceFormatsKHR vkGetPhysicalDeviceSurfaceFormatsKHR = nullptr;
  PFN_vkGetPhysicalDeviceSurfacePresentModesKHR vkGetPhysicalDeviceSurfacePresentModesKHR = nullptr;
  PFN_vkDestroySurfaceKHR vkDestroySurfaceKHR = nullptr;
#ifdef __ANDROID__
  PFN_vkCreateAndroidSurfaceKHR vkCreateAndroidSurfaceKHR = nullptr;
#endif
  bool load(const VulkanApi& api, VkInstance instance);
  bool load_surface(const VulkanApi& api, VkInstance instance);
};

#define OBSIDIAN_VULKAN_DEVICE_FUNCTIONS(X) \
  X(vkDestroyDevice) \
  X(vkGetDeviceQueue) \
  X(vkDeviceWaitIdle) \
  X(vkQueueWaitIdle) \
  X(vkQueueSubmit) \
  X(vkCreateImage) \
  X(vkDestroyImage) \
  X(vkGetImageMemoryRequirements) \
  X(vkBindImageMemory) \
  X(vkCreateImageView) \
  X(vkDestroyImageView) \
  X(vkCreateBuffer) \
  X(vkDestroyBuffer) \
  X(vkGetBufferMemoryRequirements) \
  X(vkBindBufferMemory) \
  X(vkAllocateMemory) \
  X(vkFreeMemory) \
  X(vkMapMemory) \
  X(vkUnmapMemory) \
  X(vkFlushMappedMemoryRanges) \
  X(vkInvalidateMappedMemoryRanges) \
  X(vkCreateCommandPool) \
  X(vkDestroyCommandPool) \
  X(vkAllocateCommandBuffers) \
  X(vkFreeCommandBuffers) \
  X(vkResetCommandPool) \
  X(vkBeginCommandBuffer) \
  X(vkEndCommandBuffer) \
  X(vkCreateFence) \
  X(vkDestroyFence) \
  X(vkResetFences) \
  X(vkWaitForFences) \
  X(vkCreateSemaphore) \
  X(vkDestroySemaphore) \
  X(vkCreateRenderPass) \
  X(vkDestroyRenderPass) \
  X(vkCreateFramebuffer) \
  X(vkDestroyFramebuffer) \
  X(vkCreateShaderModule) \
  X(vkDestroyShaderModule) \
  X(vkCreatePipelineLayout) \
  X(vkDestroyPipelineLayout) \
  X(vkCreateGraphicsPipelines) \
  X(vkDestroyPipeline) \
  X(vkCmdBeginRenderPass) \
  X(vkCmdEndRenderPass) \
  X(vkCmdBindPipeline) \
  X(vkCmdBindVertexBuffers) \
  X(vkCmdBindIndexBuffer) \
  X(vkCmdDrawIndexed) \
  X(vkCmdSetViewport) \
  X(vkCmdSetScissor) \
  X(vkCmdPipelineBarrier) \
  X(vkCmdCopyBuffer) \
  X(vkCmdCopyBufferToImage) \
  X(vkCmdCopyImageToBuffer) \
  X(vkCmdPushConstants)

struct VulkanDeviceFunctions {
#define OBSIDIAN_VULKAN_DECLARE_FUNCTION(name) PFN_##name name = nullptr;
  OBSIDIAN_VULKAN_DEVICE_FUNCTIONS(OBSIDIAN_VULKAN_DECLARE_FUNCTION)
#undef OBSIDIAN_VULKAN_DECLARE_FUNCTION

  // Swapchain and presentation commands are loaded lazily so headless
  // desktop rendering does not require WSI. Semaphores are already core
  // entry points in the device function list above.
  PFN_vkCreateSwapchainKHR vkCreateSwapchainKHR = nullptr;
  PFN_vkDestroySwapchainKHR vkDestroySwapchainKHR = nullptr;
  PFN_vkGetSwapchainImagesKHR vkGetSwapchainImagesKHR = nullptr;
  PFN_vkAcquireNextImageKHR vkAcquireNextImageKHR = nullptr;
  PFN_vkQueuePresentKHR vkQueuePresentKHR = nullptr;
  bool load(const VulkanApi& api, VkDevice device);
  bool load_surface(const VulkanApi& api, VkDevice device);
  bool valid() const;
};

std::string vulkan_result_string(VkResult result);

}  // namespace obsidian::render
