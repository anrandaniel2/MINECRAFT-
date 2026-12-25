#pragma once

#include <cstddef>
#include <cstdint>
#include <vulkan/vulkan.h>

namespace obsidian::render::detail {

struct Buffer {
    VkBuffer buffer{};
    VkDeviceMemory memory{};
    void* mapped{};
    VkDeviceSize size{};
};
struct Image {
    VkImage image{};
    VkDeviceMemory memory{};
    VkImageView view{};
};

void vk(VkResult value, const char* operation);
Buffer buffer(VkDevice device, VkPhysicalDevice physical, VkDeviceSize size,
              VkBufferUsageFlags usage, VkMemoryPropertyFlags flags);
void destroy(VkDevice device, Buffer& value);
Image image(VkDevice device, VkPhysicalDevice physical, std::uint32_t width, std::uint32_t height,
            VkFormat format, VkImageUsageFlags usage);
void destroy(VkDevice device, Image& value);
void barrier(VkCommandBuffer command, VkImage image, VkImageLayout from, VkImageLayout to,
             VkAccessFlags source, VkAccessFlags destination, VkPipelineStageFlags source_stage,
             VkPipelineStageFlags destination_stage);
VkShaderModule module(VkDevice device, const std::uint32_t* data, std::size_t size);

} // namespace obsidian::render::detail
