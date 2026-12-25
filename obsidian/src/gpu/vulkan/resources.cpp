#include "obsidian/gpu/vulkan/resources.hpp"

#include <algorithm>
#include <cstring>

#include "obsidian/base/log.hpp"

namespace obsidian::gpu::vulkan {
namespace {

constexpr VkDeviceSize kBlockSizeSmall = 8ull * 1024ull * 1024ull;
constexpr VkDeviceSize kBlockSizeLarge = 64ull * 1024ull * 1024ull;
// Vulkan requires non-coherent ranges to be aligned to this value when flushing.
constexpr VkDeviceSize kNonCoherentAtomSize = 64;

VkDeviceSize align_up(VkDeviceSize value, VkDeviceSize alignment) {
    if (alignment <= 1) {
        return value;
    }
    return (value + alignment - 1) & ~(alignment - 1);
}

VkFormat to_vk_format(Format format) {
    switch (format) {
        case Format::Rgba8Unorm:
            return VK_FORMAT_R8G8B8A8_UNORM;
        case Format::Rgba8Srgb:
            return VK_FORMAT_R8G8B8A8_SRGB;
        case Format::Bgra8Unorm:
            return VK_FORMAT_B8G8R8A8_UNORM;
        case Format::Bgra8Srgb:
            return VK_FORMAT_B8G8R8A8_SRGB;
        case Format::Rgba16Float:
            return VK_FORMAT_R16G16B16A16_SFLOAT;
        case Format::R8Unorm:
            return VK_FORMAT_R8_UNORM;
        case Format::Depth32Float:
            return VK_FORMAT_D32_SFLOAT;
        case Format::Depth24UnormStencil8:
            return VK_FORMAT_D24_UNORM_S8_UINT;
        case Format::Undefined:
            return VK_FORMAT_UNDEFINED;
    }
    return VK_FORMAT_UNDEFINED;
}

VkImageAspectFlags aspect_of(Format format) {
    return is_depth_format(format) ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT;
}

VkFilter to_vk_filter(FilterMode filter) {
    return filter == FilterMode::Linear ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
}

VkSamplerMipmapMode to_vk_mipmap(SamplerMipmap mode) {
    switch (mode) {
        case SamplerMipmap::None:
        case SamplerMipmap::Nearest:
            return VK_SAMPLER_MIPMAP_MODE_NEAREST;
        case SamplerMipmap::Linear:
            return VK_SAMPLER_MIPMAP_MODE_LINEAR;
    }
    return VK_SAMPLER_MIPMAP_MODE_NEAREST;
}

VkSamplerAddressMode to_vk_address(AddressMode mode) {
    switch (mode) {
        case AddressMode::Repeat:
            return VK_SAMPLER_ADDRESS_MODE_REPEAT;
        case AddressMode::ClampToEdge:
            return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        case AddressMode::MirroredRepeat:
            return VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT;
    }
    return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
}

}  // namespace

// ---------------------------------------------------------------------------------------------
// MemoryAllocator
// ---------------------------------------------------------------------------------------------

MemoryAllocator::MemoryAllocator(Context& context) : context_(context) {}
MemoryAllocator::~MemoryAllocator() { trim(); }

std::uint32_t MemoryAllocator::memory_type_for(const Context& context, MemoryKind kind,
                                               std::uint32_t requirements_mask) {
    const VkPhysicalDeviceMemoryProperties& properties = context.memory_properties;
    const auto find = [&](VkMemoryPropertyFlags required, VkMemoryPropertyFlags rejected) {
        for (std::uint32_t index = 0; index < properties.memoryTypeCount; ++index) {
            if ((requirements_mask & (1u << index)) == 0u) {
                continue;
            }
            const VkMemoryPropertyFlags flags = properties.memoryTypes[index].propertyFlags;
            if ((flags & required) == required && (flags & rejected) == 0) {
                return index;
            }
        }
        return UINT32_MAX;
    };

    switch (kind) {
        case MemoryKind::Upload:
            return find(VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                        VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        case MemoryKind::ReadbackBuffer:
            return find(VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT, 0);
        case MemoryKind::DeviceLocalGpuOnly:
            break;
    }
    const std::uint32_t device_local = find(VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0);
    return device_local != UINT32_MAX ? device_local : 0;
}

base::Result<std::size_t> MemoryAllocator::create_block(std::uint32_t memory_type, VkDeviceSize size,
                                                        MemoryKind kind) {
    VkMemoryAllocateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    info.allocationSize = size;
    info.memoryTypeIndex = memory_type;

    Block block;
    block.memory_type = memory_type;
    block.size = size;
    block.kind = kind;
    if (const VkResult result = context_.api.allocate_memory(context_.device, &info, nullptr,
                                                             &block.memory);
        result != VK_SUCCESS) {
        return error_from("vkAllocateMemory", result);
    }
    const VkMemoryPropertyFlags flags = context_.memory_properties.memoryTypes[memory_type].propertyFlags;
    if ((flags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) != 0u) {
        if (const VkResult result = context_.api.map_memory(context_.device, block.memory, 0,
                                                            VK_WHOLE_SIZE, 0, &block.mapped);
            result != VK_SUCCESS) {
            context_.api.free_memory(context_.device, block.memory, nullptr);
            return error_from("vkMapMemory", result);
        }
    }
    block.regions.push_back(Block::Region{0, size, true});
    blocks_.push_back(std::move(block));
    return blocks_.size() - 1;
}

base::Result<Allocation> MemoryAllocator::allocate(const VkMemoryRequirements& requirements,
                                                   MemoryKind kind, bool linear) {
    const std::uint32_t memory_type =
        memory_type_for(context_, kind, requirements.memoryTypeBits);
    const VkDeviceSize alignment = std::max<VkDeviceSize>(requirements.alignment, 16);

    // Best fit inside an existing block of the right type.
    std::size_t best_block = blocks_.size();
    std::size_t best_region = 0;
    VkDeviceSize best_size = ~VkDeviceSize{0};
    for (std::size_t block_index = 0; block_index < blocks_.size(); ++block_index) {
        Block& block = blocks_[block_index];
        if (block.memory_type != memory_type || block.kind != kind) {
            continue;
        }
        for (std::size_t region_index = 0; region_index < block.regions.size(); ++region_index) {
            const Block::Region& region = block.regions[region_index];
            if (!region.free) {
                continue;
            }
            const VkDeviceSize offset = align_up(region.offset, alignment);
            const VkDeviceSize padding = offset - region.offset;
            if (region.size < padding + requirements.size) {
                continue;
            }
            const VkDeviceSize waste = region.size - requirements.size;
            if (waste < best_size) {
                best_size = waste;
                best_block = block_index;
                best_region = region_index;
            }
        }
    }

    if (best_block == blocks_.size()) {
        // No block fits: create one. Linear (non-optimal) resources get the smaller block so a
        // single large mesh does not reserve 64 MB.
        const VkDeviceSize block_size =
            std::max(requirements.size + alignment,
                     linear ? kBlockSizeSmall : kBlockSizeLarge);
        const auto created = create_block(memory_type, block_size, kind);
        if (!created.ok()) {
            return created.error();
        }
        best_block = created.value();
        best_region = 0;
    }

    Block& block = blocks_[best_block];
    const Block::Region region = block.regions[best_region];
    const VkDeviceSize offset = align_up(region.offset, alignment);
    const VkDeviceSize padding = offset - region.offset;

    // Carve the region: optional alignment padding, the allocation, then the remainder.
    std::vector<Block::Region> replacement;
    if (padding > 0) {
        replacement.push_back(Block::Region{region.offset, padding, true});
    }
    replacement.push_back(Block::Region{offset, requirements.size, false});
    const VkDeviceSize tail = region.size - padding - requirements.size;
    if (tail > 0) {
        replacement.push_back(Block::Region{offset + requirements.size, tail, true});
    }
    block.regions.erase(block.regions.begin() + static_cast<std::ptrdiff_t>(best_region));
    block.regions.insert(block.regions.begin() + static_cast<std::ptrdiff_t>(best_region),
                         replacement.begin(), replacement.end());

    Allocation allocation;
    allocation.memory = block.memory;
    allocation.offset = offset;
    allocation.size = requirements.size;
    allocation.mapped = block.mapped != nullptr
                            ? static_cast<std::uint8_t*>(block.mapped) + offset
                            : nullptr;

    total_allocated_ += requirements.size;
    peak_allocated_ = std::max(peak_allocated_, total_allocated_);
    return allocation;
}

void MemoryAllocator::free(const Allocation& allocation) {
    for (Block& block : blocks_) {
        if (block.memory != allocation.memory) {
            continue;
        }
        for (Block::Region& region : block.regions) {
            if (!region.free && region.offset == allocation.offset &&
                region.size == allocation.size) {
                region.free = true;
                break;
            }
        }
        // Coalesce adjacent free regions so the free list does not fragment over a session.
        std::sort(block.regions.begin(), block.regions.end(),
                  [](const Block::Region& a, const Block::Region& b) { return a.offset < b.offset; });
        for (std::size_t index = 0; index + 1 < block.regions.size();) {
            if (block.regions[index].free && block.regions[index + 1].free &&
                block.regions[index].offset + block.regions[index].size ==
                    block.regions[index + 1].offset) {
                block.regions[index].size += block.regions[index + 1].size;
                block.regions.erase(block.regions.begin() + static_cast<std::ptrdiff_t>(index + 1));
            } else {
                ++index;
            }
        }
        break;
    }
    total_allocated_ = total_allocated_ >= allocation.size ? total_allocated_ - allocation.size : 0;
}

void MemoryAllocator::trim() {
    for (Block& block : blocks_) {
        if (block.memory == VK_NULL_HANDLE) {
            continue;
        }
        if (block.mapped != nullptr) {
            context_.api.unmap_memory(context_.device, block.memory);
        }
        context_.api.free_memory(context_.device, block.memory, nullptr);
    }
    blocks_.clear();
    total_allocated_ = 0;
}

// ---------------------------------------------------------------------------------------------
// ResourceManager
// ---------------------------------------------------------------------------------------------

ResourceManager::ResourceManager(Context& context) : context_(context), allocator_(context) {}
ResourceManager::~ResourceManager() {
    std::vector<BufferHandle> buffer_handles;
    buffers_.for_each([&buffer_handles](BufferHandle handle, BufferResource&) {
        buffer_handles.push_back(handle);
    });
    for (BufferHandle handle : buffer_handles) {
        destroy_buffer(handle);
    }
    std::vector<TextureHandle> texture_handles;
    textures_.for_each([&texture_handles](TextureHandle handle, TextureResource&) {
        texture_handles.push_back(handle);
    });
    for (TextureHandle handle : texture_handles) {
        destroy_texture(handle);
    }
    std::vector<SamplerHandle> sampler_handles;
    samplers_.for_each([&sampler_handles](SamplerHandle handle, VkSampler&) {
        sampler_handles.push_back(handle);
    });
    for (SamplerHandle handle : sampler_handles) {
        destroy_sampler(handle);
    }
}

base::Result<BufferHandle> ResourceManager::create_buffer(const BufferDesc& desc,
                                                          base::ByteSpan initial) {
    VkBufferCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    info.size = desc.size;
    info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if ((desc.usage & to_bits(BufferUsage::Vertex)) != 0u) {
        info.usage |= VK_BUFFER_USAGE_VERTEX_BUFFER_BIT;
    }
    if ((desc.usage & to_bits(BufferUsage::Index)) != 0u) {
        info.usage |= VK_BUFFER_USAGE_INDEX_BUFFER_BIT;
    }
    if ((desc.usage & to_bits(BufferUsage::Uniform)) != 0u) {
        info.usage |= VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT;
    }
    if ((desc.usage & to_bits(BufferUsage::Storage)) != 0u) {
        info.usage |= VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
    }
    if ((desc.usage & to_bits(BufferUsage::TransferSource)) != 0u) {
        info.usage |= VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    }
    if ((desc.usage & to_bits(BufferUsage::TransferDestination)) != 0u ||
        (desc.memory == MemoryKind::Upload && desc.persistent)) {
        info.usage |= VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    }
    if (info.usage == 0) {
        info.usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    }

    BufferResource resource;
    resource.desc = desc;
    if (const VkResult result =
            context_.api.create_buffer(context_.device, &info, nullptr, &resource.buffer);
        result != VK_SUCCESS) {
        return error_from("vkCreateBuffer", result);
    }
    VkMemoryRequirements requirements{};
    context_.api.get_buffer_memory_requirements(context_.device, resource.buffer, &requirements);
    auto allocation = allocator_.allocate(requirements, desc.memory, true);
    if (!allocation.ok()) {
        context_.api.destroy_buffer(context_.device, resource.buffer, nullptr);
        return allocation.error();
    }
    resource.allocation = allocation.value();
    resource.mapped = resource.allocation.mapped;
    if (const VkResult result = context_.api.bind_buffer_memory(context_.device, resource.buffer,
                                                                resource.allocation.memory,
                                                                resource.allocation.offset);
        result != VK_SUCCESS) {
        allocator_.free(resource.allocation);
        context_.api.destroy_buffer(context_.device, resource.buffer, nullptr);
        return error_from("vkBindBufferMemory", result);
    }
    if (!initial.empty() && resource.mapped != nullptr) {
        std::memcpy(resource.mapped, initial.data(), initial.size());
    }
    stats_.buffer_bytes += desc.size;
    return buffers_.insert(std::move(resource));
}

void ResourceManager::destroy_buffer(BufferHandle handle) {
    BufferResource* resource = buffers_.get(handle);
    if (resource == nullptr) {
        return;
    }
    if (resource->buffer != VK_NULL_HANDLE) {
        context_.api.destroy_buffer(context_.device, resource->buffer, nullptr);
    }
    allocator_.free(resource->allocation);
    stats_.buffer_bytes -= resource->desc.size;
    (void)buffers_.erase(handle);
}

base::Status ResourceManager::write_buffer(BufferHandle handle, std::uint64_t offset,
                                           base::ByteSpan data) {
    BufferResource* resource = buffers_.get(handle);
    if (resource == nullptr || resource->mapped == nullptr) {
        return base::Error{base::ErrorCode::InvalidArgument,
                           "buffer is not host-visible or does not exist"};
    }
    if (offset + data.size() > resource->desc.size) {
        return base::Error{base::ErrorCode::InvalidArgument, "write past the buffer end"};
    }
    std::memcpy(static_cast<std::uint8_t*>(resource->mapped) + offset, data.data(), data.size());
    return {};
}

const void* ResourceManager::mapped_pointer(BufferHandle handle) const {
    const BufferResource* resource = buffers_.get(handle);
    return resource != nullptr ? resource->mapped : nullptr;
}

VkBuffer ResourceManager::buffer(BufferHandle handle) const {
    const BufferResource* resource = buffers_.get(handle);
    return resource != nullptr ? resource->buffer : VK_NULL_HANDLE;
}

base::Result<TextureHandle> ResourceManager::create_texture(const TextureDesc& desc) {
    TextureResource resource;
    resource.desc = desc;

    VkImageCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    info.imageType = VK_IMAGE_TYPE_2D;
    info.format = to_vk_format(desc.format);
    info.extent = VkExtent3D{desc.width, desc.height, 1};
    info.mipLevels = desc.mip_levels;
    info.arrayLayers = desc.depth;
    info.samples = VK_SAMPLE_COUNT_1_BIT;
    info.tiling = VK_IMAGE_TILING_OPTIMAL;
    info.usage = 0;
    if (has_usage(desc.usage, TextureUsage::Sampled)) {
        info.usage |= VK_IMAGE_USAGE_SAMPLED_BIT;
    }
    if (has_usage(desc.usage, TextureUsage::ColorAttachment)) {
        info.usage |= VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    }
    if (has_usage(desc.usage, TextureUsage::DepthAttachment)) {
        info.usage |= VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
    }
    if (has_usage(desc.usage, TextureUsage::TransferDestination)) {
        info.usage |= VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    }
    if (has_usage(desc.usage, TextureUsage::Storage)) {
        info.usage |= VK_IMAGE_USAGE_STORAGE_BIT;
    }
    // Mip chains are generated by blitting, which needs both transfer roles.
    if (desc.generate_mips && desc.mip_levels > 1) {
        info.usage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    }
    info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

    if (const VkResult result =
            context_.api.create_image(context_.device, &info, nullptr, &resource.image);
        result != VK_SUCCESS) {
        return error_from("vkCreateImage", result);
    }
    VkMemoryRequirements requirements{};
    context_.api.get_image_memory_requirements(context_.device, resource.image, &requirements);
    auto allocation = allocator_.allocate(requirements, MemoryKind::DeviceLocalGpuOnly, false);
    if (!allocation.ok()) {
        context_.api.destroy_image(context_.device, resource.image, nullptr);
        return allocation.error();
    }
    resource.allocation = allocation.value();
    if (const VkResult result = context_.api.bind_image_memory(context_.device, resource.image,
                                                               resource.allocation.memory,
                                                               resource.allocation.offset);
        result != VK_SUCCESS) {
        allocator_.free(resource.allocation);
        context_.api.destroy_image(context_.device, resource.image, nullptr);
        return error_from("vkBindImageMemory", result);
    }

    VkImageViewCreateInfo view_info{};
    view_info.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    view_info.image = resource.image;
    view_info.viewType = desc.depth > 1 ? VK_IMAGE_VIEW_TYPE_2D_ARRAY : VK_IMAGE_VIEW_TYPE_2D;
    view_info.format = info.format;
    view_info.subresourceRange.aspectMask = aspect_of(desc.format);
    view_info.subresourceRange.levelCount = desc.mip_levels;
    view_info.subresourceRange.layerCount = desc.depth;
    if (const VkResult result = context_.api.create_image_view(context_.device, &view_info,
                                                              nullptr, &resource.view);
        result != VK_SUCCESS) {
        allocator_.free(resource.allocation);
        context_.api.destroy_image(context_.device, resource.image, nullptr);
        return error_from("vkCreateImageView", result);
    }

    stats_.texture_bytes += static_cast<std::uint64_t>(desc.width) * desc.height * desc.depth *
                            format_bytes_per_pixel(desc.format);
    return textures_.insert(std::move(resource));
}

void ResourceManager::destroy_texture(TextureHandle handle) {
    TextureResource* resource = textures_.get(handle);
    if (resource == nullptr) {
        return;
    }
    if (resource->view != VK_NULL_HANDLE) {
        context_.api.destroy_image_view(context_.device, resource->view, nullptr);
    }
    if (resource->image != VK_NULL_HANDLE) {
        context_.api.destroy_image(context_.device, resource->image, nullptr);
    }
    allocator_.free(resource->allocation);
    stats_.texture_bytes -= static_cast<std::uint64_t>(resource->desc.width) *
                            resource->desc.height * resource->desc.depth *
                            format_bytes_per_pixel(resource->desc.format);
    (void)textures_.erase(handle);
}

base::Status ResourceManager::upload_texture(TextureHandle handle, base::ByteSpan pixels,
                                             std::uint32_t mip, std::uint32_t layer) {
    TextureResource* resource = textures_.get(handle);
    if (resource == nullptr) {
        return base::Error{base::ErrorCode::InvalidArgument, "upload to an unknown texture"};
    }
    const std::uint32_t mip_width = std::max(1u, resource->desc.width >> mip);
    const std::uint32_t mip_height = std::max(1u, resource->desc.height >> mip);
    const std::uint64_t expected = static_cast<std::uint64_t>(mip_width) * mip_height *
                                   format_bytes_per_pixel(resource->desc.format);
    if (pixels.size() != expected) {
        return base::Error{base::ErrorCode::InvalidArgument,
                           "texture upload size does not match the mip dimensions"};
    }

    VkBufferCreateInfo buffer_info{};
    buffer_info.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    buffer_info.size = pixels.size();
    buffer_info.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    PendingUpload upload;
    if (const VkResult result = context_.api.create_buffer(context_.device, &buffer_info, nullptr,
                                                           &upload.staging);
        result != VK_SUCCESS) {
        return error_from("vkCreateBuffer(staging)", result);
    }
    VkMemoryRequirements requirements{};
    context_.api.get_buffer_memory_requirements(context_.device, upload.staging, &requirements);
    auto allocation = allocator_.allocate(requirements, MemoryKind::Upload, true);
    if (!allocation.ok()) {
        context_.api.destroy_buffer(context_.device, upload.staging, nullptr);
        return allocation.error();
    }
    upload.allocation = allocation.value();
    if (upload.allocation.mapped != nullptr) {
        std::memcpy(upload.allocation.mapped, pixels.data(), pixels.size());
    }
    if (const VkResult result = context_.api.bind_buffer_memory(context_.device, upload.staging,
                                                               upload.allocation.memory,
                                                               upload.allocation.offset);
        result != VK_SUCCESS) {
        allocator_.free(upload.allocation);
        context_.api.destroy_buffer(context_.device, upload.staging, nullptr);
        return error_from("vkBindBufferMemory(staging)", result);
    }
    upload.image = resource->image;
    upload.mip = mip;
    upload.layer = layer;
    upload.width = mip_width;
    upload.height = mip_height;
    resource->initialized = true;
    pending_uploads_.push_back(upload);
    return {};
}

std::vector<VkBuffer> ResourceManager::flush_uploads(VkCommandBuffer command_buffer) {
    std::vector<VkBuffer> staged;
    if (pending_uploads_.empty() || command_buffer == VK_NULL_HANDLE) {
        return staged;
    }
    for (PendingUpload& upload : pending_uploads_) {
        VkImageMemoryBarrier to_transfer{};
        to_transfer.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        to_transfer.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        to_transfer.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        to_transfer.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        to_transfer.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        to_transfer.image = upload.image;
        to_transfer.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        to_transfer.subresourceRange.baseMipLevel = upload.mip;
        to_transfer.subresourceRange.levelCount = 1;
        to_transfer.subresourceRange.baseArrayLayer = upload.layer;
        to_transfer.subresourceRange.layerCount = 1;
        to_transfer.srcAccessMask = 0;
        to_transfer.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        context_.api.cmd_pipeline_barrier(command_buffer, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                                          VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0,
                                          nullptr, 1, &to_transfer);

        VkBufferImageCopy region{};
        region.bufferOffset = 0;
        region.bufferRowLength = 0;
        region.bufferImageHeight = 0;
        region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        region.imageSubresource.mipLevel = upload.mip;
        region.imageSubresource.baseArrayLayer = upload.layer;
        region.imageSubresource.layerCount = 1;
        region.imageExtent = VkExtent3D{upload.width, upload.height, 1};
        context_.api.cmd_copy_buffer_to_image(command_buffer, upload.staging, upload.image,
                                              VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);

        VkImageMemoryBarrier to_shader = to_transfer;
        to_shader.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        to_shader.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        to_shader.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        to_shader.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        context_.api.cmd_pipeline_barrier(command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                          VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 0,
                                          nullptr, 1, &to_shader);

        staged.push_back(upload.staging);
        live_staging_.emplace_back(upload.staging, upload.allocation);
    }
    pending_uploads_.clear();
    return staged;
}

void ResourceManager::release_staging() {
    for (auto& [buffer, allocation] : live_staging_) {
        context_.api.destroy_buffer(context_.device, buffer, nullptr);
        allocator_.free(allocation);
    }
    live_staging_.clear();
}

base::Result<SamplerHandle> ResourceManager::create_sampler(const SamplerDesc& desc) {
    VkSamplerCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    info.magFilter = to_vk_filter(desc.mag_filter);
    info.minFilter = to_vk_filter(desc.min_filter);
    info.mipmapMode = to_vk_mipmap(desc.mipmap);
    info.addressModeU = to_vk_address(desc.address_u);
    info.addressModeV = to_vk_address(desc.address_v);
    info.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    info.maxAnisotropy = desc.max_anisotropy;
    info.compareEnable = desc.compare ? VK_TRUE : VK_FALSE;
    info.compareOp = VK_COMPARE_OP_GREATER_OR_EQUAL;
    info.maxLod = VK_LOD_CLAMP_NONE;

    VkSampler sampler = VK_NULL_HANDLE;
    if (const VkResult result =
            context_.api.create_sampler(context_.device, &info, nullptr, &sampler);
        result != VK_SUCCESS) {
        return error_from("vkCreateSampler", result);
    }
    return samplers_.insert(sampler);
}

VkSampler ResourceManager::sampler(SamplerHandle handle) const {
    const VkSampler* value = samplers_.get(handle);
    return value != nullptr ? *value : VK_NULL_HANDLE;
}

void ResourceManager::destroy_sampler(SamplerHandle handle) {
    if (VkSampler* value = samplers_.get(handle)) {
        context_.api.destroy_sampler(context_.device, *value, nullptr);
        (void)samplers_.erase(handle);
    }
}

VkImageView ResourceManager::image_view(TextureHandle handle) const {
    const TextureResource* resource = textures_.get(handle);
    return resource != nullptr ? resource->view : VK_NULL_HANDLE;
}

VkImage ResourceManager::image(TextureHandle handle) const {
    const TextureResource* resource = textures_.get(handle);
    return resource != nullptr ? resource->image : VK_NULL_HANDLE;
}

}  // namespace obsidian::gpu::vulkan
