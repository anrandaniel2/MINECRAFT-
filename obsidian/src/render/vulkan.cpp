#include <obsidian/render/vulkan.hpp>
#include <obsidian/ui/text.hpp>
#include "shaders.hpp"
#include "vulkan_helpers.hpp"

#include <vulkan/vulkan.h>
#ifdef __ANDROID__
#include <vulkan/vulkan_android.h>
#include <android/native_window.h>
#endif
#ifdef _WIN32
#include <vulkan/vulkan_win32.h>
#endif
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <compare>
#include <cstring>
#include <limits>
#include <map>
#include <stdexcept>
#include <string>
#include <utility>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#endif

namespace obsidian::render {
namespace {
using detail::barrier;
using detail::Buffer;
using detail::buffer;
using detail::destroy;
using detail::Image;
using detail::image;
using detail::module;
using detail::vk;
struct Vertex {
    float x, y, u, v, r, g, b, a;
};
struct AtlasRegion {
    int x{}, y{}, w{}, h{};
};
std::array<float, 4> uv(const AtlasRegion& r, std::array<float, 4> relative = {0, 0, 1, 1}) {
    return {(r.x + relative[0] * r.w) / 2048.f, (r.y + relative[1] * r.h) / 2048.f,
            (r.x + relative[2] * r.w) / 2048.f, (r.y + relative[3] * r.h) / 2048.f};
}
void put(std::vector<Vertex>& vertices, float x, float y, float w, float h, std::array<float, 4> t,
         ui::Color c) {
    if (w <= 0 || h <= 0)
        return;
    auto color = c.rgba();
    auto v = [&](float px, float py, float u, float v) {
        return Vertex{px, py, u, v, color[0], color[1], color[2], color[3]};
    };
    const auto a = v(x, y, t[0], t[1]), b = v(x + w, y, t[2], t[1]), d = v(x, y + h, t[0], t[3]),
               e = v(x + w, y + h, t[2], t[3]);
    vertices.insert(vertices.end(), {a, d, b, b, d, e});
}
struct GlyphKey {
    int font, size, code;
    auto operator<=>(const GlyphKey&) const = default;
};
} // namespace

struct Renderer::Impl {
    Options options;
    VkInstance instance{};
    VkPhysicalDevice physical{};
    VkDevice device{};
    VkQueue queue{};
    std::uint32_t family{};
    VkCommandPool pool{};
    VkCommandBuffer command{};
    VkFence fence{};
    VkRenderPass pass{};
    VkPipelineLayout layout{};
    VkPipeline pipeline{};
    VkDescriptorSetLayout set_layout{};
    VkDescriptorPool descriptor_pool{};
    VkDescriptorSet set{};
    VkSampler sampler{};
    Image atlas{}, target{};
    Buffer vertex{}, readback{}, staging{};
    VkFramebuffer framebuffer{};
    std::vector<std::uint8_t> pixels;
    std::map<GlyphKey, AtlasRegion> glyphs;
    int glyph_x{1024}, glyph_y{0}, glyph_row{};
    bool dirty{};
    std::array<AtlasRegion, 6> regions{};
    std::unique_ptr<ui::Font> seven, ten;
    std::string device_name, driver_name;
    std::uint32_t api_version{};
    double frame_ms{};
    VkSurfaceKHR surface{};
    VkSwapchainKHR swapchain{};
    bool swapchain_supported{};
    VkFormat surface_format{};
    VkRenderPass surface_pass{};
    VkPipeline surface_pipeline{};
    std::vector<VkImage> swap_images;
    std::vector<VkImageView> swap_views;
    std::vector<VkFramebuffer> swap_frames;
    VkSemaphore available{}, finished{};

    explicit Impl(Options o) : options(o) {
        if (!options.width || !options.height)
            throw std::runtime_error("invalid Vulkan viewport");
        try {
            create_instance();
            create_device();
            create_resources();
            create_atlas();
        } catch (...) {
            cleanup();
            throw;
        }
    }
    ~Impl() {
        cleanup();
    }
    void cleanup() {
        if (device) {
            clear_surface();
            destroy(device, vertex);
            destroy(device, readback);
            destroy(device, staging);
            destroy(device, atlas);
            destroy(device, target);
            if (framebuffer)
                vkDestroyFramebuffer(device, framebuffer, nullptr);
            if (pipeline)
                vkDestroyPipeline(device, pipeline, nullptr);
            if (layout)
                vkDestroyPipelineLayout(device, layout, nullptr);
            if (pass)
                vkDestroyRenderPass(device, pass, nullptr);
            if (sampler)
                vkDestroySampler(device, sampler, nullptr);
            if (descriptor_pool)
                vkDestroyDescriptorPool(device, descriptor_pool, nullptr);
            if (set_layout)
                vkDestroyDescriptorSetLayout(device, set_layout, nullptr);
            if (fence)
                vkDestroyFence(device, fence, nullptr);
            if (pool)
                vkDestroyCommandPool(device, pool, nullptr);
            vkDestroyDevice(device, nullptr);
            device = {};
        }
        if (instance) {
            vkDestroyInstance(instance, nullptr);
            instance = {};
        }
    }
    void create_instance() {
        std::vector<const char*> extensions;
        std::uint32_t count{};
        vk(vkEnumerateInstanceExtensionProperties(nullptr, &count, nullptr),
           "vkEnumerateInstanceExtensionProperties");
        std::vector<VkExtensionProperties> available(count);
        if (count)
            vk(vkEnumerateInstanceExtensionProperties(nullptr, &count, available.data()),
               "vkEnumerateInstanceExtensionProperties");
        auto has = [&](const char* n) {
            return std::any_of(available.begin(), available.end(),
                               [&](const auto& e) { return std::strcmp(e.extensionName, n) == 0; });
        };
        if (has(VK_KHR_SURFACE_EXTENSION_NAME))
            extensions.push_back(VK_KHR_SURFACE_EXTENSION_NAME);
#ifdef __ANDROID__
        if (has(VK_KHR_ANDROID_SURFACE_EXTENSION_NAME))
            extensions.push_back(VK_KHR_ANDROID_SURFACE_EXTENSION_NAME);
#elif defined(_WIN32)
        if (has(VK_KHR_WIN32_SURFACE_EXTENSION_NAME))
            extensions.push_back(VK_KHR_WIN32_SURFACE_EXTENSION_NAME);
#else
        if (has("VK_KHR_xlib_surface"))
            extensions.push_back("VK_KHR_xlib_surface");
#endif
        VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
        app.pApplicationName = "OBSIDIAN";
        app.applicationVersion = VK_MAKE_VERSION(0, 1, 0);
        app.pEngineName = "OBSIDIAN";
        app.engineVersion = VK_MAKE_VERSION(0, 1, 0);
        app.apiVersion = VK_API_VERSION_1_0;
        VkInstanceCreateInfo ci{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
        ci.pApplicationInfo = &app;
        ci.enabledExtensionCount = static_cast<std::uint32_t>(extensions.size());
        ci.ppEnabledExtensionNames = extensions.data();
        vk(vkCreateInstance(&ci, nullptr, &instance), "vkCreateInstance (install a Vulkan ICD)");
    }
    void create_device() {
        std::uint32_t count{};
        vk(vkEnumeratePhysicalDevices(instance, &count, nullptr), "vkEnumeratePhysicalDevices");
        if (!count)
            throw std::runtime_error(
                "no Vulkan physical devices (install a driver or set VK_ICD_FILENAMES)");
        std::vector<VkPhysicalDevice> devices(count);
        vk(vkEnumeratePhysicalDevices(instance, &count, devices.data()),
           "vkEnumeratePhysicalDevices");
        physical = devices[0];
        for (auto d : devices) {
            VkPhysicalDeviceProperties p{};
            vkGetPhysicalDeviceProperties(d, &p);
            if (p.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU ||
                p.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU) {
                physical = d;
                break;
            }
        }
        VkPhysicalDeviceProperties p{};
        vkGetPhysicalDeviceProperties(physical, &p);
        device_name = p.deviceName;
        driver_name = std::to_string(p.driverVersion);
        api_version = p.apiVersion;
        count = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(physical, &count, nullptr);
        std::vector<VkQueueFamilyProperties> queues(count);
        vkGetPhysicalDeviceQueueFamilyProperties(physical, &count, queues.data());
        bool found = false;
        for (std::uint32_t i = 0; i < count; ++i)
            if (queues[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) {
                family = i;
                found = true;
                break;
            }
        if (!found)
            throw std::runtime_error("Vulkan graphics queue not found");
        float priority = 1.f;
        VkDeviceQueueCreateInfo qi{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
        qi.queueFamilyIndex = family;
        qi.queueCount = 1;
        qi.pQueuePriorities = &priority;
        std::vector<const char*> extensions;
        count = 0;
        vk(vkEnumerateDeviceExtensionProperties(physical, nullptr, &count, nullptr),
           "vkEnumerateDeviceExtensionProperties");
        std::vector<VkExtensionProperties> e(count);
        if (count)
            vk(vkEnumerateDeviceExtensionProperties(physical, nullptr, &count, e.data()),
               "vkEnumerateDeviceExtensionProperties");
        swapchain_supported = std::any_of(e.begin(), e.end(), [](const auto& e) {
            return std::strcmp(e.extensionName, VK_KHR_SWAPCHAIN_EXTENSION_NAME) == 0;
        });
        if (swapchain_supported)
            extensions.push_back(VK_KHR_SWAPCHAIN_EXTENSION_NAME);
        VkDeviceCreateInfo ci{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
        ci.queueCreateInfoCount = 1;
        ci.pQueueCreateInfos = &qi;
        ci.enabledExtensionCount = static_cast<std::uint32_t>(extensions.size());
        ci.ppEnabledExtensionNames = extensions.data();
        vk(vkCreateDevice(physical, &ci, nullptr, &device), "vkCreateDevice");
        vkGetDeviceQueue(device, family, 0, &queue);
        VkCommandPoolCreateInfo pi{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        pi.queueFamilyIndex = family;
        pi.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        vk(vkCreateCommandPool(device, &pi, nullptr, &pool), "vkCreateCommandPool");
        VkCommandBufferAllocateInfo ai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        ai.commandPool = pool;
        ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        ai.commandBufferCount = 1;
        vk(vkAllocateCommandBuffers(device, &ai, &command), "vkAllocateCommandBuffers");
        VkFenceCreateInfo fi{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        vk(vkCreateFence(device, &fi, nullptr, &fence), "vkCreateFence");
    }
    VkRenderPass make_pass(VkFormat format) {
        VkAttachmentDescription attachment{};
        attachment.format = format;
        attachment.samples = VK_SAMPLE_COUNT_1_BIT;
        attachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        attachment.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        attachment.finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        VkAttachmentReference ref{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
        VkSubpassDescription sub{};
        sub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        sub.colorAttachmentCount = 1;
        sub.pColorAttachments = &ref;
        VkSubpassDependency dep{};
        dep.srcSubpass = VK_SUBPASS_EXTERNAL;
        dep.dstSubpass = 0;
        dep.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        dep.dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        dep.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        VkRenderPassCreateInfo ri{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
        ri.attachmentCount = 1;
        ri.pAttachments = &attachment;
        ri.subpassCount = 1;
        ri.pSubpasses = &sub;
        ri.dependencyCount = 1;
        ri.pDependencies = &dep;
        VkRenderPass out{};
        vk(vkCreateRenderPass(device, &ri, nullptr, &out), "vkCreateRenderPass");
        return out;
    }
    VkPipeline make_pipeline(VkRenderPass render_pass) {
        auto vs = module(device, spirv::ui_vert, sizeof(spirv::ui_vert)),
             fs = module(device, spirv::ui_frag, sizeof(spirv::ui_frag));
        VkPipelineShaderStageCreateInfo stages[2]{};
        stages[0] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
        stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
        stages[0].module = vs;
        stages[0].pName = "main";
        stages[1] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
        stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
        stages[1].module = fs;
        stages[1].pName = "main";
        VkVertexInputBindingDescription binding_v{0, sizeof(Vertex), VK_VERTEX_INPUT_RATE_VERTEX};
        VkVertexInputAttributeDescription attrs[] = {{0, 0, VK_FORMAT_R32G32_SFLOAT, 0},
                                                     {1, 0, VK_FORMAT_R32G32_SFLOAT, 8},
                                                     {2, 0, VK_FORMAT_R32G32B32A32_SFLOAT, 16}};
        VkPipelineVertexInputStateCreateInfo vi{
            VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
        vi.vertexBindingDescriptionCount = 1;
        vi.pVertexBindingDescriptions = &binding_v;
        vi.vertexAttributeDescriptionCount = 3;
        vi.pVertexAttributeDescriptions = attrs;
        VkPipelineInputAssemblyStateCreateInfo ia{
            VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
        ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
        VkPipelineViewportStateCreateInfo vp{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
        vp.viewportCount = 1;
        vp.scissorCount = 1;
        VkPipelineRasterizationStateCreateInfo rs{
            VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
        rs.polygonMode = VK_POLYGON_MODE_FILL;
        rs.cullMode = VK_CULL_MODE_NONE;
        rs.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
        rs.lineWidth = 1;
        VkPipelineMultisampleStateCreateInfo ms{
            VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
        ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
        VkPipelineColorBlendAttachmentState ba{};
        ba.blendEnable = VK_TRUE;
        ba.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
        ba.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        ba.colorBlendOp = VK_BLEND_OP_ADD;
        ba.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        ba.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        ba.alphaBlendOp = VK_BLEND_OP_ADD;
        ba.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                            VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
        VkPipelineColorBlendStateCreateInfo bs{
            VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
        bs.attachmentCount = 1;
        bs.pAttachments = &ba;
        VkDynamicState dynamic[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
        VkPipelineDynamicStateCreateInfo ds{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
        ds.dynamicStateCount = 2;
        ds.pDynamicStates = dynamic;
        VkGraphicsPipelineCreateInfo pi{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
        pi.stageCount = 2;
        pi.pStages = stages;
        pi.pVertexInputState = &vi;
        pi.pInputAssemblyState = &ia;
        pi.pViewportState = &vp;
        pi.pRasterizationState = &rs;
        pi.pMultisampleState = &ms;
        pi.pColorBlendState = &bs;
        pi.pDynamicState = &ds;
        pi.layout = layout;
        pi.renderPass = render_pass;
        VkPipeline out{};
        try {
            vk(vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &pi, nullptr, &out),
               "vkCreateGraphicsPipelines");
        } catch (...) {
            vkDestroyShaderModule(device, vs, nullptr);
            vkDestroyShaderModule(device, fs, nullptr);
            throw;
        }
        vkDestroyShaderModule(device, vs, nullptr);
        vkDestroyShaderModule(device, fs, nullptr);
        return out;
    }
    void create_resources() {
        pass = make_pass(VK_FORMAT_R8G8B8A8_UNORM);
        VkDescriptorSetLayoutBinding binding{};
        binding.binding = 0;
        binding.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        binding.descriptorCount = 1;
        binding.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
        VkDescriptorSetLayoutCreateInfo di{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        di.bindingCount = 1;
        di.pBindings = &binding;
        vk(vkCreateDescriptorSetLayout(device, &di, nullptr, &set_layout),
           "vkCreateDescriptorSetLayout");
        VkDescriptorPoolSize ps{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1};
        VkDescriptorPoolCreateInfo dpi{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        dpi.maxSets = 1;
        dpi.poolSizeCount = 1;
        dpi.pPoolSizes = &ps;
        vk(vkCreateDescriptorPool(device, &dpi, nullptr, &descriptor_pool),
           "vkCreateDescriptorPool");
        VkDescriptorSetAllocateInfo da{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        da.descriptorPool = descriptor_pool;
        da.descriptorSetCount = 1;
        da.pSetLayouts = &set_layout;
        vk(vkAllocateDescriptorSets(device, &da, &set), "vkAllocateDescriptorSets");
        VkPushConstantRange range{VK_SHADER_STAGE_VERTEX_BIT, 0, 8};
        VkPipelineLayoutCreateInfo li{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        li.setLayoutCount = 1;
        li.pSetLayouts = &set_layout;
        li.pushConstantRangeCount = 1;
        li.pPushConstantRanges = &range;
        vk(vkCreatePipelineLayout(device, &li, nullptr, &layout), "vkCreatePipelineLayout");
        pipeline = make_pipeline(pass);
        VkSamplerCreateInfo si{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        si.magFilter = VK_FILTER_LINEAR;
        si.minFilter = VK_FILTER_LINEAR;
        si.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
        si.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        si.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        si.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        vk(vkCreateSampler(device, &si, nullptr, &sampler), "vkCreateSampler");
        atlas = image(device, physical, 2048, 2048, VK_FORMAT_R8G8B8A8_UNORM,
                      VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT);
        VkDescriptorImageInfo ii{sampler, atlas.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        w.dstSet = set;
        w.descriptorCount = 1;
        w.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        w.pImageInfo = &ii;
        vkUpdateDescriptorSets(device, 1, &w, 0, nullptr);
        staging =
            buffer(device, physical, 2048 * 2048 * 4, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                   VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        vertex = buffer(device, physical, 8 * 1024 * 1024, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
                        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        make_target();
    }
    void make_target() {
        if (framebuffer)
            vkDestroyFramebuffer(device, framebuffer, nullptr);
        if (target.image)
            destroy(device, target);
        if (readback.buffer)
            destroy(device, readback);
        target = image(device, physical, options.width, options.height, VK_FORMAT_R8G8B8A8_UNORM,
                       VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
        readback = buffer(
            device, physical, options.width * options.height * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        VkFramebufferCreateInfo fi{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
        fi.renderPass = pass;
        fi.attachmentCount = 1;
        fi.pAttachments = &target.view;
        fi.width = options.width;
        fi.height = options.height;
        fi.layers = 1;
        vk(vkCreateFramebuffer(device, &fi, nullptr, &framebuffer), "vkCreateFramebuffer");
    }
    void copy_image(const assets::Image& image, AtlasRegion r) {
        if (r.x < 0 || r.y < 0 || r.x + r.w > 2048 || r.y + r.h > 2048 || image.width < r.w ||
            image.height < r.h)
            throw std::runtime_error("invalid Obsidian atlas image dimensions");
        for (int y = 0; y < r.h; ++y)
            for (int x = 0; x < r.w; ++x) {
                auto to = static_cast<std::size_t>((r.y + y) * 2048 + r.x + x) * 4;
                auto from = static_cast<std::size_t>(y * image.width + x) * 4;
                std::copy_n(image.rgba.data() + from, 4, pixels.data() + to);
            }
        dirty = true;
    }
    void create_atlas() {
        pixels.assign(2048 * 2048 * 4, 0);
        for (int c = 0; c < 4; ++c)
            pixels[(2048 * 2048 - 1) * 4 + c] = 255;
        regions[0] = {0, 0, 1024, 1024};
        regions[1] = {0, 1024, 418, 82};
        regions[2] = {0, 1110, 5, 7};
        regions[3] = {10, 1110, 5, 7};
        regions[4] = {20, 1110, 5, 7};
        regions[5] = {30, 1110, 5, 7};
        auto p = panorama(1024, float(options.width) / options.height);
        if (p.rgba.empty())
            throw std::runtime_error("missing panorama faces");
        copy_image(p, regions[0]);
        auto title = assets::require("branding/title.png");
        auto im = assets::load_image(title);
        if (!im)
            throw std::runtime_error("invalid branding/title.png");
        copy_image(*im, regions[1]);
        const char* paths[] = {
            "oreui-icons/button_primary/pressable_elevated_primary_default.png",
            "oreui-icons/button_secondary/pressable_elevated_secondary_default.png",
            "oreui-icons/button_neutral/pressable_elevated_neutral_default.png",
            "oreui-icons/button_destructive/pressable_elevated_destructive_default.png"};
        for (int i = 0; i < 4; ++i) {
            auto path = assets::require(paths[i]);
            auto button = assets::load_image(path);
            if (!button)
                throw std::runtime_error("invalid button artwork: " + path.string());
            copy_image(*button, regions[i + 2]);
        }
        auto f7 = assets::require("fonts/CinnanglesSeven.ttf"),
             f10 = assets::require("fonts/CinnanglesTen.ttf");
        seven = std::make_unique<ui::Font>(f7.string());
        ten = std::make_unique<ui::Font>(f10.string());
        dirty = true;
    }
    AtlasRegion glyph(int font, int size, int c) {
        GlyphKey key{font, size, c};
        if (auto it = glyphs.find(key); it != glyphs.end())
            return it->second;
        ui::Font* f = font == 1 ? ten.get() : seven.get();
        if (!f)
            return {2047, 2047, 1, 1};
        int width{}, height{};
        auto mask = f->raster(static_cast<std::uint32_t>(c), size, width, height);
        if (width < 1 || height < 1)
            return {2047, 2047, 1, 1};
        if (glyph_x + width + 2 > 2048) {
            glyph_x = 1024;
            glyph_y += glyph_row + 2;
            glyph_row = 0;
        }
        if (glyph_y + height + 2 > 2048)
            throw std::runtime_error("Obsidian font atlas full");
        AtlasRegion r{glyph_x, glyph_y, width, height};
        for (int y = 0; y < height; ++y)
            for (int x = 0; x < width; ++x) {
                auto p = static_cast<std::size_t>((r.y + y) * 2048 + r.x + x) * 4;
                pixels[p] = 255;
                pixels[p + 1] = 255;
                pixels[p + 2] = 255;
                pixels[p + 3] = mask[y * width + x];
            }
        glyph_x += width + 2;
        glyph_row = std::max(glyph_row, height);
        glyphs[key] = r;
        dirty = true;
        return r;
    }
    void upload() {
        if (!dirty)
            return;
        std::memcpy(staging.mapped, pixels.data(), pixels.size());
        VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        vk(vkBeginCommandBuffer(command, &bi), "vkBeginCommandBuffer upload");
        barrier(command, atlas.image, VK_IMAGE_LAYOUT_UNDEFINED,
                VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0, VK_ACCESS_TRANSFER_WRITE_BIT,
                VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
        VkBufferImageCopy copy{};
        copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        copy.imageExtent = {2048, 2048, 1};
        vkCmdCopyBufferToImage(command, staging.buffer, atlas.image,
                               VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
        barrier(command, atlas.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_ACCESS_TRANSFER_WRITE_BIT,
                VK_ACCESS_SHADER_READ_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
        vk(vkEndCommandBuffer(command), "vkEndCommandBuffer upload");
        submit();
        dirty = false;
    }
    void submit() {
        VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        si.commandBufferCount = 1;
        si.pCommandBuffers = &command;
        vk(vkResetFences(device, 1, &fence), "vkResetFences");
        vk(vkQueueSubmit(queue, 1, &si, fence), "vkQueueSubmit");
        vk(vkWaitForFences(device, 1, &fence, VK_TRUE, std::numeric_limits<std::uint64_t>::max()),
           "vkWaitForFences");
    }
    std::vector<Vertex> geometry(const ui::Scene& scene) {
        std::vector<Vertex> out;
        for (const auto& r : scene.rects) {
            auto texture = r.texture >= 0 && r.texture < 6 ? uv(regions[r.texture], r.uv)
                                                           : uv({2047, 2047, 1, 1});
            if (r.texture < 0)
                texture = uv({2047, 2047, 1, 1});
            put(out, r.rect.x, r.rect.y, r.rect.w, r.rect.h, texture, r.color);
        }
        for (const auto& t : scene.texts) {
            ui::Font* f = t.font == 1 ? ten.get() : seven.get();
            if (!f)
                continue;
            const auto cp = ui::utf8(t.text);
            const int size = std::max(1, int(std::round(t.size)));
            int width = 0;
            for (auto c : cp)
                width += f->advance(c, size);
            float x = t.x - (t.align == 1 ? width * .5f : 0);
            for (auto c : cp) {
                auto g = f->glyph(c, size);
                auto r = glyph(t.font, size, int(c));
                if (g.w > 0 && g.h > 0) {
                    auto tex = uv(r);
                    const float y = t.y + size * .8f + g.top;
                    if (t.shadow) {
                        auto shadow = ui::from_rgba(0x0000004d);
                        put(out, x + g.left + 2, y + 2, g.w, g.h, tex, shadow);
                    }
                    put(out, x + g.left, y, g.w, g.h, tex, t.color);
                }
                x += g.advance;
            }
        }
        return out;
    }
    void draw(const std::vector<Vertex>& geometry) {
        if (geometry.size() * sizeof(Vertex) > vertex.size)
            throw std::runtime_error("UI vertex buffer full");
        if (!geometry.empty())
            std::memcpy(vertex.mapped, geometry.data(), geometry.size() * sizeof(Vertex));
        VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        vk(vkBeginCommandBuffer(command, &bi), "vkBeginCommandBuffer draw");
        VkClearValue clear{};
        clear.color.float32[0] = 0;
        clear.color.float32[1] = 0;
        clear.color.float32[2] = 0;
        clear.color.float32[3] = 1;
        VkRenderPassBeginInfo rp{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
        rp.renderPass = pass;
        rp.framebuffer = framebuffer;
        rp.renderArea.extent = {options.width, options.height};
        rp.clearValueCount = 1;
        rp.pClearValues = &clear;
        vkCmdBeginRenderPass(command, &rp, VK_SUBPASS_CONTENTS_INLINE);
        vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
        vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 0, 1, &set, 0,
                                nullptr);
        VkViewport viewport{0, 0, float(options.width), float(options.height), 0, 1};
        VkRect2D scissor{{0, 0}, {options.width, options.height}};
        vkCmdSetViewport(command, 0, 1, &viewport);
        vkCmdSetScissor(command, 0, 1, &scissor);
        float size[] = {float(options.width), float(options.height)};
        vkCmdPushConstants(command, layout, VK_SHADER_STAGE_VERTEX_BIT, 0, 8, size);
        VkDeviceSize offset = 0;
        vkCmdBindVertexBuffers(command, 0, 1, &vertex.buffer, &offset);
        if (!geometry.empty())
            vkCmdDraw(command, static_cast<std::uint32_t>(geometry.size()), 1, 0, 0);
        vkCmdEndRenderPass(command);
        barrier(command, target.image, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                VK_ACCESS_TRANSFER_READ_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                VK_PIPELINE_STAGE_TRANSFER_BIT);
        VkBufferImageCopy copy{};
        copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        copy.imageExtent = {options.width, options.height, 1};
        vkCmdCopyImageToBuffer(command, target.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                               readback.buffer, 1, &copy);
        barrier(command, target.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_ACCESS_TRANSFER_READ_BIT,
                VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT);
        vk(vkEndCommandBuffer(command), "vkEndCommandBuffer draw");
        submit();
    }
    assets::Image render(const ui::Scene& scene) {
        auto begin = std::chrono::steady_clock::now();
        auto g = geometry(scene);
        upload();
        draw(g);
        const auto end = std::chrono::steady_clock::now();
        frame_ms = std::chrono::duration<double, std::milli>(end - begin).count();
        assets::Image out{int(options.width), int(options.height),
                          std::vector<std::uint8_t>(options.width * options.height * 4)};
        std::memcpy(out.rgba.data(), readback.mapped, out.rgba.size());
        return out;
    }
    void resize(std::uint32_t w, std::uint32_t h) {
        if (!w || !h)
            return;
        if (w == options.width && h == options.height)
            return;
        vkDeviceWaitIdle(device);
        options.width = w;
        options.height = h;
        make_target();
    }
    void clear_surface() {
        if (device) {
            vkDeviceWaitIdle(device);
            for (auto f : swap_frames)
                if (f)
                    vkDestroyFramebuffer(device, f, nullptr);
            swap_frames.clear();
            for (auto v : swap_views)
                if (v)
                    vkDestroyImageView(device, v, nullptr);
            swap_views.clear();
            if (swapchain)
                vkDestroySwapchainKHR(device, swapchain, nullptr);
            swapchain = {};
            swap_images.clear();
            if (surface_pipeline)
                vkDestroyPipeline(device, surface_pipeline, nullptr);
            if (surface_pass)
                vkDestroyRenderPass(device, surface_pass, nullptr);
            surface_pipeline = {};
            surface_pass = {};
            if (available)
                vkDestroySemaphore(device, available, nullptr);
            if (finished)
                vkDestroySemaphore(device, finished, nullptr);
            available = {};
            finished = {};
        }
        if (instance && surface)
            vkDestroySurfaceKHR(instance, surface, nullptr);
        surface = {};
    }
    void set_surface(void* window, [[maybe_unused]] void* display) {
        clear_surface();
        if (!window)
            return;
        if (!swapchain_supported)
            throw std::runtime_error("Vulkan device lacks VK_KHR_swapchain");
#ifdef __ANDROID__
        VkAndroidSurfaceCreateInfoKHR ci{VK_STRUCTURE_TYPE_ANDROID_SURFACE_CREATE_INFO_KHR};
        ci.window = static_cast<ANativeWindow*>(window);
        vk(vkCreateAndroidSurfaceKHR(instance, &ci, nullptr, &surface),
           "vkCreateAndroidSurfaceKHR");
#elif defined(_WIN32)
        VkWin32SurfaceCreateInfoKHR ci{VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR};
        ci.hinstance = static_cast<HINSTANCE>(display);
        ci.hwnd = static_cast<HWND>(window);
        vk(vkCreateWin32SurfaceKHR(instance, &ci, nullptr, &surface), "vkCreateWin32SurfaceKHR");
#else
        struct XlibSurface {
            VkStructureType sType;
            const void* next;
            VkFlags flags;
            void* display;
            unsigned long window;
        };
        using Fn = VkResult(VKAPI_PTR*)(VkInstance, const XlibSurface*,
                                        const VkAllocationCallbacks*, VkSurfaceKHR*);
        auto fn = reinterpret_cast<Fn>(vkGetInstanceProcAddr(instance, "vkCreateXlibSurfaceKHR"));
        if (!fn)
            throw std::runtime_error("Vulkan loader lacks VK_KHR_xlib_surface");
        XlibSurface ci{VK_STRUCTURE_TYPE_XLIB_SURFACE_CREATE_INFO_KHR, nullptr, 0, display,
                       reinterpret_cast<std::uintptr_t>(window)};
        vk(fn(instance, &ci, nullptr, &surface), "vkCreateXlibSurfaceKHR");
#endif
        VkBool32 supported{};
        vk(vkGetPhysicalDeviceSurfaceSupportKHR(physical, family, surface, &supported),
           "vkGetPhysicalDeviceSurfaceSupportKHR");
        if (!supported)
            throw std::runtime_error("Vulkan surface is not supported by selected queue");
        VkSurfaceCapabilitiesKHR caps{};
        vk(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(physical, surface, &caps),
           "vkGetPhysicalDeviceSurfaceCapabilitiesKHR");
        std::uint32_t n{};
        vk(vkGetPhysicalDeviceSurfaceFormatsKHR(physical, surface, &n, nullptr),
           "vkGetPhysicalDeviceSurfaceFormatsKHR");
        if (!n)
            throw std::runtime_error("Vulkan surface has no formats");
        std::vector<VkSurfaceFormatKHR> formats(n);
        vk(vkGetPhysicalDeviceSurfaceFormatsKHR(physical, surface, &n, formats.data()),
           "vkGetPhysicalDeviceSurfaceFormatsKHR");
        auto selected = formats[0];
        for (auto f : formats)
            if (f.format == VK_FORMAT_R8G8B8A8_UNORM)
                selected = f;
        for (auto f : formats)
            if (selected.format != VK_FORMAT_R8G8B8A8_UNORM && f.format == VK_FORMAT_B8G8R8A8_UNORM)
                selected = f;
        surface_format = selected.format;
        if (caps.currentExtent.width != std::numeric_limits<std::uint32_t>::max())
            resize(caps.currentExtent.width, caps.currentExtent.height);
        if (surface_format != VK_FORMAT_R8G8B8A8_UNORM &&
            surface_format != VK_FORMAT_B8G8R8A8_UNORM &&
            surface_format != VK_FORMAT_R8G8B8A8_SRGB && surface_format != VK_FORMAT_B8G8R8A8_SRGB)
            throw std::runtime_error("Vulkan surface does not expose RGBA8/BGRA8");
        surface_pass = make_pass(surface_format);
        surface_pipeline = make_pipeline(surface_pass);
        VkSwapchainCreateInfoKHR sc{VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
        sc.surface = surface;
        sc.minImageCount = std::max(2u, caps.minImageCount);
        if (caps.maxImageCount && sc.minImageCount > caps.maxImageCount)
            sc.minImageCount = caps.maxImageCount;
        sc.imageFormat = surface_format;
        sc.imageColorSpace = selected.colorSpace;
        sc.imageExtent = {options.width, options.height};
        sc.imageArrayLayers = 1;
        sc.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
        sc.preTransform = caps.currentTransform;
        if (caps.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR)
            sc.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
        else if (caps.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR)
            sc.compositeAlpha = VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR;
        else if (caps.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR)
            sc.compositeAlpha = VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR;
        else
            throw std::runtime_error("Vulkan surface has no supported composite alpha");
        sc.presentMode = VK_PRESENT_MODE_FIFO_KHR;
        std::uint32_t mode_count{};
        vk(vkGetPhysicalDeviceSurfacePresentModesKHR(physical, surface, &mode_count, nullptr),
           "vkGetPhysicalDeviceSurfacePresentModesKHR");
        std::vector<VkPresentModeKHR> modes(mode_count);
        if (mode_count) {
            vk(vkGetPhysicalDeviceSurfacePresentModesKHR(physical, surface, &mode_count,
                                                         modes.data()),
               "vkGetPhysicalDeviceSurfacePresentModesKHR");
            if (std::find(modes.begin(), modes.end(), VK_PRESENT_MODE_MAILBOX_KHR) != modes.end())
                sc.presentMode = VK_PRESENT_MODE_MAILBOX_KHR;
        }
        sc.clipped = VK_TRUE;
        vk(vkCreateSwapchainKHR(device, &sc, nullptr, &swapchain), "vkCreateSwapchainKHR");
        vk(vkGetSwapchainImagesKHR(device, swapchain, &n, nullptr), "vkGetSwapchainImagesKHR");
        swap_images.resize(n);
        vk(vkGetSwapchainImagesKHR(device, swapchain, &n, swap_images.data()),
           "vkGetSwapchainImagesKHR");
        for (auto im : swap_images) {
            VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
            vi.image = im;
            vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
            vi.format = surface_format;
            vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
            VkImageView view{};
            vk(vkCreateImageView(device, &vi, nullptr, &view), "vkCreateImageView swapchain");
            swap_views.push_back(view);
            VkFramebufferCreateInfo fi{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
            fi.renderPass = surface_pass;
            fi.attachmentCount = 1;
            fi.pAttachments = &swap_views.back();
            fi.width = options.width;
            fi.height = options.height;
            fi.layers = 1;
            VkFramebuffer fb{};
            vk(vkCreateFramebuffer(device, &fi, nullptr, &fb), "vkCreateFramebuffer swapchain");
            swap_frames.push_back(fb);
        }
        VkSemaphoreCreateInfo si{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        vk(vkCreateSemaphore(device, &si, nullptr, &available), "vkCreateSemaphore");
        vk(vkCreateSemaphore(device, &si, nullptr, &finished), "vkCreateSemaphore");
    }
    bool present(const ui::Scene& scene) {
        if (!swapchain)
            return false;
        auto g = geometry(scene);
        upload();
        std::uint32_t index{};
        auto result =
            vkAcquireNextImageKHR(device, swapchain, std::numeric_limits<std::uint64_t>::max(),
                                  available, VK_NULL_HANDLE, &index);
        if (result == VK_ERROR_OUT_OF_DATE_KHR || result == VK_ERROR_SURFACE_LOST_KHR)
            return false;
        if (result != VK_SUBOPTIMAL_KHR)
            vk(result, "vkAcquireNextImageKHR");
        if (g.size() * sizeof(Vertex) > vertex.size)
            throw std::runtime_error("UI vertex buffer full");
        if (!g.empty())
            std::memcpy(vertex.mapped, g.data(), g.size() * sizeof(Vertex));
        VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        vk(vkBeginCommandBuffer(command, &bi), "vkBeginCommandBuffer present");
        VkClearValue clear{};
        clear.color.float32[3] = 1;
        VkRenderPassBeginInfo rp{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
        rp.renderPass = surface_pass;
        rp.framebuffer = swap_frames[index];
        rp.renderArea.extent = {options.width, options.height};
        rp.clearValueCount = 1;
        rp.pClearValues = &clear;
        vkCmdBeginRenderPass(command, &rp, VK_SUBPASS_CONTENTS_INLINE);
        vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_GRAPHICS, surface_pipeline);
        vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 0, 1, &set, 0,
                                nullptr);
        VkViewport viewport{0, 0, float(options.width), float(options.height), 0, 1};
        VkRect2D scissor{{0, 0}, {options.width, options.height}};
        vkCmdSetViewport(command, 0, 1, &viewport);
        vkCmdSetScissor(command, 0, 1, &scissor);
        float size[] = {float(options.width), float(options.height)};
        vkCmdPushConstants(command, layout, VK_SHADER_STAGE_VERTEX_BIT, 0, 8, size);
        VkDeviceSize offset = 0;
        vkCmdBindVertexBuffers(command, 0, 1, &vertex.buffer, &offset);
        if (!g.empty())
            vkCmdDraw(command, static_cast<std::uint32_t>(g.size()), 1, 0, 0);
        vkCmdEndRenderPass(command);
        barrier(command, swap_images[index], VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, 0,
                VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT);
        vk(vkEndCommandBuffer(command), "vkEndCommandBuffer present");
        VkPipelineStageFlags wait = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        si.waitSemaphoreCount = 1;
        si.pWaitSemaphores = &available;
        si.pWaitDstStageMask = &wait;
        si.commandBufferCount = 1;
        si.pCommandBuffers = &command;
        si.signalSemaphoreCount = 1;
        si.pSignalSemaphores = &finished;
        vk(vkResetFences(device, 1, &fence), "vkResetFences");
        vk(vkQueueSubmit(queue, 1, &si, fence), "vkQueueSubmit");
        VkPresentInfoKHR pi{
            VK_STRUCTURE_TYPE_PRESENT_INFO_KHR, nullptr, 0, nullptr, 0, nullptr, nullptr, nullptr};
        pi.waitSemaphoreCount = 1;
        pi.pWaitSemaphores = &finished;
        pi.swapchainCount = 1;
        pi.pSwapchains = &swapchain;
        pi.pImageIndices = &index;
        result = vkQueuePresentKHR(queue, &pi);
        if (result != VK_SUBOPTIMAL_KHR && result != VK_ERROR_OUT_OF_DATE_KHR &&
            result != VK_ERROR_SURFACE_LOST_KHR)
            vk(result, "vkQueuePresentKHR");
        vk(vkWaitForFences(device, 1, &fence, VK_TRUE, std::numeric_limits<std::uint64_t>::max()),
           "vkWaitForFences");
        return result == VK_SUCCESS || result == VK_SUBOPTIMAL_KHR;
    }
};
Renderer::Renderer(Options o) : impl_(std::make_unique<Impl>(o)) {}
Renderer::~Renderer() = default;
assets::Image Renderer::render(const ui::Scene& scene) {
    return impl_->render(scene);
}
Statistics Renderer::statistics() const {
    return {impl_->device_name, impl_->driver_name, impl_->api_version, impl_->frame_ms};
}
void Renderer::resize(std::uint32_t w, std::uint32_t h) {
    impl_->resize(w, h);
}
void Renderer::set_surface(void* w, void* d) {
    impl_->set_surface(w, d);
}
bool Renderer::present(const ui::Scene& scene) {
    return impl_->present(scene);
}
} // namespace obsidian::render

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic pop
#endif
