// GPU resource management: the memory allocator plus buffer, texture and sampler objects.
//
// Mobile memory is the binding constraint, so the allocator suballocates from a small number of
// large `VkDeviceMemory` blocks, one per memory type, with size-classed free lists and
// best-fit reuse. Allocating one `VkDeviceMemory` per buffer (the naive approach) stalls a
// mobile driver: Mali and Adreno both cap allocations per process well below what a streaming
// chunk pipeline needs, and every `vkAllocateMemory` can block the driver's internal lock.
#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

#include <vulkan/vulkan.h>

#include "obsidian/base/handle.hpp"
#include "obsidian/base/result.hpp"
#include "obsidian/gpu/device.hpp"
#include "obsidian/gpu/vulkan/vulkan_context.hpp"

namespace obsidian::gpu::vulkan {

// One region of a memory block handed out to a resource.
struct Allocation {
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkDeviceSize offset = 0;
    VkDeviceSize size = 0;
    void* mapped = nullptr;  // valid only for host-visible kinds
};

class MemoryAllocator {
public:
    explicit MemoryAllocator(Context& context);
    ~MemoryAllocator();
    MemoryAllocator(const MemoryAllocator&) = delete;
    MemoryAllocator& operator=(const MemoryAllocator&) = delete;

    [[nodiscard]] base::Result<Allocation> allocate(const VkMemoryRequirements& requirements,
                                                    MemoryKind kind, bool linear);
    void free(const Allocation& allocation);

    [[nodiscard]] std::uint64_t total_allocated() const noexcept { return total_allocated_; }
    [[nodiscard]] std::uint64_t peak_allocated() const noexcept { return peak_allocated_; }
    // Releases empty blocks back to the driver. Called when a world unloads.
    void trim();

private:
    struct Block {
        VkDeviceMemory memory = VK_NULL_HANDLE;
        std::uint32_t memory_type = 0;
        VkDeviceSize size = 0;
        void* mapped = nullptr;
        MemoryKind kind = MemoryKind::DeviceLocalGpuOnly;
        struct Region {
            VkDeviceSize offset = 0;
            VkDeviceSize size = 0;
            bool free = true;
        };
        std::vector<Region> regions;
    };

    [[nodiscard]] base::Result<std::size_t> create_block(std::uint32_t memory_type,
                                                         VkDeviceSize size, MemoryKind kind);
public:
    // Picks the memory type index a kind maps to. Public because the device resolves its three
    // kinds once at startup and the swapchain's headless target needs the device-local one.
    [[nodiscard]] static std::uint32_t memory_type_for(const Context& context, MemoryKind kind,
                                                       std::uint32_t requirements_mask);

private:

    Context& context_;
    std::vector<Block> blocks_;
    std::uint64_t total_allocated_ = 0;
    std::uint64_t peak_allocated_ = 0;
};

// Owns every VkBuffer/VkImage/VkSampler the client creates, keyed by the RHI's handles so the
// renderer never sees a Vulkan object.
class ResourceManager {
public:
    explicit ResourceManager(Context& context);
    ~ResourceManager();
    ResourceManager(const ResourceManager&) = delete;
    ResourceManager& operator=(const ResourceManager&) = delete;

    [[nodiscard]] base::Result<BufferHandle> create_buffer(const BufferDesc& desc,
                                                           base::ByteSpan initial);
    void destroy_buffer(BufferHandle handle);
    [[nodiscard]] base::Status write_buffer(BufferHandle handle, std::uint64_t offset,
                                            base::ByteSpan data);
    [[nodiscard]] VkBuffer buffer(BufferHandle handle) const;
    // Host pointer for host-visible buffers; null for device-local ones.
    [[nodiscard]] const void* mapped_pointer(BufferHandle handle) const;

    [[nodiscard]] base::Result<TextureHandle> create_texture(const TextureDesc& desc);
    void destroy_texture(TextureHandle handle);
    [[nodiscard]] base::Status upload_texture(TextureHandle handle, base::ByteSpan pixels,
                                              std::uint32_t mip, std::uint32_t layer);
    [[nodiscard]] VkImageView image_view(TextureHandle handle) const;
    [[nodiscard]] VkImage image(TextureHandle handle) const;

    [[nodiscard]] base::Result<SamplerHandle> create_sampler(const SamplerDesc& desc);
    [[nodiscard]] VkSampler sampler(SamplerHandle handle) const;
    void destroy_sampler(SamplerHandle handle);

    [[nodiscard]] const DeviceStatistics& statistics() const noexcept { return stats_; }
    [[nodiscard]] MemoryAllocator& allocator() noexcept { return allocator_; }

    // Records pending image uploads into `command_buffer` and returns the staging buffers that
    // must live until the submission completes. Called once per frame before recording passes.
    [[nodiscard]] std::vector<VkBuffer> flush_uploads(VkCommandBuffer command_buffer);
    void release_staging();

private:
    struct BufferResource {
        VkBuffer buffer = VK_NULL_HANDLE;
        Allocation allocation;
        BufferDesc desc;
        void* mapped = nullptr;
    };
    struct TextureResource {
        VkImage image = VK_NULL_HANDLE;
        VkImageView view = VK_NULL_HANDLE;
        Allocation allocation;
        TextureDesc desc;
        bool initialized = false;
    };
    struct PendingUpload {
        VkBuffer staging = VK_NULL_HANDLE;
        Allocation allocation;
        VkImage image = VK_NULL_HANDLE;
        std::uint32_t mip = 0;
        std::uint32_t layer = 0;
        std::uint32_t width = 0;
        std::uint32_t height = 0;
    };

    Context& context_;
    MemoryAllocator allocator_;
    base::Pool<BufferResource, base::BufferTag> buffers_;
    base::Pool<TextureResource, base::TextureTag> textures_;
    base::Pool<VkSampler, base::SamplerTag> samplers_;
    std::vector<PendingUpload> pending_uploads_;
    std::vector<std::pair<VkBuffer, Allocation>> live_staging_;
    DeviceStatistics stats_;
};

}  // namespace obsidian::gpu::vulkan
