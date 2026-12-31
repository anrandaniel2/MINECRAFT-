//! Window surfaces and the swapchain.
//!
//! Surfaces are created from `raw-window-handle` values (what winit hands out), so
//! the backend stays windowing-library agnostic: the app passes its display and
//! window handles in, and keeps the window alive for as long as the renderer does.
//! Win32, Xlib, Wayland and Android are supported; other platforms report
//! [`Error::UnsupportedSurfacePlatform`] instead of guessing.

use crate::error::{Error, Result, wrap};
use ash::{Entry, Instance, vk};
use raw_window_handle::{DisplayHandle, WindowHandle};

/// The display/window pair a surface is created from.
///
/// `WindowHandle::borrow_raw`/`DisplayHandle::borrow_raw` produce the `'static`
/// handles this struct holds; the caller guarantees the underlying window and
/// display outlive the renderer built from them, exactly as with wgpu surfaces.
pub struct SurfaceHandles {
    /// The display connection for the window.
    pub display: DisplayHandle<'static>,
    /// The window to present on.
    pub window: WindowHandle<'static>,
}

/// The `VK_KHR_*_surface` extension the instance needs for this window, or an
/// unsupported-platform error when the backend cannot create such a surface.
pub fn surface_instance_extension(window: &WindowHandle<'_>) -> Result<&'static str> {
    use raw_window_handle::RawWindowHandle;
    match window.as_raw() {
        #[cfg(windows)]
        RawWindowHandle::Win32(_) => Ok("VK_KHR_win32_surface"),
        #[cfg(all(
            unix,
            not(any(target_os = "macos", target_os = "ios", target_os = "android"))
        ))]
        RawWindowHandle::Xlib(_) => Ok("VK_KHR_xlib_surface"),
        #[cfg(all(
            unix,
            not(any(target_os = "macos", target_os = "ios", target_os = "android"))
        ))]
        RawWindowHandle::Wayland(_) => Ok("VK_KHR_wayland_surface"),
        #[cfg(target_os = "android")]
        RawWindowHandle::AndroidNdk(_) => Ok("VK_KHR_android_surface"),
        _ => Err(Error::UnsupportedSurfacePlatform),
    }
}

/// Creates a `VkSurfaceKHR` for the given native handles. The caller keeps the
/// window/display alive and destroys the surface (via the renderer) before they go.
pub fn create_surface(
    entry: &Entry,
    instance: &Instance,
    handles: &SurfaceHandles,
) -> Result<vk::SurfaceKHR> {
    use raw_window_handle::{RawDisplayHandle, RawWindowHandle};
    match handles.window.as_raw() {
        #[cfg(windows)]
        RawWindowHandle::Win32(handle) => {
            let loader = ash::khr::win32_surface::Instance::new(entry, instance);
            let create_info = vk::Win32SurfaceCreateInfoKHR::default()
                .hwnd(handle.hwnd.get() as vk::HWND)
                .hinstance(
                    handle
                        .hinstance
                        .map_or(std::ptr::null_mut(), |h| h.get() as vk::HINSTANCE),
                );
            // SAFETY: The HWND/HINSTANCE come from the caller's live window,
            // whose lifetime the caller guarantees (see `SurfaceHandles`).
            wrap("create_win32_surface", unsafe {
                loader.create_win32_surface(&create_info, None)
            })
        }
        #[cfg(all(
            unix,
            not(any(target_os = "macos", target_os = "ios", target_os = "android"))
        ))]
        RawWindowHandle::Xlib(handle) => {
            let RawDisplayHandle::Xlib(display) = handles.display.as_raw() else {
                return Err(Error::UnsupportedSurfacePlatform);
            };
            let loader = ash::khr::xlib_surface::Instance::new(entry, instance);
            let create_info = vk::XlibSurfaceCreateInfoKHR::default()
                .dpy(display.display.map_or(std::ptr::null_mut(), |d| d.as_ptr()))
                .window(handle.window);
            // SAFETY: The Display/Window pair comes from the caller's live
            // connection, whose lifetime the caller guarantees.
            wrap("create_xlib_surface", unsafe {
                loader.create_xlib_surface(&create_info, None)
            })
        }
        #[cfg(all(
            unix,
            not(any(target_os = "macos", target_os = "ios", target_os = "android"))
        ))]
        RawWindowHandle::Wayland(handle) => {
            let RawDisplayHandle::Wayland(display) = handles.display.as_raw() else {
                return Err(Error::UnsupportedSurfacePlatform);
            };
            let loader = ash::khr::wayland_surface::Instance::new(entry, instance);
            let create_info = vk::WaylandSurfaceCreateInfoKHR::default()
                .display(display.display.as_ptr() as *mut _)
                .surface(handle.surface.as_ptr() as *mut _);
            // SAFETY: The wl_display/wl_surface pair comes from the caller's live
            // connection, whose lifetime the caller guarantees.
            wrap("create_wayland_surface", unsafe {
                loader.create_wayland_surface(&create_info, None)
            })
        }
        #[cfg(target_os = "android")]
        RawWindowHandle::AndroidNdk(handle) => {
            let loader = ash::khr::android_surface::Instance::new(entry, instance);
            let create_info = vk::AndroidSurfaceCreateInfoKHR::default()
                .window(handle.a_native_window.as_ptr() as *mut _);
            // SAFETY: The ANativeWindow comes from the caller's live window,
            // whose lifetime the caller guarantees.
            wrap("create_android_surface", unsafe {
                loader.create_android_surface(&create_info, None)
            })
        }
        _ => Err(Error::UnsupportedSurfacePlatform),
    }
}

/// Which present mode to prefer when the surface offers a choice. FIFO is always
/// available and always the fallback; the app's present-mode policy (see
/// `crates/render/src/present_mode.rs`) maps user preference onto this.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum PresentPreference {
    /// Lowest latency when offered (tearing acceptable).
    Immediate,
    /// Triple-buffer style low latency without tearing.
    Mailbox,
    /// VSync-paced FIFO, the default.
    Fifo,
}

/// An owned swapchain and its image views. Destroyed on drop; the renderer drops
/// it after waiting for idle and before destroying the device.
pub struct Swapchain {
    loader: ash::khr::swapchain::Device,
    device: ash::Device,
    handle: vk::SwapchainKHR,
    /// Colour format of the swapchain images.
    pub format: vk::Format,
    /// Image extent in pixels.
    pub extent: vk::Extent2D,
    /// The swapchain images (owned by the loader handle, not destroyed by us).
    pub images: Vec<vk::Image>,
    /// One 2D view per image.
    pub views: Vec<vk::ImageView>,
}

impl Swapchain {
    /// Creates a swapchain for `surface` on `physical_device`. `desired_extent`
    /// is used only when the surface does not dictate one (e.g. most Wayland
    /// setups report `u32::MAX`).
    #[allow(clippy::too_many_arguments)]
    pub fn create(
        device: &ash::Device,
        instance: &Instance,
        physical_device: vk::PhysicalDevice,
        surface: vk::SurfaceKHR,
        surface_loader: &ash::khr::surface::Instance,
        graphics_family: u32,
        present_family: Option<u32>,
        desired_extent: Option<vk::Extent2D>,
        preference: PresentPreference,
    ) -> Result<Self> {
        let loader = ash::khr::swapchain::Device::new(instance, device);
        // SAFETY: Read-only surface queries on this device/surface pair.
        let capabilities = wrap("get_physical_device_surface_capabilities_khr", unsafe {
            surface_loader.get_physical_device_surface_capabilities(physical_device, surface)
        })?;
        // SAFETY: Read-only surface queries on this device/surface pair.
        let formats = wrap("get_physical_device_surface_formats_khr", unsafe {
            surface_loader.get_physical_device_surface_formats(physical_device, surface)
        })?;
        let format = formats
            .iter()
            .find(|f| {
                f.format == vk::Format::B8G8R8A8_SRGB
                    && f.color_space == vk::ColorSpaceKHR::SRGB_NONLINEAR
            })
            .or_else(|| {
                formats.iter().find(|f| {
                    f.format == vk::Format::R8G8B8A8_SRGB
                        && f.color_space == vk::ColorSpaceKHR::SRGB_NONLINEAR
                })
            })
            .copied()
            .or_else(|| formats.first().copied())
            .ok_or(Error::SurfaceUnsupported)?;
        // SAFETY: Read-only surface queries on this device/surface pair.
        let modes = wrap("get_physical_device_surface_present_modes_khr", unsafe {
            surface_loader.get_physical_device_surface_present_modes(physical_device, surface)
        })?;
        let preferred = match preference {
            PresentPreference::Immediate => vk::PresentModeKHR::IMMEDIATE,
            PresentPreference::Mailbox => vk::PresentModeKHR::MAILBOX,
            PresentPreference::Fifo => vk::PresentModeKHR::FIFO,
        };
        let present_mode = if modes.contains(&preferred) {
            preferred
        } else if modes.contains(&vk::PresentModeKHR::MAILBOX) {
            vk::PresentModeKHR::MAILBOX
        } else {
            // FIFO is guaranteed by the specification even when unlisted.
            vk::PresentModeKHR::FIFO
        };
        let extent = if capabilities.current_extent.width != u32::MAX {
            capabilities.current_extent
        } else {
            let wanted = desired_extent.unwrap_or(capabilities.min_image_extent);
            vk::Extent2D {
                width: wanted.width.clamp(
                    capabilities.min_image_extent.width,
                    capabilities.max_image_extent.width,
                ),
                height: wanted.height.clamp(
                    capabilities.min_image_extent.height,
                    capabilities.max_image_extent.height,
                ),
            }
        };
        let mut image_count = capabilities.min_image_count.saturating_add(1);
        if capabilities.max_image_count > 0 {
            image_count = image_count.min(capabilities.max_image_count);
        }
        let mut usage = vk::ImageUsageFlags::COLOR_ATTACHMENT;
        if capabilities
            .supported_usage_flags
            .contains(vk::ImageUsageFlags::TRANSFER_SRC)
        {
            usage |= vk::ImageUsageFlags::TRANSFER_SRC;
        }
        let pre_transform = if capabilities
            .supported_transforms
            .contains(vk::SurfaceTransformFlagsKHR::IDENTITY)
        {
            vk::SurfaceTransformFlagsKHR::IDENTITY
        } else {
            capabilities.current_transform
        };
        let composite_alpha = [
            vk::CompositeAlphaFlagsKHR::OPAQUE,
            vk::CompositeAlphaFlagsKHR::INHERIT,
            vk::CompositeAlphaFlagsKHR::PRE_MULTIPLIED,
            vk::CompositeAlphaFlagsKHR::POST_MULTIPLIED,
        ]
        .into_iter()
        .find(|alpha| capabilities.supported_composite_alpha.contains(*alpha))
        .unwrap_or(vk::CompositeAlphaFlagsKHR::OPAQUE);
        let (sharing_mode, queue_families) = match present_family {
            Some(present) if present != graphics_family => {
                (vk::SharingMode::CONCURRENT, vec![graphics_family, present])
            }
            _ => (vk::SharingMode::EXCLUSIVE, Vec::new()),
        };
        let create_info = vk::SwapchainCreateInfoKHR::default()
            .surface(surface)
            .min_image_count(image_count)
            .image_format(format.format)
            .image_color_space(format.color_space)
            .image_extent(extent)
            .image_usage(usage)
            .image_sharing_mode(sharing_mode)
            .queue_family_indices(&queue_families)
            .pre_transform(pre_transform)
            .composite_alpha(composite_alpha)
            .present_mode(present_mode)
            .clipped(true)
            .image_array_layers(1);
        // SAFETY: All queries above describe this surface; the create-info
        // pointers stay alive for the call.
        let handle = wrap("create_swapchain_khr", unsafe {
            loader.create_swapchain(&create_info, None)
        })?;
        // SAFETY: The swapchain was just created.
        let images = wrap("get_swapchain_images_khr", unsafe {
            loader.get_swapchain_images(handle)
        })?;
        let mut views = Vec::with_capacity(images.len());
        for &image in &images {
            let view_info = vk::ImageViewCreateInfo::default()
                .image(image)
                .view_type(vk::ImageViewType::TYPE_2D)
                .format(format.format)
                .subresource_range(vk::ImageSubresourceRange {
                    aspect_mask: vk::ImageAspectFlags::COLOR,
                    base_mip_level: 0,
                    level_count: 1,
                    base_array_layer: 0,
                    layer_count: 1,
                });
            // SAFETY: Plain image-view creation on a live device.
            match unsafe { device.create_image_view(&view_info, None) } {
                Ok(view) => views.push(view),
                Err(result) => {
                    for view in views.drain(..) {
                        // SAFETY: Each view was created above and is destroyed once.
                        unsafe { device.destroy_image_view(view, None) };
                    }
                    // SAFETY: The swapchain exists and is destroyed once here.
                    unsafe { loader.destroy_swapchain(handle, None) };
                    return Err(Error::vulkan("create_image_view(swapchain)", result));
                }
            }
        }
        Ok(Self {
            loader,
            device: device.clone(),
            handle,
            format: format.format,
            extent,
            images,
            views,
        })
    }

    /// Acquires the next presentable image into `image_available`.
    /// Returns `(image index, suboptimal)`.
    pub fn acquire_next(
        &self,
        timeout_ns: u64,
        image_available: vk::Semaphore,
    ) -> Result<(u32, bool)> {
        // SAFETY: The swapchain and semaphore belong to the live renderer.
        match unsafe {
            self.loader.acquire_next_image(
                self.handle,
                timeout_ns,
                image_available,
                vk::Fence::null(),
            )
        } {
            Ok(pair) => Ok(pair),
            Err(vk::Result::ERROR_OUT_OF_DATE_KHR) => Err(Error::SwapchainOutOfDate),
            Err(result) => Err(Error::vulkan("acquire_next_image_khr", result)),
        }
    }

    /// Presents `image_index`, waiting on `render_finished` first.
    /// Returns whether the swapchain is suboptimal and should be recreated soon.
    pub fn present(
        &self,
        queue: vk::Queue,
        render_finished: &[vk::Semaphore],
        image_index: u32,
    ) -> Result<bool> {
        let present_info = vk::PresentInfoKHR::default()
            .wait_semaphores(render_finished)
            .swapchains(std::slice::from_ref(&self.handle))
            .image_indices(std::slice::from_ref(&image_index));
        // SAFETY: The queue, swapchain and semaphores belong to the live renderer.
        match unsafe { self.loader.queue_present(queue, &present_info) } {
            Ok(suboptimal) => Ok(suboptimal),
            Err(vk::Result::ERROR_OUT_OF_DATE_KHR) => Err(Error::SwapchainOutOfDate),
            Err(result) => Err(Error::vulkan("queue_present_khr", result)),
        }
    }

    /// Destroys the image views and the swapchain. Safe to call once; dropping
    /// afterwards is a no-op.
    pub fn destroy(&mut self) {
        if self.handle == vk::SwapchainKHR::null() {
            return;
        }
        for view in self.views.drain(..) {
            // SAFETY: Views were created for this swapchain and no frame is using
            // them (the caller waited for idle or the fence).
            unsafe { self.device.destroy_image_view(view, None) };
        }
        // SAFETY: The swapchain handle is live and destroyed exactly once here.
        unsafe { self.loader.destroy_swapchain(self.handle, None) };
        self.handle = vk::SwapchainKHR::null();
    }
}

impl Drop for Swapchain {
    fn drop(&mut self) {
        self.destroy();
    }
}
