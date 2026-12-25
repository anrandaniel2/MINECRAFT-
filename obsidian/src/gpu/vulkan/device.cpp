#include "obsidian/gpu/vulkan/device.hpp"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <cstring>

#include "obsidian/base/log.hpp"
#include "obsidian/gpu/vertex.hpp"

namespace obsidian::gpu::vulkan {
namespace {

constexpr const char* kValidationLayer = "VK_LAYER_KHRONOS_validation";
constexpr std::uint64_t kFrameUniformSize = sizeof(FrameUniforms);

}  // namespace

bool validation_enabled() noexcept {
    const char* value = std::getenv("OBSIDIAN_VULKAN_VALIDATION");
    return value != nullptr && value[0] != '0';
}

// -------------------------------------------------------------------------------------------
// Encoder
// -------------------------------------------------------------------------------------------
class VulkanDevice::Encoder final : public CommandEncoder {
public:
    explicit Encoder(VulkanDevice& device) : device_(device) {}

    void set_viewport(Rect2D viewport) override {
        VkViewport vk_viewport{};
        vk_viewport.x = static_cast<float>(viewport.offset.x);
        vk_viewport.y = static_cast<float>(viewport.offset.y);
        vk_viewport.width = static_cast<float>(viewport.extent.width);
        vk_viewport.height = static_cast<float>(viewport.extent.height);
        vk_viewport.minDepth = 0.0f;
        vk_viewport.maxDepth = 1.0f;
        device_.context_.api.cmd_set_viewport(device_.command_buffer(), 0, 1, &vk_viewport);
    }

    void set_scissor(Rect2D scissor) override {
        VkRect2D vk_scissor{};
        vk_scissor.offset = VkOffset2D{scissor.offset.x, scissor.offset.y};
        vk_scissor.extent = VkExtent2D{scissor.extent.width, scissor.extent.height};
        device_.context_.api.cmd_set_scissor(device_.command_buffer(), 0, 1, &vk_scissor);
    }

    void bind_pipeline(PipelineHandle pipeline) override {
        device_.bound_pipeline_ = pipeline;
        device_.bound_vk_pipeline_ = device_.pipelines_->pipeline(pipeline);
        if (device_.bound_vk_pipeline_ == VK_NULL_HANDLE) {
            OBS_ERROR("vulkan", "bind_pipeline with an unknown handle");
            return;
        }
        device_.context_.api.cmd_bind_pipeline(device_.command_buffer(),
                                               VK_PIPELINE_BIND_POINT_GRAPHICS,
                                               device_.bound_vk_pipeline_);
    }

    void bind_vertex_buffer(BufferHandle buffer, std::uint64_t offset) override {
        device_.bound_vertex_buffer_ = buffer;
        device_.bound_vertex_offset_ = offset;
    }

    void bind_index_buffer(BufferHandle buffer, std::uint64_t offset, IndexType type) override {
        device_.bound_index_buffer_ = buffer;
        device_.bound_index_offset_ = offset;
        device_.bound_index_type_ =
            type == IndexType::Uint16 ? VK_INDEX_TYPE_UINT16 : VK_INDEX_TYPE_UINT32;
    }

    void bind_uniform_buffer(std::uint32_t slot, BufferHandle buffer, std::uint64_t offset,
                             std::uint64_t size) override {
        if (slot != 0) {
            return;
        }
        FrameResources& frame = device_.frames_[device_.frame_slot_];
        const void* source = device_.resources_->mapped_pointer(buffer);
        if (source == nullptr || frame.uniform_mapped == nullptr || size != kFrameUniformSize) {
            OBS_ERROR("vulkan", "frame uniform binding needs a host-visible block of %llu bytes",
                      static_cast<unsigned long long>(kFrameUniformSize));
            return;
        }
        std::memcpy(frame.uniform_mapped,
                    static_cast<const std::uint8_t*>(source) + offset,
                    static_cast<std::size_t>(kFrameUniformSize));
        device_.uniform_bound_ = true;
        // The frame set is written once per pass: the buffer, range and dynamic offset never
        // change while a frame is recorded.
        VkDescriptorBufferInfo buffer_info{};
        buffer_info.buffer = device_.resources_->buffer(frame.uniform_buffer);
        buffer_info.offset = 0;
        buffer_info.range = kFrameUniformSize;

        VkWriteDescriptorSet write{};
        write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        write.dstSet = frame.frame_set;
        write.dstBinding = 0;
        write.descriptorCount = 1;
        write.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
        write.pBufferInfo = &buffer_info;
        device_.context_.api.update_descriptor_sets(device_.context_.device, 1, &write, 0, nullptr);

        const std::uint32_t dynamic_offset = 0;
        const VkDescriptorSet sets[2] = {frame.frame_set, device_.pass_texture_set_};
        device_.context_.api.cmd_bind_descriptor_sets(
            device_.command_buffer(), VK_PIPELINE_BIND_POINT_GRAPHICS,
            device_.pipelines_->pipeline_layout(), 0, device_.pass_texture_set_ == VK_NULL_HANDLE ? 1u : 2u,
            sets, 1, &dynamic_offset);
    }

    void bind_texture(std::uint32_t slot, TextureHandle texture, SamplerHandle sampler) override {
        if (slot >= 16) {
            return;
        }
        device_.bound_textures_[slot] = texture;
        if (sampler.valid()) {
            device_.bound_sampler_ = sampler;
        }
        device_.texture_set_dirty_ = true;
    }

    void push_constants(const void* data, std::size_t size) override {
        if (data == nullptr || size > sizeof(DrawPushConstants)) {
            return;
        }
        device_.context_.api.cmd_push_constants(device_.command_buffer(),
                                                device_.pipelines_->pipeline_layout(),
                                                VK_SHADER_STAGE_VERTEX_BIT |
                                                    VK_SHADER_STAGE_FRAGMENT_BIT,
                                                0, static_cast<std::uint32_t>(size), data);
    }

    void draw(std::uint32_t vertex_count, std::uint32_t first_vertex,
              std::uint32_t instance_count) override {
        if (!prepare_draw()) {
            return;
        }
        const VkBuffer buffers[1] = {device_.resources_->buffer(device_.bound_vertex_buffer_)};
        const VkDeviceSize offsets[1] = {device_.bound_vertex_offset_};
        device_.context_.api.cmd_bind_vertex_buffers(device_.command_buffer(), 0, 1, buffers,
                                                     offsets);
        device_.context_.api.cmd_draw(device_.command_buffer(), vertex_count, instance_count,
                                      first_vertex, 0);
        device_.stats_.draw_calls += 1;
    }

    void draw_indexed(std::uint32_t index_count, std::uint32_t first_index,
                      std::int32_t vertex_offset, std::uint32_t instance_count) override {
        if (!prepare_draw()) {
            return;
        }
        if (device_.bound_vertex_buffer_.valid()) {
            const VkBuffer buffers[1] = {
                device_.resources_->buffer(device_.bound_vertex_buffer_)};
            const VkDeviceSize offsets[1] = {device_.bound_vertex_offset_};
            device_.context_.api.cmd_bind_vertex_buffers(device_.command_buffer(), 0, 1, buffers,
                                                        offsets);
        }
        device_.context_.api.cmd_bind_index_buffer(
            device_.command_buffer(), device_.resources_->buffer(device_.bound_index_buffer_),
            device_.bound_index_offset_, device_.bound_index_type_);
        device_.context_.api.cmd_draw_indexed(device_.command_buffer(), index_count,
                                              instance_count, first_index, vertex_offset, 0);
        device_.stats_.draw_calls += 1;
    }

private:
    bool prepare_draw() {
        if (!device_.pass_open_) {
            OBS_ERROR("vulkan", "draw outside a render pass");
            return false;
        }
        if (device_.bound_vk_pipeline_ == VK_NULL_HANDLE) {
            OBS_ERROR("vulkan", "draw without a pipeline");
            return false;
        }
        if (device_.texture_set_dirty_) {
            device_.update_texture_set();
        }
        return true;
    }

    VulkanDevice& device_;
};

// -------------------------------------------------------------------------------------------
// Lifecycle
// -------------------------------------------------------------------------------------------

VulkanDevice::VulkanDevice(const ShaderLibrary& shaders) : shaders_(shaders) {}

VulkanDevice::~VulkanDevice() {
    if (context_.device != VK_NULL_HANDLE) {
        context_.api.device_wait_idle(context_.device);
    }
    if (readback_buffer_.valid() && resources_ != nullptr) {
        resources_->destroy_buffer(readback_buffer_);
        readback_buffer_ = BufferHandle{};
    }
    if (depth_target_.valid() && resources_ != nullptr) {
        resources_->destroy_texture(depth_target_);
        depth_target_ = TextureHandle{};
    }
    for (auto& [key, framebuffer] : framebuffers_) {
        (void)key;
        if (context_.device != VK_NULL_HANDLE) {
            context_.api.destroy_framebuffer(context_.device, framebuffer, nullptr);
        }
    }
    framebuffers_.clear();
    destroy_frame_resources();
    pipelines_.reset();
    swapchain_.reset();
    resources_.reset();
    if (context_.device != VK_NULL_HANDLE) {
        context_.api.destroy_device(context_.device, nullptr);
        context_.device = VK_NULL_HANDLE;
    }
    if (context_.instance != VK_NULL_HANDLE) {
        context_.api.destroy_instance(context_.instance, nullptr);
        context_.instance = VK_NULL_HANDLE;
    }
}

base::Result<std::unique_ptr<VulkanDevice>> VulkanDevice::create(const VulkanDeviceOptions& options,
                                                                 const ShaderLibrary& shaders) {
    auto api = load_api();
    if (!api.ok()) {
        return api.error();
    }
    auto device = std::unique_ptr<VulkanDevice>(new VulkanDevice(shaders));
    device->context_.api = api.value();
    if (auto status = device->create_instance(options); !status.ok()) {
        return status.error();
    }
    if (auto status = device->pick_physical_device(); !status.ok()) {
        return status.error();
    }
    if (auto status = device->create_logical_device(options); !status.ok()) {
        return status.error();
    }
    device->resolve_capabilities();
    device->resources_ = std::make_unique<ResourceManager>(device->context_);
    auto swapchain = std::make_unique<Swapchain>(device->context_,
                                                 base::Result<Format>{options.preferred_format});
    if (auto status = swapchain->create(options.surface); !status.ok()) {
        return status.error();
    }
    device->swapchain_ = std::move(swapchain);
    device->pipelines_ = std::make_unique<PipelineLibrary>(device->context_, *device->resources_,
                                                           shaders);
    device->pipelines_->set_color_format(device->swapchain_->format());
    device->frames_in_flight_ = std::max(1u, std::min(options.frames_in_flight, 3u));
    if (auto status = device->create_frame_resources(); !status.ok()) {
        return status.error();
    }
    device->encoder_ = std::make_unique<Encoder>(*device);
    OBS_INFO("vulkan", "%s ready: %s, %s, %ux%u", options.application_name.c_str(),
             device->caps_.device_name.c_str(),
             std::string{to_string(device->caps_.family)}.c_str(),
             device->swapchain_->extent().width, device->swapchain_->extent().height);
    return device;
}

base::Status VulkanDevice::create_instance(const VulkanDeviceOptions& options) {
    VkApplicationInfo application{};
    application.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    application.pApplicationName = options.application_name.c_str();
    application.applicationVersion = VK_MAKE_VERSION(0, 1, 0);
    application.pEngineName = "Obsidian";
    application.engineVersion = VK_MAKE_VERSION(0, 1, 0);
    application.apiVersion = kRequiredApiVersion;

    std::vector<const char*> extensions;
    // Instance-level surface extensions are optional: without them the device renders offscreen.
    if (context_.api.enumerate_instance_extension_properties != nullptr) {
        std::uint32_t count = 0;
        (void)context_.api.enumerate_instance_extension_properties(nullptr, &count, nullptr);
        std::vector<VkExtensionProperties> available(count);
        if (count > 0) {
            (void)context_.api.enumerate_instance_extension_properties(nullptr, &count,
                                                                      available.data());
        }
        const auto has = [&available](const char* name) {
            for (const VkExtensionProperties& extension : available) {
                if (std::strcmp(extension.extensionName, name) == 0) {
                    return true;
                }
            }
            return false;
        };
        if (has(VK_KHR_SURFACE_EXTENSION_NAME)) {
            extensions.push_back(VK_KHR_SURFACE_EXTENSION_NAME);
        }
        const char* platform_extension = nullptr;
        switch (options.surface.kind) {
            case SurfaceInfo::Kind::AndroidNativeWindow:
                platform_extension = "VK_KHR_android_surface";
                break;
            case SurfaceInfo::Kind::Xlib:
                platform_extension = "VK_KHR_xlib_surface";
                break;
            case SurfaceInfo::Kind::Wayland:
                platform_extension = "VK_KHR_wayland_surface";
                break;
            case SurfaceInfo::Kind::Win32:
                platform_extension = "VK_KHR_win32_surface";
                break;
            case SurfaceInfo::Kind::Metal:
                platform_extension = "VK_EXT_metal_surface";
                break;
            case SurfaceInfo::Kind::Headless:
                break;
        }
        if (platform_extension != nullptr && has(platform_extension)) {
            extensions.push_back(platform_extension);
        }
        if (validation_enabled() && has(VK_EXT_DEBUG_UTILS_EXTENSION_NAME)) {
            extensions.push_back(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
            context_.supports_debug_labels = true;
        }
    }

    std::vector<const char*> layers;
    if (validation_enabled() || options.enable_validation) {
        layers.push_back(kValidationLayer);
    }

    VkInstanceCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    info.pApplicationInfo = &application;
    info.enabledExtensionCount = static_cast<std::uint32_t>(extensions.size());
    info.ppEnabledExtensionNames = extensions.empty() ? nullptr : extensions.data();
    info.enabledLayerCount = static_cast<std::uint32_t>(layers.size());
    info.ppEnabledLayerNames = layers.empty() ? nullptr : layers.data();

    if (const VkResult result =
            context_.api.create_instance(&info, nullptr, &context_.instance);
        result != VK_SUCCESS) {
        if (!layers.empty()) {
            // A validation layer that is not installed must not stop a release build.
            OBS_WARN("vulkan", "instance creation failed with validation enabled; retrying");
            info.enabledLayerCount = 0;
            info.ppEnabledLayerNames = nullptr;
            if (const VkResult retry =
                    context_.api.create_instance(&info, nullptr, &context_.instance);
                retry != VK_SUCCESS) {
                return error_from("vkCreateInstance", retry);
            }
        } else {
            return error_from("vkCreateInstance", result);
        }
    }
    return load_instance_functions(context_.api, context_.instance);
}

base::Status VulkanDevice::pick_physical_device() {
    std::uint32_t count = 0;
    if (const VkResult result = context_.api.enumerate_physical_devices(
            context_.instance, &count, nullptr);
        result != VK_SUCCESS) {
        return error_from("vkEnumeratePhysicalDevices", result);
    }
    if (count == 0) {
        return base::Error{base::ErrorCode::Unsupported, "no Vulkan physical devices"};
    }
    std::vector<VkPhysicalDevice> devices(count);
    if (const VkResult result = context_.api.enumerate_physical_devices(context_.instance, &count,
                                                                       devices.data());
        result != VK_SUCCESS) {
        return error_from("vkEnumeratePhysicalDevices", result);
    }

    // Prefer a device that can present and supports the 1.1 feature set the renderer uses.
    VkPhysicalDevice best = VK_NULL_HANDLE;
    int best_score = -1;
    for (VkPhysicalDevice candidate : devices) {
        VkPhysicalDeviceProperties properties{};
        context_.api.get_physical_device_properties(candidate, &properties);
        if (properties.apiVersion < kRequiredApiVersion) {
            continue;
        }
        std::uint32_t family_count = 0;
        context_.api.get_physical_device_queue_family_properties(candidate, &family_count, nullptr);
        std::vector<VkQueueFamilyProperties> families(family_count);
        context_.api.get_physical_device_queue_family_properties(candidate, &family_count,
                                                                families.data());
        bool has_graphics = false;
        for (const VkQueueFamilyProperties& family : families) {
            if ((family.queueFlags & VK_QUEUE_GRAPHICS_BIT) != 0u) {
                has_graphics = true;
            }
        }
        if (!has_graphics) {
            continue;
        }
        int score = 1;
        if (properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU) {
            score = 3;
        } else if (properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU) {
            score = 2;
        }
        if (score > best_score) {
            best_score = score;
            best = candidate;
            context_.properties = properties;
        }
    }
    if (best == VK_NULL_HANDLE) {
        return base::Error{base::ErrorCode::Unsupported,
                           "no Vulkan device supports API version 1.1 with graphics queues"};
    }
    context_.physical_device = best;
    context_.vendor_id = context_.properties.vendorID;
    context_.api.get_physical_device_features(best, &context_.features);
    context_.api.get_physical_device_memory_properties(best, &context_.memory_properties);
    return {};
}

base::Status VulkanDevice::create_logical_device(const VulkanDeviceOptions& options) {
    std::uint32_t family_count = 0;
    context_.api.get_physical_device_queue_family_properties(context_.physical_device, &family_count,
                                                            nullptr);
    std::vector<VkQueueFamilyProperties> families(family_count);
    context_.api.get_physical_device_queue_family_properties(context_.physical_device, &family_count,
                                                            families.data());

    // Prefer a single family that does graphics and present: two queues from different families
    // require concurrent-sharing swapchains, which costs bandwidth on mobile.
    std::int32_t graphics_family = -1;
    std::int32_t present_family = -1;
    const bool want_present = context_.surface != VK_NULL_HANDLE &&
                             context_.api.get_physical_device_surface_support != nullptr;
    for (std::uint32_t index = 0; index < family_count; ++index) {
        if ((families[index].queueFlags & VK_QUEUE_GRAPHICS_BIT) == 0u) {
            continue;
        }
        if (graphics_family < 0) {
            graphics_family = static_cast<std::int32_t>(index);
        }
        if (!want_present) {
            present_family = graphics_family;
            continue;
        }
        VkBool32 supported = VK_FALSE;
        (void)context_.api.get_physical_device_surface_support(
            context_.physical_device, index, context_.surface, &supported);
        if (supported == VK_TRUE) {
            graphics_family = static_cast<std::int32_t>(index);
            present_family = graphics_family;
            break;
        }
    }
    if (graphics_family < 0) {
        return base::Error{base::ErrorCode::Unsupported, "no graphics queue family"};
    }
    if (present_family < 0) {
        present_family = graphics_family;
    }
    context_.graphics_family = static_cast<std::uint32_t>(graphics_family);
    context_.present_family = static_cast<std::uint32_t>(present_family);

    const std::array<std::uint32_t, 2> unique_families{
        context_.graphics_family, context_.present_family};
    std::vector<VkDeviceQueueCreateInfo> queue_infos;
    const float priority = 1.0f;
    queue_infos.resize(context_.graphics_family == context_.present_family ? 1u : 2u);
    for (std::size_t index = 0; index < queue_infos.size(); ++index) {
        queue_infos[index].sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
        queue_infos[index].queueFamilyIndex = unique_families[index];
        queue_infos[index].queueCount = 1;
        queue_infos[index].pQueuePriorities = &priority;
    }

    std::vector<const char*> extensions{VK_KHR_SWAPCHAIN_EXTENSION_NAME};
    // Timeline semaphores are core in 1.2 and an extension in 1.1; the backend probes instead of
    // requiring them so Android 9-era drivers still run.
    std::uint32_t extension_count = 0;
    (void)context_.api.get_instance_proc_addr;  // keep the table reference explicit
    VkPhysicalDeviceFeatures features{};
    // Indirect-first-instance and wide lines stay off: the renderer does not need them.
    features.samplerAnisotropy = context_.features.samplerAnisotropy;
    features.shaderInt16 = context_.features.shaderInt16;

    VkDeviceCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
    info.queueCreateInfoCount = static_cast<std::uint32_t>(queue_infos.size());
    info.pQueueCreateInfos = queue_infos.data();
    info.enabledExtensionCount = static_cast<std::uint32_t>(extensions.size());
    info.ppEnabledExtensionNames = extensions.data();
    info.pEnabledFeatures = &features;
    (void)extension_count;

    if (const VkResult result =
            context_.api.create_device(context_.physical_device, &info, nullptr, &context_.device);
        result != VK_SUCCESS) {
        return error_from("vkCreateDevice", result);
    }
    if (auto status = load_device_functions(context_.api, context_.device); !status.ok()) {
        return status;
    }
    context_.api.get_device_queue(context_.device, context_.graphics_family, 0,
                                  &context_.graphics_queue);
    context_.api.get_device_queue(context_.device, context_.present_family, 0,
                                  &context_.present_queue);
    (void)options;
    return {};
}

void VulkanDevice::resolve_capabilities() {
    const VkPhysicalDeviceProperties& properties = context_.properties;
    const auto& limits = properties.limits;
    context_.device_local_type =
        MemoryAllocator::memory_type_for(context_, MemoryKind::DeviceLocalGpuOnly, 0xffffffffu);
    context_.upload_type =
        MemoryAllocator::memory_type_for(context_, MemoryKind::Upload, 0xffffffffu);
    context_.readback_type =
        MemoryAllocator::memory_type_for(context_, MemoryKind::ReadbackBuffer, 0xffffffffu);

    caps_.device_name = properties.deviceName;
    caps_.driver_version = std::to_string(VK_VERSION_MAJOR(properties.driverVersion)) + "." +
                           std::to_string(VK_VERSION_MINOR(properties.driverVersion)) + "." +
                           std::to_string(VK_VERSION_PATCH(properties.driverVersion));
    caps_.family = classify_gpu("", properties.deviceName);
    context_.gpu_is_tile_based = caps_.family != GpuFamily::ImmediateMode &&
                                 caps_.family != GpuFamily::Unknown;
    caps_.tile_based = context_.gpu_is_tile_based;
    caps_.limits.max_texture_dimension = limits.maxImageDimension2D;
    caps_.limits.max_texture_array_layers = limits.maxImageArrayLayers;
    caps_.limits.max_push_constant_bytes = limits.maxPushConstantsSize;
    caps_.limits.max_descriptor_sets = limits.maxBoundDescriptorSets;
    caps_.limits.max_sampled_textures = limits.maxPerStageDescriptorSampledImages;
    caps_.limits.max_vertex_attributes = limits.maxVertexInputAttributes;
    caps_.limits.max_framebuffer_width = limits.maxFramebufferWidth;
    caps_.limits.max_framebuffer_height = limits.maxFramebufferHeight;
    caps_.limits.min_uniform_buffer_offset_alignment = limits.minUniformBufferOffsetAlignment;
    caps_.limits.max_msaa_samples = 1;  // mobile: no MSAA in the default path
    caps_.limits.supports_reversed_z = true;
    caps_.limits.supports_timeline_semaphores = properties.apiVersion >= VK_API_VERSION_1_2;
    context_.supports_timeline_semaphores = caps_.limits.supports_timeline_semaphores;
    caps_.max_swapchain_extent = Extent2D{limits.maxImageDimension2D, limits.maxImageDimension2D};
    caps_.preferred_frames_in_flight = context_.gpu_is_tile_based ? 2u : 3u;
    // Mobile GPUs share system RAM; the budget is a quarter of the reported heap size, which
    // leaves room for the OS, the compositor and the game's own data.
    std::uint64_t device_local_bytes = 0;
    for (std::uint32_t index = 0; index < context_.memory_properties.memoryHeapCount; ++index) {
        const VkMemoryHeap& heap = context_.memory_properties.memoryHeaps[index];
        if ((heap.flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) != 0u) {
            device_local_bytes += heap.size;
        }
    }
    caps_.memory_budget_bytes = device_local_bytes > 0 ? device_local_bytes / 4
                                                       : 512ull * 1024ull * 1024ull;
    stats_.pipeline_count = 0;
}

base::Status VulkanDevice::create_frame_resources() {
    const std::uint32_t image_count = std::max(1u, frames_in_flight_);
    frames_.resize(image_count);
    for (std::uint32_t index = 0; index < image_count; ++index) {
        FrameResources& frame = frames_[index];
        VkCommandPoolCreateInfo pool_info{};
        pool_info.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
        pool_info.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
        pool_info.queueFamilyIndex = context_.graphics_family;
        if (const VkResult result = context_.api.create_command_pool(context_.device, &pool_info,
                                                                    nullptr, &frame.command_pool);
            result != VK_SUCCESS) {
            return error_from("vkCreateCommandPool", result);
        }
        VkCommandBufferAllocateInfo buffer_info{};
        buffer_info.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
        buffer_info.commandPool = frame.command_pool;
        buffer_info.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        buffer_info.commandBufferCount = 1;
        if (const VkResult result = context_.api.allocate_command_buffers(context_.device,
                                                                         &buffer_info,
                                                                         &frame.command_buffer);
            result != VK_SUCCESS) {
            return error_from("vkAllocateCommandBuffers", result);
        }
        VkFenceCreateInfo fence_info{};
        fence_info.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
        fence_info.flags = VK_FENCE_CREATE_SIGNALED_BIT;
        if (const VkResult result = context_.api.create_fence(context_.device, &fence_info,
                                                             nullptr, &frame.fence);
            result != VK_SUCCESS) {
            return error_from("vkCreateFence", result);
        }
        VkSemaphoreCreateInfo semaphore_info{};
        semaphore_info.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
        if (const VkResult result = context_.api.create_semaphore(context_.device, &semaphore_info,
                                                                 nullptr, &frame.image_available);
            result != VK_SUCCESS) {
            return error_from("vkCreateSemaphore", result);
        }
        if (const VkResult result = context_.api.create_semaphore(context_.device, &semaphore_info,
                                                                 nullptr, &frame.render_finished);
            result != VK_SUCCESS) {
            return error_from("vkCreateSemaphore", result);
        }

        // Descriptor pool sized for one frame set plus a handful of per-pass texture sets.
        std::array<VkDescriptorPoolSize, 2> sizes{};
        sizes[0].type = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
        sizes[0].descriptorCount = 8;
        sizes[1].type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        sizes[1].descriptorCount = 16 * 8;
        VkDescriptorPoolCreateInfo descriptor_info{};
        descriptor_info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
        descriptor_info.maxSets = 16;
        descriptor_info.poolSizeCount = static_cast<std::uint32_t>(sizes.size());
        descriptor_info.pPoolSizes = sizes.data();
        if (const VkResult result = context_.api.create_descriptor_pool(
                context_.device, &descriptor_info, nullptr, &frame.descriptor_pool);
            result != VK_SUCCESS) {
            return error_from("vkCreateDescriptorPool", result);
        }

        VkDescriptorSetAllocateInfo set_info{};
        set_info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
        set_info.descriptorPool = frame.descriptor_pool;
        set_info.descriptorSetCount = 1;
        const VkDescriptorSetLayout frame_layout = pipelines_->frame_set_layout();
        set_info.pSetLayouts = &frame_layout;
        if (const VkResult result = context_.api.allocate_descriptor_sets(context_.device,
                                                                         &set_info,
                                                                         &frame.frame_set);
            result != VK_SUCCESS) {
            return error_from("vkAllocateDescriptorSets(frame)", result);
        }

        BufferDesc uniform_desc;
        uniform_desc.name = "frame-uniforms[" + std::to_string(index) + "]";
        uniform_desc.size = kFrameUniformSize;
        uniform_desc.usage = to_bits(BufferUsage::Uniform) | to_bits(BufferUsage::TransferDestination);
        uniform_desc.memory = MemoryKind::Upload;
        uniform_desc.persistent = true;
        auto uniform = resources_->create_buffer(uniform_desc, {});
        if (!uniform.ok()) {
            return uniform.error();
        }
        frame.uniform_buffer = uniform.value();
        frame.uniform_mapped =
            const_cast<void*>(resources_->mapped_pointer(frame.uniform_buffer));
        if (frame.uniform_mapped == nullptr) {
            return base::Error{base::ErrorCode::OutOfMemory,
                               "frame uniform buffer is not host visible"};
        }
    }

    // Shared depth target: one per frame, recreated on resize.
    const Extent2D extent = swapchain_->extent();
    TextureDesc depth_desc;
    depth_desc.name = "scene-depth";
    depth_desc.width = extent.width;
    depth_desc.height = extent.height;
    depth_desc.format = Format::Depth32Float;
    depth_desc.usage = to_bits(TextureUsage::DepthAttachment);
    auto depth = resources_->create_texture(depth_desc);
    if (!depth.ok()) {
        return depth.error();
    }
    depth_target_ = depth.value();

    BufferDesc readback_desc;
    readback_desc.name = "readback";
    readback_desc.size = static_cast<std::uint64_t>(extent.width) * extent.height * 4u;
    readback_desc.usage = to_bits(BufferUsage::TransferDestination);
    readback_desc.memory = MemoryKind::ReadbackBuffer;
    auto readback = resources_->create_buffer(readback_desc, {});
    if (!readback.ok()) {
        return readback.error();
    }
    readback_buffer_ = readback.value();
    return {};
}

void VulkanDevice::destroy_frame_resources() {
    for (FrameResources& frame : frames_) {
        if (context_.device == VK_NULL_HANDLE) {
            continue;
        }
        if (frame.fence != VK_NULL_HANDLE) {
            context_.api.destroy_fence(context_.device, frame.fence, nullptr);
        }
        if (frame.image_available != VK_NULL_HANDLE) {
            context_.api.destroy_semaphore(context_.device, frame.image_available, nullptr);
        }
        if (frame.render_finished != VK_NULL_HANDLE) {
            context_.api.destroy_semaphore(context_.device, frame.render_finished, nullptr);
        }
        if (frame.descriptor_pool != VK_NULL_HANDLE) {
            context_.api.destroy_descriptor_pool(context_.device, frame.descriptor_pool, nullptr);
        }
        if (frame.command_pool != VK_NULL_HANDLE) {
            context_.api.destroy_command_pool(context_.device, frame.command_pool, nullptr);
        }
        if (frame.uniform_buffer.valid() && resources_ != nullptr) {
            resources_->destroy_buffer(frame.uniform_buffer);
        }
    }
    frames_.clear();
}

// -------------------------------------------------------------------------------------------
// Device interface
// -------------------------------------------------------------------------------------------

base::Result<BufferHandle> VulkanDevice::create_buffer(const BufferDesc& desc,
                                                       base::ByteSpan initial) {
    return resources_->create_buffer(desc, initial);
}

void VulkanDevice::destroy_buffer(BufferHandle buffer) { resources_->destroy_buffer(buffer); }

base::Status VulkanDevice::write_buffer(BufferHandle buffer, std::uint64_t offset,
                                        base::ByteSpan data) {
    return resources_->write_buffer(buffer, offset, data);
}

base::Result<TextureHandle> VulkanDevice::create_texture(const TextureDesc& desc) {
    return resources_->create_texture(desc);
}

base::Status VulkanDevice::upload_texture(TextureHandle texture, base::ByteSpan pixels,
                                          std::uint32_t mip, std::uint32_t layer) {
    return resources_->upload_texture(texture, pixels, mip, layer);
}

void VulkanDevice::destroy_texture(TextureHandle texture) { resources_->destroy_texture(texture); }

base::Result<SamplerHandle> VulkanDevice::create_sampler(const SamplerDesc& desc) {
    return resources_->create_sampler(desc);
}

base::Result<PipelineHandle> VulkanDevice::create_pipeline(const PipelineDesc& desc) {
    auto pipeline = pipelines_->create(desc);
    if (pipeline.ok()) {
        stats_.pipeline_count += 1;
    }
    return pipeline;
}

void VulkanDevice::set_color_format(Format format) {
    pipelines_->set_color_format(format);
    (void)pipelines_->rebuild_for_color_format(format);
}

base::Result<FrameContext> VulkanDevice::begin_frame() {
    if (frame_open_) {
        return base::Error{base::ErrorCode::InvalidState, "begin_frame called twice"};
    }
    FrameResources& frame = frames_[frame_slot_];
    if (const VkResult result =
            context_.api.wait_for_fences(context_.device, 1, &frame.fence, VK_TRUE, UINT64_MAX);
        result != VK_SUCCESS) {
        return error_from("vkWaitForFences", result);
    }
    if (const VkResult result =
            context_.api.reset_fences(context_.device, 1, &frame.fence);
        result != VK_SUCCESS) {
        return error_from("vkResetFences", result);
    }
    if (const VkResult result = context_.api.reset_command_pool(
            context_.device, frame.command_pool, VK_COMMAND_POOL_RESET_RELEASE_RESOURCES_BIT);
        result != VK_SUCCESS) {
        return error_from("vkResetCommandPool", result);
    }
    if (const VkResult result = context_.api.reset_descriptor_pool(context_.device,
                                                                  frame.descriptor_pool, 0);
        result != VK_SUCCESS) {
        return error_from("vkResetDescriptorPool", result);
    }
    // Re-allocate the frame descriptor set from the reset pool so its bindings match this frame's
    // uniform buffer.
    VkDescriptorSetAllocateInfo set_info{};
    set_info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    set_info.descriptorPool = frame.descriptor_pool;
    set_info.descriptorSetCount = 1;
    const VkDescriptorSetLayout frame_layout = pipelines_->frame_set_layout();
    set_info.pSetLayouts = &frame_layout;
    if (const VkResult result =
            context_.api.allocate_descriptor_sets(context_.device, &set_info, &frame.frame_set);
        result != VK_SUCCESS) {
        return error_from("vkAllocateDescriptorSets(frame)", result);
    }

    auto image = swapchain_->acquire(frame.image_available);
    if (!image.ok()) {
        return image.error();
    }
    active_image_ = image.value();

    VkCommandBufferBeginInfo begin{};
    begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if (const VkResult result =
            context_.api.begin_command_buffer(frame.command_buffer, &begin);
        result != VK_SUCCESS) {
        return error_from("vkBeginCommandBuffer", result);
    }
    // Uploads staged since the last frame are recorded first, so every sampled texture is ready
    // before any pass samples it.
    resources_->release_staging();
    (void)resources_->flush_uploads(frame.command_buffer);

    frame_open_ = true;
    uniform_bound_ = false;
    frame_.slot = frame_slot_;
    frame_.number += 1;
    frame_.extent = swapchain_->extent();
    frame_.image_index = active_image_;
    return frame_;
}

VkFramebuffer VulkanDevice::framebuffer_for(const std::string& key, VkRenderPass pass,
                                            VkImageView color, VkImageView depth) {
    if (const auto existing = framebuffers_.find(key); existing != framebuffers_.end()) {
        return existing->second;
    }
    std::array<VkImageView, 2> attachments{color, depth};
    VkFramebufferCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
    info.renderPass = pass;
    info.attachmentCount = depth == VK_NULL_HANDLE ? 1u : 2u;
    info.pAttachments = attachments.data();
    info.width = swapchain_->extent().width;
    info.height = swapchain_->extent().height;
    info.layers = 1;
    VkFramebuffer framebuffer = VK_NULL_HANDLE;
    if (const VkResult result =
            context_.api.create_framebuffer(context_.device, &info, nullptr, &framebuffer);
        result != VK_SUCCESS) {
        OBS_ERROR("vulkan", "vkCreateFramebuffer failed: %s",
                  std::string{result_name(result)}.c_str());
        return VK_NULL_HANDLE;
    }
    framebuffers_.emplace(key, framebuffer);
    return framebuffer;
}

base::Status VulkanDevice::begin_pass(const PassDesc& desc) {
    if (!frame_open_) {
        return base::Error{base::ErrorCode::InvalidState, "begin_pass outside a frame"};
    }
    if (pass_open_) {
        return base::Error{base::ErrorCode::InvalidState, "pass already open"};
    }
    const RenderPassKey key = PipelineLibrary::key_for(desc, swapchain_->format());
    auto pass = pipelines_->render_pass(key);
    if (!pass.ok()) {
        return pass.error();
    }
    active_render_pass_ = pass.value();

    const VkImageView color = swapchain_->image_view(active_image_);
    const VkImageView depth = resources_->image_view(depth_target_);
    const std::string framebuffer_key =
        key.describe() + "/image" + std::to_string(active_image_);
    VkFramebuffer framebuffer =
        framebuffer_for(framebuffer_key, active_render_pass_, color,
                        key.has_depth ? depth : VK_NULL_HANDLE);
    if (framebuffer == VK_NULL_HANDLE) {
        return base::Error{base::ErrorCode::VulkanFailure, "pass has no framebuffer"};
    }

    std::array<VkClearValue, 2> clears{};
    std::uint32_t clear_count = 0;
    for (const ColorAttachmentDesc& attachment : desc.color_attachments) {
        clears[clear_count].color.float32[0] = attachment.clear.r;
        clears[clear_count].color.float32[1] = attachment.clear.g;
        clears[clear_count].color.float32[2] = attachment.clear.b;
        clears[clear_count].color.float32[3] = attachment.clear.a;
        ++clear_count;
        break;  // the engine renders to a single colour attachment
    }
    if (desc.depth_attachment.has_value()) {
        clears[clear_count].depthStencil.depth = desc.depth_attachment->clear.depth;
        clears[clear_count].depthStencil.stencil = desc.depth_attachment->clear.stencil;
        ++clear_count;
    }

    VkRenderPassBeginInfo info{};
    info.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
    info.renderPass = active_render_pass_;
    info.framebuffer = framebuffer;
    info.renderArea.offset = VkOffset2D{0, 0};
    info.renderArea.extent =
        VkExtent2D{swapchain_->extent().width, swapchain_->extent().height};
    info.clearValueCount = clear_count;
    info.pClearValues = clears.data();
    context_.api.cmd_begin_render_pass(command_buffer(), &info, VK_SUBPASS_CONTENTS_INLINE);

    const Rect2D area = desc.render_area.extent.width == 0
                            ? Rect2D{Offset2D{0, 0}, swapchain_->extent()}
                            : desc.render_area;
    encoder_->set_viewport(area);
    encoder_->set_scissor(area);

    // Per-pass texture descriptor set: allocated fresh so writing it cannot disturb a set used by
    // a submission still in flight.
    FrameResources& frame = frames_[frame_slot_];
    VkDescriptorSetAllocateInfo set_info{};
    set_info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    set_info.descriptorPool = frame.descriptor_pool;
    set_info.descriptorSetCount = 1;
    const VkDescriptorSetLayout texture_layout = pipelines_->texture_set_layout();
    set_info.pSetLayouts = &texture_layout;
    if (const VkResult result =
            context_.api.allocate_descriptor_sets(context_.device, &set_info, &pass_texture_set_);
        result != VK_SUCCESS) {
        pass_texture_set_ = VK_NULL_HANDLE;
        return error_from("vkAllocateDescriptorSets(textures)", result);
    }
    std::fill(std::begin(bound_textures_), std::end(bound_textures_), TextureHandle{});
    bound_sampler_ = SamplerHandle{};
    texture_set_dirty_ = false;
    pass_open_ = true;
    stats_.render_passes += 1;
    return {};
}

void VulkanDevice::update_texture_set() {
    if (pass_texture_set_ == VK_NULL_HANDLE) {
        return;
    }
    const VkSampler sampler = resources_->sampler(bound_sampler_);
    VkDescriptorImageInfo sampler_info{};
    sampler_info.sampler = sampler;
    sampler_info.imageView = VK_NULL_HANDLE;
    sampler_info.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

    std::array<VkDescriptorImageInfo, 16> image_infos{};
    for (std::size_t index = 0; index < image_infos.size(); ++index) {
        image_infos[index].sampler = VK_NULL_HANDLE;
        image_infos[index].imageView = resources_->image_view(bound_textures_[index]);
        image_infos[index].imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    }

    std::array<VkWriteDescriptorSet, 2> writes{};
    writes[0].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    writes[0].dstSet = pass_texture_set_;
    writes[0].dstBinding = 0;
    writes[0].descriptorCount = 1;
    writes[0].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER;
    writes[0].pImageInfo = &sampler_info;
    writes[1].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    writes[1].dstSet = pass_texture_set_;
    writes[1].dstBinding = 1;
    writes[1].descriptorCount = static_cast<std::uint32_t>(image_infos.size());
    writes[1].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    writes[1].pImageInfo = image_infos.data();
    context_.api.update_descriptor_sets(context_.device,
                                        static_cast<std::uint32_t>(writes.size()), writes.data(),
                                        0, nullptr);
    stats_.descriptor_set_updates += 1;
    texture_set_dirty_ = false;

    // Re-bind so the freshly written set is the one the driver uses.
    if (uniform_bound_) {
        const std::uint32_t dynamic_offset = 0;
        const VkDescriptorSet sets[2] = {frames_[frame_slot_].frame_set, pass_texture_set_};
        context_.api.cmd_bind_descriptor_sets(command_buffer(), VK_PIPELINE_BIND_POINT_GRAPHICS,
                                              pipelines_->pipeline_layout(), 0, 2, sets, 1,
                                              &dynamic_offset);
    }
}

base::Status VulkanDevice::end_pass() {
    if (!pass_open_) {
        return base::Error{base::ErrorCode::InvalidState, "end_pass without a pass"};
    }
    context_.api.cmd_end_render_pass(command_buffer());
    pass_open_ = false;
    pass_texture_set_ = VK_NULL_HANDLE;
    return {};
}

base::Status VulkanDevice::end_frame() {
    if (!frame_open_ || pass_open_) {
        return base::Error{base::ErrorCode::InvalidState, "end_frame in the wrong state"};
    }
    FrameResources& frame = frames_[frame_slot_];
    if (const VkResult result = context_.api.end_command_buffer(frame.command_buffer);
        result != VK_SUCCESS) {
        return error_from("vkEndCommandBuffer", result);
    }

    VkSubmitInfo submit{};
    submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    const VkPipelineStageFlags wait_stage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    submit.waitSemaphoreCount = swapchain_->headless() ? 0u : 1u;
    submit.pWaitSemaphores = &frame.image_available;
    submit.pWaitDstStageMask = &wait_stage;
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &frame.command_buffer;
    submit.signalSemaphoreCount = swapchain_->headless() ? 0u : 1u;
    submit.pSignalSemaphores = &frame.render_finished;

    if (const VkResult result = context_.api.queue_submit(context_.graphics_queue, 1, &submit,
                                                          frame.fence);
        result != VK_SUCCESS) {
        return error_from("vkQueueSubmit", result);
    }
    if (auto status = swapchain_->present(frame.render_finished, active_image_); !status.ok()) {
        frame_open_ = false;
        return status;
    }
    frame_open_ = false;
    stats_.transient_bytes = 0;
    stats_.barrier_count = 0;
    frame_slot_ = (frame_slot_ + 1u) % static_cast<std::uint32_t>(frames_.size());
    return {};
}

void VulkanDevice::wait_idle() {
    if (context_.device != VK_NULL_HANDLE) {
        (void)context_.api.device_wait_idle(context_.device);
    }
}

base::Status VulkanDevice::resize(Extent2D extent) {
    if (context_.device == VK_NULL_HANDLE) {
        return base::Error{base::ErrorCode::InvalidState, "device is not created"};
    }
    (void)context_.api.device_wait_idle(context_.device);
    for (auto& [key, framebuffer] : framebuffers_) {
        (void)key;
        context_.api.destroy_framebuffer(context_.device, framebuffer, nullptr);
    }
    framebuffers_.clear();
    if (auto status = swapchain_->recreate(extent); !status.ok()) {
        return status;
    }
    if (depth_target_.valid()) {
        resources_->destroy_texture(depth_target_);
        depth_target_ = TextureHandle{};
    }
    const Extent2D size = swapchain_->extent();
    TextureDesc depth_desc;
    depth_desc.name = "scene-depth";
    depth_desc.width = size.width;
    depth_desc.height = size.height;
    depth_desc.format = Format::Depth32Float;
    depth_desc.usage = to_bits(TextureUsage::DepthAttachment);
    auto depth = resources_->create_texture(depth_desc);
    if (!depth.ok()) {
        return depth.error();
    }
    depth_target_ = depth.value();

    if (readback_buffer_.valid()) {
        resources_->destroy_buffer(readback_buffer_);
    }
    BufferDesc readback_desc;
    readback_desc.name = "readback";
    readback_desc.size = static_cast<std::uint64_t>(size.width) * size.height * 4u;
    readback_desc.usage = to_bits(BufferUsage::TransferDestination);
    readback_desc.memory = MemoryKind::ReadbackBuffer;
    auto readback = resources_->create_buffer(readback_desc, {});
    if (!readback.ok()) {
        return readback.error();
    }
    readback_buffer_ = readback.value();
    pipelines_->set_color_format(swapchain_->format());
    return {};
}

base::Result<std::vector<std::uint8_t>> VulkanDevice::read_back_color() {
    if (!readback_buffer_.valid() || context_.device == VK_NULL_HANDLE) {
        return base::Error{base::ErrorCode::InvalidState, "no readback target"};
    }
    wait_idle();
    const Extent2D extent = swapchain_->extent();
    FrameResources& frame = frames_[frame_slot_];
    VkCommandBufferBeginInfo begin{};
    begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    (void)context_.api.reset_command_pool(context_.device, frame.command_pool, 0);
    if (const VkResult result =
            context_.api.begin_command_buffer(frame.command_buffer, &begin);
        result != VK_SUCCESS) {
        return error_from("vkBeginCommandBuffer(readback)", result);
    }
    VkImage image = swapchain_->headless() ? swapchain_->headless_image()
                                           : VK_NULL_HANDLE;
    if (image == VK_NULL_HANDLE) {
        // A presented swapchain image cannot be read back after present without re-acquiring it;
        // the headless path is what screenshot tests use.
        return base::Error{base::ErrorCode::Unsupported,
                           "readback needs the headless presentation path"};
    }
    VkImageMemoryBarrier barrier{};
    barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    barrier.oldLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = image;
    barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    barrier.subresourceRange.levelCount = 1;
    barrier.subresourceRange.layerCount = 1;
    barrier.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    context_.api.cmd_pipeline_barrier(frame.command_buffer, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                                      VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1,
                                      &barrier);

    VkBufferImageCopy region{};
    region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    region.imageSubresource.layerCount = 1;
    region.imageExtent = VkExtent3D{extent.width, extent.height, 1};
    context_.api.cmd_copy_image_to_buffer(frame.command_buffer, image,
                                          VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                          resources_->buffer(readback_buffer_), 1, &region);
    (void)context_.api.end_command_buffer(frame.command_buffer);

    VkSubmitInfo submit{};
    submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &frame.command_buffer;
    if (const VkResult result =
            context_.api.queue_submit(context_.graphics_queue, 1, &submit, VK_NULL_HANDLE);
        result != VK_SUCCESS) {
        return error_from("vkQueueSubmit(readback)", result);
    }
    wait_idle();

    const std::size_t bytes = static_cast<std::size_t>(extent.width) * extent.height * 4u;
    std::vector<std::uint8_t> pixels(bytes, 0u);
    const void* mapped = resources_->mapped_pointer(readback_buffer_);
    if (mapped == nullptr) {
        return base::Error{base::ErrorCode::Unsupported, "readback buffer is not host visible"};
    }
    std::memcpy(pixels.data(), mapped, bytes);
    return pixels;
}

CommandEncoder& VulkanDevice::encoder() { return *encoder_; }

VkCommandBuffer VulkanDevice::command_buffer() const {
    return frames_[frame_slot_].command_buffer;
}

}  // namespace obsidian::gpu::vulkan
