#include "obsidian/render/vulkan.hpp"

#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace obsidian::render {
namespace {

void* open_library(const char* name) {
#ifdef _WIN32
  return reinterpret_cast<void*>(LoadLibraryA(name));
#else
  return dlopen(name, RTLD_NOW | RTLD_LOCAL);
#endif
}

void* library_symbol(void* library, const char* name) {
#ifdef _WIN32
  return reinterpret_cast<void*>(GetProcAddress(reinterpret_cast<HMODULE>(library), name));
#else
  return dlsym(library, name);
#endif
}

void close_library(void* library) {
  if (library == nullptr) return;
#ifdef _WIN32
  FreeLibrary(reinterpret_cast<HMODULE>(library));
#else
  dlclose(library);
#endif
}

}  // namespace

VulkanApi::~VulkanApi() { unload(); }

bool VulkanApi::load(std::string& error) {
  if (loaded()) return true;
#ifdef _WIN32
  library_ = open_library("vulkan-1.dll");
#elif defined(__APPLE__)
  library_ = open_library("libvulkan.dylib");
  if (library_ == nullptr) library_ = open_library("libMoltenVK.dylib");
#else
  library_ = open_library("libvulkan.so.1");
  if (library_ == nullptr) library_ = open_library("libvulkan.so");
#endif
  if (library_ == nullptr) {
    error = "Vulkan loader could not be found";
    return false;
  }
  get_instance_proc_addr = reinterpret_cast<PFN_vkGetInstanceProcAddr>(library_symbol(library_, "vkGetInstanceProcAddr"));
  get_device_proc_addr = reinterpret_cast<PFN_vkGetDeviceProcAddr>(library_symbol(library_, "vkGetDeviceProcAddr"));
  create_instance = reinterpret_cast<PFN_vkCreateInstance>(library_symbol(library_, "vkCreateInstance"));
  enumerate_instance_extension_properties = reinterpret_cast<PFN_vkEnumerateInstanceExtensionProperties>(library_symbol(library_, "vkEnumerateInstanceExtensionProperties"));
  enumerate_instance_layer_properties = reinterpret_cast<PFN_vkEnumerateInstanceLayerProperties>(library_symbol(library_, "vkEnumerateInstanceLayerProperties"));
  if (get_instance_proc_addr == nullptr || create_instance == nullptr ||
      enumerate_instance_extension_properties == nullptr ||
      enumerate_instance_layer_properties == nullptr) {
    error = "Vulkan loader does not export the required entry points";
    unload();
    return false;
  }
  if (get_device_proc_addr == nullptr)
    get_device_proc_addr = instance<PFN_vkGetDeviceProcAddr>(VK_NULL_HANDLE, "vkGetDeviceProcAddr");
  if (get_device_proc_addr == nullptr) {
    error = "Vulkan loader does not export vkGetDeviceProcAddr";
    unload();
    return false;
  }
  return true;
}

void VulkanApi::unload() {
  if (library_ != nullptr) close_library(library_);
  library_ = nullptr;
  get_instance_proc_addr = nullptr;
  get_device_proc_addr = nullptr;
  create_instance = nullptr;
  enumerate_instance_extension_properties = nullptr;
  enumerate_instance_layer_properties = nullptr;
}

bool VulkanInstanceFunctions::load(const VulkanApi& api, VkInstance instance) {
#define OBSIDIAN_VULKAN_LOAD_INSTANCE_FUNCTION(name) \
  name = api.instance<PFN_##name>(instance, #name); \
  if (name == nullptr) return false;
  OBSIDIAN_VULKAN_INSTANCE_FUNCTIONS(OBSIDIAN_VULKAN_LOAD_INSTANCE_FUNCTION)
#undef OBSIDIAN_VULKAN_LOAD_INSTANCE_FUNCTION
  return true;
}

bool VulkanInstanceFunctions::load_surface(const VulkanApi& api, VkInstance instance) {
#define OBSIDIAN_VULKAN_LOAD_SURFACE_FUNCTION(name) \
  name = api.instance<PFN_##name>(instance, #name); \
  if (name == nullptr) return false;
  OBSIDIAN_VULKAN_LOAD_SURFACE_FUNCTION(vkGetPhysicalDeviceSurfaceSupportKHR)
  OBSIDIAN_VULKAN_LOAD_SURFACE_FUNCTION(vkGetPhysicalDeviceSurfaceCapabilitiesKHR)
  OBSIDIAN_VULKAN_LOAD_SURFACE_FUNCTION(vkGetPhysicalDeviceSurfaceFormatsKHR)
  OBSIDIAN_VULKAN_LOAD_SURFACE_FUNCTION(vkGetPhysicalDeviceSurfacePresentModesKHR)
  OBSIDIAN_VULKAN_LOAD_SURFACE_FUNCTION(vkDestroySurfaceKHR)
#undef OBSIDIAN_VULKAN_LOAD_SURFACE_FUNCTION
#ifdef __ANDROID__
  vkCreateAndroidSurfaceKHR = api.instance<PFN_vkCreateAndroidSurfaceKHR>(
      instance, "vkCreateAndroidSurfaceKHR");
  if (vkCreateAndroidSurfaceKHR == nullptr) return false;
#endif
  return true;
}

bool VulkanDeviceFunctions::load(const VulkanApi& api, VkDevice device) {
#define OBSIDIAN_VULKAN_LOAD_FUNCTION(name) \
  name = api.device<PFN_##name>(device, #name); \
  if (name == nullptr) return false;
  OBSIDIAN_VULKAN_DEVICE_FUNCTIONS(OBSIDIAN_VULKAN_LOAD_FUNCTION)
#undef OBSIDIAN_VULKAN_LOAD_FUNCTION
  return true;
}

bool VulkanDeviceFunctions::load_surface(const VulkanApi& api, VkDevice device) {
#define OBSIDIAN_VULKAN_LOAD_SURFACE_FUNCTION(name) \
  name = api.device<PFN_##name>(device, #name); \
  if (name == nullptr) return false;
  OBSIDIAN_VULKAN_LOAD_SURFACE_FUNCTION(vkCreateSemaphore)
  OBSIDIAN_VULKAN_LOAD_SURFACE_FUNCTION(vkDestroySemaphore)
  OBSIDIAN_VULKAN_LOAD_SURFACE_FUNCTION(vkCreateSwapchainKHR)
  OBSIDIAN_VULKAN_LOAD_SURFACE_FUNCTION(vkDestroySwapchainKHR)
  OBSIDIAN_VULKAN_LOAD_SURFACE_FUNCTION(vkGetSwapchainImagesKHR)
  OBSIDIAN_VULKAN_LOAD_SURFACE_FUNCTION(vkAcquireNextImageKHR)
  OBSIDIAN_VULKAN_LOAD_SURFACE_FUNCTION(vkQueuePresentKHR)
#undef OBSIDIAN_VULKAN_LOAD_SURFACE_FUNCTION
  return true;
}

bool VulkanDeviceFunctions::valid() const {
  bool result = true;
#define OBSIDIAN_VULGAN_CHECK_FUNCTION(name) result = result && (name != nullptr);
  OBSIDIAN_VULKAN_DEVICE_FUNCTIONS(OBSIDIAN_VULGAN_CHECK_FUNCTION)
#undef OBSIDIAN_VULGAN_CHECK_FUNCTION
  return result;
}

std::string vulkan_result_string(VkResult result) {
  return "Vulkan error " + std::to_string(static_cast<int>(result));
}

}  // namespace obsidian::render
