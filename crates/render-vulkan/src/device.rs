//! Instance and logical-device creation, physical-device selection, and the
//! capabilities record every other module reads.
//!
//! Selection policy: a device must expose a graphics queue (and present support
//! when windowed). Among candidates, discrete GPUs beat integrated, which beat
//! virtual/software adapters. The scoring and queue-role functions are pure so
//! they are tested without a GPU; vendor quirks never influence selection, only
//! the resulting `VendorProfile`.

use crate::error::{Error, Result, wrap};
use ash::{Entry, Instance, vk};
use std::ffi::{CStr, CString};

/// The newest API version the backend asks the loader for. Devices below it are
/// still usable; 1.3-only features are enabled per device when supported.
const REQUESTED_API_VERSION: u32 = vk::make_api_version(0, 1, 3, 0);
/// `get_physical_device_properties2` and the 1.3 feature structs need at least
/// this (or the backing extensions, which this foundation does not use).
const API_1_1: u32 = vk::make_api_version(0, 1, 1, 0);
const API_1_3: u32 = vk::make_api_version(0, 1, 3, 0);

/// Converts a fixed-size Vulkan char array to a Rust string (lossy, NUL-truncated).
pub(crate) fn fixed_cstr(bytes: &[i8]) -> String {
    let end = bytes.iter().position(|&b| b == 0).unwrap_or(bytes.len());
    let slice = bytes[..end].iter().map(|&b| b as u8).collect::<Vec<u8>>();
    String::from_utf8_lossy(&slice).into_owned()
}

/// Capabilities and identity of the chosen physical device.
#[derive(Clone, Debug)]
pub struct DeviceCaps {
    /// The chosen physical device handle.
    pub physical_device: vk::PhysicalDevice,
    /// `apiVersion` the device reports.
    pub api_version: u32,
    /// PCI vendor id (`deviceId` companion).
    pub vendor_id: u32,
    /// Device id inside the vendor's range.
    pub device_id: u32,
    /// Packed driver version as reported by the device.
    pub driver_version: u32,
    /// Integrated/discrete/virtual classification.
    pub device_type: vk::PhysicalDeviceType,
    /// `deviceName`, e.g. "Adreno (TM) 750".
    pub device_name: String,
    /// `VK_KHR_driver_properties` driver name, empty when the device is pre-1.1
    /// or does not expose it.
    pub driver_name: String,
    /// Queue family index of the graphics queue.
    pub graphics_queue_family: u32,
    /// Queue family index of the present queue when windowed; the graphics family
    /// when it also presents, `None` when headless.
    pub present_queue_family: Option<u32>,
    /// A dedicated transfer/compute family when one exists (async uploads later);
    /// `None` means uploads share the graphics queue.
    pub transfer_queue_family: Option<u32>,
    /// Queues available in the graphics family.
    pub graphics_queue_count: u32,
    /// `multiDrawIndirect` core feature supported and enabled.
    pub multi_draw_indirect: bool,
    /// `shaderClipDistance` core feature supported and enabled.
    pub shader_clip_distance: bool,
    /// `samplerAnisotropy` core feature supported and enabled.
    pub sampler_anisotropy: bool,
    /// `VK_KHR_draw_indirect_count` present and enabled.
    pub supports_draw_indirect_count: bool,
    /// Vulkan 1.3 dynamic rendering supported and enabled.
    pub dynamic_rendering: bool,
    /// Vulkan 1.3 synchronization2 supported and enabled.
    pub synchronization2: bool,
    /// Nanoseconds per timestamp tick (`limits.timestampPeriod`), for GPU timing.
    pub timestamp_period: f32,
    /// `(property flags, heap index)` per memory type, in device order.
    pub memory_types: Vec<(vk::MemoryPropertyFlags, u32)>,
}

impl DeviceCaps {
    /// Device-class rank for selection: higher wins.
    #[must_use]
    pub const fn score(&self) -> i32 {
        device_type_score(self.device_type)
    }
}

/// Ranks device types for selection.
const fn device_type_score(device_type: vk::PhysicalDeviceType) -> i32 {
    match device_type {
        vk::PhysicalDeviceType::DISCRETE_GPU => 3,
        vk::PhysicalDeviceType::INTEGRATED_GPU => 2,
        vk::PhysicalDeviceType::VIRTUAL_GPU => 1,
        _ => 0,
    }
}

/// Picks graphics/present/transfer families from `get_physical_device_queue_family_properties`
/// output plus per-family present support. Returns `(graphics, present, transfer)`.
fn queue_family_roles(
    families: &[vk::QueueFamilyProperties],
    present_support: &[bool],
) -> (Option<u32>, Option<u32>, Option<u32>) {
    let graphics = families
        .iter()
        .position(|f| f.queue_flags.contains(vk::QueueFlags::GRAPHICS));
    let present = present_support
        .iter()
        .position(|&supported| supported)
        .map(|index| index as u32);
    // Prefer the graphics family when it presents; otherwise the first present one.
    let present = match (graphics, present) {
        (Some(g), Some(p)) if present_support[g as usize] => Some(g as u32),
        (_, present) => present,
    };
    let transfer = families.iter().position(|f| {
        f.queue_flags.contains(vk::QueueFlags::TRANSFER)
            && !f.queue_flags.contains(vk::QueueFlags::GRAPHICS)
    });
    (
        graphics.map(|index| index as u32),
        present,
        transfer.map(|index| index as u32),
    )
}

/// Creates a Vulkan instance. `extension_names` are the already-resolved C strings
/// (surface extensions come from the swapchain module). Returns the instance and
/// the API version actually requested.
pub fn create_instance(
    entry: &Entry,
    extension_names: &[&CStr],
    validation: bool,
) -> Result<(Instance, u32)> {
    // SAFETY: Enumerating the loader version only reads loader tables.
    let supported_api = unsafe { entry.enumerate_instance_version() }
        .unwrap_or_else(|_| vk::make_api_version(0, 1, 0, 0));
    let api_version = REQUESTED_API_VERSION
        .min(supported_api)
        .max(vk::API_VERSION_1_0);
    // SAFETY: The byte string is a NUL-terminated literal, valid for the call.
    let validation_layer =
        unsafe { CStr::from_bytes_with_nul_unchecked(b"VK_LAYER_KHRONOS_validation\0") };
    let mut layer_ptrs: Vec<*const std::ffi::c_char> = Vec::new();
    if validation {
        // SAFETY: Reading the available layer list only.
        let layers = unsafe { entry.enumerate_instance_layer_properties() }
            .map_err(|result| Error::vulkan("enumerate_instance_layer_properties", result))?;
        if !layers
            .iter()
            .any(|layer| fixed_cstr(&layer.layer_name) == "VK_LAYER_KHRONOS_validation")
        {
            return Err(Error::ValidationLayerMissing);
        }
        layer_ptrs.push(validation_layer.as_ptr());
    }
    let extension_ptrs: Vec<*const std::ffi::c_char> =
        extension_names.iter().map(|name| name.as_ptr()).collect();
    // SAFETY: A static literal name, terminated and valid for the call.
    let app_name = unsafe { CStr::from_bytes_with_nul_unchecked(b"Cinnabar\0") };
    let app_info = vk::ApplicationInfo::default()
        .application_name(app_name)
        .application_version(vk::make_api_version(0, 0, 4, 6))
        .engine_name(app_name)
        .engine_version(0)
        .api_version(api_version);
    #[cfg(any(target_os = "macos", target_os = "ios"))]
    let flags = vk::InstanceCreateFlags::ENUMERATE_PORTABILITY_KHR;
    #[cfg(not(any(target_os = "macos", target_os = "ios")))]
    let flags = vk::InstanceCreateFlags::empty();
    let create_info = vk::InstanceCreateInfo::default()
        .application_info(&app_info)
        .enabled_layer_names(&layer_ptrs)
        .enabled_extension_names(&extension_ptrs)
        .flags(flags);
    // SAFETY: All pointers above refer to data alive for this call; the instance
    // creation itself follows the Vulkan contract.
    let instance = unsafe { entry.create_instance(&create_info, None) }
        .map_err(|result| Error::vulkan("create_instance", result))?;
    Ok((instance, api_version))
}

/// Extension names a device supports, as strings.
fn device_extension_names(instance: &Instance, physical_device: vk::PhysicalDevice) -> Vec<String> {
    // SAFETY: Enumerating the device's own extension list only.
    match unsafe { instance.enumerate_device_extension_properties(physical_device) } {
        Ok(properties) => properties
            .iter()
            .map(|prop| fixed_cstr(&prop.extension_name))
            .collect(),
        Err(_) => Vec::new(),
    }
}

/// Reads `VK_KHR_driver_properties` when the device API allows the 1.1 query.
fn driver_name(
    instance: &Instance,
    physical_device: vk::PhysicalDevice,
    api_version: u32,
) -> String {
    if api_version < API_1_1 {
        return String::new();
    }
    let mut driver_props = vk::PhysicalDeviceDriverProperties::default();
    let mut properties = vk::PhysicalDeviceProperties2::default().push_next(&mut driver_props);
    // SAFETY: Both structs are initialized by `default()`; the API-level guard
    // above ensures the 1.1 entry point exists.
    unsafe { instance.get_physical_device_properties2(physical_device, &mut properties) };
    fixed_cstr(&driver_props.driver_name)
}

/// Probes Vulkan 1.3 features used by the backend. `(dynamic_rendering, synchronization2)`.
fn vulkan13_support(
    instance: &Instance,
    physical_device: vk::PhysicalDevice,
    api_version: u32,
) -> (bool, bool) {
    if api_version < API_1_3 {
        return (false, false);
    }
    let mut features13 = vk::PhysicalDeviceVulkan13Features::default();
    let mut features2 = vk::PhysicalDeviceFeatures2::default().push_next(&mut features13);
    // SAFETY: Both structs are initialized by `default()`; the API-level guard
    // above ensures the 1.3 query path exists.
    unsafe { instance.get_physical_device_features2(physical_device, &mut features2) };
    (
        features13.dynamic_rendering != vk::FALSE,
        features13.synchronization2 != vk::FALSE,
    )
}

/// Enumerates physical devices and returns capabilities for the best one.
///
/// `surface`/`surface_loader` must be supplied together when windowed; present
/// support then constrains queue selection.
pub fn select_device(
    instance: &Instance,
    surface: Option<vk::SurfaceKHR>,
    surface_loader: Option<&ash::khr::surface::Instance>,
) -> Result<DeviceCaps> {
    if surface.is_some() && surface_loader.is_none() {
        return Err(Error::SurfaceUnsupported);
    }
    // SAFETY: The instance is alive; enumeration follows the Vulkan contract.
    let devices = unsafe { instance.enumerate_physical_devices() }.map_err(|result| {
        if result == vk::VkResult::ERROR_INITIALIZATION_FAILED {
            Error::NoPhysicalDevice
        } else {
            Error::vulkan("enumerate_physical_devices", result)
        }
    })?;
    if devices.is_empty() {
        return Err(Error::NoPhysicalDevice);
    }
    let mut best: Option<(i32, DeviceCaps)> = None;
    for physical_device in devices {
        // SAFETY: Read-only property queries on a device of this instance.
        let properties = unsafe { instance.get_physical_device_properties(physical_device) };
        let families =
            unsafe { instance.get_physical_device_queue_family_properties(physical_device) };
        let present_support: Vec<bool> = match (surface, surface_loader) {
            (Some(surface), Some(loader)) => families
                .iter()
                .enumerate()
                .map(|(index, _)| {
                    // SAFETY: Querying this device's support for our surface.
                    unsafe {
                        loader.get_physical_device_surface_support(
                            physical_device,
                            index as u32,
                            surface,
                        )
                    }
                    .unwrap_or(false)
                })
                .collect(),
            _ => vec![false; families.len()],
        };
        let (Some(graphics), present, transfer) = queue_family_roles(&families, &present_support)
        else {
            continue;
        };
        if surface.is_some() && present.is_none() {
            continue;
        }
        let extensions = device_extension_names(instance, physical_device);
        let memory_properties =
            // SAFETY: Read-only query on this device.
            unsafe { instance.get_physical_device_memory_properties(physical_device) };
        let memory_types = (0..memory_properties.memory_type_count)
            .map(|index| {
                let memory_type = memory_properties.memory_types[index as usize];
                (memory_type.property_flags, memory_type.heap_index)
            })
            .collect();
        // SAFETY: Read-only feature query on this device.
        let features = unsafe { instance.get_physical_device_features(physical_device) };
        let (dynamic_rendering, synchronization2) =
            vulkan13_support(instance, physical_device, properties.api_version);
        let caps = DeviceCaps {
            physical_device,
            api_version: properties.api_version,
            vendor_id: properties.vendor_id,
            device_id: properties.device_id,
            driver_version: properties.driver_version,
            device_type: properties.device_type,
            device_name: fixed_cstr(&properties.device_name),
            driver_name: driver_name(instance, physical_device, properties.api_version),
            graphics_queue_family: graphics,
            present_queue_family: present,
            transfer_queue_family: transfer,
            graphics_queue_count: families[graphics as usize].queue_count,
            multi_draw_indirect: features.multi_draw_indirect != vk::FALSE,
            shader_clip_distance: features.shader_clip_distance != vk::FALSE,
            sampler_anisotropy: features.sampler_anisotropy != vk::FALSE,
            supports_draw_indirect_count: extensions.iter().any(|name| {
                name == ash::khr::draw_indirect_count::NAME
                    .to_str()
                    .unwrap_or_default()
            }),
            dynamic_rendering,
            synchronization2,
            timestamp_period: properties.limits.timestamp_period,
            memory_types,
        };
        let score = caps.score();
        if best
            .as_ref()
            .is_none_or(|(best_score, _)| score > *best_score)
        {
            best = Some((score, caps));
        }
    }
    best.map(|(_, caps)| caps).ok_or(Error::NoSuitableDevice)
}

/// A created logical device and its queues.
pub struct LogicalDevice {
    /// The logical device.
    pub device: ash::Device,
    /// Queue 0 of the graphics family.
    pub graphics_queue: vk::Queue,
    /// Queue 0 of the present family when it differs from the graphics family.
    pub present_queue: Option<vk::Queue>,
}

/// Creates the logical device for `caps`, enabling the extensions and features the
/// caps record (swapchain only when `want_swapchain`).
pub fn create_logical_device(
    instance: &Instance,
    caps: &DeviceCaps,
    want_swapchain: bool,
) -> Result<LogicalDevice> {
    let mut extension_names: Vec<CString> = Vec::new();
    if want_swapchain {
        extension_names.push(ash::khr::swapchain::NAME.to_owned());
    }
    if caps.supports_draw_indirect_count {
        extension_names.push(ash::khr::draw_indirect_count::NAME.to_owned());
    }
    let extension_ptrs: Vec<*const std::ffi::c_char> =
        extension_names.iter().map(|name| name.as_ptr()).collect();
    let priorities = [1.0_f32];
    let mut queue_infos = vec![
        vk::DeviceQueueCreateInfo::default()
            .queue_family_index(caps.graphics_queue_family)
            .queue_priorities(&priorities),
    ];
    if let Some(present) = caps.present_queue_family
        && present != caps.graphics_queue_family
    {
        queue_infos.push(
            vk::DeviceQueueCreateInfo::default()
                .queue_family_index(present)
                .queue_priorities(&priorities),
        );
    }
    let features = vk::PhysicalDeviceFeatures {
        multi_draw_indirect: u32::from(caps.multi_draw_indirect),
        shader_clip_distance: u32::from(caps.shader_clip_distance),
        sampler_anisotropy: u32::from(caps.sampler_anisotropy),
        ..Default::default()
    };
    let mut features13 = vk::PhysicalDeviceVulkan13Features::default();
    features13.dynamic_rendering = u32::from(caps.dynamic_rendering);
    features13.synchronization2 = u32::from(caps.synchronization2);
    let mut create_info = vk::DeviceCreateInfo::default()
        .queue_create_infos(&queue_infos)
        .enabled_extension_names(&extension_ptrs)
        .enabled_features(&features);
    let mut features2 = vk::PhysicalDeviceFeatures2::default();
    if caps.dynamic_rendering || caps.synchronization2 {
        features2 = features2.push_next(&mut features13);
        create_info = create_info.push_next(&mut features2);
    }
    // SAFETY: Queue infos, extension names and features above all describe this
    // physical device (probed in `select_device`) and stay alive for the call.
    let device = wrap("create_device", unsafe {
        instance.create_device(caps.physical_device, &create_info, None)
    })?;
    // SAFETY: The logical device was just created with these queue families.
    let graphics_queue = unsafe { device.get_device_queue(caps.graphics_queue_family, 0) };
    let present_queue = match caps.present_queue_family {
        Some(family) if family != caps.graphics_queue_family => Some(
            // SAFETY: This family was given queue infos above.
            unsafe { device.get_device_queue(family, 0) },
        ),
        _ => None,
    };
    Ok(LogicalDevice {
        device,
        graphics_queue,
        present_queue,
    })
}

#[cfg(test)]
mod tests {
    use super::*;

    fn family(flags: vk::QueueFlags) -> vk::QueueFamilyProperties {
        vk::QueueFamilyProperties {
            queue_flags: flags,
            queue_count: 1,
            timestamp_valid_bits: 0,
            min_image_transfer_granularity: vk::Extent3D::default(),
        }
    }

    #[test]
    fn graphics_family_wins_and_presents_when_it_can() {
        let families = vec![
            family(vk::QueueFlags::TRANSFER),
            family(vk::QueueFlags::GRAPHICS | vk::QueueFlags::COMPUTE),
            family(vk::QueueFlags::GRAPHICS),
        ];
        let (graphics, present, transfer) = queue_family_roles(&families, &[false, true, true]);
        assert_eq!(graphics, Some(1));
        assert_eq!(present, Some(1), "present prefers the graphics family");
        assert_eq!(transfer, Some(0), "dedicated transfer family");
    }

    #[test]
    fn separate_present_family_is_reported() {
        let families = vec![
            family(vk::QueueFlags::GRAPHICS),
            family(vk::QueueFlags::TRANSFER),
        ];
        let (graphics, present, _) = queue_family_roles(&families, &[false, true]);
        assert_eq!(graphics, Some(0));
        assert_eq!(present, Some(1));
    }

    #[test]
    fn no_graphics_family_means_no_selection() {
        let families = vec![family(vk::QueueFlags::TRANSFER)];
        let (graphics, _, _) = queue_family_roles(&families, &[true]);
        assert_eq!(graphics, None);
    }

    #[test]
    fn device_type_ranking_prefers_discrete_then_integrated() {
        assert!(
            device_type_score(vk::PhysicalDeviceType::DISCRETE_GPU)
                > device_type_score(vk::PhysicalDeviceType::INTEGRATED_GPU)
        );
        assert!(
            device_type_score(vk::PhysicalDeviceType::INTEGRATED_GPU)
                > device_type_score(vk::PhysicalDeviceType::VIRTUAL_GPU)
        );
        assert!(
            device_type_score(vk::PhysicalDeviceType::VIRTUAL_GPU)
                > device_type_score(vk::PhysicalDeviceType::OTHER)
        );
    }

    #[test]
    fn fixed_strings_truncate_at_nul() {
        assert_eq!(fixed_cstr(&[65, 66, 0, 67]), "AB");
        assert_eq!(fixed_cstr(&[]), "");
    }
}
