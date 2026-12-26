#include "obsidian/render/pipeline.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <fstream>
#include <limits>
#include <optional>
#include <string_view>
#include <utility>

#ifdef __ANDROID__
#include <android/native_window.h>
#include "obsidian/android/embedded_shaders.hpp"
#endif

namespace obsidian::render {
namespace {

constexpr VkFormat kColorFormat = VK_FORMAT_R8G8B8A8_UNORM;
constexpr VkFormat kDepthFormat = VK_FORMAT_D32_SFLOAT;
constexpr std::size_t kPushConstantBytes = 64;

bool failed(VkResult result, const char* operation, std::string& error) {
  error = std::string(operation) + ": " + vulkan_result_string(result);
  return false;
}

bool has_validation_layer(const VulkanApi& api) {
  if (api.enumerate_instance_layer_properties == nullptr) return false;
  std::uint32_t count = 0;
  if (api.enumerate_instance_layer_properties(&count, nullptr) != VK_SUCCESS || count == 0) return false;
  std::vector<VkLayerProperties> layers(count);
  if (api.enumerate_instance_layer_properties(&count, layers.data()) != VK_SUCCESS) return false;
  return std::any_of(layers.begin(), layers.end(), [](const VkLayerProperties& layer) {
    return std::string_view(layer.layerName) == "VK_LAYER_KHRONOS_validation";
  });
}

std::optional<std::uint32_t> memory_type(const VkPhysicalDeviceMemoryProperties& properties,
                                         std::uint32_t type_bits,
                                         VkMemoryPropertyFlags required) {
  for (std::uint32_t i = 0; i < properties.memoryTypeCount; ++i) {
    if ((type_bits & (1U << i)) != 0 &&
        (properties.memoryTypes[i].propertyFlags & required) == required) return i;
  }
  return std::nullopt;
}

struct Buffer {
  VkBuffer handle = VK_NULL_HANDLE;
  VkDeviceMemory memory = VK_NULL_HANDLE;
  VkDeviceSize size = 0;
};

struct Image {
  VkImage handle = VK_NULL_HANDLE;
  VkDeviceMemory memory = VK_NULL_HANDLE;
  VkImageView view = VK_NULL_HANDLE;
};

}  // namespace

std::vector<std::uint8_t> read_file(const std::filesystem::path& path) {
  std::ifstream stream(path, std::ios::binary);
  if (!stream) return {};
  stream.seekg(0, std::ios::end);
  const auto end = stream.tellg();
  if (end <= 0) return {};
  std::vector<std::uint8_t> bytes(static_cast<std::size_t>(end));
  stream.seekg(0, std::ios::beg);
  stream.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
  if (!stream) return {};
  return bytes;
}

std::string shader_source_path(const std::filesystem::path& directory, const char* name) {
  return (directory / (std::string(name) + ".spv")).string();
}

bool validate_spirv(const std::vector<std::uint8_t>& bytes, std::string& error) {
  if (bytes.size() < 20 || bytes.size() % 4 != 0) {
    error = "SPIR-V module is truncated or not word aligned";
    return false;
  }
  std::uint32_t magic = 0;
  std::memcpy(&magic, bytes.data(), sizeof(magic));
  if (magic != 0x07230203U) {
    error = "SPIR-V module has an invalid magic number";
    return false;
  }
  return true;
}

struct VulkanRenderer::Impl {
  VulkanApi api;
  VulkanInstanceFunctions instance_functions;
  VulkanDeviceFunctions functions;
  VkInstance instance = VK_NULL_HANDLE;
  VkPhysicalDevice physical_device = VK_NULL_HANDLE;
  VkDevice device = VK_NULL_HANDLE;
  VkQueue queue = VK_NULL_HANDLE;
  std::uint32_t queue_family = 0;
  VkCommandPool command_pool = VK_NULL_HANDLE;
  VkCommandBuffer command_buffer = VK_NULL_HANDLE;
  VkFence fence = VK_NULL_HANDLE;
  VkRenderPass render_pass = VK_NULL_HANDLE;
  VkPipelineLayout pipeline_layout = VK_NULL_HANDLE;
  VkPipeline pipeline = VK_NULL_HANDLE;
  Image color;
  Image depth;
  VkFramebuffer framebuffer = VK_NULL_HANDLE;
  VkSurfaceKHR surface = VK_NULL_HANDLE;
  VkSwapchainKHR swapchain = VK_NULL_HANDLE;
  std::vector<VkImage> swapchain_images;
  std::vector<VkImageView> swapchain_views;
  std::vector<VkFramebuffer> surface_framebuffers;
  VkFormat color_format = kColorFormat;
  VkColorSpaceKHR color_space = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
  VkSemaphore image_available = VK_NULL_HANDLE;
  VkSemaphore render_finished = VK_NULL_HANDLE;
  std::uint32_t image_index = 0;
  void* native_window = nullptr;
  Buffer vertices;
  Buffer indices;
  Buffer readback_buffer;
  VkDeviceSize vertex_capacity = 0;
  VkDeviceSize index_capacity = 0;
  VkImageLayout image_layout = VK_IMAGE_LAYOUT_UNDEFINED;
  bool initialized = false;
  bool capture = false;
  bool capture_valid = false;
  bool headless = true;
  RenderExtent extent{};
  std::filesystem::path shader_directory;
  std::string adapter;

  ~Impl() { destroy(); }

  void destroy_buffer(Buffer& buffer) {
    if (device == VK_NULL_HANDLE || functions.vkDestroyBuffer == nullptr) return;
    if (buffer.handle != VK_NULL_HANDLE) functions.vkDestroyBuffer(device, buffer.handle, nullptr);
    if (buffer.memory != VK_NULL_HANDLE) functions.vkFreeMemory(device, buffer.memory, nullptr);
    buffer = {};
  }

  void destroy_image(Image& image) {
    if (device == VK_NULL_HANDLE || functions.vkDestroyImage == nullptr) return;
    if (image.view != VK_NULL_HANDLE) functions.vkDestroyImageView(device, image.view, nullptr);
    if (image.handle != VK_NULL_HANDLE) functions.vkDestroyImage(device, image.handle, nullptr);
    if (image.memory != VK_NULL_HANDLE) functions.vkFreeMemory(device, image.memory, nullptr);
    image = {};
  }

  void destroy_headless_target() {
    if (device == VK_NULL_HANDLE) return;
    if (framebuffer != VK_NULL_HANDLE && functions.vkDestroyFramebuffer != nullptr)
      functions.vkDestroyFramebuffer(device, framebuffer, nullptr);
    framebuffer = VK_NULL_HANDLE;
    destroy_image(color);
    destroy_image(depth);
    destroy_buffer(readback_buffer);
  }

  void destroy_surface_framebuffers() {
    if (device == VK_NULL_HANDLE) return;
    for (const auto framebuffer_handle : surface_framebuffers) {
      if (framebuffer_handle != VK_NULL_HANDLE && functions.vkDestroyFramebuffer != nullptr)
        functions.vkDestroyFramebuffer(device, framebuffer_handle, nullptr);
    }
    surface_framebuffers.clear();
    destroy_image(depth);
  }

  void destroy_surface_target() {
    destroy_surface_framebuffers();
    if (device != VK_NULL_HANDLE) {
      for (const auto view : swapchain_views) {
        if (view != VK_NULL_HANDLE && functions.vkDestroyImageView != nullptr)
          functions.vkDestroyImageView(device, view, nullptr);
      }
      if (swapchain != VK_NULL_HANDLE && functions.vkDestroySwapchainKHR != nullptr)
        functions.vkDestroySwapchainKHR(device, swapchain, nullptr);
    }
    swapchain_views.clear();
    swapchain_images.clear();
    swapchain = VK_NULL_HANDLE;
    image_index = 0;
  }

  void destroy_target() {
    if (headless) destroy_headless_target();
    else destroy_surface_target();
  }

  void destroy() {
    if (device != VK_NULL_HANDLE && functions.vkDeviceWaitIdle != nullptr) functions.vkDeviceWaitIdle(device);
    destroy_buffer(vertices);
    destroy_buffer(indices);
    destroy_target();
    if (device != VK_NULL_HANDLE) {
      if (image_available != VK_NULL_HANDLE && functions.vkDestroySemaphore != nullptr)
        functions.vkDestroySemaphore(device, image_available, nullptr);
      if (render_finished != VK_NULL_HANDLE && functions.vkDestroySemaphore != nullptr)
        functions.vkDestroySemaphore(device, render_finished, nullptr);
    }
    image_available = VK_NULL_HANDLE;
    render_finished = VK_NULL_HANDLE;
    if (device != VK_NULL_HANDLE) {
      if (pipeline != VK_NULL_HANDLE && functions.vkDestroyPipeline != nullptr)
        functions.vkDestroyPipeline(device, pipeline, nullptr);
      if (pipeline_layout != VK_NULL_HANDLE && functions.vkDestroyPipelineLayout != nullptr)
        functions.vkDestroyPipelineLayout(device, pipeline_layout, nullptr);
      if (render_pass != VK_NULL_HANDLE && functions.vkDestroyRenderPass != nullptr)
        functions.vkDestroyRenderPass(device, render_pass, nullptr);
      if (command_pool != VK_NULL_HANDLE && functions.vkDestroyCommandPool != nullptr)
        functions.vkDestroyCommandPool(device, command_pool, nullptr);
      if (fence != VK_NULL_HANDLE && functions.vkDestroyFence != nullptr)
        functions.vkDestroyFence(device, fence, nullptr);
      if (functions.vkDestroyDevice != nullptr) functions.vkDestroyDevice(device, nullptr);
    }
    pipeline = VK_NULL_HANDLE;
    pipeline_layout = VK_NULL_HANDLE;
    render_pass = VK_NULL_HANDLE;
    command_pool = VK_NULL_HANDLE;
    command_buffer = VK_NULL_HANDLE;
    fence = VK_NULL_HANDLE;
    device = VK_NULL_HANDLE;
    queue = VK_NULL_HANDLE;
    physical_device = VK_NULL_HANDLE;
    if (instance != VK_NULL_HANDLE && surface != VK_NULL_HANDLE &&
        instance_functions.vkDestroySurfaceKHR != nullptr)
      instance_functions.vkDestroySurfaceKHR(instance, surface, nullptr);
    surface = VK_NULL_HANDLE;
    native_window = nullptr;
    if (instance != VK_NULL_HANDLE && instance_functions.vkDestroyInstance != nullptr)
      instance_functions.vkDestroyInstance(instance, nullptr);
    instance = VK_NULL_HANDLE;
    initialized = false;
    capture_valid = false;
    image_layout = VK_IMAGE_LAYOUT_UNDEFINED;
    vertex_capacity = index_capacity = 0;
    color_format = kColorFormat;
    color_space = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
    api.unload();
  }

  bool create_buffer(VkDeviceSize size, VkBufferUsageFlags usage,
                     VkMemoryPropertyFlags properties, Buffer& output, std::string& error) {
    if (size == 0) { error = "cannot create a zero-sized Vulkan buffer"; return false; }
    VkBufferCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    info.size = size;
    info.usage = usage;
    info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if (functions.vkCreateBuffer(device, &info, nullptr, &output.handle) != VK_SUCCESS)
      return failed(VK_ERROR_INITIALIZATION_FAILED, "vkCreateBuffer", error);
    VkMemoryRequirements requirements{};
    functions.vkGetBufferMemoryRequirements(device, output.handle, &requirements);
    VkPhysicalDeviceMemoryProperties memory_properties{};
    instance_functions.vkGetPhysicalDeviceMemoryProperties(physical_device, &memory_properties);
    const auto type = memory_type(memory_properties, requirements.memoryTypeBits, properties);
    if (!type) {
      functions.vkDestroyBuffer(device, output.handle, nullptr);
      output.handle = VK_NULL_HANDLE;
      error = "no Vulkan memory type satisfies the buffer requirements";
      return false;
    }
    VkMemoryAllocateInfo allocation{};
    allocation.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    allocation.allocationSize = requirements.size;
    allocation.memoryTypeIndex = *type;
    if (functions.vkAllocateMemory(device, &allocation, nullptr, &output.memory) != VK_SUCCESS) {
      functions.vkDestroyBuffer(device, output.handle, nullptr);
      output.handle = VK_NULL_HANDLE;
      return failed(VK_ERROR_OUT_OF_DEVICE_MEMORY, "vkAllocateMemory", error);
    }
    if (functions.vkBindBufferMemory(device, output.handle, output.memory, 0) != VK_SUCCESS) {
      functions.vkFreeMemory(device, output.memory, nullptr);
      functions.vkDestroyBuffer(device, output.handle, nullptr);
      output = {};
      return failed(VK_ERROR_INITIALIZATION_FAILED, "vkBindBufferMemory", error);
    }
    output.size = size;
    return true;
  }

  bool create_image(std::uint32_t width, std::uint32_t height, VkFormat format,
                    VkImageUsageFlags usage, VkImageAspectFlags aspect, Image& output,
                    std::string& error) {
    VkImageCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    info.imageType = VK_IMAGE_TYPE_2D;
    info.format = format;
    info.extent = {width, height, 1};
    info.mipLevels = 1;
    info.arrayLayers = 1;
    info.samples = VK_SAMPLE_COUNT_1_BIT;
    info.tiling = VK_IMAGE_TILING_OPTIMAL;
    info.usage = usage;
    info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (functions.vkCreateImage(device, &info, nullptr, &output.handle) != VK_SUCCESS)
      return failed(VK_ERROR_INITIALIZATION_FAILED, "vkCreateImage", error);
    VkMemoryRequirements requirements{};
    functions.vkGetImageMemoryRequirements(device, output.handle, &requirements);
    VkPhysicalDeviceMemoryProperties memory_properties{};
    instance_functions.vkGetPhysicalDeviceMemoryProperties(physical_device, &memory_properties);
    const auto type = memory_type(memory_properties, requirements.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (!type) {
      functions.vkDestroyImage(device, output.handle, nullptr);
      output.handle = VK_NULL_HANDLE;
      error = "no device-local Vulkan memory type satisfies the image requirements";
      return false;
    }
    VkMemoryAllocateInfo allocation{};
    allocation.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    allocation.allocationSize = requirements.size;
    allocation.memoryTypeIndex = *type;
    if (functions.vkAllocateMemory(device, &allocation, nullptr, &output.memory) != VK_SUCCESS ||
        functions.vkBindImageMemory(device, output.handle, output.memory, 0) != VK_SUCCESS) {
      destroy_image(output);
      return failed(VK_ERROR_OUT_OF_DEVICE_MEMORY, "allocating image memory", error);
    }
    VkImageViewCreateInfo view{};
    view.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    view.image = output.handle;
    view.viewType = VK_IMAGE_VIEW_TYPE_2D;
    view.format = format;
    view.subresourceRange.aspectMask = aspect;
    view.subresourceRange.baseMipLevel = 0;
    view.subresourceRange.levelCount = 1;
    view.subresourceRange.baseArrayLayer = 0;
    view.subresourceRange.layerCount = 1;
    if (functions.vkCreateImageView(device, &view, nullptr, &output.view) != VK_SUCCESS) {
      destroy_image(output);
      return failed(VK_ERROR_INITIALIZATION_FAILED, "vkCreateImageView", error);
    }
    return true;
  }

  bool begin_commands(std::string& error) {
    if (functions.vkResetCommandPool(device, command_pool, 0) != VK_SUCCESS ||
        functions.vkResetFences(device, 1, &fence) != VK_SUCCESS)
      return failed(VK_ERROR_INITIALIZATION_FAILED, "resetting commands", error);
    VkCommandBufferBeginInfo begin{};
    begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if (functions.vkBeginCommandBuffer(command_buffer, &begin) != VK_SUCCESS)
      return failed(VK_ERROR_INITIALIZATION_FAILED, "vkBeginCommandBuffer", error);
    return true;
  }

  bool submit_and_wait(std::string& error, bool present = false) {
    if (functions.vkEndCommandBuffer(command_buffer) != VK_SUCCESS)
      return failed(VK_ERROR_INITIALIZATION_FAILED, "vkEndCommandBuffer", error);
    VkSubmitInfo submit{};
    submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &command_buffer;
    VkPipelineStageFlags wait_stage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    if (present) {
      if (image_available == VK_NULL_HANDLE || render_finished == VK_NULL_HANDLE) {
        error = "surface synchronization objects are not initialized";
        return false;
      }
      submit.waitSemaphoreCount = 1;
      submit.pWaitSemaphores = &image_available;
      submit.pWaitDstStageMask = &wait_stage;
      submit.signalSemaphoreCount = 1;
      submit.pSignalSemaphores = &render_finished;
    }
    if (functions.vkQueueSubmit(queue, 1, &submit, fence) != VK_SUCCESS)
      return failed(VK_ERROR_INITIALIZATION_FAILED, "vkQueueSubmit", error);
    if (functions.vkWaitForFences(device, 1, &fence, VK_TRUE, std::numeric_limits<std::uint64_t>::max()) != VK_SUCCESS)
      return failed(VK_ERROR_INITIALIZATION_FAILED, "waiting for GPU", error);
    if (present) {
      VkPresentInfoKHR presentation{};
      presentation.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
      presentation.waitSemaphoreCount = 1;
      presentation.pWaitSemaphores = &render_finished;
      presentation.swapchainCount = 1;
      presentation.pSwapchains = &swapchain;
      presentation.pImageIndices = &image_index;
      const VkResult present_result = functions.vkQueuePresentKHR(queue, &presentation);
      if (present_result != VK_SUCCESS && present_result != VK_SUBOPTIMAL_KHR)
        return failed(present_result, "vkQueuePresentKHR", error);
      // This controlled renderer submits and presents one frame at a time. Waiting for
      // the queue makes semaphore reuse and surface teardown deterministic.
      if (functions.vkQueueWaitIdle(queue) != VK_SUCCESS)
        return failed(VK_ERROR_DEVICE_LOST, "vkQueueWaitIdle", error);
    }
    return true;
  }

  bool upload_buffer(Buffer& destination, VkDeviceSize& capacity, const std::uint8_t* data,
                     VkDeviceSize size, VkBufferUsageFlags usage, std::string& error) {
    if (size == 0) return true;
    if (destination.handle == VK_NULL_HANDLE || capacity < size) {
      if (functions.vkDeviceWaitIdle(device) != VK_SUCCESS) return failed(VK_ERROR_DEVICE_LOST, "vkDeviceWaitIdle", error);
      destroy_buffer(destination);
      if (!create_buffer(size, usage | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                         VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, destination, error)) return false;
      capacity = size;
    }
    Buffer staging;
    if (!create_buffer(size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                       VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                       staging, error)) return false;
    void* mapped = nullptr;
    if (functions.vkMapMemory(device, staging.memory, 0, size, 0, &mapped) != VK_SUCCESS) {
      destroy_buffer(staging);
      return failed(VK_ERROR_MEMORY_MAP_FAILED, "vkMapMemory", error);
    }
    std::memcpy(mapped, data, static_cast<std::size_t>(size));
    functions.vkUnmapMemory(device, staging.memory);
    if (!begin_commands(error)) { destroy_buffer(staging); return false; }
    VkBufferCopy copy{0, 0, size};
    functions.vkCmdCopyBuffer(command_buffer, staging.handle, destination.handle, 1, &copy);
    const bool result = submit_and_wait(error);
    destroy_buffer(staging);
    return result;
  }

  bool create_render_pass(std::string& error) {
    std::array<VkAttachmentDescription, 2> attachments{};
    attachments[0].format = color_format;
    attachments[0].samples = VK_SAMPLE_COUNT_1_BIT;
    attachments[0].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    attachments[0].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    attachments[0].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    attachments[0].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    if (headless) {
      attachments[0].initialLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
      attachments[0].finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    } else {
      // A full-screen clear makes UNDEFINED a valid discard on every acquired
      // swapchain image. The render pass ends in the layout required by present.
      attachments[0].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
      attachments[0].finalLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    }
    attachments[1].format = kDepthFormat;
    attachments[1].samples = VK_SAMPLE_COUNT_1_BIT;
    attachments[1].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    attachments[1].storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    attachments[1].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    attachments[1].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    // The depth contents are cleared every pass, so UNDEFINED is a valid
    // discard transition on both the first and subsequent frames.
    attachments[1].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    attachments[1].finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    VkAttachmentReference color_reference{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkAttachmentReference depth_reference{1, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
    VkSubpassDescription subpass{};
    subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpass.colorAttachmentCount = 1;
    subpass.pColorAttachments = &color_reference;
    subpass.pDepthStencilAttachment = &depth_reference;
    VkSubpassDependency dependency{};
    dependency.srcSubpass = VK_SUBPASS_EXTERNAL;
    dependency.dstSubpass = 0;
    dependency.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                              VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
    dependency.dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                              VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
    dependency.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
                               VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    VkRenderPassCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
    info.attachmentCount = static_cast<std::uint32_t>(attachments.size());
    info.pAttachments = attachments.data();
    info.subpassCount = 1;
    info.pSubpasses = &subpass;
    info.dependencyCount = 1;
    info.pDependencies = &dependency;
    if (functions.vkCreateRenderPass(device, &info, nullptr, &render_pass) != VK_SUCCESS)
      return failed(VK_ERROR_INITIALIZATION_FAILED, "vkCreateRenderPass", error);
    return true;
  }

  bool create_swapchain(std::string& error) {
    if (surface == VK_NULL_HANDLE || device == VK_NULL_HANDLE) {
      error = "cannot create a swapchain without a surface and device";
      return false;
    }
    VkSurfaceCapabilitiesKHR capabilities{};
    if (instance_functions.vkGetPhysicalDeviceSurfaceCapabilitiesKHR(
            physical_device, surface, &capabilities) != VK_SUCCESS) {
      error = "could not query Android surface capabilities";
      return false;
    }
    VkExtent2D selected_extent = capabilities.currentExtent;
    if (selected_extent.width == std::numeric_limits<std::uint32_t>::max() ||
        selected_extent.height == std::numeric_limits<std::uint32_t>::max()) {
      selected_extent.width = std::clamp(extent.width, capabilities.minImageExtent.width,
                                         capabilities.maxImageExtent.width);
      selected_extent.height = std::clamp(extent.height, capabilities.minImageExtent.height,
                                          capabilities.maxImageExtent.height);
    }
    if (selected_extent.width == 0 || selected_extent.height == 0) {
      error = "Android surface has a zero-sized extent";
      return false;
    }
    extent.width = selected_extent.width;
    extent.height = selected_extent.height;

    std::uint32_t format_count = 0;
    if (instance_functions.vkGetPhysicalDeviceSurfaceFormatsKHR(
            physical_device, surface, &format_count, nullptr) != VK_SUCCESS || format_count == 0) {
      error = "Android surface reports no color formats";
      return false;
    }
    std::vector<VkSurfaceFormatKHR> formats(format_count);
    if (instance_functions.vkGetPhysicalDeviceSurfaceFormatsKHR(
            physical_device, surface, &format_count, formats.data()) != VK_SUCCESS) {
      error = "could not enumerate Android surface formats";
      return false;
    }
    VkSurfaceFormatKHR selected_format = formats.front();
    if (formats.size() == 1 && formats.front().format == VK_FORMAT_UNDEFINED) {
      selected_format.format = VK_FORMAT_R8G8B8A8_UNORM;
      selected_format.colorSpace = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
    } else {
      const auto preferred = std::find_if(formats.begin(), formats.end(), [](const auto& format) {
        return format.format == VK_FORMAT_B8G8R8A8_UNORM ||
               format.format == VK_FORMAT_R8G8B8A8_UNORM;
      });
      if (preferred != formats.end()) selected_format = *preferred;
    }
    color_format = selected_format.format;
    color_space = selected_format.colorSpace;

    std::uint32_t image_count = capabilities.minImageCount + 1;
    if (capabilities.maxImageCount != 0 && image_count > capabilities.maxImageCount)
      image_count = capabilities.maxImageCount;
    VkCompositeAlphaFlagBitsKHR composite_alpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    if ((capabilities.supportedCompositeAlpha & composite_alpha) == 0) {
      if ((capabilities.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR) != 0)
        composite_alpha = VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR;
      else if ((capabilities.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_POST_MULTIPLIED_BIT_KHR) != 0)
        composite_alpha = VK_COMPOSITE_ALPHA_POST_MULTIPLIED_BIT_KHR;
      else
        composite_alpha = VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR;
    }
    VkSwapchainCreateInfoKHR info{};
    info.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
    info.surface = surface;
    info.minImageCount = image_count;
    info.imageFormat = color_format;
    info.imageColorSpace = color_space;
    info.imageExtent = selected_extent;
    info.imageArrayLayers = 1;
    info.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    info.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    info.preTransform = capabilities.currentTransform;
    info.compositeAlpha = composite_alpha;
    info.presentMode = VK_PRESENT_MODE_FIFO_KHR;
    info.clipped = VK_TRUE;
    info.oldSwapchain = VK_NULL_HANDLE;
    if (functions.vkCreateSwapchainKHR(device, &info, nullptr, &swapchain) != VK_SUCCESS)
      return failed(VK_ERROR_INITIALIZATION_FAILED, "vkCreateSwapchainKHR", error);

    std::uint32_t swapchain_image_count = 0;
    if (functions.vkGetSwapchainImagesKHR(device, swapchain, &swapchain_image_count, nullptr) != VK_SUCCESS ||
        swapchain_image_count == 0) {
      error = "could not enumerate swapchain images";
      return false;
    }
    swapchain_images.resize(swapchain_image_count);
    if (functions.vkGetSwapchainImagesKHR(device, swapchain, &swapchain_image_count,
                                          swapchain_images.data()) != VK_SUCCESS) {
      error = "could not read swapchain images";
      return false;
    }
    swapchain_views.resize(swapchain_images.size());
    for (std::size_t i = 0; i < swapchain_images.size(); ++i) {
      VkImageViewCreateInfo view{};
      view.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
      view.image = swapchain_images[i];
      view.viewType = VK_IMAGE_VIEW_TYPE_2D;
      view.format = color_format;
      view.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
      if (functions.vkCreateImageView(device, &view, nullptr, &swapchain_views[i]) != VK_SUCCESS)
        return failed(VK_ERROR_INITIALIZATION_FAILED, "vkCreateImageView(swapchain)", error);
    }

    if (image_available == VK_NULL_HANDLE || render_finished == VK_NULL_HANDLE) {
      VkSemaphoreCreateInfo semaphore_info{};
      semaphore_info.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
      if (functions.vkCreateSemaphore(device, &semaphore_info, nullptr, &image_available) != VK_SUCCESS ||
          functions.vkCreateSemaphore(device, &semaphore_info, nullptr, &render_finished) != VK_SUCCESS)
        return failed(VK_ERROR_INITIALIZATION_FAILED, "vkCreateSemaphore", error);
    }
    return true;
  }

  bool create_target(std::string& error) {
    if (headless) {
      destroy_headless_target();
      if (!create_image(extent.width, extent.height, kColorFormat,
                        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                        VK_IMAGE_ASPECT_COLOR_BIT, color, error)) return false;
      if (!create_image(extent.width, extent.height, kDepthFormat,
                        VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT,
                        VK_IMAGE_ASPECT_DEPTH_BIT, depth, error)) return false;
      std::array<VkImageView, 2> views{color.view, depth.view};
      VkFramebufferCreateInfo framebuffer_info{};
      framebuffer_info.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
      framebuffer_info.renderPass = render_pass;
      framebuffer_info.attachmentCount = static_cast<std::uint32_t>(views.size());
      framebuffer_info.pAttachments = views.data();
      framebuffer_info.width = extent.width;
      framebuffer_info.height = extent.height;
      framebuffer_info.layers = 1;
      if (functions.vkCreateFramebuffer(device, &framebuffer_info, nullptr, &framebuffer) != VK_SUCCESS)
        return failed(VK_ERROR_INITIALIZATION_FAILED, "vkCreateFramebuffer", error);
      if (capture) {
        const VkDeviceSize bytes = static_cast<VkDeviceSize>(extent.width) * extent.height * 4;
        if (!create_buffer(bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                           VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                           readback_buffer, error)) return false;
      }
      image_layout = VK_IMAGE_LAYOUT_UNDEFINED;
    } else {
      destroy_surface_framebuffers();
      if (swapchain_views.empty()) {
        error = "cannot create surface targets without swapchain images";
        return false;
      }
      if (!create_image(extent.width, extent.height, kDepthFormat,
                        VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT,
                        VK_IMAGE_ASPECT_DEPTH_BIT, depth, error)) return false;
      surface_framebuffers.resize(swapchain_views.size());
      for (std::size_t i = 0; i < swapchain_views.size(); ++i) {
        std::array<VkImageView, 2> views{swapchain_views[i], depth.view};
        VkFramebufferCreateInfo framebuffer_info{};
        framebuffer_info.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
        framebuffer_info.renderPass = render_pass;
        framebuffer_info.attachmentCount = static_cast<std::uint32_t>(views.size());
        framebuffer_info.pAttachments = views.data();
        framebuffer_info.width = extent.width;
        framebuffer_info.height = extent.height;
        framebuffer_info.layers = 1;
        if (functions.vkCreateFramebuffer(device, &framebuffer_info, nullptr,
                                          &surface_framebuffers[i]) != VK_SUCCESS)
          return failed(VK_ERROR_INITIALIZATION_FAILED, "vkCreateFramebuffer(surface)", error);
      }
    }
    capture_valid = false;
    return true;
  }

  bool create_pipeline(std::string& error) {
#ifdef __ANDROID__
    // Android packages these modules in the shared library. There is no
    // desktop shader directory or external asset dependency at runtime.
    const auto& vertex_bytes = embedded_terrain_vertex_shader();
    const auto& fragment_bytes = embedded_terrain_fragment_shader();
#else
    const auto vertex_bytes = read_file(shader_source_path(shader_directory, "terrain.vert"));
    const auto fragment_bytes = read_file(shader_source_path(shader_directory, "terrain.frag"));
#endif
    std::string spirv_error;
    if (!validate_spirv(vertex_bytes, spirv_error) || !validate_spirv(fragment_bytes, spirv_error)) {
      error = "cannot load terrain SPIR-V from " + shader_directory.string() + ": " + spirv_error;
      return false;
    }
    VkShaderModule vertex_module = VK_NULL_HANDLE;
    VkShaderModule fragment_module = VK_NULL_HANDLE;
    auto make_module = [&](const std::vector<std::uint8_t>& bytes, VkShaderModule& module) {
      std::vector<std::uint32_t> words(bytes.size() / 4);
      std::memcpy(words.data(), bytes.data(), bytes.size());
      VkShaderModuleCreateInfo info{};
      info.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
      info.codeSize = bytes.size();
      info.pCode = words.data();
      return functions.vkCreateShaderModule(device, &info, nullptr, &module) == VK_SUCCESS;
    };
    if (!make_module(vertex_bytes, vertex_module) || !make_module(fragment_bytes, fragment_module)) {
      if (vertex_module != VK_NULL_HANDLE) functions.vkDestroyShaderModule(device, vertex_module, nullptr);
      if (fragment_module != VK_NULL_HANDLE) functions.vkDestroyShaderModule(device, fragment_module, nullptr);
      return failed(VK_ERROR_INITIALIZATION_FAILED, "vkCreateShaderModule", error);
    }
    std::array<VkPipelineShaderStageCreateInfo, 2> stages{};
    stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = vertex_module;
    stages[0].pName = "main";
    stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = fragment_module;
    stages[1].pName = "main";

    VkVertexInputBindingDescription binding{0, sizeof(Vertex), VK_VERTEX_INPUT_RATE_VERTEX};
    std::array<VkVertexInputAttributeDescription, 5> attributes{{
        {0, 0, VK_FORMAT_R32G32B32_SFLOAT, 0},
        {1, 0, VK_FORMAT_R32G32B32_SFLOAT, 12},
        {2, 0, VK_FORMAT_R32G32_SFLOAT, 24},
        {3, 0, VK_FORMAT_R8G8B8A8_UNORM, 32},
        {4, 0, VK_FORMAT_R32_UINT, 36},
    }};
    VkPipelineVertexInputStateCreateInfo vertex_input{};
    vertex_input.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
    vertex_input.vertexBindingDescriptionCount = 1;
    vertex_input.pVertexBindingDescriptions = &binding;
    vertex_input.vertexAttributeDescriptionCount = static_cast<std::uint32_t>(attributes.size());
    vertex_input.pVertexAttributeDescriptions = attributes.data();
    VkPipelineInputAssemblyStateCreateInfo assembly{};
    assembly.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineViewportStateCreateInfo viewport{};
    viewport.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
    viewport.viewportCount = 1;
    viewport.scissorCount = 1;
    std::array<VkDynamicState, 2> dynamic_states{VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dynamic{};
    dynamic.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
    dynamic.dynamicStateCount = static_cast<std::uint32_t>(dynamic_states.size());
    dynamic.pDynamicStates = dynamic_states.data();
    VkPipelineRasterizationStateCreateInfo raster{};
    raster.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
    raster.polygonMode = VK_POLYGON_MODE_FILL;
    raster.cullMode = VK_CULL_MODE_NONE;
    raster.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    raster.lineWidth = 1.0f;
    VkPipelineMultisampleStateCreateInfo multisample{};
    multisample.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
    multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineDepthStencilStateCreateInfo depth_state{};
    depth_state.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
    depth_state.depthTestEnable = VK_TRUE;
    depth_state.depthWriteEnable = VK_TRUE;
    depth_state.depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL;
    VkPipelineColorBlendAttachmentState blend_attachment{};
    blend_attachment.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                                      VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    VkPipelineColorBlendStateCreateInfo blend{};
    blend.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    blend.attachmentCount = 1;
    blend.pAttachments = &blend_attachment;
    VkPushConstantRange push_constant{VK_SHADER_STAGE_VERTEX_BIT, 0, kPushConstantBytes};
    VkPipelineLayoutCreateInfo layout_info{};
    layout_info.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    layout_info.pushConstantRangeCount = 1;
    layout_info.pPushConstantRanges = &push_constant;
    if (functions.vkCreatePipelineLayout(device, &layout_info, nullptr, &pipeline_layout) != VK_SUCCESS) {
      functions.vkDestroyShaderModule(device, vertex_module, nullptr);
      functions.vkDestroyShaderModule(device, fragment_module, nullptr);
      return failed(VK_ERROR_INITIALIZATION_FAILED, "vkCreatePipelineLayout", error);
    }
    VkGraphicsPipelineCreateInfo pipeline_info{};
    pipeline_info.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    pipeline_info.stageCount = static_cast<std::uint32_t>(stages.size());
    pipeline_info.pStages = stages.data();
    pipeline_info.pVertexInputState = &vertex_input;
    pipeline_info.pInputAssemblyState = &assembly;
    pipeline_info.pViewportState = &viewport;
    pipeline_info.pRasterizationState = &raster;
    pipeline_info.pMultisampleState = &multisample;
    pipeline_info.pDepthStencilState = &depth_state;
    pipeline_info.pColorBlendState = &blend;
    pipeline_info.pDynamicState = &dynamic;
    pipeline_info.layout = pipeline_layout;
    pipeline_info.renderPass = render_pass;
    const VkResult result = functions.vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &pipeline_info, nullptr, &pipeline);
    functions.vkDestroyShaderModule(device, vertex_module, nullptr);
    functions.vkDestroyShaderModule(device, fragment_module, nullptr);
    if (result != VK_SUCCESS) return failed(result, "vkCreateGraphicsPipelines", error);
    return true;
  }

  bool initialize_device(const GpuConfiguration& configuration, std::string& error) {
    if (!api.load(error)) return false;
    const bool want_surface = native_window != nullptr;
#ifndef __ANDROID__
    if (want_surface) {
      error = "native window presentation is only implemented for Android";
      return false;
    }
#endif
    VkApplicationInfo application{};
    application.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    application.pApplicationName = "Obsidian";
    application.applicationVersion = VK_MAKE_VERSION(0, 1, 0);
    application.pEngineName = "Obsidian native renderer";
    application.engineVersion = VK_MAKE_VERSION(0, 1, 0);
    application.apiVersion = VK_API_VERSION_1_1;
    std::vector<const char*> instance_extensions;
#ifdef __ANDROID__
    if (want_surface) {
      std::uint32_t extension_count = 0;
      if (api.enumerate_instance_extension_properties(nullptr, &extension_count, nullptr) != VK_SUCCESS)
        return failed(VK_ERROR_INITIALIZATION_FAILED, "vkEnumerateInstanceExtensionProperties", error);
      std::vector<VkExtensionProperties> available(extension_count);
      if (extension_count != 0 &&
          api.enumerate_instance_extension_properties(nullptr, &extension_count, available.data()) != VK_SUCCESS)
        return failed(VK_ERROR_INITIALIZATION_FAILED, "vkEnumerateInstanceExtensionProperties", error);
      const auto supports = [&available](const char* name) {
        return std::any_of(available.begin(), available.end(), [&name](const auto& extension) {
          return std::string_view(extension.extensionName) == name;
        });
      };
      if (!supports(VK_KHR_SURFACE_EXTENSION_NAME) ||
          !supports(VK_KHR_ANDROID_SURFACE_EXTENSION_NAME)) {
        error = "the Vulkan loader does not provide Android surface extensions";
        return false;
      }
      instance_extensions.push_back(VK_KHR_SURFACE_EXTENSION_NAME);
      instance_extensions.push_back(VK_KHR_ANDROID_SURFACE_EXTENSION_NAME);
    }
#endif
    const char* validation_layer = "VK_LAYER_KHRONOS_validation";
    const char* validation_layers[] = {validation_layer};
    VkInstanceCreateInfo instance_info{};
    instance_info.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    instance_info.pApplicationInfo = &application;
    instance_info.enabledExtensionCount = static_cast<std::uint32_t>(instance_extensions.size());
    instance_info.ppEnabledExtensionNames = instance_extensions.empty() ? nullptr : instance_extensions.data();
    if (configuration.validate) {
      if (!has_validation_layer(api)) { error = "Vulkan validation was requested but is unavailable"; return false; }
      instance_info.enabledLayerCount = 1;
      instance_info.ppEnabledLayerNames = validation_layers;
    }
    const VkResult instance_result = api.create_instance(&instance_info, nullptr, &instance);
    if (instance_result != VK_SUCCESS) return failed(instance_result, "vkCreateInstance", error);
    if (!instance_functions.load(api, instance)) { error = "could not resolve Vulkan instance functions"; return false; }
#ifdef __ANDROID__
    if (want_surface) {
      if (!instance_functions.load_surface(api, instance)) {
        error = "could not resolve Android surface functions";
        return false;
      }
      VkAndroidSurfaceCreateInfoKHR surface_info{};
      surface_info.sType = VK_STRUCTURE_TYPE_ANDROID_SURFACE_CREATE_INFO_KHR;
      surface_info.window = static_cast<ANativeWindow*>(native_window);
      if (instance_functions.vkCreateAndroidSurfaceKHR(instance, &surface_info, nullptr, &surface) != VK_SUCCESS)
        return failed(VK_ERROR_INITIALIZATION_FAILED, "vkCreateAndroidSurfaceKHR", error);
    }
#else
    (void)want_surface;
#endif
    std::uint32_t count = 0;
    if (instance_functions.vkEnumeratePhysicalDevices(instance, &count, nullptr) != VK_SUCCESS || count == 0) {
      error = "no Vulkan physical devices are available";
      return false;
    }
    std::vector<VkPhysicalDevice> devices(count);
    if (instance_functions.vkEnumeratePhysicalDevices(instance, &count, devices.data()) != VK_SUCCESS) {
      error = "could not enumerate Vulkan physical devices";
      return false;
    }
    const auto supports_swapchain = [&](VkPhysicalDevice candidate) {
      if (!want_surface) return true;
      std::uint32_t extension_count = 0;
      if (instance_functions.vkEnumerateDeviceExtensionProperties(candidate, nullptr, &extension_count, nullptr) != VK_SUCCESS)
        return false;
      std::vector<VkExtensionProperties> extensions(extension_count);
      if (extension_count != 0 &&
          instance_functions.vkEnumerateDeviceExtensionProperties(candidate, nullptr, &extension_count,
                                                                  extensions.data()) != VK_SUCCESS)
        return false;
      return std::any_of(extensions.begin(), extensions.end(), [](const auto& extension) {
        return std::string_view(extension.extensionName) == VK_KHR_SWAPCHAIN_EXTENSION_NAME;
      });
    };
    VkPhysicalDevice best = VK_NULL_HANDLE;
    std::uint32_t best_queue_family = 0;
    std::uint32_t best_score = 0;
    for (const auto candidate : devices) {
      if (!supports_swapchain(candidate)) continue;
      VkPhysicalDeviceProperties properties{};
      instance_functions.vkGetPhysicalDeviceProperties(candidate, &properties);
      std::uint32_t family_count = 0;
      instance_functions.vkGetPhysicalDeviceQueueFamilyProperties(candidate, &family_count, nullptr);
      std::vector<VkQueueFamilyProperties> families(family_count);
      instance_functions.vkGetPhysicalDeviceQueueFamilyProperties(candidate, &family_count, families.data());
      bool graphics = false;
      std::uint32_t candidate_queue = 0;
      for (std::uint32_t i = 0; i < family_count; ++i) {
        if ((families[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) == 0) continue;
        if (want_surface) {
          VkBool32 supported = VK_FALSE;
          if (instance_functions.vkGetPhysicalDeviceSurfaceSupportKHR(candidate, i, surface, &supported) != VK_SUCCESS ||
              supported != VK_TRUE) continue;
        }
        graphics = true;
        candidate_queue = i;
        break;
      }
      if (!graphics) continue;
      const std::string_view name(properties.deviceName);
      const bool software = name.find("SwiftShader") != std::string_view::npos ||
                            name.find("llvmpipe") != std::string_view::npos ||
                            name.find("Software") != std::string_view::npos;
      if (configuration.use_software_adapter && !software) continue;
      std::uint32_t score = software ? 1 : 2;
      if (properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU) score += 4;
      if (score > best_score) {
        best = candidate;
        best_queue_family = candidate_queue;
        best_score = score;
        adapter = properties.deviceName;
      }
      if (!configuration.use_software_adapter && best != VK_NULL_HANDLE && score >= 6) break;
    }
    if (best == VK_NULL_HANDLE) { error = "no suitable Vulkan graphics adapter was found"; return false; }
    physical_device = best;
    queue_family = best_queue_family;
    const float priority = 1.0f;
    VkDeviceQueueCreateInfo queue_info{};
    queue_info.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
    queue_info.queueFamilyIndex = queue_family;
    queue_info.queueCount = 1;
    queue_info.pQueuePriorities = &priority;
    const char* swapchain_extension = VK_KHR_SWAPCHAIN_EXTENSION_NAME;
    VkDeviceCreateInfo device_info{};
    device_info.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
    device_info.queueCreateInfoCount = 1;
    device_info.pQueueCreateInfos = &queue_info;
    if (want_surface) {
      device_info.enabledExtensionCount = 1;
      device_info.ppEnabledExtensionNames = &swapchain_extension;
    }
    if (instance_functions.vkCreateDevice(physical_device, &device_info, nullptr, &device) != VK_SUCCESS)
      return failed(VK_ERROR_INITIALIZATION_FAILED, "vkCreateDevice", error);
    if (!functions.load(api, device)) { error = "could not resolve Vulkan device functions"; return false; }
    if (want_surface && !functions.load_surface(api, device)) {
      error = "could not resolve Vulkan swapchain functions";
      return false;
    }
    functions.vkGetDeviceQueue(device, queue_family, 0, &queue);
    VkCommandPoolCreateInfo pool_info{};
    pool_info.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    pool_info.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    pool_info.queueFamilyIndex = queue_family;
    if (functions.vkCreateCommandPool(device, &pool_info, nullptr, &command_pool) != VK_SUCCESS)
      return failed(VK_ERROR_INITIALIZATION_FAILED, "vkCreateCommandPool", error);
    VkCommandBufferAllocateInfo command_info{};
    command_info.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    command_info.commandPool = command_pool;
    command_info.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    command_info.commandBufferCount = 1;
    if (functions.vkAllocateCommandBuffers(device, &command_info, &command_buffer) != VK_SUCCESS)
      return failed(VK_ERROR_INITIALIZATION_FAILED, "vkAllocateCommandBuffers", error);
    VkFenceCreateInfo fence_info{};
    fence_info.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
    if (functions.vkCreateFence(device, &fence_info, nullptr, &fence) != VK_SUCCESS)
      return failed(VK_ERROR_INITIALIZATION_FAILED, "vkCreateFence", error);
    if (want_surface && !create_swapchain(error)) return false;
    return true;
  }

  bool initialize(const GpuConfiguration& configuration, std::string& error) {
    if (initialized) { error = "renderer is already initialized"; return false; }
    headless = configuration.headless && native_window == nullptr;
    if (!headless && native_window == nullptr) {
      error = "a native window is required for surface presentation";
      return false;
    }
    capture = configuration.capture && headless;
    extent = configuration.extent;
    if (extent.width == 0) extent.width = 1280;
    if (extent.height == 0) extent.height = 720;
    shader_directory = configuration.shader_directory;
    if (!initialize_device(configuration, error)) { destroy(); return false; }
    if (!create_render_pass(error) || !create_pipeline(error) || !create_target(error)) {
      destroy();
      return false;
    }
    initialized = true;
    return true;
  }

  bool render(const SceneSubmission& scene, const std::array<float, 16>& view_projection,
              std::string& error) {
    if (!initialized) { error = "renderer is not initialized"; return false; }
    capture_valid = false;
    if (!scene.vertices.empty() && scene.indices.empty()) { error = "indexed scene has vertices but no indices"; return false; }
    if (scene.indices.empty() && (!scene.vertices.empty() || !scene.draws.empty())) {
      error = "indexed scene has geometry but no indices";
      return false;
    }
    if (!scene.indices.empty() && scene.vertices.empty()) {
      error = "indexed scene has indices but no vertices";
      return false;
    }
    for (const auto& draw : scene.draws) {
      if (draw.first_instance != 0 || draw.instance_count != 1) {
        error = "instanced draws are not implemented by this renderer slice";
        return false;
      }
      if (draw.index_count == 0 || static_cast<std::uint64_t>(draw.first_index) + draw.index_count > scene.indices.size()) {
        error = "draw command exceeds the index buffer";
        return false;
      }
    }
    if (!headless) {
      if (swapchain == VK_NULL_HANDLE || image_available == VK_NULL_HANDLE ||
          surface_framebuffers.empty()) {
        error = "surface is not ready for presentation";
        return false;
      }
      const VkResult acquired = functions.vkAcquireNextImageKHR(
          device, swapchain, std::numeric_limits<std::uint64_t>::max(), image_available,
          VK_NULL_HANDLE, &image_index);
      if (acquired == VK_ERROR_OUT_OF_DATE_KHR) {
        error = "Android surface is out of date; recreate the window";
        return false;
      }
      if (acquired != VK_SUCCESS && acquired != VK_SUBOPTIMAL_KHR)
        return failed(acquired, "vkAcquireNextImageKHR", error);
      if (image_index >= surface_framebuffers.size()) {
        error = "swapchain returned an invalid image index";
        return false;
      }
    }
    const VkDeviceSize vertex_bytes = static_cast<VkDeviceSize>(scene.vertices.size()) * sizeof(Vertex);
    const VkDeviceSize index_bytes = static_cast<VkDeviceSize>(scene.indices.size()) * sizeof(std::uint32_t);
    if (!upload_buffer(vertices, vertex_capacity,
                       reinterpret_cast<const std::uint8_t*>(scene.vertices.data()), vertex_bytes,
                       VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, error) ||
        !upload_buffer(indices, index_capacity,
                       reinterpret_cast<const std::uint8_t*>(scene.indices.data()), index_bytes,
                       VK_BUFFER_USAGE_INDEX_BUFFER_BIT, error)) return false;
    if (!begin_commands(error)) return false;
    if (headless) {
      VkImageMemoryBarrier before{};
      before.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
      before.oldLayout = image_layout;
      before.newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
      before.srcQueueFamilyIndex = before.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
      before.image = color.handle;
      before.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
      before.srcAccessMask = image_layout == VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL ? VK_ACCESS_TRANSFER_READ_BIT : 0;
      before.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
      functions.vkCmdPipelineBarrier(command_buffer,
          image_layout == VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL ? VK_PIPELINE_STAGE_TRANSFER_BIT : VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
          VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0, 0, nullptr, 0, nullptr, 1, &before);
    }
    std::array<VkClearValue, 2> clear_values{};
    clear_values[0].color = {{0.025f, 0.04f, 0.07f, 1.0f}};
    clear_values[1].depthStencil = {1.0f, 0};
    VkRenderPassBeginInfo render_pass_info{};
    render_pass_info.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
    render_pass_info.renderPass = render_pass;
    render_pass_info.framebuffer = headless ? framebuffer : surface_framebuffers[image_index];
    render_pass_info.renderArea.extent = {extent.width, extent.height};
    render_pass_info.clearValueCount = static_cast<std::uint32_t>(clear_values.size());
    render_pass_info.pClearValues = clear_values.data();
    functions.vkCmdBeginRenderPass(command_buffer, &render_pass_info, VK_SUBPASS_CONTENTS_INLINE);
    VkViewport viewport{0.0f, 0.0f, static_cast<float>(extent.width), static_cast<float>(extent.height), 0.0f, 1.0f};
    VkRect2D scissor{{0, 0}, {extent.width, extent.height}};
    functions.vkCmdSetViewport(command_buffer, 0, 1, &viewport);
    functions.vkCmdSetScissor(command_buffer, 0, 1, &scissor);
    functions.vkCmdBindPipeline(command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
    if (!scene.indices.empty()) {
      VkBuffer vertex_buffer = vertices.handle;
      VkDeviceSize offset = 0;
      functions.vkCmdBindVertexBuffers(command_buffer, 0, 1, &vertex_buffer, &offset);
      functions.vkCmdBindIndexBuffer(command_buffer, indices.handle, 0, VK_INDEX_TYPE_UINT32);
      functions.vkCmdPushConstants(command_buffer, pipeline_layout, VK_SHADER_STAGE_VERTEX_BIT,
                                 0, kPushConstantBytes, view_projection.data());
      if (scene.draws.empty()) {
        functions.vkCmdDrawIndexed(command_buffer, static_cast<std::uint32_t>(scene.indices.size()), 1, 0, 0, 0);
      } else {
        for (const auto& draw : scene.draws)
          functions.vkCmdDrawIndexed(command_buffer, draw.index_count, 1, draw.first_index, 0, 0);
      }
    }
    functions.vkCmdEndRenderPass(command_buffer);
    if (capture) {
      VkImageMemoryBarrier after{};
      after.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
      after.oldLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
      after.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
      after.srcQueueFamilyIndex = after.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
      after.image = color.handle;
      after.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
      after.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
      after.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
      functions.vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                                   VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &after);
      VkBufferImageCopy copy{};
      copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
      copy.imageExtent = {extent.width, extent.height, 1};
      functions.vkCmdCopyImageToBuffer(command_buffer, color.handle, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                     readback_buffer.handle, 1, &copy);
    }
    const bool result = submit_and_wait(error, !headless);
    if (result && headless)
      image_layout = capture ? VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL :
                               VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    capture_valid = result && capture;
    return result;
  }

  bool readback(std::vector<std::uint8_t>& pixels, std::string& error) {
    if (!capture || !capture_valid || readback_buffer.handle == VK_NULL_HANDLE) {
      error = "no captured headless frame is available";
      return false;
    }
    const VkDeviceSize bytes = static_cast<VkDeviceSize>(extent.width) * extent.height * 4;
    void* mapped = nullptr;
    if (functions.vkMapMemory(device, readback_buffer.memory, 0, bytes, 0, &mapped) != VK_SUCCESS)
      return failed(VK_ERROR_MEMORY_MAP_FAILED, "vkMapMemory", error);
    VkMappedMemoryRange range{};
    range.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE;
    range.memory = readback_buffer.memory;
    range.size = bytes;
    functions.vkInvalidateMappedMemoryRanges(device, 1, &range);
    pixels.resize(static_cast<std::size_t>(bytes));
    std::memcpy(pixels.data(), mapped, static_cast<std::size_t>(bytes));
    functions.vkUnmapMemory(device, readback_buffer.memory);
    return true;
  }
};

VulkanRenderer::VulkanRenderer() : impl_(new Impl) {}
VulkanRenderer::~VulkanRenderer() { delete impl_; }

bool VulkanRenderer::initialize(const GpuConfiguration& configuration, std::string& error) {
  const bool result = impl_->initialize(configuration, error);
  if (result) extent_ = impl_->extent;
  return result;
}

bool VulkanRenderer::create_surface(void* native_window, std::string& error) {
  if (impl_->initialized) {
    error = "provide the native window before initializing the renderer";
    return false;
  }
#ifndef __ANDROID__
  (void)native_window;
  error = "native window surface presentation is only implemented for Android";
  return false;
#else
  if (native_window == nullptr) {
    error = "native window must not be null";
    return false;
  }
  impl_->native_window = native_window;
  return true;
#endif
}

bool VulkanRenderer::resize(RenderExtent extent, std::string& error) {
  if (!impl_->initialized) { error = "renderer is not initialized"; return false; }
  if (extent.width == 0 || extent.height == 0) { error = "render extent must be nonzero"; return false; }
  if (impl_->functions.vkDeviceWaitIdle(impl_->device) != VK_SUCCESS)
    return failed(VK_ERROR_DEVICE_LOST, "vkDeviceWaitIdle", error);
  const auto previous_format = impl_->color_format;
  impl_->extent = extent;
  if (!impl_->headless) {
    impl_->destroy_surface_target();
    if (!impl_->create_swapchain(error) || !impl_->create_target(error)) return false;
    if (previous_format != impl_->color_format) {
      error = "surface color format changed; restart the renderer";
      return false;
    }
  } else if (!impl_->create_target(error)) return false;
  extent_ = impl_->extent;
  return true;
}

bool VulkanRenderer::render(const SceneSubmission& scene, const std::array<float, 16>& view_projection,
                            std::string& error) {
  const bool result = impl_->render(scene, view_projection, error);
  extent_ = impl_->extent;
  return result;
}

bool VulkanRenderer::wait_idle(std::string& error) {
  if (!impl_->initialized) { error = "renderer is not initialized"; return false; }
  if (impl_->functions.vkDeviceWaitIdle(impl_->device) != VK_SUCCESS)
    return failed(VK_ERROR_DEVICE_LOST, "vkDeviceWaitIdle", error);
  return true;
}

void VulkanRenderer::shutdown() { impl_->destroy(); }

bool VulkanRenderer::readback_rgba(std::vector<std::uint8_t>& pixels, std::string& error) {
  return impl_->readback(pixels, error);
}

std::string VulkanRenderer::adapter_name() const { return impl_->adapter; }

}  // namespace obsidian::render
