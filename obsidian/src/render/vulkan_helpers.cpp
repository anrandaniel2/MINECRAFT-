#include "vulkan_helpers.hpp"

#include <stdexcept>
#include <string>

namespace obsidian::render::detail {
namespace {
std::uint32_t memory_type(VkPhysicalDevice physical, std::uint32_t bits,
                          VkMemoryPropertyFlags flags) {
    VkPhysicalDeviceMemoryProperties properties{};
    vkGetPhysicalDeviceMemoryProperties(physical, &properties);
    for (std::uint32_t i = 0; i < properties.memoryTypeCount; ++i)
        if ((bits & (1u << i)) && (properties.memoryTypes[i].propertyFlags & flags) == flags)
            return i;
    throw std::runtime_error("no suitable Vulkan memory type");
}
} // namespace

void vk(VkResult value, const char* operation) {
    if (value != VK_SUCCESS)
        throw std::runtime_error(std::string(operation) + " failed: " + std::to_string(value));
}

Buffer buffer(VkDevice device, VkPhysicalDevice physical, VkDeviceSize size,
              VkBufferUsageFlags usage, VkMemoryPropertyFlags flags) {
    Buffer out;
    out.size = size;
    try {
        VkBufferCreateInfo create{};
        create.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
        create.size = size;
        create.usage = usage;
        create.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        vk(vkCreateBuffer(device, &create, nullptr, &out.buffer), "vkCreateBuffer");
        VkMemoryRequirements requirements{};
        vkGetBufferMemoryRequirements(device, out.buffer, &requirements);
        VkMemoryAllocateInfo allocate{};
        allocate.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
        allocate.allocationSize = requirements.size;
        allocate.memoryTypeIndex = memory_type(physical, requirements.memoryTypeBits, flags);
        vk(vkAllocateMemory(device, &allocate, nullptr, &out.memory), "vkAllocateMemory buffer");
        vk(vkBindBufferMemory(device, out.buffer, out.memory, 0), "vkBindBufferMemory");
        if (flags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT)
            vk(vkMapMemory(device, out.memory, 0, size, 0, &out.mapped), "vkMapMemory");
        return out;
    } catch (...) {
        destroy(device, out);
        throw;
    }
}

void destroy(VkDevice device, Buffer& value) {
    if (value.buffer)
        vkDestroyBuffer(device, value.buffer, nullptr);
    if (value.memory) {
        if (value.mapped)
            vkUnmapMemory(device, value.memory);
        vkFreeMemory(device, value.memory, nullptr);
    }
    value = {};
}

Image image(VkDevice device, VkPhysicalDevice physical, std::uint32_t width, std::uint32_t height,
            VkFormat format, VkImageUsageFlags usage) {
    Image out;
    try {
        VkImageCreateInfo create{};
        create.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
        create.imageType = VK_IMAGE_TYPE_2D;
        create.format = format;
        create.extent = {width, height, 1};
        create.mipLevels = 1;
        create.arrayLayers = 1;
        create.samples = VK_SAMPLE_COUNT_1_BIT;
        create.tiling = VK_IMAGE_TILING_OPTIMAL;
        create.usage = usage;
        create.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        create.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        vk(vkCreateImage(device, &create, nullptr, &out.image), "vkCreateImage");
        VkMemoryRequirements requirements{};
        vkGetImageMemoryRequirements(device, out.image, &requirements);
        VkMemoryAllocateInfo allocate{};
        allocate.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
        allocate.allocationSize = requirements.size;
        allocate.memoryTypeIndex =
            memory_type(physical, requirements.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        vk(vkAllocateMemory(device, &allocate, nullptr, &out.memory), "vkAllocateMemory image");
        vk(vkBindImageMemory(device, out.image, out.memory, 0), "vkBindImageMemory");
        VkImageViewCreateInfo view{};
        view.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        view.image = out.image;
        view.viewType = VK_IMAGE_VIEW_TYPE_2D;
        view.format = format;
        view.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        vk(vkCreateImageView(device, &view, nullptr, &out.view), "vkCreateImageView");
        return out;
    } catch (...) {
        destroy(device, out);
        throw;
    }
}

void destroy(VkDevice device, Image& value) {
    if (value.view)
        vkDestroyImageView(device, value.view, nullptr);
    if (value.image)
        vkDestroyImage(device, value.image, nullptr);
    if (value.memory)
        vkFreeMemory(device, value.memory, nullptr);
    value = {};
}

void barrier(VkCommandBuffer command, VkImage image, VkImageLayout from, VkImageLayout to,
             VkAccessFlags source, VkAccessFlags destination, VkPipelineStageFlags source_stage,
             VkPipelineStageFlags destination_stage) {
    VkImageMemoryBarrier value{};
    value.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    value.srcAccessMask = source;
    value.dstAccessMask = destination;
    value.oldLayout = from;
    value.newLayout = to;
    value.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    value.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    value.image = image;
    value.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    vkCmdPipelineBarrier(command, source_stage, destination_stage, 0, 0, nullptr, 0, nullptr, 1,
                         &value);
}

VkShaderModule module(VkDevice device, const std::uint32_t* data, std::size_t size) {
    VkShaderModuleCreateInfo create{};
    create.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
    create.codeSize = size;
    create.pCode = data;
    VkShaderModule out{};
    vk(vkCreateShaderModule(device, &create, nullptr, &out), "vkCreateShaderModule");
    return out;
}

} // namespace obsidian::render::detail
