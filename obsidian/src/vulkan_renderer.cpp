// Obsidian Vulkan renderer.
//
// Design notes (mobile-first):
//  * The loader is resolved at runtime (dlopen), so one binary serves
//    desktop (libvulkan.so.1), Android (libvulkan.so) and Windows
//    (vulkan-1.dll) without link-time loader dependencies.
//  * One explicit render pass per frame phase with DONT_CARE-friendly
//    attachment ops where the contents are fully overwritten; scene and UI
//    composite in a single pass when rendering at native resolution, and
//    through a scaled offscreen target + blit pass when the dynamic
//    resolution governor reduces scale (common on tile-based GPUs).
//  * Frames-in-flight bound command buffers, descriptor pools, UBOs and
//    staging buffers; GPU resources retired through a frame-counted queue
//    so destruction never races the GPU.
//  * Chunk meshes are immutable GPU buffers keyed by content identity and
//    reused across frames; per-frame dynamic data (entities, particles,
//    UI) uses persistent host-visible buffers written once per frame.
//  * Timestamp queries measure GPU time; a simple governor adjusts render
//    scale against the configured target frame rate.
#include "obsidian/render.hpp"

#include "obsidian/platform.hpp"
#include "obsidian/ui.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <unordered_map>

#if defined(__ANDROID__)
#  include <android/native_window.h>
#  include <dlfcn.h>
#elif defined(_WIN32)
#  include <windows.h>
#else
#  include <dlfcn.h>
#endif

#define VK_NO_PROTOTYPES 1
#include <vulkan/vulkan.h>

// Surface extension names without pulling in X11/Android platform headers;
// the create-info structs used below are minimal local mirrors.
#ifndef VK_KHR_XLIB_SURFACE_EXTENSION_NAME
#define VK_KHR_XLIB_SURFACE_EXTENSION_NAME "VK_KHR_xlib_surface"
#endif
#ifndef VK_KHR_ANDROID_SURFACE_EXTENSION_NAME
#define VK_KHR_ANDROID_SURFACE_EXTENSION_NAME "VK_KHR_android_surface"
#endif

#include "../shaders/generated/blit_frag.spv.h"
#include "../shaders/generated/blit_vert.spv.h"
#include "../shaders/generated/entity_frag.spv.h"
#include "../shaders/generated/entity_vert.spv.h"
#include "../shaders/generated/particle_frag.spv.h"
#include "../shaders/generated/particle_vert.spv.h"
#include "../shaders/generated/sky_frag.spv.h"
#include "../shaders/generated/sky_vert.spv.h"
#include "../shaders/generated/terrain_frag.spv.h"
#include "../shaders/generated/terrain_vert.spv.h"
#include "../shaders/generated/ui_frag.spv.h"
#include "../shaders/generated/ui_vert.spv.h"

namespace obsidian::render {
namespace {

// Minimal platform surface structs (avoid X11/Android headers in this TU).
struct VkXlibSurfaceCreateInfo {
    VkStructureType sType;
    const void* pNext;
    uint32_t flags;
    void* display;
    uint64_t window;
};
typedef VkResult (*PFN_createXlibSurface)(VkInstance, const VkXlibSurfaceCreateInfo*, const VkAllocationCallbacks*, VkSurfaceKHR*);
struct VkAndroidSurfaceCreateInfo {
    VkStructureType sType;
    const void* pNext;
    uint32_t flags;
    void* window; // ANativeWindow*
};
typedef VkResult (*PFN_createAndroidSurface)(VkInstance, const VkAndroidSurfaceCreateInfo*, const VkAllocationCallbacks*, VkSurfaceKHR*);

struct Loader {
    void* lib = nullptr;
    // Instance-level
    PFN_vkCreateInstance createInstance = nullptr;
    PFN_vkDestroyInstance destroyInstance = nullptr;
    PFN_vkEnumerateInstanceVersion enumerateInstanceVersion = nullptr;
    PFN_vkEnumerateInstanceExtensionProperties enumerateInstanceExtensions = nullptr;
    PFN_vkEnumeratePhysicalDevices enumeratePhysicalDevices = nullptr;
    PFN_vkGetPhysicalDeviceProperties getPhysicalDeviceProperties = nullptr;
    PFN_vkGetPhysicalDeviceFeatures getPhysicalDeviceFeatures = nullptr;
    PFN_vkGetPhysicalDeviceQueueFamilyProperties getPhysicalDeviceQueueFamilies = nullptr;
    PFN_vkGetPhysicalDeviceMemoryProperties getPhysicalDeviceMemoryProperties = nullptr;
    PFN_vkGetPhysicalDeviceFormatProperties getPhysicalDeviceFormatProperties = nullptr;
    PFN_vkEnumerateDeviceExtensionProperties enumerateDeviceExtensions = nullptr;
    PFN_vkCreateDevice createDevice = nullptr;
    PFN_vkDestroyDevice destroyDevice = nullptr;
    PFN_vkGetDeviceProcAddr getDeviceProcAddr = nullptr;
    PFN_vkGetInstanceProcAddr getInstanceProcAddr = nullptr;
    PFN_vkGetPhysicalDeviceSurfaceCapabilitiesKHR getSurfaceCapabilities = nullptr;
    PFN_vkGetPhysicalDeviceSurfaceFormatsKHR getSurfaceFormats = nullptr;
    PFN_vkGetPhysicalDeviceSurfacePresentModesKHR getSurfacePresentModes = nullptr;
    PFN_createXlibSurface createXlibSurface = nullptr;
    PFN_createAndroidSurface createAndroidSurface = nullptr;
    PFN_vkDestroySurfaceKHR destroySurface = nullptr;
    // Device-level (filled after device creation)
    PFN_vkGetDeviceQueue getDeviceQueue = nullptr;
    PFN_vkQueueSubmit queueSubmit = nullptr;
    PFN_vkQueueWaitIdle queueWaitIdle = nullptr;
    PFN_vkDeviceWaitIdle deviceWaitIdle = nullptr;
    PFN_vkQueuePresentKHR queuePresent = nullptr;
    PFN_vkCreateSemaphore createSemaphore = nullptr;
    PFN_vkDestroySemaphore destroySemaphore = nullptr;
    PFN_vkCreateFence createFence = nullptr;
    PFN_vkDestroyFence destroyFence = nullptr;
    PFN_vkWaitForFences waitForFences = nullptr;
    PFN_vkResetFences resetFences = nullptr;
    PFN_vkCreateBuffer createBuffer = nullptr;
    PFN_vkDestroyBuffer destroyBuffer = nullptr;
    PFN_vkGetBufferMemoryRequirements getBufferMemoryRequirements = nullptr;
    PFN_vkCreateImage createImage = nullptr;
    PFN_vkDestroyImage destroyImage = nullptr;
    PFN_vkGetImageMemoryRequirements getImageMemoryRequirements = nullptr;
    PFN_vkCreateImageView createImageView = nullptr;
    PFN_vkDestroyImageView destroyImageView = nullptr;
    PFN_vkAllocateMemory allocateMemory = nullptr;
    PFN_vkFreeMemory freeMemory = nullptr;
    PFN_vkBindBufferMemory bindBufferMemory = nullptr;
    PFN_vkBindImageMemory bindImageMemory = nullptr;
    PFN_vkMapMemory mapMemory = nullptr;
    PFN_vkUnmapMemory unmapMemory = nullptr;
    PFN_vkCreateRenderPass createRenderPass = nullptr;
    PFN_vkDestroyRenderPass destroyRenderPass = nullptr;
    PFN_vkCreateFramebuffer createFramebuffer = nullptr;
    PFN_vkDestroyFramebuffer destroyFramebuffer = nullptr;
    PFN_vkCreatePipelineLayout createPipelineLayout = nullptr;
    PFN_vkDestroyPipelineLayout destroyPipelineLayout = nullptr;
    PFN_vkCreateGraphicsPipelines createGraphicsPipelines = nullptr;
    PFN_vkDestroyPipeline destroyPipeline = nullptr;
    PFN_vkCreateShaderModule createShaderModule = nullptr;
    PFN_vkDestroyShaderModule destroyShaderModule = nullptr;
    PFN_vkCreateDescriptorSetLayout createDescriptorSetLayout = nullptr;
    PFN_vkDestroyDescriptorSetLayout destroyDescriptorSetLayout = nullptr;
    PFN_vkCreateDescriptorPool createDescriptorPool = nullptr;
    PFN_vkDestroyDescriptorPool destroyDescriptorPool = nullptr;
    PFN_vkResetDescriptorPool resetDescriptorPool = nullptr;
    PFN_vkAllocateDescriptorSets allocateDescriptorSets = nullptr;
    PFN_vkUpdateDescriptorSets updateDescriptorSets = nullptr;
    PFN_vkCreateCommandPool createCommandPool = nullptr;
    PFN_vkDestroyCommandPool destroyCommandPool = nullptr;
    PFN_vkAllocateCommandBuffers allocateCommandBuffers = nullptr;
    PFN_vkBeginCommandBuffer beginCommandBuffer = nullptr;
    PFN_vkEndCommandBuffer endCommandBuffer = nullptr;
    PFN_vkResetCommandBuffer resetCommandBuffer = nullptr;
    PFN_vkCmdBeginRenderPass cmdBeginRenderPass = nullptr;
    PFN_vkCmdEndRenderPass cmdEndRenderPass = nullptr;
    PFN_vkCmdBindPipeline cmdBindPipeline = nullptr;
    PFN_vkCmdBindVertexBuffers cmdBindVertexBuffers = nullptr;
    PFN_vkCmdBindIndexBuffer cmdBindIndexBuffer = nullptr;
    PFN_vkCmdBindDescriptorSets cmdBindDescriptorSets = nullptr;
    PFN_vkCmdDraw cmdDraw = nullptr;
    PFN_vkCmdDrawIndexed cmdDrawIndexed = nullptr;
    PFN_vkCmdPushConstants cmdPushConstants = nullptr;
    PFN_vkCmdSetViewport cmdSetViewport = nullptr;
    PFN_vkCmdSetScissor cmdSetScissor = nullptr;
    PFN_vkCmdCopyBuffer cmdCopyBuffer = nullptr;
    PFN_vkCmdCopyBufferToImage cmdCopyBufferToImage = nullptr;
    PFN_vkCmdCopyImageToBuffer cmdCopyImageToBuffer = nullptr;
    PFN_vkCmdCopyImage cmdCopyImage = nullptr;
    PFN_vkCmdPipelineBarrier cmdPipelineBarrier = nullptr;
    PFN_vkCreateSampler createSampler = nullptr;
    PFN_vkDestroySampler destroySampler = nullptr;
    PFN_vkCreateSwapchainKHR createSwapchain = nullptr;
    PFN_vkDestroySwapchainKHR destroySwapchain = nullptr;
    PFN_vkGetSwapchainImagesKHR getSwapchainImages = nullptr;
    PFN_vkAcquireNextImageKHR acquireNextImage = nullptr;
    PFN_vkCreateQueryPool createQueryPool = nullptr;
    PFN_vkDestroyQueryPool destroyQueryPool = nullptr;
    PFN_vkCmdResetQueryPool cmdResetQueryPool = nullptr;
    PFN_vkCmdWriteTimestamp cmdWriteTimestamp = nullptr;
    PFN_vkGetQueryPoolResults getQueryPoolResults = nullptr;
};

void* loadLib(const char* name) {
#if defined(_WIN32)
    return reinterpret_cast<void*>(LoadLibraryA(name));
#else
    return dlopen(name, RTLD_NOW | RTLD_LOCAL);
#endif
}
void* loadSym(void* lib, const char* name) {
#if defined(_WIN32)
    return reinterpret_cast<void*>(GetProcAddress(reinterpret_cast<HMODULE>(lib), name));
#else
    return dlsym(lib, name);
#endif
}

template <typename T>
T loadFrom(void* lib, const char* name) {
    return reinterpret_cast<T>(loadSym(lib, name));
}

Mat4 invertMat4(const Mat4& m) {
    const float* a = m.m.data();
    float inv[16];
    inv[0] = a[5] * a[10] * a[15] - a[5] * a[11] * a[14] - a[9] * a[6] * a[15] + a[9] * a[7] * a[14] +
             a[13] * a[6] * a[11] - a[13] * a[7] * a[10];
    inv[4] = -a[4] * a[10] * a[15] + a[4] * a[11] * a[14] + a[8] * a[6] * a[15] - a[8] * a[7] * a[14] -
             a[12] * a[6] * a[11] + a[12] * a[7] * a[10];
    inv[8] = a[4] * a[9] * a[15] - a[4] * a[11] * a[13] - a[8] * a[5] * a[15] + a[8] * a[7] * a[13] +
             a[12] * a[5] * a[11] - a[12] * a[7] * a[9];
    inv[12] = -a[4] * a[9] * a[14] + a[4] * a[10] * a[13] + a[8] * a[5] * a[14] - a[8] * a[6] * a[13] -
              a[12] * a[5] * a[10] + a[12] * a[6] * a[9];
    inv[1] = -a[1] * a[10] * a[15] + a[1] * a[11] * a[14] + a[9] * a[2] * a[15] - a[9] * a[3] * a[14] -
             a[13] * a[2] * a[11] + a[13] * a[3] * a[10];
    inv[5] = a[0] * a[10] * a[15] - a[0] * a[11] * a[14] - a[8] * a[2] * a[15] + a[8] * a[3] * a[14] +
             a[12] * a[2] * a[11] - a[12] * a[3] * a[10];
    inv[9] = -a[0] * a[9] * a[15] + a[0] * a[11] * a[13] + a[8] * a[1] * a[15] - a[8] * a[3] * a[13] -
             a[12] * a[1] * a[11] + a[12] * a[3] * a[9];
    inv[13] = a[0] * a[9] * a[14] - a[0] * a[10] * a[13] - a[8] * a[1] * a[14] + a[8] * a[2] * a[13] +
              a[12] * a[1] * a[10] - a[12] * a[2] * a[9];
    inv[2] = a[1] * a[6] * a[15] - a[1] * a[7] * a[14] - a[5] * a[2] * a[15] + a[5] * a[3] * a[14] +
             a[13] * a[2] * a[7] - a[13] * a[3] * a[6];
    inv[6] = -a[0] * a[6] * a[15] + a[0] * a[7] * a[14] + a[4] * a[2] * a[15] - a[4] * a[3] * a[14] -
             a[12] * a[2] * a[7] + a[12] * a[3] * a[6];
    inv[10] = a[0] * a[5] * a[15] - a[0] * a[7] * a[13] - a[4] * a[1] * a[15] + a[4] * a[3] * a[13] +
              a[12] * a[1] * a[7] - a[12] * a[3] * a[5];
    inv[14] = -a[0] * a[5] * a[14] + a[0] * a[6] * a[13] + a[4] * a[1] * a[14] - a[4] * a[2] * a[13] -
              a[12] * a[1] * a[6] + a[12] * a[2] * a[5];
    inv[3] = -a[1] * a[6] * a[11] + a[1] * a[7] * a[10] + a[5] * a[2] * a[11] - a[5] * a[3] * a[10] -
             a[13] * a[2] * a[7] + a[13] * a[3] * a[6];
    inv[7] = a[0] * a[6] * a[11] - a[0] * a[7] * a[10] - a[4] * a[2] * a[11] + a[4] * a[3] * a[10] +
             a[12] * a[2] * a[7] - a[12] * a[3] * a[6];
    inv[11] = -a[0] * a[5] * a[11] + a[0] * a[7] * a[9] + a[4] * a[1] * a[11] - a[4] * a[3] * a[9] -
              a[12] * a[1] * a[7] + a[12] * a[3] * a[5];
    inv[15] = a[0] * a[5] * a[10] - a[0] * a[6] * a[9] - a[4] * a[1] * a[10] + a[4] * a[2] * a[9] +
              a[12] * a[1] * a[6] - a[12] * a[2] * a[5];
    float det = a[0] * inv[0] + a[1] * inv[4] + a[2] * inv[8] + a[3] * inv[12];
    Mat4 out = Mat4::identity();
    if (std::abs(det) < 1e-12F) return out;
    float invDet = 1.0F / det;
    for (int i = 0; i < 16; ++i) out.m[i] = inv[i] * invDet;
    return out;
}

struct CameraUbo {
    Mat4 viewProj;
    Mat4 invViewProj;
    Vec4 cameraPos;
    Vec4 sunDir;
    Vec4 fogColor;
    Vec4 fogParams;
    Vec4 skyZenith;
    Vec4 skyHorizon;
    Vec4 camRight;
    Vec4 camUp;
};

struct GpuBuffer {
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkDeviceSize size = 0;
    void* mapped = nullptr;
};

struct GpuImage {
    VkImage image = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    uint32_t width = 0, height = 0;
    VkFormat format = VK_FORMAT_UNDEFINED;
    uint32_t layers = 1;
};

struct GpuMesh {
    GpuBuffer buffer;
    uint32_t opaqueIndexOffset = 0, opaqueIndexCount = 0;
    uint32_t cutoutIndexOffset = 0, cutoutIndexCount = 0;
    uint32_t translucentIndexOffset = 0, translucentIndexCount = 0;
    uint32_t vertexBase = 0; // vertices follow indices in the same buffer? no: separate regions below
    VkDeviceSize vertexOffset = 0;
    VkDeviceSize indexOffset = 0;
};

enum class BlendKind { None, Normal, Additive, Multiply };

class VulkanRenderer final : public IRenderer {
public:
    bool init(const RendererConfig& config) override {
        config_ = config;
        caps_ = Capabilities{};
        const platform::SurfaceInfo* surfaceInfo = static_cast<const platform::SurfaceInfo*>(config.platformSurfaceInfo);
        if (surfaceInfo != nullptr) surfaceInfo_ = *surfaceInfo;
        return initialize();
    }
    void shutdown() override { destroyAll(); }
    [[nodiscard]] const Capabilities& capabilities() const override { return caps_; }
    void resize(int width, int height) override {
        if (width <= 0 || height <= 0) return;
        if (width == config_.width && height == config_.height) return;
        config_.width = width;
        config_.height = height;
        surfaceInfo_.width = width;
        surfaceInfo_.height = height;
        targetsDirty_ = true;
    }
    bool drawFrame(const SceneFrame& scene, FrameStats& stats) override;
    [[nodiscard]] std::vector<uint8_t> readbackFrame() const override;
    [[nodiscard]] bool isOffscreen() const override { return offscreenMode_; }

private:
    bool initialize();
    void loadInstanceFunctions();
    bool loadDeviceFunctions();
    void destroyAll();
    void destroyTargets();
    bool createDeviceAndQueues();
    bool createSwapchain();
    bool createOffscreenTargets();
    bool createRenderPasses();
    bool createPipelines();
    bool createStaticResources();
    bool recreateSwapchainAndTargets();
    [[nodiscard]] bool ensureTargets();

    uint32_t findMemoryType(uint32_t typeBits, VkMemoryPropertyFlags flags) const;
    GpuBuffer createBuffer(VkDeviceSize size, VkBufferUsageFlags usage, VkMemoryPropertyFlags memFlags);
    void destroyBuffer(GpuBuffer& buffer);
    GpuImage createImage(uint32_t w, uint32_t h, VkFormat format, VkImageUsageFlags usage,
                         VkMemoryPropertyFlags memFlags, uint32_t layers = 1, bool sampledOnly = false);
    void destroyImage(GpuImage& image);
    VkShaderModule createShader(const uint32_t* spirv, size_t words);
    VkPipeline createPipeline(VkRenderPass pass, VkPipelineLayout layout,
                              const uint32_t* vert, size_t vertWords,
                              const uint32_t* frag, size_t fragWords,
                              const std::vector<VkVertexInputBindingDescription>& bindings,
                              const std::vector<VkVertexInputAttributeDescription>& attrs,
                              BlendKind blend, bool depthTest, bool depthWrite, bool cullBack,
                              const VkSpecializationInfo* spec = nullptr);
    VkDeviceSize stagingAlloc(VkDeviceSize bytes, VkDeviceSize alignment);
    void uploadToImage(VkCommandBuffer cmd, const uint8_t* data, GpuImage& image, uint32_t layer, uint32_t w, uint32_t h);
    void retireBuffer(GpuBuffer buffer);
    void processRetirements(uint64_t frame);
    void recordScene(VkCommandBuffer cmd, VkFramebuffer framebuffer, const SceneFrame& scene,
                     uint32_t width, uint32_t height, bool includeUi, FrameStats& stats);
    void recordUi(VkCommandBuffer cmd, const SceneFrame& scene, uint32_t width, uint32_t height, FrameStats& stats);
    void updateDescriptors();
    void updateCameraUbo(const SceneFrame& scene, uint32_t width, uint32_t height);
    [[nodiscard]] GpuMesh& meshForChunk(size_t slot, const render::ChunkDraw& draw, VkCommandBuffer cmd);
    void uploadAtlas(const SceneFrame& scene, VkCommandBuffer cmd);
    void uploadUiPages(const SceneFrame& scene, VkCommandBuffer cmd);

    Loader loader_;
    RendererConfig config_{};
    Capabilities caps_{};
    platform::SurfaceInfo surfaceInfo_{};
    bool offscreenMode_ = true;
    bool initialized_ = false;
    bool targetsDirty_ = true;
    float renderScale_ = 1.0F;

    VkInstance instance_ = VK_NULL_HANDLE;
    VkPhysicalDevice physical_ = VK_NULL_HANDLE;
    VkDevice device_ = VK_NULL_HANDLE;
    VkQueue queue_ = VK_NULL_HANDLE;
    uint32_t queueFamily_ = 0;
    VkPhysicalDeviceMemoryProperties memoryProps_{};
    VkPhysicalDeviceProperties deviceProps_{};
    VkSurfaceKHR surface_ = VK_NULL_HANDLE;
    VkFormat colorFormat_ = VK_FORMAT_B8G8R8A8_UNORM;
    VkFormat depthFormat_ = VK_FORMAT_D32_SFLOAT;
    VkColorSpaceKHR colorSpace_ = VK_COLORSPACE_SRGB_NONLINEAR_KHR;
    VkPresentModeKHR presentMode_ = VK_PRESENT_MODE_FIFO_KHR;

    VkSwapchainKHR swapchain_ = VK_NULL_HANDLE;
    std::vector<VkImage> swapchainImages_;
    std::vector<VkImageView> swapchainViews_;
    std::vector<VkFramebuffer> swapchainFramebuffers_;
    uint32_t swapchainWidth_ = 0, swapchainHeight_ = 0;

    GpuImage offscreenColor_;
    GpuImage depthImage_;
    VkFramebuffer offscreenFramebuffer_ = VK_NULL_HANDLE;
    VkFramebuffer blitFramebuffer_ = VK_NULL_HANDLE; // per swapchain image, recreated with targets
    std::vector<VkFramebuffer> blitFramebuffers_;

    VkRenderPass scenePassSwap_ = VK_NULL_HANDLE;
    VkRenderPass scenePassOff_ = VK_NULL_HANDLE;
    VkRenderPass blitPass_ = VK_NULL_HANDLE;

    VkDescriptorSetLayout layoutA_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout layoutUi_ = VK_NULL_HANDLE;
    VkPipelineLayout pipelineLayoutA_ = VK_NULL_HANDLE;
    VkPipelineLayout pipelineLayoutUi_ = VK_NULL_HANDLE;

    VkPipeline pipelineTerrainOpaque_ = VK_NULL_HANDLE;
    VkPipeline pipelineTerrainCutout_ = VK_NULL_HANDLE;
    VkPipeline pipelineTerrainTranslucent_ = VK_NULL_HANDLE;
    VkPipeline pipelineEntity_ = VK_NULL_HANDLE;
    VkPipeline pipelineEntityTranslucent_ = VK_NULL_HANDLE;
    VkPipeline pipelineParticle_ = VK_NULL_HANDLE;
    VkPipeline pipelineSky_ = VK_NULL_HANDLE;
    VkPipeline pipelineSkyOff_ = VK_NULL_HANDLE;
    VkPipeline pipelineTerrainOff_ = VK_NULL_HANDLE;
    VkPipeline pipelineTerrainCutoutOff_ = VK_NULL_HANDLE;
    VkPipeline pipelineTerrainTranslucentOff_ = VK_NULL_HANDLE;
    VkPipeline pipelineEntityOff_ = VK_NULL_HANDLE;
    VkPipeline pipelineParticleOff_ = VK_NULL_HANDLE;
    VkPipeline pipelineBlit_ = VK_NULL_HANDLE;
    VkPipeline pipelineUiNormal_ = VK_NULL_HANDLE;
    VkPipeline pipelineUiAdditive_ = VK_NULL_HANDLE;
    VkPipeline pipelineUiMultiply_ = VK_NULL_HANDLE;

    VkSampler samplerLinearRepeat_ = VK_NULL_HANDLE;
    VkSampler samplerLinearClamp_ = VK_NULL_HANDLE;

    GpuImage atlasImage_;
    uint64_t atlasRevision_ = 0;
    GpuImage uiPagesImage_;
    uint32_t uiPagesCount_ = 0;
    std::vector<std::pair<int, int>> uiPagesDims_;

    GpuBuffer entityVertexBuffer_;
    GpuBuffer entityInstanceBuffer_;
    GpuBuffer particleVertexBuffer_;
    GpuBuffer particleInstanceBuffer_;
    GpuBuffer uiVertexBuffer_;
    GpuBuffer uiIndexBuffer_;
    GpuBuffer dummyVertexBuffer_;

    struct Slot {
        VkCommandPool pool = VK_NULL_HANDLE;
        VkCommandBuffer cmd = VK_NULL_HANDLE;
        VkFence fence = VK_NULL_HANDLE;
        VkSemaphore imageAvailable = VK_NULL_HANDLE;
        VkSemaphore renderDone = VK_NULL_HANDLE;
        VkDescriptorPool descriptorPool = VK_NULL_HANDLE;
        VkDescriptorSet setA = VK_NULL_HANDLE;
        VkDescriptorSet setUi = VK_NULL_HANDLE;
        GpuBuffer ubo;
        GpuBuffer staging;
        VkDeviceSize stagingOffset = 0;
        double frameStartSeconds = 0.0;
    };
    std::vector<Slot> slots_;
    uint32_t slotIndex_ = 0;
    uint64_t frameNumber_ = 0;

    VkQueryPool queryPool_ = VK_NULL_HANDLE;
    double lastGpuMs_ = 0.0;
    bool queryValid_ = false;

    struct Retired { GpuBuffer buffer; uint64_t frame; };
    std::vector<Retired> retired_;
    std::unordered_map<size_t, GpuMesh> chunkMeshes_;
    std::unordered_map<size_t, uint64_t> chunkMeshIdentity_;

    // Governor state
    double governorAccumMs_ = 0.0;
    int governorFrames_ = 0;
};

} // namespace

namespace {

// ---- helpers ----------------------------------------------------------------

bool hasExtension(const std::vector<VkExtensionProperties>& props, const char* name) {
    for (const auto& p : props) if (std::strcmp(p.extensionName, name) == 0) return true;
    return false;
}

std::vector<uint8_t> stretchRgba(const uint8_t* src, int sw, int sh, int tw, int th) {
    std::vector<uint8_t> out(size_t(tw) * size_t(th) * 4);
    for (int y = 0; y < th; ++y) {
        int sy = std::min(sh - 1, y * sh / std::max(1, th));
        for (int x = 0; x < tw; ++x) {
            int sx = std::min(sw - 1, x * sw / std::max(1, tw));
            const uint8_t* s = src + (size_t(sy) * size_t(sw) + size_t(sx)) * 4;
            uint8_t* d = out.data() + (size_t(y) * size_t(tw) + size_t(x)) * 4;
            std::memcpy(d, s, 4);
        }
    }
    return out;
}

} // namespace

// ---- VulkanRenderer implementation ------------------------------------------

bool VulkanRenderer::initialize() {
    // Load the loader library.
    const char* candidates[] = {"libvulkan.so.1", "libvulkan.so", "vulkan-1.dll", nullptr};
    for (const char** c = candidates; *c != nullptr && loader_.lib == nullptr; ++c)
        loader_.lib = loadLib(*c);
    if (loader_.lib == nullptr) {
        caps_.vulkanAvailable = false;
        caps_.unavailableReason = "Vulkan loader library not found (libvulkan.so.1 / libvulkan.so / vulkan-1.dll)";
        return false;
    }
    loadInstanceFunctions();
    if (loader_.createInstance == nullptr) {
        caps_.unavailableReason = "vkCreateInstance not exported by the loader";
        return false;
    }

    uint32_t apiVersion = VK_API_VERSION_1_0;
    if (loader_.enumerateInstanceVersion != nullptr) {
        uint32_t v = VK_API_VERSION_1_0;
        if (loader_.enumerateInstanceVersion(&v) == VK_SUCCESS) apiVersion = v;
    }
    uint32_t wantApi = std::min(apiVersion, uint32_t(VK_API_VERSION_1_2));
    caps_.apiVersion = wantApi;

    // Instance extensions.
    std::vector<VkExtensionProperties> instanceExts;
    {
        uint32_t count = 0;
        if (loader_.enumerateInstanceExtensions != nullptr &&
            loader_.enumerateInstanceExtensions(nullptr, &count, nullptr) == VK_SUCCESS && count > 0) {
            instanceExts.resize(count);
            (void)loader_.enumerateInstanceExtensions(nullptr, &count, instanceExts.data());
        }
    }
    offscreenMode_ = config_.offscreen || surfaceInfo_.windowHandle == nullptr;
    std::vector<const char*> extNames;
    if (!offscreenMode_) {
        extNames.push_back(VK_KHR_SURFACE_EXTENSION_NAME);
        if (surfaceInfo_.isAndroidWindow) {
            if (hasExtension(instanceExts, VK_KHR_ANDROID_SURFACE_EXTENSION_NAME))
                extNames.push_back(VK_KHR_ANDROID_SURFACE_EXTENSION_NAME);
        } else if (hasExtension(instanceExts, VK_KHR_XLIB_SURFACE_EXTENSION_NAME)) {
            extNames.push_back(VK_KHR_XLIB_SURFACE_EXTENSION_NAME);
        }
    }

    VkApplicationInfo appInfo{};
    appInfo.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    appInfo.pApplicationName = "Obsidian";
    appInfo.applicationVersion = VK_MAKE_VERSION(0, 1, 0);
    appInfo.pEngineName = "Obsidian VulkanRenderer";
    appInfo.engineVersion = VK_MAKE_VERSION(0, 1, 0);
    appInfo.apiVersion = wantApi;

    VkInstanceCreateInfo createInfo{};
    createInfo.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    createInfo.pApplicationInfo = &appInfo;
    createInfo.enabledExtensionCount = uint32_t(extNames.size());
    createInfo.ppEnabledExtensionNames = extNames.data();

    VkResult result = loader_.createInstance(&createInfo, nullptr, &instance_);
    if (result != VK_SUCCESS) {
        caps_.unavailableReason = "vkCreateInstance failed: " + std::to_string(int(result));
        return false;
    }
    caps_.vulkanAvailable = true;

    // Re-resolve instance functions that need a live instance.
    if (loader_.getInstanceProcAddr != nullptr) {
        auto getInst = [&](const char* name) {
            PFN_vkVoidFunction fn = loader_.getInstanceProcAddr(instance_, name);
            return fn;
        };
        loader_.createXlibSurface = reinterpret_cast<PFN_createXlibSurface>(getInst("vkCreateXlibSurfaceKHR"));
        loader_.createAndroidSurface = reinterpret_cast<PFN_createAndroidSurface>(getInst("vkCreateAndroidSurfaceKHR"));
        loader_.destroySurface = reinterpret_cast<PFN_vkDestroySurfaceKHR>(getInst("vkDestroySurfaceKHR"));
    }

    if (!createDeviceAndQueues()) return false;
    if (!loadDeviceFunctions()) {
        caps_.unavailableReason = "failed to resolve device functions";
        return false;
    }
    caps_.dynamicRendering = false; // classic render passes chosen for compatibility
    caps_.timelineSemaphores = false;
    caps_.vramBytes = 0;
    for (uint32_t h = 0; h < memoryProps_.memoryHeapCount; ++h)
        caps_.vramBytes += memoryProps_.memoryHeaps[h].size;
    caps_.maxImageDimension = deviceProps_.limits.maxImageDimension2D;

    // Surface.
    if (!offscreenMode_) {
        VkResult sr = VK_ERROR_INITIALIZATION_FAILED;
        if (surfaceInfo_.isAndroidWindow && loader_.createAndroidSurface != nullptr) {
            VkAndroidSurfaceCreateInfo sci{};
            sci.sType = VK_STRUCTURE_TYPE_ANDROID_SURFACE_CREATE_INFO_KHR;
            sci.window = surfaceInfo_.windowHandle;
            sr = loader_.createAndroidSurface(instance_, &sci, nullptr, &surface_);
        } else if (loader_.createXlibSurface != nullptr) {
            VkXlibSurfaceCreateInfo sci{};
            sci.sType = VK_STRUCTURE_TYPE_XLIB_SURFACE_CREATE_INFO_KHR;
            sci.display = surfaceInfo_.displayHandle;
            sci.window = reinterpret_cast<uint64_t>(surfaceInfo_.windowHandle);
            sr = loader_.createXlibSurface(instance_, &sci, nullptr, &surface_);
        }
        if (sr != VK_SUCCESS || surface_ == VK_NULL_HANDLE) {
            caps_.unavailableReason = "surface creation failed: " + std::to_string(int(sr)) +
                                      " (falling back to offscreen)";
            offscreenMode_ = true;
            surface_ = VK_NULL_HANDLE;
        }
    }

    if (!createStaticResources()) return false;
    if (!createRenderPasses()) return false;
    if (!createPipelines()) return false;

    // Frames in flight.
    uint32_t framesInFlight = config_.framesInFlight;
    if (framesInFlight == 0) framesInFlight = caps_.tier == GpuTier::Software ? 2 : 2;
    framesInFlight = clampv(framesInFlight, 1u, 3u);
    caps_.framesInFlight = framesInFlight;
    slots_.resize(framesInFlight);
    for (auto& slot : slots_) {
        VkCommandPoolCreateInfo poolInfo{};
        poolInfo.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
        poolInfo.queueFamilyIndex = queueFamily_;
        poolInfo.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        if (loader_.createCommandPool(device_, &poolInfo, nullptr, &slot.pool) != VK_SUCCESS) return false;
        VkCommandBufferAllocateInfo allocInfo{};
        allocInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
        allocInfo.commandPool = slot.pool;
        allocInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        allocInfo.commandBufferCount = 1;
        if (loader_.allocateCommandBuffers(device_, &allocInfo, &slot.cmd) != VK_SUCCESS) return false;
        VkFenceCreateInfo fenceInfo{};
        fenceInfo.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
        fenceInfo.flags = VK_FENCE_CREATE_SIGNALED_BIT;
        if (loader_.createFence(device_, &fenceInfo, nullptr, &slot.fence) != VK_SUCCESS) return false;
        VkSemaphoreCreateInfo semInfo{};
        semInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
        if (loader_.createSemaphore(device_, &semInfo, nullptr, &slot.imageAvailable) != VK_SUCCESS) return false;
        if (loader_.createSemaphore(device_, &semInfo, nullptr, &slot.renderDone) != VK_SUCCESS) return false;
        slot.ubo = createBuffer(512, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
                                VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        slot.staging = createBuffer(16u << 20, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                                    VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        if (slot.ubo.buffer == VK_NULL_HANDLE || slot.staging.buffer == VK_NULL_HANDLE) return false;
        if (loader_.mapMemory(device_, slot.ubo.memory, 0, slot.ubo.size, 0, &slot.ubo.mapped) != VK_SUCCESS ||
            loader_.mapMemory(device_, slot.staging.memory, 0, slot.staging.size, 0, &slot.staging.mapped) != VK_SUCCESS)
            return false;
        // Descriptor pool.
        VkDescriptorPoolSize poolSizes[3] = {
            {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 4},
            {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 16},
            {VK_DESCRIPTOR_TYPE_SAMPLER, 4},
        };
        VkDescriptorPoolCreateInfo descInfo{};
        descInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
        descInfo.maxSets = 2;
        descInfo.poolSizeCount = 3;
        descInfo.pPoolSizes = poolSizes;
        if (loader_.createDescriptorPool(device_, &descInfo, nullptr, &slot.descriptorPool) != VK_SUCCESS) return false;
    }

    { // query pool
        VkQueryPoolCreateInfo qinfo{};
        qinfo.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
        qinfo.queryType = VK_QUERY_TYPE_TIMESTAMP;
        qinfo.queryCount = 4;
        if (loader_.createQueryPool(device_, &qinfo, nullptr, &queryPool_) != VK_SUCCESS) return false;
    }

    if (!recreateSwapchainAndTargets()) return false;
    updateDescriptors();
    targetsDirty_ = false;
    initialized_ = true;
    return true;
}

void VulkanRenderer::loadInstanceFunctions() {
    auto& L = loader_;
    void* lib = L.lib;
    L.createInstance = loadFrom<PFN_vkCreateInstance>(lib, "vkCreateInstance");
    L.destroyInstance = loadFrom<PFN_vkDestroyInstance>(lib, "vkDestroyInstance");
    L.enumerateInstanceVersion = loadFrom<PFN_vkEnumerateInstanceVersion>(lib, "vkEnumerateInstanceVersion");
    L.enumerateInstanceExtensions = loadFrom<PFN_vkEnumerateInstanceExtensionProperties>(lib, "vkEnumerateInstanceExtensionProperties");
    L.enumeratePhysicalDevices = loadFrom<PFN_vkEnumeratePhysicalDevices>(lib, "vkEnumeratePhysicalDevices");
    L.getPhysicalDeviceProperties = loadFrom<PFN_vkGetPhysicalDeviceProperties>(lib, "vkGetPhysicalDeviceProperties");
    L.getPhysicalDeviceFeatures = loadFrom<PFN_vkGetPhysicalDeviceFeatures>(lib, "vkGetPhysicalDeviceFeatures");
    L.getPhysicalDeviceQueueFamilies = loadFrom<PFN_vkGetPhysicalDeviceQueueFamilyProperties>(lib, "vkGetPhysicalDeviceQueueFamilyProperties");
    L.getPhysicalDeviceMemoryProperties = loadFrom<PFN_vkGetPhysicalDeviceMemoryProperties>(lib, "vkGetPhysicalDeviceMemoryProperties");
    L.getPhysicalDeviceFormatProperties = loadFrom<PFN_vkGetPhysicalDeviceFormatProperties>(lib, "vkGetPhysicalDeviceFormatProperties");
    L.enumerateDeviceExtensions = loadFrom<PFN_vkEnumerateDeviceExtensionProperties>(lib, "vkEnumerateDeviceExtensionProperties");
    L.createDevice = loadFrom<PFN_vkCreateDevice>(lib, "vkCreateDevice");
    L.destroyDevice = loadFrom<PFN_vkDestroyDevice>(lib, "vkDestroyDevice");
    L.getDeviceProcAddr = loadFrom<PFN_vkGetDeviceProcAddr>(lib, "vkGetDeviceProcAddr");
    L.getInstanceProcAddr = loadFrom<PFN_vkGetInstanceProcAddr>(lib, "vkGetInstanceProcAddr");
    L.getSurfaceCapabilities = loadFrom<PFN_vkGetPhysicalDeviceSurfaceCapabilitiesKHR>(lib, "vkGetPhysicalDeviceSurfaceCapabilitiesKHR");
    L.getSurfaceFormats = loadFrom<PFN_vkGetPhysicalDeviceSurfaceFormatsKHR>(lib, "vkGetPhysicalDeviceSurfaceFormatsKHR");
    L.getSurfacePresentModes = loadFrom<PFN_vkGetPhysicalDeviceSurfacePresentModesKHR>(lib, "vkGetPhysicalDeviceSurfacePresentModesKHR");
}

bool VulkanRenderer::loadDeviceFunctions() {
    auto& L = loader_;
    auto get = [&](const char* name) { return L.getDeviceProcAddr(device_, name); };
    bool ok = true;
    auto need = [&](const char* name, auto& target) {
        target = reinterpret_cast<std::decay_t<decltype(target)>>(get(name));
        if (target == nullptr) ok = false;
    };
    need("vkGetDeviceQueue", L.getDeviceQueue);
    need("vkQueueSubmit", L.queueSubmit);
    need("vkQueueWaitIdle", L.queueWaitIdle);
    need("vkDeviceWaitIdle", L.deviceWaitIdle);
    need("vkQueuePresentKHR", L.queuePresent);
    need("vkCreateSemaphore", L.createSemaphore);
    need("vkDestroySemaphore", L.destroySemaphore);
    need("vkCreateFence", L.createFence);
    need("vkDestroyFence", L.destroyFence);
    need("vkWaitForFences", L.waitForFences);
    need("vkResetFences", L.resetFences);
    need("vkCreateBuffer", L.createBuffer);
    need("vkDestroyBuffer", L.destroyBuffer);
    need("vkGetBufferMemoryRequirements", L.getBufferMemoryRequirements);
    need("vkCreateImage", L.createImage);
    need("vkDestroyImage", L.destroyImage);
    need("vkGetImageMemoryRequirements", L.getImageMemoryRequirements);
    need("vkCreateImageView", L.createImageView);
    need("vkDestroyImageView", L.destroyImageView);
    need("vkAllocateMemory", L.allocateMemory);
    need("vkFreeMemory", L.freeMemory);
    need("vkBindBufferMemory", L.bindBufferMemory);
    need("vkBindImageMemory", L.bindImageMemory);
    need("vkMapMemory", L.mapMemory);
    need("vkUnmapMemory", L.unmapMemory);
    need("vkCreateRenderPass", L.createRenderPass);
    need("vkDestroyRenderPass", L.destroyRenderPass);
    need("vkCreateFramebuffer", L.createFramebuffer);
    need("vkDestroyFramebuffer", L.destroyFramebuffer);
    need("vkCreatePipelineLayout", L.createPipelineLayout);
    need("vkDestroyPipelineLayout", L.destroyPipelineLayout);
    need("vkCreateGraphicsPipelines", L.createGraphicsPipelines);
    need("vkDestroyPipeline", L.destroyPipeline);
    need("vkCreateShaderModule", L.createShaderModule);
    need("vkDestroyShaderModule", L.destroyShaderModule);
    need("vkCreateDescriptorSetLayout", L.createDescriptorSetLayout);
    need("vkDestroyDescriptorSetLayout", L.destroyDescriptorSetLayout);
    need("vkCreateDescriptorPool", L.createDescriptorPool);
    need("vkDestroyDescriptorPool", L.destroyDescriptorPool);
    need("vkResetDescriptorPool", L.resetDescriptorPool);
    need("vkAllocateDescriptorSets", L.allocateDescriptorSets);
    need("vkUpdateDescriptorSets", L.updateDescriptorSets);
    need("vkCreateCommandPool", L.createCommandPool);
    need("vkDestroyCommandPool", L.destroyCommandPool);
    need("vkAllocateCommandBuffers", L.allocateCommandBuffers);
    need("vkBeginCommandBuffer", L.beginCommandBuffer);
    need("vkEndCommandBuffer", L.endCommandBuffer);
    need("vkResetCommandBuffer", L.resetCommandBuffer);
    need("vkCmdBeginRenderPass", L.cmdBeginRenderPass);
    need("vkCmdEndRenderPass", L.cmdEndRenderPass);
    need("vkCmdBindPipeline", L.cmdBindPipeline);
    need("vkCmdBindVertexBuffers", L.cmdBindVertexBuffers);
    need("vkCmdBindIndexBuffer", L.cmdBindIndexBuffer);
    need("vkCmdBindDescriptorSets", L.cmdBindDescriptorSets);
    need("vkCmdDraw", L.cmdDraw);
    need("vkCmdDrawIndexed", L.cmdDrawIndexed);
    need("vkCmdPushConstants", L.cmdPushConstants);
    need("vkCmdSetViewport", L.cmdSetViewport);
    need("vkCmdSetScissor", L.cmdSetScissor);
    need("vkCmdCopyBuffer", L.cmdCopyBuffer);
    need("vkCmdCopyBufferToImage", L.cmdCopyBufferToImage);
    need("vkCmdCopyImageToBuffer", L.cmdCopyImageToBuffer);
    need("vkCmdCopyImage", L.cmdCopyImage);
    need("vkCmdPipelineBarrier", L.cmdPipelineBarrier);
    need("vkCreateSampler", L.createSampler);
    need("vkDestroySampler", L.destroySampler);
    need("vkCreateSwapchainKHR", L.createSwapchain);
    need("vkDestroySwapchainKHR", L.destroySwapchain);
    need("vkGetSwapchainImagesKHR", L.getSwapchainImages);
    need("vkAcquireNextImageKHR", L.acquireNextImage);
    need("vkCreateQueryPool", L.createQueryPool);
    need("vkDestroyQueryPool", L.destroyQueryPool);
    need("vkCmdResetQueryPool", L.cmdResetQueryPool);
    need("vkCmdWriteTimestamp", L.cmdWriteTimestamp);
    need("vkGetQueryPoolResults", L.getQueryPoolResults);
    return ok;
}

bool VulkanRenderer::createDeviceAndQueues() {
    uint32_t count = 0;
    if (loader_.enumeratePhysicalDevices(instance_, &count, nullptr) != VK_SUCCESS || count == 0) {
        caps_.unavailableReason = "no Vulkan physical devices enumerated";
        return false;
    }
    std::vector<VkPhysicalDevice> devices(count);
    (void)loader_.enumeratePhysicalDevices(instance_, &count, devices.data());

    struct Scored { VkPhysicalDevice device; int score; VkPhysicalDeviceProperties props; uint32_t graphicsFamily; };
    std::vector<Scored> candidates;
    for (VkPhysicalDevice dev : devices) {
        VkPhysicalDeviceProperties props{};
        loader_.getPhysicalDeviceProperties(dev, &props);
        uint32_t familyCount = 0;
        loader_.getPhysicalDeviceQueueFamilies(dev, &familyCount, nullptr);
        std::vector<VkQueueFamilyProperties> families(familyCount);
        if (familyCount > 0) loader_.getPhysicalDeviceQueueFamilies(dev, &familyCount, families.data());
        int graphics = -1;
        for (uint32_t i = 0; i < familyCount; ++i) {
            if ((families[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) != 0) { graphics = int(i); break; }
        }
        if (graphics < 0) continue;
        int score = 0;
        switch (props.deviceType) {
            case VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU: score += 100; break;
            case VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU: score += 50; break;
            case VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU: score += 10; break;
            case VK_PHYSICAL_DEVICE_TYPE_CPU: score += 0; break;
            default: score += 5; break;
        }
        if (props.apiVersion >= VK_API_VERSION_1_2) score += 5;
        candidates.push_back({dev, score, props, uint32_t(graphics)});
    }
    if (candidates.empty()) {
        caps_.unavailableReason = "no Vulkan device exposes a graphics queue";
        return false;
    }
    std::sort(candidates.begin(), candidates.end(), [](const Scored& a, const Scored& b) { return a.score > b.score; });

    // Try devices in score order until creation succeeds.
    for (const Scored& candidate : candidates) {
        std::vector<VkExtensionProperties> devExts;
        uint32_t extCount = 0;
        if (loader_.enumerateDeviceExtensions(candidate.device, nullptr, &extCount, nullptr) == VK_SUCCESS && extCount > 0) {
            devExts.resize(extCount);
            (void)loader_.enumerateDeviceExtensions(candidate.device, nullptr, &extCount, devExts.data());
        }
        std::vector<const char*> deviceExts;
        if (!offscreenMode_) deviceExts.push_back(VK_KHR_SWAPCHAIN_EXTENSION_NAME);

        float priority = 1.0F;
        VkDeviceQueueCreateInfo queueInfo{};
        queueInfo.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
        queueInfo.queueFamilyIndex = candidate.graphicsFamily;
        queueInfo.queueCount = 1;
        queueInfo.pQueuePriorities = &priority;
        VkPhysicalDeviceFeatures features{};
        VkDeviceCreateInfo createInfo{};
        createInfo.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
        createInfo.queueCreateInfoCount = 1;
        createInfo.pQueueCreateInfos = &queueInfo;
        createInfo.enabledExtensionCount = uint32_t(deviceExts.size());
        createInfo.ppEnabledExtensionNames = deviceExts.data();
        createInfo.pEnabledFeatures = &features;
        VkDevice device = VK_NULL_HANDLE;
        if (loader_.createDevice(candidate.device, &createInfo, nullptr, &device) != VK_SUCCESS) continue;
        physical_ = candidate.device;
        device_ = device;
        queueFamily_ = candidate.graphicsFamily;
        deviceProps_ = candidate.props;
        loader_.getPhysicalDeviceMemoryProperties(physical_, &memoryProps_);
        loader_.getDeviceQueue(device_, queueFamily_, 0, &queue_);
        caps_.deviceName = candidate.props.deviceName;
        const std::string name = caps_.deviceName;
        auto contains = [&](const char* needle) { return name.find(needle) != std::string::npos; };
        if (contains("llvmpipe") || contains("SwiftShader") || contains(" "), false) {}
        if (contains("llvmpipe") || contains("SwiftShader")) caps_.tier = GpuTier::Software;
        else if (contains("Adreno 7")) caps_.tier = GpuTier::Adreno7;
        else if (contains("Adreno 6")) caps_.tier = GpuTier::Adreno6;
        else if (contains("Adreno")) caps_.tier = GpuTier::Adreno6;
        else if (contains("Mali")) caps_.tier = GpuTier::MaliMid;
        else if (contains("Apple")) caps_.tier = GpuTier::Apple;
        else if (candidate.props.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU ||
                 candidate.props.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU)
            caps_.tier = GpuTier::Desktop;
        caps_.driverInfo = "driverVersion=" + std::to_string(candidate.props.driverVersion);
        return true;
    }
    caps_.unavailableReason = "vkCreateDevice failed for every physical device";
    return false;
}

uint32_t VulkanRenderer::findMemoryType(uint32_t typeBits, VkMemoryPropertyFlags flags) const {
    for (uint32_t i = 0; i < memoryProps_.memoryTypeCount; ++i) {
        if ((typeBits & (1u << i)) != 0 &&
            (memoryProps_.memoryTypes[i].propertyFlags & flags) == flags)
            return i;
    }
    return 0;
}

GpuBuffer VulkanRenderer::createBuffer(VkDeviceSize size, VkBufferUsageFlags usage, VkMemoryPropertyFlags memFlags) {
    GpuBuffer out;
    out.size = size;
    VkBufferCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    info.size = size;
    info.usage = usage;
    info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if (loader_.createBuffer(device_, &info, nullptr, &out.buffer) != VK_SUCCESS) return out;
    VkMemoryRequirements req{};
    loader_.getBufferMemoryRequirements(device_, out.buffer, &req);
    VkMemoryAllocateInfo alloc{};
    alloc.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    alloc.allocationSize = req.size;
    alloc.memoryTypeIndex = findMemoryType(req.memoryTypeBits, memFlags);
    if (loader_.allocateMemory(device_, &alloc, nullptr, &out.memory) != VK_SUCCESS) {
        loader_.destroyBuffer(device_, out.buffer, nullptr);
        out.buffer = VK_NULL_HANDLE;
        return out;
    }
    (void)loader_.bindBufferMemory(device_, out.buffer, out.memory, 0);
    return out;
}

void VulkanRenderer::destroyBuffer(GpuBuffer& buffer) {
    if (buffer.mapped != nullptr && buffer.memory != VK_NULL_HANDLE) {
        loader_.unmapMemory(device_, buffer.memory);
        buffer.mapped = nullptr;
    }
    if (buffer.buffer != VK_NULL_HANDLE) loader_.destroyBuffer(device_, buffer.buffer, nullptr);
    if (buffer.memory != VK_NULL_HANDLE) loader_.freeMemory(device_, buffer.memory, nullptr);
    buffer = GpuBuffer{};
}

GpuImage VulkanRenderer::createImage(uint32_t w, uint32_t h, VkFormat format, VkImageUsageFlags usage,
                                     VkMemoryPropertyFlags memFlags, uint32_t layers, bool sampledOnly) {
    GpuImage out;
    out.width = w; out.height = h; out.format = format; out.layers = layers;
    VkImageCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    info.imageType = VK_IMAGE_TYPE_2D;
    info.format = format;
    info.extent = {w, h, 1};
    info.mipLevels = 1;
    info.arrayLayers = layers;
    info.samples = VK_SAMPLE_COUNT_1_BIT;
    info.tiling = VK_IMAGE_TILING_OPTIMAL;
    info.usage = usage;
    info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    (void)sampledOnly;
    if (loader_.createImage(device_, &info, nullptr, &out.image) != VK_SUCCESS) return out;
    VkMemoryRequirements req{};
    loader_.getImageMemoryRequirements(device_, out.image, &req);
    VkMemoryAllocateInfo alloc{};
    alloc.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    alloc.allocationSize = req.size;
    alloc.memoryTypeIndex = findMemoryType(req.memoryTypeBits, memFlags);
    if (loader_.allocateMemory(device_, &alloc, nullptr, &out.memory) != VK_SUCCESS) {
        loader_.destroyImage(device_, out.image, nullptr);
        out.image = VK_NULL_HANDLE;
        return out;
    }
    (void)loader_.bindImageMemory(device_, out.image, out.memory, 0);
    VkImageViewCreateInfo viewInfo{};
    viewInfo.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    viewInfo.image = out.image;
    viewInfo.viewType = layers > 1 ? VK_IMAGE_VIEW_TYPE_2D_ARRAY : VK_IMAGE_VIEW_TYPE_2D;
    viewInfo.format = format;
    viewInfo.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    viewInfo.subresourceRange.baseMipLevel = 0;
    viewInfo.subresourceRange.levelCount = 1;
    viewInfo.subresourceRange.baseArrayLayer = 0;
    viewInfo.subresourceRange.layerCount = layers;
    if (loader_.createImageView(device_, &viewInfo, nullptr, &out.view) != VK_SUCCESS) {
        // leave view null; caller checks
    }
    return out;
}

void VulkanRenderer::destroyImage(GpuImage& image) {
    if (image.view != VK_NULL_HANDLE) loader_.destroyImageView(device_, image.view, nullptr);
    if (image.image != VK_NULL_HANDLE) loader_.destroyImage(device_, image.image, nullptr);
    if (image.memory != VK_NULL_HANDLE) loader_.freeMemory(device_, image.memory, nullptr);
    image = GpuImage{};
}

bool VulkanRenderer::createStaticResources() {
    // Descriptor layouts.
    {
        VkDescriptorSetLayoutBinding bindings[3]{};
        bindings[0].binding = 0;
        bindings[0].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        bindings[0].descriptorCount = 1;
        bindings[0].stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
        bindings[1].binding = 1;
        bindings[1].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
        bindings[1].descriptorCount = 1;
        bindings[1].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
        bindings[2].binding = 2;
        bindings[2].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER;
        bindings[2].descriptorCount = 1;
        bindings[2].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
        VkDescriptorSetLayoutCreateInfo info{};
        info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
        info.bindingCount = 3;
        info.pBindings = bindings;
        if (loader_.createDescriptorSetLayout(device_, &info, nullptr, &layoutA_) != VK_SUCCESS) return false;
    }
    {
        VkDescriptorSetLayoutBinding bindings[2]{};
        bindings[0].binding = 1;
        bindings[0].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
        bindings[0].descriptorCount = 8;
        bindings[0].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
        bindings[1].binding = 2;
        bindings[1].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER;
        bindings[1].descriptorCount = 1;
        bindings[1].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
        VkDescriptorSetLayoutCreateInfo info{};
        info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
        info.bindingCount = 2;
        info.pBindings = bindings;
        if (loader_.createDescriptorSetLayout(device_, &info, nullptr, &layoutUi_) != VK_SUCCESS) return false;
    }
    {
        VkPipelineLayoutCreateInfo info{};
        info.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
        info.setLayoutCount = 1;
        info.pSetLayouts = &layoutA_;
        if (loader_.createPipelineLayout(device_, &info, nullptr, &pipelineLayoutA_) != VK_SUCCESS) return false;
        VkPipelineLayoutCreateInfo uiInfo{};
        uiInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
        uiInfo.setLayoutCount = 1;
        uiInfo.pSetLayouts = &layoutUi_;
        uiInfo.pushConstantRangeCount = 1;
        VkPushConstantRange range{VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, 16};
        uiInfo.pPushConstantRanges = &range;
        if (loader_.createPipelineLayout(device_, &uiInfo, nullptr, &pipelineLayoutUi_) != VK_SUCCESS) return false;
    }
    // Samplers.
    auto makeSampler = [&](bool repeat) {
        VkSamplerCreateInfo info{};
        info.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
        info.magFilter = VK_FILTER_LINEAR;
        info.minFilter = VK_FILTER_LINEAR;
        info.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
        info.addressModeU = repeat ? VK_SAMPLER_ADDRESS_MODE_REPEAT : VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        info.addressModeV = info.addressModeU;
        info.addressModeW = info.addressModeU;
        info.anisotropyEnable = VK_FALSE;
        info.maxAnisotropy = 1.0F;
        info.maxLod = 0.0F;
        VkSampler sampler = VK_NULL_HANDLE;
        (void)loader_.createSampler(device_, &info, nullptr, &sampler);
        return sampler;
    };
    samplerLinearRepeat_ = makeSampler(true);
    samplerLinearClamp_ = makeSampler(false);

    // Dummy 1x1 atlas so descriptors are always valid.
    entityVertexBuffer_ = createBuffer(36 * 24, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                       VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    entityInstanceBuffer_ = createBuffer(96 * 4096, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                         VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    particleVertexBuffer_ = createBuffer(8 * 6, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                         VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    particleInstanceBuffer_ = createBuffer(32 * 16384, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                           VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    uiVertexBuffer_ = createBuffer(64, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                   VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    uiIndexBuffer_ = createBuffer(64, VK_BUFFER_USAGE_INDEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                  VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    dummyVertexBuffer_ = createBuffer(64, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                      VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (loader_.mapMemory(device_, entityInstanceBuffer_.memory, 0, entityInstanceBuffer_.size, 0,
                          &entityInstanceBuffer_.mapped) != VK_SUCCESS) return false;
    if (loader_.mapMemory(device_, particleInstanceBuffer_.memory, 0, particleInstanceBuffer_.size, 0,
                          &particleInstanceBuffer_.mapped) != VK_SUCCESS) return false;
    if (loader_.mapMemory(device_, uiVertexBuffer_.memory, 0, uiVertexBuffer_.size, 0,
                          &uiVertexBuffer_.mapped) != VK_SUCCESS) return false;
    if (loader_.mapMemory(device_, uiIndexBuffer_.memory, 0, uiIndexBuffer_.size, 0,
                          &uiIndexBuffer_.mapped) != VK_SUCCESS) return false;

    // Unit cube for entities (pos, uv, normal per vertex).
    struct EV { float p[3], uv[2], n[3]; };
    const float faces[6][4][3] = {
        {{0,0,1},{1,0,1},{1,0,0},{0,0,0}}, {{0,1,0},{1,1,0},{1,1,1},{0,1,1}},
        {{1,0,0},{0,0,0},{0,1,0},{1,1,0}}, {{0,0,1},{0,1,1},{1,1,1},{1,0,1}},
        {{0,1,1},{0,1,0},{0,0,0},{0,0,1}}, {{1,0,1},{1,1,1},{1,1,0},{1,0,0}},
    };
    const float normals[6][3] = {{0,-1,0},{0,1,0},{0,0,-1},{0,0,1},{-1,0,0},{1,0,0}};
    const float uvs[4][2] = {{0,0},{1,0},{1,1},{0,1}};
    // Upload through a transient command buffer (device idle afterwards).
    {
        VkCommandPoolCreateInfo poolInfo{};
        poolInfo.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
        poolInfo.queueFamilyIndex = queueFamily_;
        VkCommandPool pool = VK_NULL_HANDLE;
        if (loader_.createCommandPool(device_, &poolInfo, nullptr, &pool) != VK_SUCCESS) return false;
        VkCommandBufferAllocateInfo alloc{};
        alloc.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
        alloc.commandPool = pool;
        alloc.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        alloc.commandBufferCount = 1;
        VkCommandBuffer cmd = VK_NULL_HANDLE;
        (void)loader_.allocateCommandBuffers(device_, &alloc, &cmd);
        GpuBuffer staging = createBuffer(36 * 24, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                                         VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        void* mapped = nullptr;
        (void)loader_.mapMemory(device_, staging.memory, 0, staging.size, 0, &mapped);
        EV* verts = static_cast<EV*>(mapped);
        int vi = 0;
        for (int f = 0; f < 6; ++f)
            for (int c = 0; c < 4; ++c) {
                for (int k = 0; k < 3; ++k) verts[vi].p[k] = faces[f][c][k];
                verts[vi].uv[0] = uvs[c][0]; verts[vi].uv[1] = uvs[c][1];
                for (int k = 0; k < 3; ++k) verts[vi].n[k] = normals[f][k];
                ++vi;
            }
        // Particle quad corners.
        const float corners[6][2] = {{-1,-1},{1,-1},{1,1},{-1,-1},{1,1},{-1,1}};
        GpuBuffer pstaging = createBuffer(8 * 6, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                                          VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        void* pmapped = nullptr;
        (void)loader_.mapMemory(device_, pstaging.memory, 0, pstaging.size, 0, &pmapped);
        std::memcpy(pmapped, corners, sizeof(corners));
        VkCommandBufferBeginInfo begin{};
        begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        (void)loader_.beginCommandBuffer(cmd, &begin);
        VkBufferCopy copy{0, 0, 36 * 24};
        loader_.cmdCopyBuffer(cmd, staging.buffer, entityVertexBuffer_.buffer, 1, &copy);
        VkBufferCopy pcopy{0, 0, 8 * 6};
        loader_.cmdCopyBuffer(cmd, pstaging.buffer, particleVertexBuffer_.buffer, 1, &pcopy);
        (void)loader_.endCommandBuffer(cmd);
        VkSubmitInfo submit{};
        submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
        submit.commandBufferCount = 1;
        submit.pCommandBuffers = &cmd;
        (void)loader_.queueSubmit(queue_, 1, &submit, VK_NULL_HANDLE);
        (void)loader_.queueWaitIdle(queue_);
        destroyBuffer(staging);
        destroyBuffer(pstaging);
        loader_.destroyCommandPool(device_, pool, nullptr);
    }
    return true;
}

VkShaderModule VulkanRenderer::createShader(const uint32_t* spirv, size_t words) {
    VkShaderModuleCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
    info.codeSize = words * 4;
    info.pCode = spirv;
    VkShaderModule mod = VK_NULL_HANDLE;
    (void)loader_.createShaderModule(device_, &info, nullptr, &mod);
    return mod;
}

VkPipeline VulkanRenderer::createPipeline(VkRenderPass pass, VkPipelineLayout layout,
                                          const uint32_t* vert, size_t vertWords,
                                          const uint32_t* frag, size_t fragWords,
                                          const std::vector<VkVertexInputBindingDescription>& bindings,
                                          const std::vector<VkVertexInputAttributeDescription>& attrs,
                                          BlendKind blend, bool depthTest, bool depthWrite, bool cullBack,
                                          const VkSpecializationInfo* spec) {
    VkShaderModule vs = createShader(vert, vertWords);
    VkShaderModule fs = createShader(frag, fragWords);
    if (vs == VK_NULL_HANDLE || fs == VK_NULL_HANDLE) return VK_NULL_HANDLE;
    VkPipelineShaderStageCreateInfo stages[2]{};
    stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = vs;
    stages[0].pName = "main";
    stages[0].pSpecializationInfo = spec;
    stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = fs;
    stages[1].pName = "main";

    VkPipelineVertexInputStateCreateInfo vinfo{};
    vinfo.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
    vinfo.vertexBindingDescriptionCount = uint32_t(bindings.size());
    vinfo.pVertexAttributeDescriptions = attrs.data();
    vinfo.vertexAttributeDescriptionCount = uint32_t(attrs.size());
    vinfo.pVertexBindingDescriptions = bindings.data();

    VkPipelineInputAssemblyStateCreateInfo ia{};
    ia.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;

    VkPipelineViewportStateCreateInfo vp{};
    vp.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
    vp.viewportCount = 1;
    vp.scissorCount = 1;

    VkPipelineRasterizationStateCreateInfo rast{};
    rast.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
    rast.depthClampEnable = VK_FALSE;
    rast.rasterizerDiscardEnable = VK_FALSE;
    rast.polygonMode = VK_POLYGON_MODE_FILL;
    rast.cullMode = cullBack ? VK_CULL_MODE_BACK_BIT : VK_CULL_MODE_NONE;
    rast.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    rast.depthBiasEnable = VK_FALSE;
    rast.lineWidth = 1.0F;

    VkPipelineMultisampleStateCreateInfo ms{};
    ms.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
    ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

    VkPipelineDepthStencilStateCreateInfo ds{};
    ds.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
    ds.depthTestEnable = depthTest ? VK_TRUE : VK_FALSE;
    ds.depthWriteEnable = depthWrite ? VK_TRUE : VK_FALSE;
    ds.depthCompareOp = VK_COMPARE_OP_LESS;
    ds.depthBoundsTestEnable = VK_FALSE;
    ds.stencilTestEnable = VK_FALSE;

    VkPipelineColorBlendAttachmentState blendAttachment{};
    blendAttachment.blendEnable = blend != BlendKind::None ? VK_TRUE : VK_FALSE;
    if (blend == BlendKind::Normal) {
        blendAttachment.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
        blendAttachment.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        blendAttachment.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        blendAttachment.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    } else if (blend == BlendKind::Additive) {
        blendAttachment.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
        blendAttachment.dstColorBlendFactor = VK_BLEND_FACTOR_ONE;
        blendAttachment.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        blendAttachment.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    } else if (blend == BlendKind::Multiply) {
        blendAttachment.srcColorBlendFactor = VK_BLEND_FACTOR_ZERO;
        blendAttachment.dstColorBlendFactor = VK_BLEND_FACTOR_SRC_COLOR;
        blendAttachment.srcAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
        blendAttachment.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
    }
    blendAttachment.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                                     VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    VkPipelineColorBlendStateCreateInfo cb{};
    cb.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    cb.attachmentCount = 1;
    cb.pAttachments = &blendAttachment;

    VkDynamicState dynamicStates[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dyn{};
    dyn.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
    dyn.dynamicStateCount = 2;
    dyn.pDynamicStates = dynamicStates;

    VkGraphicsPipelineCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    info.stageCount = 2;
    info.pStages = stages;
    info.pVertexInputState = &vinfo;
    info.pInputAssemblyState = &ia;
    info.pViewportState = &vp;
    info.pRasterizationState = &rast;
    info.pMultisampleState = &ms;
    info.pDepthStencilState = &ds;
    info.pColorBlendState = &cb;
    info.pDynamicState = &dyn;
    info.layout = layout;
    info.renderPass = pass;
    info.subpass = 0;

    VkPipeline pipeline = VK_NULL_HANDLE;
    VkResult result = loader_.createGraphicsPipelines(device_, VK_NULL_HANDLE, 1, &info, nullptr, &pipeline);
    loader_.destroyShaderModule(device_, vs, nullptr);
    loader_.destroyShaderModule(device_, fs, nullptr);
    if (result != VK_SUCCESS) return VK_NULL_HANDLE;
    return pipeline;
}

bool VulkanRenderer::createRenderPasses() {
    auto makeAttachment = [](VkFormat format, VkAttachmentLoadOp load, VkAttachmentStoreOp store,
                             VkImageLayout initial, VkImageLayout final) {
        VkAttachmentDescription desc{};
        desc.format = format;
        desc.samples = VK_SAMPLE_COUNT_1_BIT;
        desc.loadOp = load;
        desc.storeOp = store;
        desc.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        desc.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        desc.initialLayout = initial;
        desc.finalLayout = final;
        return desc;
    };
    auto colorRef = VkAttachmentReference{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    auto depthRef = VkAttachmentReference{1, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};

    // Scene -> swapchain (present final layout).
    {
        VkAttachmentDescription attachments[2] = {
            makeAttachment(colorFormat_, VK_ATTACHMENT_LOAD_OP_CLEAR, VK_ATTACHMENT_STORE_OP_STORE,
                           VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR),
            makeAttachment(depthFormat_, VK_ATTACHMENT_LOAD_OP_CLEAR, VK_ATTACHMENT_STORE_OP_DONT_CARE,
                           VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL),
        };
        VkSubpassDescription subpass{};
        subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        subpass.colorAttachmentCount = 1;
        subpass.pColorAttachments = &colorRef;
        subpass.pDepthStencilAttachment = &depthRef;
        VkSubpassDependency deps[2]{};
        deps[0].srcSubpass = VK_SUBPASS_EXTERNAL;
        deps[0].dstSubpass = 0;
        deps[0].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
        deps[0].dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
        deps[0].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
        deps[1].srcSubpass = 0;
        deps[1].dstSubpass = VK_SUBPASS_EXTERNAL;
        deps[1].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
        deps[1].dstStageMask = VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT;
        deps[1].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
        VkRenderPassCreateInfo info{};
        info.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
        info.attachmentCount = 2;
        info.pAttachments = attachments;
        info.subpassCount = 1;
        info.pSubpasses = &subpass;
        info.dependencyCount = 2;
        info.pDependencies = deps;
        if (loader_.createRenderPass(device_, &info, nullptr, &scenePassSwap_) != VK_SUCCESS) return false;
    }
    // Scene -> offscreen (store for blit/readback).
    {
        VkAttachmentDescription attachments[2] = {
            makeAttachment(colorFormat_, VK_ATTACHMENT_LOAD_OP_CLEAR, VK_ATTACHMENT_STORE_OP_STORE,
                           VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL),
            makeAttachment(depthFormat_, VK_ATTACHMENT_LOAD_OP_CLEAR, VK_ATTACHMENT_STORE_OP_DONT_CARE,
                           VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL),
        };
        VkSubpassDescription subpass{};
        subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        subpass.colorAttachmentCount = 1;
        subpass.pColorAttachments = &colorRef;
        subpass.pDepthStencilAttachment = &depthRef;
        VkSubpassDependency deps[2]{};
        deps[0].srcSubpass = VK_SUBPASS_EXTERNAL;
        deps[0].dstSubpass = 0;
        deps[0].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
        deps[0].dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
        deps[0].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
        deps[1].srcSubpass = 0;
        deps[1].dstSubpass = VK_SUBPASS_EXTERNAL;
        deps[1].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        deps[1].dstStageMask = VK_PIPELINE_STAGE_TRANSFER_BIT;
        deps[1].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        deps[1].dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        VkRenderPassCreateInfo info{};
        info.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
        info.attachmentCount = 2;
        info.pAttachments = attachments;
        info.subpassCount = 1;
        info.pSubpasses = &subpass;
        info.dependencyCount = 2;
        info.pDependencies = deps;
        if (loader_.createRenderPass(device_, &info, nullptr, &scenePassOff_) != VK_SUCCESS) return false;
    }
    // Blit (+UI composite) -> swapchain.
    {
        VkAttachmentDescription desc = makeAttachment(colorFormat_, VK_ATTACHMENT_LOAD_OP_LOAD,
                                                      VK_ATTACHMENT_STORE_OP_STORE,
                                                      VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                                                      VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);
        VkSubpassDescription subpass{};
        subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        subpass.colorAttachmentCount = 1;
        subpass.pColorAttachments = &colorRef;
        VkSubpassDependency deps[1]{};
        deps[0].srcSubpass = VK_SUBPASS_EXTERNAL;
        deps[0].dstSubpass = 0;
        deps[0].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        deps[0].dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        VkRenderPassCreateInfo info{};
        info.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
        info.attachmentCount = 1;
        info.pAttachments = &desc;
        info.subpassCount = 1;
        info.pSubpasses = &subpass;
        info.dependencyCount = 1;
        info.pDependencies = deps;
        if (loader_.createRenderPass(device_, &info, nullptr, &blitPass_) != VK_SUCCESS) return false;
    }
    return true;
}

bool VulkanRenderer::createPipelines() {
    // Vertex layouts.
    std::vector<VkVertexInputBindingDescription> terrainBindings = {
        {0, 32, VK_VERTEX_INPUT_RATE_VERTEX},
    };
    std::vector<VkVertexInputAttributeDescription> terrainAttrs = {
        {0, 0, VK_FORMAT_R32G32B32_SFLOAT, 0},
        {1, 0, VK_FORMAT_R32G32_SFLOAT, 12},
        {2, 0, VK_FORMAT_R32_SFLOAT, 20},
        {3, 0, VK_FORMAT_R32_SFLOAT, 24},
    };
    std::vector<VkVertexInputBindingDescription> entityBindings = {
        {0, 36, VK_VERTEX_INPUT_RATE_VERTEX},
        {1, 96, VK_VERTEX_INPUT_RATE_INSTANCE},
    };
    std::vector<VkVertexInputAttributeDescription> entityAttrs = {
        {0, 0, VK_FORMAT_R32G32B32_SFLOAT, 0},
        {1, 0, VK_FORMAT_R32G32_SFLOAT, 12},
        {2, 0, VK_FORMAT_R32G32B32_SFLOAT, 20},
        {3, 1, VK_FORMAT_R32G32B32A32_SFLOAT, 0},
        {4, 1, VK_FORMAT_R32G32B32A32_SFLOAT, 16},
        {5, 1, VK_FORMAT_R32G32B32A32_SFLOAT, 32},
        {6, 1, VK_FORMAT_R32G32B32A32_SFLOAT, 48},
        {7, 1, VK_FORMAT_R32G32B32A32_SFLOAT, 64},
        {8, 1, VK_FORMAT_R32G32B32A32_SFLOAT, 80},
    };
    std::vector<VkVertexInputBindingDescription> particleBindings = {
        {0, 8, VK_VERTEX_INPUT_RATE_VERTEX},
        {1, 32, VK_VERTEX_INPUT_RATE_INSTANCE},
    };
    std::vector<VkVertexInputAttributeDescription> particleAttrs = {
        {0, 0, VK_FORMAT_R32G32_SFLOAT, 0},
        {1, 1, VK_FORMAT_R32G32B32A32_SFLOAT, 0},
        {2, 1, VK_FORMAT_R32G32B32A32_SFLOAT, 16},
    };
    std::vector<VkVertexInputBindingDescription> uiBindings = {
        {0, 56, VK_VERTEX_INPUT_RATE_VERTEX},
    };
    std::vector<VkVertexInputAttributeDescription> uiAttrs = {
        {0, 0, VK_FORMAT_R32G32B32A32_SFLOAT, 0},
        {1, 0, VK_FORMAT_R32G32_SFLOAT, 16},
        {2, 0, VK_FORMAT_R32G32B32A32_SFLOAT, 24},
        {3, 0, VK_FORMAT_R32G32B32A32_SFLOAT, 40},
    };
    std::vector<VkVertexInputBindingDescription> none;

    float alphaTestValue = 0.5F;
    VkSpecializationMapEntry specEntry{0, 0, 4};
    VkSpecializationInfo specInfo{};
    specInfo.mapEntryCount = 1;
    specInfo.pMapEntries = &specEntry;
    specInfo.dataSize = sizeof(float);
    specInfo.pData = &alphaTestValue;

    auto make = [&](VkRenderPass pass, const uint32_t* v, size_t vw, const uint32_t* f, size_t fw,
                    const std::vector<VkVertexInputBindingDescription>& b,
                    const std::vector<VkVertexInputAttributeDescription>& a,
                    BlendKind blend, bool dt, bool dw, bool cull, const VkSpecializationInfo* spec = nullptr) {
        return createPipeline(pass, pipelineLayoutA_, v, vw, f, fw, b, a, blend, dt, dw, cull, spec);
    };

    pipelineTerrainOpaque_ = make(scenePassSwap_, kTERRAIN_VERTSpirv, std::size(kTERRAIN_VERTSpirv),
                                  kTERRAIN_FRAGSpirv, std::size(kTERRAIN_FRAGSpirv), terrainBindings, terrainAttrs,
                                  BlendKind::None, true, true, true);
    pipelineTerrainCutout_ = make(scenePassSwap_, kTERRAIN_VERTSpirv, std::size(kTERRAIN_VERTSpirv),
                                  kTERRAIN_FRAGSpirv, std::size(kTERRAIN_FRAGSpirv), terrainBindings, terrainAttrs,
                                  BlendKind::None, true, true, true, &specInfo);
    pipelineTerrainTranslucent_ = make(scenePassSwap_, kTERRAIN_VERTSpirv, std::size(kTERRAIN_VERTSpirv),
                                       kTERRAIN_FRAGSpirv, std::size(kTERRAIN_FRAGSpirv), terrainBindings, terrainAttrs,
                                       BlendKind::Normal, true, false, true);
    pipelineEntity_ = make(scenePassSwap_, kENTITY_VERTSpirv, std::size(kENTITY_VERTSpirv),
                           kENTITY_FRAGSpirv, std::size(kENTITY_FRAGSpirv), entityBindings, entityAttrs,
                           BlendKind::None, true, true, true);
    pipelineEntityTranslucent_ = make(scenePassSwap_, kENTITY_VERTSpirv, std::size(kENTITY_VERTSpirv),
                                      kENTITY_FRAGSpirv, std::size(kENTITY_FRAGSpirv), entityBindings, entityAttrs,
                                      BlendKind::Normal, true, false, false);
    pipelineParticle_ = make(scenePassSwap_, kPARTICLE_VERTSpirv, std::size(kPARTICLE_VERTSpirv),
                             kPARTICLE_FRAGSpirv, std::size(kPARTICLE_FRAGSpirv), particleBindings, particleAttrs,
                             BlendKind::Normal, true, false, false);
    pipelineSky_ = make(scenePassSwap_, kSKY_VERTSpirv, std::size(kSKY_VERTSpirv),
                        kSKY_FRAGSpirv, std::size(kSKY_FRAGSpirv), none, {}, BlendKind::None, false, false, false);

    pipelineTerrainOff_ = make(scenePassOff_, kTERRAIN_VERTSpirv, std::size(kTERRAIN_VERTSpirv),
                               kTERRAIN_FRAGSpirv, std::size(kTERRAIN_FRAGSpirv), terrainBindings, terrainAttrs,
                               BlendKind::None, true, true, true);
    pipelineTerrainCutoutOff_ = make(scenePassOff_, kTERRAIN_VERTSpirv, std::size(kTERRAIN_VERTSpirv),
                                     kTERRAIN_FRAGSpirv, std::size(kTERRAIN_FRAGSpirv), terrainBindings, terrainAttrs,
                                     BlendKind::None, true, true, true, &specInfo);
    pipelineTerrainTranslucentOff_ = make(scenePassOff_, kTERRAIN_VERTSpirv, std::size(kTERRAIN_VERTSpirv),
                                          kTERRAIN_FRAGSpirv, std::size(kTERRAIN_FRAGSpirv), terrainBindings, terrainAttrs,
                                          BlendKind::Normal, true, false, true);
    pipelineEntityOff_ = make(scenePassOff_, kENTITY_VERTSpirv, std::size(kENTITY_VERTSpirv),
                              kENTITY_FRAGSpirv, std::size(kENTITY_FRAGSpirv), entityBindings, entityAttrs,
                              BlendKind::None, true, true, true);
    pipelineParticleOff_ = make(scenePassOff_, kPARTICLE_VERTSpirv, std::size(kPARTICLE_VERTSpirv),
                                kPARTICLE_FRAGSpirv, std::size(kPARTICLE_FRAGSpirv), particleBindings, particleAttrs,
                                BlendKind::Normal, true, false, false);
    pipelineSkyOff_ = make(scenePassOff_, kSKY_VERTSpirv, std::size(kSKY_VERTSpirv),
                           kSKY_FRAGSpirv, std::size(kSKY_FRAGSpirv), none, {}, BlendKind::None, false, false, false);
    pipelineBlit_ = make(blitPass_, kBLIT_VERTSpirv, std::size(kBLIT_VERTSpirv),
                         kBLIT_FRAGSpirv, std::size(kBLIT_FRAGSpirv), none, {}, BlendKind::None, false, false, false);

    pipelineUiNormal_ = createPipeline(blitPass_, pipelineLayoutUi_, kUI_VERTSpirv, std::size(kUI_VERTSpirv),
                                       kUI_FRAGSpirv, std::size(kUI_FRAGSpirv), uiBindings, uiAttrs,
                                       BlendKind::Normal, false, false, false);
    pipelineUiAdditive_ = createPipeline(blitPass_, pipelineLayoutUi_, kUI_VERTSpirv, std::size(kUI_VERTSpirv),
                                         kUI_FRAGSpirv, std::size(kUI_FRAGSpirv), uiBindings, uiAttrs,
                                         BlendKind::Additive, false, false, false);
    pipelineUiMultiply_ = createPipeline(blitPass_, pipelineLayoutUi_, kUI_VERTSpirv, std::size(kUI_VERTSpirv),
                                         kUI_FRAGSpirv, std::size(kUI_FRAGSpirv), uiBindings, uiAttrs,
                                         BlendKind::Multiply, false, false, false);
    // UI also needs pipelines compatible with the direct scene->swapchain pass?
    // UI composites in the blit pass only; when rendering direct-to-swapchain
    // at scale 1 the blit pass still runs with LOAD on the swapchain image
    // after a zero-cost clear? That would break: blit pass loads scene pass
    // contents? No: direct path draws scene into swapchain via scenePassSwap,
    // then blitPass with LOAD draws UI on top. Both passes share the image;
    // blit pipeline is NOT drawn in that path (only UI). UI pipelines above
    // use blitPass_ — correct for both paths.
    return pipelineTerrainOpaque_ != VK_NULL_HANDLE && pipelineUiNormal_ != VK_NULL_HANDLE &&
           pipelineBlit_ != VK_NULL_HANDLE;
}

bool VulkanRenderer::createSwapchain() {
    if (surface_ == VK_NULL_HANDLE) return false;
    VkSurfaceCapabilitiesKHR caps{};
    if (loader_.getSurfaceCapabilities(physical_, surface_, &caps) != VK_SUCCESS) return false;
    uint32_t formatCount = 0;
    (void)loader_.getSurfaceFormats(physical_, surface_, &formatCount, nullptr);
    std::vector<VkSurfaceFormatKHR> formats(formatCount);
    if (formatCount > 0) (void)loader_.getSurfaceFormats(physical_, surface_, &formatCount, formats.data());
    colorFormat_ = VK_FORMAT_B8G8R8A8_UNORM;
    colorSpace_ = VK_COLORSPACE_SRGB_NONLINEAR_KHR;
    bool found = false;
    for (const auto& f : formats) {
        if (f.format == VK_FORMAT_B8G8R8A8_UNORM) { colorFormat_ = f.format; colorSpace_ = f.colorSpace; found = true; break; }
        if (f.format == VK_FORMAT_R8G8B8A8_UNORM) { colorFormat_ = f.format; colorSpace_ = f.colorSpace; found = true; break; }
    }
    if (!found && !formats.empty()) {
        colorFormat_ = formats[0].format;
        colorSpace_ = formats[0].colorSpace;
    }
    uint32_t modeCount = 0;
    (void)loader_.getSurfacePresentModes(physical_, surface_, &modeCount, nullptr);
    std::vector<VkPresentModeKHR> modes(modeCount);
    if (modeCount > 0) (void)loader_.getSurfacePresentModes(physical_, surface_, &modeCount, modes.data());
    presentMode_ = VK_PRESENT_MODE_FIFO_KHR;
    bool hasMailbox = false, hasImmediate = false;
    for (auto m : modes) {
        if (m == VK_PRESENT_MODE_MAILBOX_KHR) hasMailbox = true;
        if (m == VK_PRESENT_MODE_IMMEDIATE_KHR) hasImmediate = true;
    }
    if (!config_.vsync && hasImmediate) presentMode_ = VK_PRESENT_MODE_IMMEDIATE_KHR;
    else if (hasMailbox) presentMode_ = VK_PRESENT_MODE_MAILBOX_KHR;

    uint32_t width = uint32_t(std::max(1, config_.width));
    uint32_t height = uint32_t(std::max(1, config_.height));
    if (caps.currentExtent.width != 0xFFFF'FFFFu) {
        width = caps.currentExtent.width;
        height = caps.currentExtent.height;
    } else {
        width = clampv(width, caps.minImageExtent.width, caps.maxImageExtent.width);
        height = clampv(height, caps.minImageExtent.height, caps.maxImageExtent.height);
    }
    uint32_t imageCount = caps.minImageCount + 1;
    if (caps.maxImageCount > 0) imageCount = std::min(imageCount, caps.maxImageCount);

    VkSwapchainCreateInfoKHR info{};
    info.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
    info.surface = surface_;
    info.minImageCount = imageCount;
    info.imageFormat = colorFormat_;
    info.imageColorSpace = colorSpace_;
    info.imageExtent = {width, height};
    info.imageArrayLayers = 1;
    info.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    info.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    info.preTransform = caps.currentTransform;
    info.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    info.presentMode = presentMode_;
    info.clipped = VK_TRUE;
    info.oldSwapchain = swapchain_;
    VkSwapchainKHR created = VK_NULL_HANDLE;
    VkResult result = loader_.createSwapchain(device_, &info, nullptr, &created);
    if (result != VK_SUCCESS) return false;
    if (swapchain_ != VK_NULL_HANDLE && created != swapchain_) {
        // Old swapchain is retired after images are no longer used; device idle makes this safe.
        (void)loader_.deviceWaitIdle(device_);
        loader_.destroySwapchain(device_, swapchain_, nullptr);
    }
    swapchain_ = created;
    swapchainWidth_ = width;
    swapchainHeight_ = height;
    uint32_t actualCount = 0;
    (void)loader_.getSwapchainImages(device_, swapchain_, &actualCount, nullptr);
    swapchainImages_.assign(actualCount, VK_NULL_HANDLE);
    if (actualCount > 0) (void)loader_.getSwapchainImages(device_, swapchain_, &actualCount, swapchainImages_.data());
    swapchainViews_.resize(swapchainImages_.size());
    for (uint32_t i = 0; i < swapchainImages_.size(); ++i) {
        VkImageViewCreateInfo viewInfo{};
        viewInfo.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        viewInfo.image = swapchainImages_[i];
        viewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
        viewInfo.format = colorFormat_;
        viewInfo.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        viewInfo.subresourceRange.baseMipLevel = 0;
        viewInfo.subresourceRange.levelCount = 1;
        viewInfo.subresourceRange.baseArrayLayer = 0;
        viewInfo.subresourceRange.layerCount = 1;
        if (loader_.createImageView(device_, &viewInfo, nullptr, &swapchainViews_[i]) != VK_SUCCESS) return false;
    }
    return true;
}

bool VulkanRenderer::createOffscreenTargets() {
    uint32_t width = std::max(1, int(float(config_.width) * renderScale_));
    uint32_t height = std::max(1, int(float(config_.height) * renderScale_));
    if (offscreenColor_.image == VK_NULL_HANDLE || offscreenColor_.width != width || offscreenColor_.height != height ||
        offscreenColor_.format != colorFormat_) {
        destroyImage(offscreenColor_);
        offscreenColor_ = createImage(width, height, colorFormat_,
                                      VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                                          VK_IMAGE_USAGE_SAMPLED_BIT,
                                      VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        if (offscreenColor_.image == VK_NULL_HANDLE) return false;
    }
    if (depthImage_.image == VK_NULL_HANDLE || depthImage_.width != width || depthImage_.height != height) {
        destroyImage(depthImage_);
        depthImage_ = createImage(width, height, depthFormat_,
                                  VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT,
                                  VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        // Depth image view needs depth aspect; recreate view correctly.
        if (depthImage_.image != VK_NULL_HANDLE && depthImage_.view != VK_NULL_HANDLE) {
            loader_.destroyImageView(device_, depthImage_.view, nullptr);
            depthImage_.view = VK_NULL_HANDLE;
            VkImageViewCreateInfo viewInfo{};
            viewInfo.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
            viewInfo.image = depthImage_.image;
            viewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
            viewInfo.format = depthFormat_;
            viewInfo.subresourceRange.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
            viewInfo.subresourceRange.baseMipLevel = 0;
            viewInfo.subresourceRange.levelCount = 1;
            viewInfo.subresourceRange.baseArrayLayer = 0;
            viewInfo.subresourceRange.layerCount = 1;
            (void)loader_.createImageView(device_, &viewInfo, nullptr, &depthImage_.view);
        }
        if (depthImage_.image == VK_NULL_HANDLE) return false;
    }
    if (offscreenFramebuffer_ != VK_NULL_HANDLE) {
        loader_.destroyFramebuffer(device_, offscreenFramebuffer_, nullptr);
        offscreenFramebuffer_ = VK_NULL_HANDLE;
    }
    {
        VkImageView attachments[2] = {offscreenColor_.view, depthImage_.view};
        VkFramebufferCreateInfo info{};
        info.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
        info.renderPass = scenePassOff_;
        info.attachmentCount = 2;
        info.pAttachments = attachments;
        info.width = width;
        info.height = height;
        info.layers = 1;
        if (loader_.createFramebuffer(device_, &info, nullptr, &offscreenFramebuffer_) != VK_SUCCESS) return false;
    }
    return true;
}

void VulkanRenderer::destroyTargets() {
    if (device_ == VK_NULL_HANDLE) return;
    if (offscreenFramebuffer_ != VK_NULL_HANDLE) {
        loader_.destroyFramebuffer(device_, offscreenFramebuffer_, nullptr);
        offscreenFramebuffer_ = VK_NULL_HANDLE;
    }
    for (auto fb : blitFramebuffers_) loader_.destroyFramebuffer(device_, fb, nullptr);
    blitFramebuffers_.clear();
    for (auto fb : swapchainFramebuffers_) loader_.destroyFramebuffer(device_, fb, nullptr);
    swapchainFramebuffers_.clear();
    for (auto view : swapchainViews_) loader_.destroyImageView(device_, view, nullptr);
    swapchainViews_.clear();
    swapchainImages_.clear();
    if (swapchain_ != VK_NULL_HANDLE) {
        loader_.destroySwapchain(device_, swapchain_, nullptr);
        swapchain_ = VK_NULL_HANDLE;
    }
    destroyImage(offscreenColor_);
    destroyImage(depthImage_);
}

bool VulkanRenderer::recreateSwapchainAndTargets() {
    destroyTargets();
    if (!offscreenMode_ && surface_ != VK_NULL_HANDLE) {
        if (!createSwapchain()) return false;
        // Framebuffers for direct scene pass (swapchain) — created lazily in
        // ensureTargets after depth exists. Depth at swapchain size:
        if (depthImage_.image == VK_NULL_HANDLE || depthImage_.width != swapchainWidth_ ||
            depthImage_.height != swapchainHeight_) {
            destroyImage(depthImage_);
            depthImage_ = createImage(swapchainWidth_, swapchainHeight_, depthFormat_,
                                      VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT,
                                      VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
            if (depthImage_.view != VK_NULL_HANDLE) {
                loader_.destroyImageView(device_, depthImage_.view, nullptr);
                depthImage_.view = VK_NULL_HANDLE;
                VkImageViewCreateInfo viewInfo{};
                viewInfo.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
                viewInfo.image = depthImage_.image;
                viewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
                viewInfo.format = depthFormat_;
                viewInfo.subresourceRange.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
                viewInfo.subresourceRange.baseMipLevel = 0;
                viewInfo.subresourceRange.levelCount = 1;
                viewInfo.subresourceRange.baseArrayLayer = 0;
                viewInfo.subresourceRange.layerCount = 1;
                (void)loader_.createImageView(device_, &viewInfo, nullptr, &depthImage_.view);
            }
        }
        swapchainFramebuffers_.resize(swapchainViews_.size());
        for (uint32_t i = 0; i < swapchainViews_.size(); ++i) {
            VkImageView attachments[2] = {swapchainViews_[i], depthImage_.view};
            VkFramebufferCreateInfo info{};
            info.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
            info.renderPass = scenePassSwap_;
            info.attachmentCount = 2;
            info.pAttachments = attachments;
            info.width = swapchainWidth_;
            info.height = swapchainHeight_;
            info.layers = 1;
            if (loader_.createFramebuffer(device_, &info, nullptr, &swapchainFramebuffers_[i]) != VK_SUCCESS)
                return false;
            VkFramebufferCreateInfo blitInfo{};
            blitInfo.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
            blitInfo.renderPass = blitPass_;
            blitInfo.attachmentCount = 1;
            blitInfo.pAttachments = &swapchainViews_[i];
            blitInfo.width = swapchainWidth_;
            blitInfo.height = swapchainHeight_;
            blitInfo.layers = 1;
            VkFramebuffer blitFb = VK_NULL_HANDLE;
            if (loader_.createFramebuffer(device_, &blitInfo, nullptr, &blitFb) != VK_SUCCESS) return false;
            blitFramebuffers_.push_back(blitFb);
        }
    }
    if (!createOffscreenTargets()) return false;
    targetsDirty_ = false;
    return true;
}

bool VulkanRenderer::ensureTargets() {
    if (targetsDirty_) return recreateSwapchainAndTargets();
    return true;
}

VkDeviceSize VulkanRenderer::stagingAlloc(VkDeviceSize bytes, VkDeviceSize alignment) {
    Slot& slot = slots_[slotIndex_];
    VkDeviceSize aligned = (slot.stagingOffset + alignment - 1) & ~(alignment - 1);
    if (aligned + bytes > slot.staging.size) {
        (void)loader_.waitForFences(device_, 1, &slot.fence, VK_TRUE, UINT64_MAX);
        aligned = 0;
    }
    slot.stagingOffset = aligned + bytes;
    return aligned;
}

void VulkanRenderer::uploadToImage(VkCommandBuffer cmd, const uint8_t* data, GpuImage& image,
                                   uint32_t layer, uint32_t w, uint32_t h) {
    VkDeviceSize bytes = VkDeviceSize(w) * h * 4;
    VkDeviceSize offset = stagingAlloc(bytes, 16);
    Slot& slot = slots_[slotIndex_];
    std::memcpy(static_cast<uint8_t*>(slot.staging.mapped) + offset, data, size_t(bytes));
    VkBufferImageCopy region{};
    region.bufferOffset = offset;
    region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    region.imageSubresource.mipLevel = 0;
    region.imageSubresource.baseArrayLayer = layer;
    region.imageSubresource.layerCount = 1;
    region.imageExtent = {w, h, 1};
    loader_.cmdCopyBufferToImage(cmd, slot.staging.buffer, image.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
}

void VulkanRenderer::retireBuffer(GpuBuffer buffer) { retired_.push_back({buffer, frameNumber_}); }

void VulkanRenderer::processRetirements(uint64_t frame) {
    std::vector<Retired> keep;
    keep.reserve(retired_.size());
    for (auto& item : retired_) {
        if (frame > item.frame + slots_.size() + 1) destroyBuffer(item.buffer);
        else keep.push_back(item);
    }
    retired_ = std::move(keep);
}

void VulkanRenderer::updateCameraUbo(const SceneFrame& scene, uint32_t width, uint32_t height) {
    Slot& slot = slots_[slotIndex_];
    CameraUbo ubo{};
    ubo.viewProj = scene.viewProj;
    ubo.invViewProj = invertMat4(scene.viewProj);
    ubo.cameraPos = {scene.cameraPos.x, scene.cameraPos.y, scene.cameraPos.z, scene.timeSeconds};
    ubo.sunDir = {scene.sunDirection.x, scene.sunDirection.y, scene.sunDirection.z, scene.dayTime};
    ubo.fogColor = {scene.fogColor.x, scene.fogColor.y, scene.fogColor.z, scene.fogNear};
    ubo.fogParams = {scene.fogFar, float(width), float(height), 1.0F};
    ubo.skyZenith = {scene.skyZenith.x, scene.skyZenith.y, scene.skyZenith.z, 1.0F};
    ubo.skyHorizon = {scene.skyHorizon.x, scene.skyHorizon.y, scene.skyHorizon.z, 1.0F};
    ubo.camRight = {scene.cameraRight.x, scene.cameraRight.y, scene.cameraRight.z, 0.0F};
    ubo.camUp = {scene.cameraUp.x, scene.cameraUp.y, scene.cameraUp.z, 0.0F};
    std::memcpy(slot.ubo.mapped, &ubo, sizeof(ubo));
}

void VulkanRenderer::updateDescriptors() {
    for (auto& slot : slots_) {
        VkDescriptorSetAllocateInfo alloc{};
        alloc.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
        alloc.descriptorPool = slot.descriptorPool;
        alloc.descriptorSetCount = 1;
        alloc.pSetLayouts = &layoutA_;
        if (loader_.allocateDescriptorSets(device_, &alloc, &slot.setA) != VK_SUCCESS) slot.setA = VK_NULL_HANDLE;
        VkDescriptorSetAllocateInfo uiAlloc{};
        uiAlloc.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
        uiAlloc.descriptorPool = slot.descriptorPool;
        uiAlloc.descriptorSetCount = 1;
        uiAlloc.pSetLayouts = &layoutUi_;
        if (loader_.allocateDescriptorSets(device_, &uiAlloc, &slot.setUi) != VK_SUCCESS) slot.setUi = VK_NULL_HANDLE;
    }
}

void VulkanRenderer::uploadAtlas(const SceneFrame& scene, VkCommandBuffer cmd) {
    if (scene.atlasPixels == nullptr || scene.atlasWidth <= 0 || scene.atlasHeight <= 0) return;
    bool dimsChanged = atlasImage_.image == VK_NULL_HANDLE || atlasImage_.width != uint32_t(scene.atlasWidth) ||
                       atlasImage_.height != uint32_t(scene.atlasHeight);
    if (dimsChanged) {
        if (atlasImage_.image != VK_NULL_HANDLE && loader_.deviceWaitIdle) (void)loader_.deviceWaitIdle(device_);
        destroyImage(atlasImage_);
        atlasImage_ = createImage(uint32_t(scene.atlasWidth), uint32_t(scene.atlasHeight), VK_FORMAT_R8G8B8A8_UNORM,
                                  VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                                  VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        atlasRevision_ = 0;
    }
    if (scene.atlasRevision == atlasRevision_ && !dimsChanged) return;
    if (atlasImage_.image == VK_NULL_HANDLE) return;
    VkImageMemoryBarrier barrier{};
    barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.image = atlasImage_.image;
    barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    barrier.subresourceRange.baseMipLevel = 0;
    barrier.subresourceRange.levelCount = 1;
    barrier.subresourceRange.baseArrayLayer = 0;
    barrier.subresourceRange.layerCount = 1;
    barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    loader_.cmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                               0, 0, nullptr, 0, nullptr, 1, &barrier);
    uploadToImage(cmd, scene.atlasPixels, atlasImage_, 0, uint32_t(scene.atlasWidth), uint32_t(scene.atlasHeight));
    barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    loader_.cmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                               0, 0, nullptr, 0, nullptr, 1, &barrier);
    atlasRevision_ = scene.atlasRevision;
}

void VulkanRenderer::uploadUiPages(const SceneFrame& scene, VkCommandBuffer cmd) {
    if (scene.uiPages.empty()) return;
    uint32_t count = std::min<uint32_t>(uint32_t(scene.uiPages.size()), 8);
    std::vector<std::pair<int, int>> dims;
    int maxDim = 64;
    for (uint32_t i = 0; i < count; ++i) {
        dims.push_back(scene.uiPages[i].second);
        maxDim = std::max(maxDim, std::min(1024, std::max(scene.uiPages[i].second.first, scene.uiPages[i].second.second)));
    }
    bool changed = uiPagesImage_.image == VK_NULL_HANDLE || uiPagesCount_ != count || uiPagesDims_ != dims;
    if (!changed) return;
    (void)loader_.deviceWaitIdle(device_);
    destroyImage(uiPagesImage_);
    uiPagesImage_ = createImage(uint32_t(maxDim), uint32_t(maxDim), VK_FORMAT_R8G8B8A8_UNORM,
                                VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                                VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, count);
    if (uiPagesImage_.image == VK_NULL_HANDLE) return;
    VkImageMemoryBarrier barrier{};
    barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.image = uiPagesImage_.image;
    barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    barrier.subresourceRange.baseMipLevel = 0;
    barrier.subresourceRange.levelCount = 1;
    barrier.subresourceRange.baseArrayLayer = 0;
    barrier.subresourceRange.layerCount = count;
    barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    loader_.cmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                               0, 0, nullptr, 0, nullptr, 1, &barrier);
    for (uint32_t i = 0; i < count; ++i) {
        int pw = scene.uiPages[i].second.first;
        int ph = scene.uiPages[i].second.second;
        const uint8_t* pixels = scene.uiPages[i].first;
        if (pixels == nullptr || pw <= 0 || ph <= 0) continue;
        std::vector<uint8_t> resized;
        const uint8_t* data = pixels;
        if (pw != maxDim || ph != maxDim) {
            resized = stretchRgba(pixels, pw, ph, maxDim, maxDim);
            data = resized.data();
        }
        uploadToImage(cmd, data, uiPagesImage_, i, uint32_t(maxDim), uint32_t(maxDim));
    }
    barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    loader_.cmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                               0, 0, nullptr, 0, nullptr, 1, &barrier);
    uiPagesCount_ = count;
    uiPagesDims_ = dims;
}

GpuMesh& VulkanRenderer::meshForChunk(size_t slot, const render::ChunkDraw& draw, VkCommandBuffer cmd) {
    static GpuMesh emptyMesh;
    emptyMesh = GpuMesh{};
    if (draw.streams == nullptr) return emptyMesh;
    auto it = chunkMeshes_.find(slot);
    if (it != chunkMeshes_.end() && chunkMeshIdentity_[slot] == draw.identity) return it->second;

    const meshing::Streams& streams = *draw.streams;
    struct TerrainVertex { float x, y, z, u, v, light, face, pad; };
    std::vector<TerrainVertex> verts;
    auto convert = [&verts](const std::vector<meshing::Vertex>& in) {
        for (const auto& v : in) verts.push_back({v.x, v.y, v.z, v.u, v.v, v.light, float(v.face), 0.0F});
    };
    convert(streams.opaqueVertices);
    uint32_t cutoutVertexBase = uint32_t(verts.size());
    convert(streams.cutoutVertices);
    uint32_t translucentVertexBase = uint32_t(verts.size());
    convert(streams.translucentVertices);

    std::vector<uint32_t> indices;
    GpuMesh mesh;
    auto appendIndices = [&](const std::vector<uint32_t>& in, uint32_t base, uint32_t& off, uint32_t& cnt) {
        off = uint32_t(indices.size());
        cnt = uint32_t(in.size());
        for (uint32_t idx : in) indices.push_back(idx + base);
    };
    appendIndices(streams.opaqueIndices, 0, mesh.opaqueIndexOffset, mesh.opaqueIndexCount);
    appendIndices(streams.cutoutIndices, cutoutVertexBase, mesh.cutoutIndexOffset, mesh.cutoutIndexCount);
    appendIndices(streams.translucentIndices, translucentVertexBase, mesh.translucentIndexOffset,
                  mesh.translucentIndexCount);

    VkDeviceSize vertexBytes = verts.size() * sizeof(TerrainVertex);
    VkDeviceSize indexBytes = indices.size() * sizeof(uint32_t);
    VkDeviceSize total = vertexBytes + indexBytes;
    if (total == 0) {
        if (it != chunkMeshes_.end()) {
            retireBuffer(it->second.buffer);
            chunkMeshes_.erase(it);
            chunkMeshIdentity_.erase(slot);
        }
        return emptyMesh;
    }
    GpuBuffer buffer = createBuffer(total, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT |
                                               VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                    VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (buffer.buffer == VK_NULL_HANDLE) return emptyMesh;
    VkDeviceSize offset = stagingAlloc(total, 16);
    Slot& s = slots_[slotIndex_];
    uint8_t* dst = static_cast<uint8_t*>(s.staging.mapped) + offset;
    std::memcpy(dst, verts.data(), size_t(vertexBytes));
    std::memcpy(dst + vertexBytes, indices.data(), size_t(indexBytes));
    VkBufferCopy copy{offset, 0, total};
    loader_.cmdCopyBuffer(cmd, s.staging.buffer, buffer.buffer, 1, &copy);
    mesh.buffer = buffer;
    mesh.vertexOffset = 0;
    mesh.indexOffset = vertexBytes;
    if (it != chunkMeshes_.end()) retireBuffer(it->second.buffer);
    chunkMeshes_[slot] = mesh;
    chunkMeshIdentity_[slot] = draw.identity;
    return chunkMeshes_[slot];
}

void VulkanRenderer::recordUi(VkCommandBuffer cmd, const SceneFrame& scene, uint32_t width, uint32_t height,
                              FrameStats& stats) {
    if (scene.ui == nullptr || scene.ui->vertices.empty()) return;
    Slot& slot = slots_[slotIndex_];
    const ui::DrawList& list = *scene.ui;
    // 56 bytes/vertex: pos vec4, uv vec2, color vec4, params vec4.
    VkDeviceSize needVerts = VkDeviceSize(list.vertices.size()) * 56;
    VkDeviceSize needIdx = VkDeviceSize(list.indices.size()) * 4;
    if (needVerts > uiVertexBuffer_.size) {
        (void)loader_.deviceWaitIdle(device_);
        destroyBuffer(uiVertexBuffer_);
        uiVertexBuffer_ = createBuffer(std::max<VkDeviceSize>(needVerts * 2, 1u << 20),
                                       VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                       VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        (void)loader_.mapMemory(device_, uiVertexBuffer_.memory, 0, uiVertexBuffer_.size, 0, &uiVertexBuffer_.mapped);
    }
    if (needIdx > uiIndexBuffer_.size) {
        (void)loader_.deviceWaitIdle(device_);
        destroyBuffer(uiIndexBuffer_);
        uiIndexBuffer_ = createBuffer(std::max<VkDeviceSize>(needIdx * 2, 1u << 20),
                                      VK_BUFFER_USAGE_INDEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                      VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        (void)loader_.mapMemory(device_, uiIndexBuffer_.memory, 0, uiIndexBuffer_.size, 0, &uiIndexBuffer_.mapped);
    }
    if (uiVertexBuffer_.mapped == nullptr || uiIndexBuffer_.mapped == nullptr) return;
    struct UiGpuVertex { float pos[4]; float uv[2]; float color[4]; float params[4]; };
    static_assert(sizeof(UiGpuVertex) == 56, "UI GPU vertex stride must match the pipeline");
    auto* verts = static_cast<UiGpuVertex*>(uiVertexBuffer_.mapped);
    for (size_t i = 0; i < list.vertices.size(); ++i) {
        const ui::Vertex& v = list.vertices[i];
        UiGpuVertex& g = verts[i];
        g.pos[0] = v.posX; g.pos[1] = v.posY; g.pos[2] = v.clipZ; g.pos[3] = v.clipW;
        g.uv[0] = v.u; g.uv[1] = v.v;
        g.color[0] = float(v.color.r) / 255.0F;
        g.color[1] = float(v.color.g) / 255.0F;
        g.color[2] = float(v.color.b) / 255.0F;
        g.color[3] = float(v.color.a) / 255.0F;
        g.params[0] = v.modelLight;
        g.params[1] = v.alphaCutoff;
        g.params[2] = float(v.styleFlags);
        g.params[3] = 0.0F; // page comes from the push constant per batch
    }
    std::memcpy(uiIndexBuffer_.mapped, list.indices.data(), list.indices.size() * 4);

    VkViewport viewport{0.0F, 0.0F, float(width), float(height), 0.0F, 1.0F};
    VkRect2D scissor{{0, 0}, {width, height}};
    loader_.cmdSetViewport(cmd, 0, 1, &viewport);
    loader_.cmdSetScissor(cmd, 0, 1, &scissor);
    if (slot.setUi != VK_NULL_HANDLE)
        loader_.cmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelineLayoutUi_, 0, 1, &slot.setUi, 0, nullptr);
    VkDeviceSize voff = 0;
    loader_.cmdBindVertexBuffers(cmd, 0, 1, &uiVertexBuffer_.buffer, &voff);
    for (const auto& batch : list.batches) {
        if (batch.indexRangeCount == 0) continue;
        VkPipeline pipeline = pipelineUiNormal_;
        if (batch.blend == ui::BlendMode::Additive) pipeline = pipelineUiAdditive_;
        else if (batch.blend == ui::BlendMode::Multiply) pipeline = pipelineUiMultiply_;
        if (pipeline == VK_NULL_HANDLE) continue;
        loader_.cmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
        float pushData[4] = {float(width), float(height), scene.timeSeconds, float(batch.texturePage)};
        loader_.cmdPushConstants(cmd, pipelineLayoutUi_,
                                 VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, 16, pushData);
        VkDeviceSize ioff = VkDeviceSize(batch.indexRangeBegin) * 4;
        loader_.cmdBindIndexBuffer(cmd, uiIndexBuffer_.buffer, ioff, VK_INDEX_TYPE_UINT32);
        loader_.cmdDrawIndexed(cmd, batch.indexRangeCount, 1, 0, 0, 0);
        ++stats.drawCalls;
    }
}

void VulkanRenderer::recordScene(VkCommandBuffer cmd, VkFramebuffer framebuffer, const SceneFrame& scene,
                                 uint32_t width, uint32_t height, bool includeUi, FrameStats& stats) {
    (void)includeUi;
    bool off = framebuffer == offscreenFramebuffer_;
    VkRenderPass pass = off ? scenePassOff_ : scenePassSwap_;
    VkClearValue clears[2];
    clears[0].color = {{0.55F, 0.72F, 0.95F, 1.0F}};
    clears[1].depthStencil = {1.0F, 0};
    VkRenderPassBeginInfo begin{};
    begin.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
    begin.renderPass = pass;
    begin.framebuffer = framebuffer;
    begin.renderArea = {{0, 0}, {width, height}};
    begin.clearValueCount = 2;
    begin.pClearValues = clears;
    loader_.cmdBeginRenderPass(cmd, &begin, VK_SUBPASS_CONTENTS_INLINE);

    Slot& slot = slots_[slotIndex_];
    VkViewport viewport{0.0F, 0.0F, float(width), float(height), 0.0F, 1.0F};
    VkRect2D scissor{{0, 0}, {width, height}};
    loader_.cmdSetViewport(cmd, 0, 1, &viewport);
    loader_.cmdSetScissor(cmd, 0, 1, &scissor);
    if (slot.setA != VK_NULL_HANDLE)
        loader_.cmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelineLayoutA_, 0, 1, &slot.setA, 0, nullptr);

    {
        VkPipeline pipeline = off ? pipelineSkyOff_ : pipelineSky_;
        if (pipeline != VK_NULL_HANDLE) {
            loader_.cmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
            loader_.cmdDraw(cmd, 3, 1, 0, 0);
            ++stats.drawCalls;
        }
    }

    Frustum frustum = Frustum::fromViewProj(scene.viewProj);
    auto drawChunks = [&](VkPipeline opaque, VkPipeline cutout, VkPipeline translucent) {
        for (size_t i = 0; i < scene.chunks.size(); ++i) {
            const auto& draw = scene.chunks[i];
            if (draw.streams == nullptr) continue;
            float minX = float(draw.originX), minY = float(draw.originY), minZ = float(draw.originZ);
            if (!frustum.intersectsAabb(minX, minY, minZ, minX + 16, minY + 16, minZ + 16)) continue;
            GpuMesh& mesh = meshForChunk(i, draw, cmd);
            if (mesh.buffer.buffer == VK_NULL_HANDLE) continue;
            VkDeviceSize voff = mesh.vertexOffset;
            loader_.cmdBindVertexBuffers(cmd, 0, 1, &mesh.buffer.buffer, &voff);
            loader_.cmdBindIndexBuffer(cmd, mesh.buffer.buffer, mesh.indexOffset, VK_INDEX_TYPE_UINT32);
            auto drawPart = [&](VkPipeline pipeline, uint32_t offset, uint32_t count) {
                if (pipeline == VK_NULL_HANDLE || count == 0) return;
                loader_.cmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
                loader_.cmdDrawIndexed(cmd, count, 1, offset, 0, 0);
                stats.drawCalls += 1;
                stats.triangles += count / 3;
            };
            drawPart(opaque, mesh.opaqueIndexOffset, mesh.opaqueIndexCount);
            drawPart(cutout, mesh.cutoutIndexOffset, mesh.cutoutIndexCount);
            drawPart(translucent, mesh.translucentIndexOffset, mesh.translucentIndexCount);
        }
    };
    if (off) drawChunks(pipelineTerrainOff_, pipelineTerrainCutoutOff_, pipelineTerrainTranslucentOff_);
    else drawChunks(pipelineTerrainOpaque_, pipelineTerrainCutout_, pipelineTerrainTranslucent_);

    if (!scene.entities.empty() && entityInstanceBuffer_.mapped != nullptr) {
        size_t count = std::min<size_t>(scene.entities.size(), 4096);
        struct Instance { float model[16]; float tint[4]; float uvRect[4]; };
        static_assert(sizeof(Instance) == 96, "entity instance stride");
        auto* instances = static_cast<Instance*>(entityInstanceBuffer_.mapped);
        for (size_t i = 0; i < count; ++i) {
            const auto& e = scene.entities[i];
            std::memcpy(instances[i].model, e.model.m.data(), 64);
            instances[i].tint[0] = e.tint.x; instances[i].tint[1] = e.tint.y;
            instances[i].tint[2] = e.tint.z; instances[i].tint[3] = e.tint.w;
            instances[i].uvRect[0] = float(e.textureIndex % 16) / 16.0F;
            instances[i].uvRect[1] = float(e.textureIndex / 16) / 16.0F;
            instances[i].uvRect[2] = 1.0F / 16.0F;
            instances[i].uvRect[3] = 1.0F / 16.0F;
        }
        VkPipeline pipeline = off ? pipelineEntityOff_ : pipelineEntity_;
        VkDeviceSize voff0 = 0, voff1 = 0;
        loader_.cmdBindVertexBuffers(cmd, 0, 1, &entityVertexBuffer_.buffer, &voff0);
        loader_.cmdBindVertexBuffers(cmd, 1, 1, &entityInstanceBuffer_.buffer, &voff1);
        if (pipeline != VK_NULL_HANDLE) {
            loader_.cmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
            loader_.cmdDraw(cmd, 24, uint32_t(count), 0, 0);
            stats.drawCalls += 1;
            stats.triangles += uint32_t(count) * 12;
        }
    }

    if (!scene.particles.empty() && particleInstanceBuffer_.mapped != nullptr) {
        size_t count = std::min<size_t>(scene.particles.size(), 16384);
        struct PInst { float centerSize[4]; float color[4]; };
        auto* instances = static_cast<PInst*>(particleInstanceBuffer_.mapped);
        for (size_t i = 0; i < count; ++i) {
            const auto& p = scene.particles[i];
            instances[i].centerSize[0] = p.position.x;
            instances[i].centerSize[1] = p.position.y;
            instances[i].centerSize[2] = p.position.z;
            instances[i].centerSize[3] = p.size;
            instances[i].color[0] = p.color.x; instances[i].color[1] = p.color.y;
            instances[i].color[2] = p.color.z; instances[i].color[3] = p.color.w;
        }
        VkPipeline pipeline = off ? pipelineParticleOff_ : pipelineParticle_;
        VkDeviceSize voff0 = 0, voff1 = 0;
        loader_.cmdBindVertexBuffers(cmd, 0, 1, &particleVertexBuffer_.buffer, &voff0);
        loader_.cmdBindVertexBuffers(cmd, 1, 1, &particleInstanceBuffer_.buffer, &voff1);
        if (pipeline != VK_NULL_HANDLE) {
            loader_.cmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
            loader_.cmdDraw(cmd, 6, uint32_t(count), 0, 0);
            stats.drawCalls += 1;
            stats.triangles += uint32_t(count) * 2;
        }
    }

    loader_.cmdEndRenderPass(cmd);
}

bool VulkanRenderer::drawFrame(const SceneFrame& scene, FrameStats& stats) {
    if (!initialized_) return false;
    if (!ensureTargets()) return false;
    auto frameStart = std::chrono::steady_clock::now();
    Slot& slot = slots_[slotIndex_];
    ++frameNumber_;
    processRetirements(frameNumber_);

    (void)loader_.waitForFences(device_, 1, &slot.fence, VK_TRUE, UINT64_MAX);
    (void)loader_.resetFences(device_, 1, &slot.fence);

    uint64_t timestamps[2] = {0, 0};
    VkResult qres = loader_.getQueryPoolResults(device_, queryPool_, 0, 2, sizeof(timestamps), timestamps, 8,
                                                VK_QUERY_RESULT_64_BIT);
    if (qres == VK_SUCCESS && timestamps[1] > timestamps[0] && deviceProps_.limits.timestampPeriod > 0) {
        lastGpuMs_ = double(timestamps[1] - timestamps[0]) * double(deviceProps_.limits.timestampPeriod) / 1e6;
        queryValid_ = true;
    }

    bool useIntermediate = offscreenMode_ || renderScale_ < 0.985F;
    uint32_t swapW = offscreenMode_ ? uint32_t(config_.width) : swapchainWidth_;
    uint32_t swapH = offscreenMode_ ? uint32_t(config_.height) : swapchainHeight_;
    uint32_t sceneW = useIntermediate ? std::max(1u, uint32_t(float(config_.width) * renderScale_)) : swapW;
    uint32_t sceneH = useIntermediate ? std::max(1u, uint32_t(float(config_.height) * renderScale_)) : swapH;
    if (useIntermediate && (offscreenColor_.width != sceneW || offscreenColor_.height != sceneH)) {
        targetsDirty_ = true;
        renderScale_ = renderScale_; // unchanged; sizing applied in createOffscreenTargets
        // Force recreation at the new scale by clearing the cached size.
        offscreenColor_.width = 0;
        offscreenColor_.height = 0;
        if (!ensureTargets()) return false;
    }

    uint32_t imageIndex = 0;
    if (!offscreenMode_) {
        VkResult acq = loader_.acquireNextImage(device_, swapchain_, UINT64_MAX, slot.imageAvailable, VK_NULL_HANDLE,
                                                &imageIndex);
        if (acq == VK_ERROR_OUT_OF_DATE_KHR || acq == VK_SUBOPTIMAL_KHR) {
            targetsDirty_ = true;
            (void)ensureTargets();
            return false;
        }
        if (acq != VK_SUCCESS) return false;
    }

    (void)loader_.resetCommandBuffer(slot.cmd, 0);
    VkCommandBufferBeginInfo begin{};
    begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    (void)loader_.beginCommandBuffer(slot.cmd, &begin);
    loader_.cmdResetQueryPool(slot.cmd, queryPool_, 0, 4);
    loader_.cmdWriteTimestamp(slot.cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, queryPool_, 0);

    slot.stagingOffset = 0;
    uploadAtlas(scene, slot.cmd);
    uploadUiPages(scene, slot.cmd);

    // Refresh per-frame descriptor contents.
    if (slot.setA != VK_NULL_HANDLE) {
        VkDescriptorBufferInfo uboInfo{slot.ubo.buffer, 0, slot.ubo.size};
        VkWriteDescriptorSet w0{};
        w0.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        w0.dstSet = slot.setA;
        w0.dstBinding = 0;
        w0.descriptorCount = 1;
        w0.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        w0.pBufferInfo = &uboInfo;
        VkDescriptorImageInfo atlasInfo{samplerLinearRepeat_,
                                        atlasImage_.view != VK_NULL_HANDLE ? atlasImage_.view : offscreenColor_.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        VkWriteDescriptorSet w1{};
        w1.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        w1.dstSet = slot.setA;
        w1.dstBinding = 1;
        w1.descriptorCount = 1;
        w1.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
        w1.pImageInfo = &atlasInfo;
        VkDescriptorImageInfo sampInfo{samplerLinearRepeat_, VK_NULL_HANDLE, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        VkWriteDescriptorSet w2{};
        w2.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        w2.dstSet = slot.setA;
        w2.dstBinding = 2;
        w2.descriptorCount = 1;
        w2.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER;
        w2.pImageInfo = &sampInfo;
        VkWriteDescriptorSet writes[3] = {w0, w1, w2};
        loader_.updateDescriptorSets(device_, 3, writes, 0, nullptr);
    }
    if (slot.setUi != VK_NULL_HANDLE && uiPagesImage_.view != VK_NULL_HANDLE) {
        VkDescriptorImageInfo infos[8];
        for (uint32_t i = 0; i < 8; ++i) infos[i] = {samplerLinearClamp_, uiPagesImage_.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        VkWriteDescriptorSet uw{};
        uw.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        uw.dstSet = slot.setUi;
        uw.dstBinding = 1;
        uw.descriptorCount = uiPagesCount_ > 0 ? uiPagesCount_ : 1;
        uw.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
        uw.pImageInfo = infos;
        loader_.updateDescriptorSets(device_, 1, &uw, 0, nullptr);
        VkDescriptorImageInfo dinfo{samplerLinearClamp_, VK_NULL_HANDLE, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        VkWriteDescriptorSet us{};
        us.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        us.dstSet = slot.setUi;
        us.dstBinding = 2;
        us.descriptorCount = 1;
        us.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER;
        us.pImageInfo = &dinfo;
        loader_.updateDescriptorSets(device_, 1, &us, 0, nullptr);
    }

    updateCameraUbo(scene, sceneW, sceneH);
    stats = FrameStats{};

    auto runUiPass = [&](uint32_t targetW, uint32_t targetH, uint32_t imgIdx) {
        VkFramebuffer fb = blitFramebuffers_[imgIdx % blitFramebuffers_.size()];
        VkClearValue clear{};
        clear.color = {{0.0F, 0.0F, 0.0F, 1.0F}};
        VkRenderPassBeginInfo rp{};
        rp.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
        rp.renderPass = blitPass_;
        rp.framebuffer = fb;
        rp.renderArea = {{0, 0}, {targetW, targetH}};
        rp.clearValueCount = 1;
        rp.pClearValues = &clear;
        loader_.cmdBeginRenderPass(slot.cmd, &rp, VK_SUBPASS_CONTENTS_INLINE);
    };

    if (useIntermediate) {
        recordScene(slot.cmd, offscreenFramebuffer_, scene, sceneW, sceneH, false, stats);
        if (!offscreenMode_) {
            VkFramebuffer fb = blitFramebuffers_[imageIndex % blitFramebuffers_.size()];
            VkClearValue clear{};
            clear.color = {{0.0F, 0.0F, 0.0F, 1.0F}};
            VkRenderPassBeginInfo rp{};
            rp.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
            rp.renderPass = blitPass_;
            rp.framebuffer = fb;
            rp.renderArea = {{0, 0}, {swapW, swapH}};
            rp.clearValueCount = 1;
            rp.pClearValues = &clear;
            loader_.cmdBeginRenderPass(slot.cmd, &rp, VK_SUBPASS_CONTENTS_INLINE);
            VkImageMemoryBarrier barrier{};
            barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
            barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
            barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            barrier.image = offscreenColor_.image;
            barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            barrier.subresourceRange.baseMipLevel = 0;
            barrier.subresourceRange.levelCount = 1;
            barrier.subresourceRange.baseArrayLayer = 0;
            barrier.subresourceRange.layerCount = 1;
            barrier.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
            barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
            loader_.cmdPipelineBarrier(slot.cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                                       0, 0, nullptr, 0, nullptr, 1, &barrier);
            if (pipelineBlit_ != VK_NULL_HANDLE && slot.setA != VK_NULL_HANDLE) {
                VkDescriptorImageInfo blitInfo{samplerLinearClamp_, offscreenColor_.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
                VkWriteDescriptorSet bw{};
                bw.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
                bw.dstSet = slot.setA;
                bw.dstBinding = 1;
                bw.descriptorCount = 1;
                bw.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
                bw.pImageInfo = &blitInfo;
                loader_.updateDescriptorSets(device_, 1, &bw, 0, nullptr);
                VkViewport vp{0.0F, 0.0F, float(swapW), float(swapH), 0.0F, 1.0F};
                VkRect2D sc{{0, 0}, {swapW, swapH}};
                loader_.cmdSetViewport(slot.cmd, 0, 1, &vp);
                loader_.cmdSetScissor(slot.cmd, 0, 1, &sc);
                loader_.cmdBindPipeline(slot.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelineBlit_);
                loader_.cmdBindDescriptorSets(slot.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelineLayoutA_, 0, 1,
                                              &slot.setA, 0, nullptr);
                loader_.cmdDraw(slot.cmd, 3, 1, 0, 0);
                stats.drawCalls += 1;
            }
            if (scene.ui != nullptr) recordUi(slot.cmd, scene, swapW, swapH, stats);
            loader_.cmdEndRenderPass(slot.cmd);
            barrier.oldLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
            barrier.srcAccessMask = VK_ACCESS_SHADER_READ_BIT;
            barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
            loader_.cmdPipelineBarrier(slot.cmd, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                       0, 0, nullptr, 0, nullptr, 1, &barrier);
        }
        // Offscreen captures skip the GPU UI pass; the software rasterizer
        // composites UI for the same draw list (documented in MIGRATION.md).
    } else {
        recordScene(slot.cmd, swapchainFramebuffers_[imageIndex], scene, swapW, swapH, false, stats);
        if (!offscreenMode_ && scene.ui != nullptr) {
            runUiPass(swapW, swapH, imageIndex);
            recordUi(slot.cmd, scene, swapW, swapH, stats);
            loader_.cmdEndRenderPass(slot.cmd);
        }
    }

    loader_.cmdWriteTimestamp(slot.cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, queryPool_, 1);
    (void)loader_.endCommandBuffer(slot.cmd);

    VkPipelineStageFlags waitStage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    VkSubmitInfo submit{};
    submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    if (!offscreenMode_) {
        submit.waitSemaphoreCount = 1;
        submit.pWaitSemaphores = &slot.imageAvailable;
        submit.pWaitDstStageMask = &waitStage;
        submit.signalSemaphoreCount = 1;
        submit.pSignalSemaphores = &slot.renderDone;
    }
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &slot.cmd;
    VkResult result = loader_.queueSubmit(queue_, 1, &submit, slot.fence);
    if (result == VK_ERROR_DEVICE_LOST) {
        caps_.vulkanAvailable = false;
        caps_.unavailableReason = "VK_ERROR_DEVICE_LOST during submit";
        initialized_ = false;
        return false;
    }
    if (result != VK_SUCCESS) return false;

    if (!offscreenMode_) {
        VkPresentInfoKHR present{};
        present.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
        present.waitSemaphoreCount = 1;
        present.pWaitSemaphores = &slot.renderDone;
        present.swapchainCount = 1;
        present.pSwapchains = &swapchain_;
        present.pImageIndices = &imageIndex;
        VkResult pres = loader_.queuePresent(queue_, &present);
        if (pres == VK_ERROR_OUT_OF_DATE_KHR || pres == VK_SUBOPTIMAL_KHR) targetsDirty_ = true;
        else if (pres != VK_SUCCESS) return false;
    }

    auto frameEnd = std::chrono::steady_clock::now();
    stats.cpuMs = std::chrono::duration<double, std::milli>(frameEnd - frameStart).count();
    stats.gpuMs = queryValid_ ? lastGpuMs_ : 0.0;
    double totalMs = std::max(0.01, stats.cpuMs + stats.gpuMs);
    stats.fps = 1000.0 / totalMs;
    stats.renderScale = renderScale_;

    if (config_.dynamicResolution && config_.targetFps > 0) {
        governorAccumMs_ += totalMs;
        ++governorFrames_;
        if (governorFrames_ >= 45) {
            double avg = governorAccumMs_ / double(governorFrames_);
            double targetMs = 1000.0 / double(config_.targetFps);
            if (avg > targetMs * 1.08 && renderScale_ > 0.6F) {
                renderScale_ = std::max(0.6F, renderScale_ - 0.08F);
                targetsDirty_ = true;
            } else if (avg < targetMs * 0.75 && renderScale_ < 1.0F) {
                renderScale_ = std::min(1.0F, renderScale_ + 0.05F);
                targetsDirty_ = true;
            }
            governorAccumMs_ = 0.0;
            governorFrames_ = 0;
        }
    }

    slotIndex_ = (slotIndex_ + 1) % uint32_t(slots_.size());
    return true;
}

std::vector<uint8_t> VulkanRenderer::readbackFrame() const {
    if (!initialized_ || offscreenColor_.image == VK_NULL_HANDLE) return {};
    auto& self = const_cast<VulkanRenderer&>(*this);
    (void)self.loader_.deviceWaitIdle(device_);
    VkDeviceSize bytes = VkDeviceSize(offscreenColor_.width) * offscreenColor_.height * 4;
    GpuBuffer staging = self.createBuffer(bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                          VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    if (staging.buffer == VK_NULL_HANDLE) return {};
    void* mapped = nullptr;
    (void)self.loader_.mapMemory(device_, staging.memory, 0, bytes, 0, &mapped);
    if (mapped == nullptr) {
        self.destroyBuffer(staging);
        return {};
    }
    VkCommandPoolCreateInfo poolInfo{};
    poolInfo.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    poolInfo.queueFamilyIndex = queueFamily_;
    VkCommandPool pool = VK_NULL_HANDLE;
    (void)self.loader_.createCommandPool(device_, &poolInfo, nullptr, &pool);
    VkCommandBufferAllocateInfo alloc{};
    alloc.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    alloc.commandPool = pool;
    alloc.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    alloc.commandBufferCount = 1;
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    (void)self.loader_.allocateCommandBuffers(device_, &alloc, &cmd);
    VkCommandBufferBeginInfo begin{};
    begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    (void)self.loader_.beginCommandBuffer(cmd, &begin);
    VkBufferImageCopy region{};
    region.bufferOffset = 0;
    region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    region.imageSubresource.mipLevel = 0;
    region.imageSubresource.baseArrayLayer = 0;
    region.imageSubresource.layerCount = 1;
    region.imageExtent = {offscreenColor_.width, offscreenColor_.height, 1};
    self.loader_.cmdCopyImageToBuffer(cmd, offscreenColor_.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                      staging.buffer, 1, &region);
    (void)self.loader_.endCommandBuffer(cmd);
    VkSubmitInfo submit{};
    submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &cmd;
    (void)self.loader_.queueSubmit(queue_, 1, &submit, VK_NULL_HANDLE);
    (void)self.loader_.queueWaitIdle(queue_);
    std::vector<uint8_t> out;
    out.resize(static_cast<size_t>(bytes));
    std::memcpy(out.data(), mapped, size_t(bytes));
    self.loader_.unmapMemory(device_, staging.memory);
    staging.mapped = nullptr;
    self.destroyBuffer(staging);
    self.loader_.destroyCommandPool(device_, pool, nullptr);
    if (colorFormat_ == VK_FORMAT_B8G8R8A8_UNORM || colorFormat_ == VK_FORMAT_B8G8R8A8_SRGB) {
        for (size_t i = 0; i + 3 < out.size(); i += 4) std::swap(out[i], out[i + 2]);
    }
    return out;
}

void VulkanRenderer::destroyAll() {
    if (device_ == VK_NULL_HANDLE) return;
    if (loader_.deviceWaitIdle) (void)loader_.deviceWaitIdle(device_);
    destroyTargets();
    for (auto& entry : chunkMeshes_) destroyBuffer(entry.second.buffer);
    chunkMeshes_.clear();
    for (auto& retired : retired_) destroyBuffer(retired.buffer);
    retired_.clear();
    destroyImage(atlasImage_);
    destroyImage(uiPagesImage_);
    destroyBuffer(entityVertexBuffer_);
    destroyBuffer(entityInstanceBuffer_);
    destroyBuffer(particleVertexBuffer_);
    destroyBuffer(particleInstanceBuffer_);
    destroyBuffer(uiVertexBuffer_);
    destroyBuffer(uiIndexBuffer_);
    destroyBuffer(dummyVertexBuffer_);
    for (auto& slot : slots_) {
        destroyBuffer(slot.ubo);
        destroyBuffer(slot.staging);
        if (slot.descriptorPool != VK_NULL_HANDLE && loader_.destroyDescriptorPool)
            loader_.destroyDescriptorPool(device_, slot.descriptorPool, nullptr);
        if (slot.pool != VK_NULL_HANDLE && loader_.destroyCommandPool)
            loader_.destroyCommandPool(device_, slot.pool, nullptr);
        if (slot.fence != VK_NULL_HANDLE && loader_.destroyFence) loader_.destroyFence(device_, slot.fence, nullptr);
        if (slot.imageAvailable != VK_NULL_HANDLE && loader_.destroySemaphore)
            loader_.destroySemaphore(device_, slot.imageAvailable, nullptr);
        if (slot.renderDone != VK_NULL_HANDLE && loader_.destroySemaphore)
            loader_.destroySemaphore(device_, slot.renderDone, nullptr);
    }
    slots_.clear();
    if (queryPool_ != VK_NULL_HANDLE && loader_.destroyQueryPool) loader_.destroyQueryPool(device_, queryPool_, nullptr);
    queryPool_ = VK_NULL_HANDLE;
    auto destroyPipe = [&](VkPipeline& p) {
        if (p != VK_NULL_HANDLE) { loader_.destroyPipeline(device_, p, nullptr); p = VK_NULL_HANDLE; }
    };
    destroyPipe(pipelineTerrainOpaque_);
    destroyPipe(pipelineTerrainCutout_);
    destroyPipe(pipelineTerrainTranslucent_);
    destroyPipe(pipelineEntity_);
    destroyPipe(pipelineEntityTranslucent_);
    destroyPipe(pipelineParticle_);
    destroyPipe(pipelineSky_);
    destroyPipe(pipelineTerrainOff_);
    destroyPipe(pipelineTerrainCutoutOff_);
    destroyPipe(pipelineTerrainTranslucentOff_);
    destroyPipe(pipelineEntityOff_);
    destroyPipe(pipelineParticleOff_);
    destroyPipe(pipelineSkyOff_);
    destroyPipe(pipelineBlit_);
    destroyPipe(pipelineUiNormal_);
    destroyPipe(pipelineUiAdditive_);
    destroyPipe(pipelineUiMultiply_);
    if (pipelineLayoutA_ != VK_NULL_HANDLE && loader_.destroyPipelineLayout)
        loader_.destroyPipelineLayout(device_, pipelineLayoutA_, nullptr);
    if (pipelineLayoutUi_ != VK_NULL_HANDLE && loader_.destroyPipelineLayout)
        loader_.destroyPipelineLayout(device_, pipelineLayoutUi_, nullptr);
    if (layoutA_ != VK_NULL_HANDLE && loader_.destroyDescriptorSetLayout)
        loader_.destroyDescriptorSetLayout(device_, layoutA_, nullptr);
    if (layoutUi_ != VK_NULL_HANDLE && loader_.destroyDescriptorSetLayout)
        loader_.destroyDescriptorSetLayout(device_, layoutUi_, nullptr);
    if (scenePassSwap_ != VK_NULL_HANDLE && loader_.destroyRenderPass)
        loader_.destroyRenderPass(device_, scenePassSwap_, nullptr);
    if (scenePassOff_ != VK_NULL_HANDLE && loader_.destroyRenderPass)
        loader_.destroyRenderPass(device_, scenePassOff_, nullptr);
    if (blitPass_ != VK_NULL_HANDLE && loader_.destroyRenderPass)
        loader_.destroyRenderPass(device_, blitPass_, nullptr);
    if (samplerLinearRepeat_ != VK_NULL_HANDLE && loader_.destroySampler)
        loader_.destroySampler(device_, samplerLinearRepeat_, nullptr);
    if (samplerLinearClamp_ != VK_NULL_HANDLE && loader_.destroySampler)
        loader_.destroySampler(device_, samplerLinearClamp_, nullptr);
    if (surface_ != VK_NULL_HANDLE && loader_.destroySurface && instance_ != VK_NULL_HANDLE)
        loader_.destroySurface(instance_, surface_, nullptr);
    if (device_ != VK_NULL_HANDLE && loader_.destroyDevice) loader_.destroyDevice(device_, nullptr);
    if (instance_ != VK_NULL_HANDLE && loader_.destroyInstance) loader_.destroyInstance(instance_, nullptr);
    instance_ = VK_NULL_HANDLE;
    device_ = VK_NULL_HANDLE;
    physical_ = VK_NULL_HANDLE;
    surface_ = VK_NULL_HANDLE;
    initialized_ = false;
}

} // namespace obsidian::render

namespace obsidian::render {
std::unique_ptr<IRenderer> createVulkanRenderer() { return std::make_unique<VulkanRenderer>(); }
} // namespace obsidian::render
