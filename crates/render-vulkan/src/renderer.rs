//! The owning renderer: logical device, memory allocator, pipeline cache, frame
//! slots, optional swapchain, and the synchronous one-time submission path used
//! for uploads and readbacks.
//!
//! Ownership rules, enforced by construction rather than convention:
//!
//! * The renderer owns the Vulkan device; buffers and textures are plain handles
//!   plus an [`Allocation`](crate::memory::Allocation) and must be handed back to
//!   [`Renderer::destroy_buffer`] / [`Renderer::destroy_texture`] (or left for the
//!   renderer's tracked teardown, which destroys everything still live).
//! * Teardown order is wait-idle → swapchain → pipelines cache → tracked
//!   resources → frame slots → transfers → allocator blocks → device → surface →
//!   instance. [`Renderer`]'s `Drop` performs exactly that sequence.
//! * The transfer path waits on its own fence before returning. That is the
//!   foundation's upload contract; the terrain phase replaces it with a staging
//!   ring retired by frame fences (see `vulkan-plan.md`).

use crate::device::{DeviceCaps, create_instance, create_logical_device, select_device};
use crate::error::{Error, Result, wrap};
use crate::frame::FrameSet;
use crate::memory::{Allocation, Allocator, AllocatorStats};
use crate::pipeline::{self, GraphicsPipelineDesc};
use crate::swapchain::{
    PresentPreference, SurfaceHandles, Swapchain, create_surface, surface_instance_extension,
};
use crate::vendor::VendorProfile;
use ash::{Entry, Instance, vk};
use std::ffi::{CStr, CString};
use std::sync::Mutex;

/// Which memory properties a buffer should prefer. Device-local is the fast path
/// for anything the GPU reads; host-visible is for staging and readback.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum MemoryClass {
    /// `DEVICE_LOCAL` preferred (required when absent is an error only for
    /// host-visible requests; see `create_buffer`).
    DeviceLocal,
    /// `HOST_VISIBLE | HOST_COHERENT` required, `DEVICE_LOCAL` preferred second.
    HostVisible,
}

/// A buffer suballocated from the renderer's memory blocks.
pub struct Buffer {
    /// The Vulkan buffer handle (backend-internal).
    pub(crate) handle: vk::Buffer,
    /// Where the buffer's memory lives.
    pub(crate) allocation: Allocation,
    /// Size in bytes as requested.
    pub size: u64,
}

/// A 2D colour image and its view, suballocated like [`Buffer`].
pub struct Texture {
    /// The Vulkan image handle (backend-internal).
    pub(crate) handle: vk::Image,
    /// A `TYPE_2D` view of the image at its creation format.
    pub(crate) view: vk::ImageView,
    /// Where the image's memory lives.
    pub(crate) allocation: Allocation,
    /// Width in pixels.
    pub width: u32,
    /// Height in pixels.
    pub height: u32,
    /// The format the image (and view) were created with.
    pub format: vk::Format,
}

/// Startup configuration for [`Renderer::new`].
pub struct RendererConfig {
    /// Enable `VK_LAYER_KHRONOS_validation` (must be installed; an error if not).
    pub validation: bool,
    /// Frames in flight (rotation slots). Clamped to at least 1.
    pub frames_in_flight: usize,
    /// Windowed rendering: create a surface and swapchain from these handles.
    pub surface: Option<SurfaceHandles>,
    /// Pipeline-cache blob from a previous run on the same device/driver, if any.
    pub pipeline_cache_data: Option<Vec<u8>>,
    /// Swapchain present-mode preference when windowed.
    pub present_preference: PresentPreference,
    /// Swapchain extent when the surface does not dictate one.
    pub desired_extent: Option<vk::Extent2D>,
}

impl Default for RendererConfig {
    fn default() -> Self {
        Self {
            validation: false,
            frames_in_flight: 2,
            surface: None,
            pipeline_cache_data: None,
            present_preference: PresentPreference::Fifo,
            desired_extent: None,
        }
    }
}

/// Synchronous one-time submissions (upload staging, readback) on their own
/// command pool, fence-signalled per run. Replaced by a staging ring in Phase 4.
struct OneTimeSubmitter {
    device: ash::Device,
    pool: vk::CommandPool,
    command_buffer: vk::CommandBuffer,
    fence: vk::Fence,
}

impl OneTimeSubmitter {
    fn new(device: &ash::Device, queue_family: u32) -> Result<Self> {
        let pool_info = vk::CommandPoolCreateInfo {
            flags: vk::CommandPoolCreateFlags::RESET_COMMAND_BUFFER,
            queue_family_index: queue_family,
            ..Default::default()
        };
        // SAFETY: Creating a pool on the graphics family of a live device.
        let pool = wrap("create_command_pool(transfer)", unsafe {
            device.create_command_pool(&pool_info, None)
        })?;
        let alloc_info = vk::CommandBufferAllocateInfo {
            command_pool: pool,
            level: vk::CommandBufferLevel::PRIMARY,
            command_buffer_count: 1,
            ..Default::default()
        };
        // SAFETY: One primary buffer from the pool just created.
        let command_buffer = wrap("allocate_command_buffers(transfer)", unsafe {
            device.allocate_command_buffers(&alloc_info)
        })?[0];
        let fence_info = vk::FenceCreateInfo::default().flags(vk::FenceCreateFlags::SIGNALED);
        // SAFETY: Plain fence creation; starting signalled lets `run` reset it
        // uniformly before every submission.
        let fence = wrap("create_fence(transfer)", unsafe {
            device.create_fence(&fence_info, None)
        })?;
        Ok(Self {
            device: device.clone(),
            pool,
            command_buffer,
            fence,
        })
    }

    /// Records `record`, submits it on `queue`, and waits for completion.
    fn run(
        &mut self,
        queue: vk::Queue,
        record: impl FnOnce(&ash::Device, vk::CommandBuffer),
    ) -> Result<()> {
        // SAFETY: The pool allows per-buffer reset and the previous run was
        // waited on below, so the buffer is not in flight.
        unsafe {
            self.device
                .reset_command_buffer(self.command_buffer, vk::CommandBufferResetFlags::empty())
        }
        .map_err(|result| Error::vulkan("reset_command_buffer(transfer)", result))?;
        let begin_info = vk::CommandBufferBeginInfo::default()
            .flags(vk::CommandBufferUsageFlags::ONE_TIME_SUBMIT);
        // SAFETY: Recording into an idle, reset buffer.
        unsafe {
            self.device
                .begin_command_buffer(self.command_buffer, &begin_info)
        }
        .map_err(|result| Error::vulkan("begin_command_buffer(transfer)", result))?;
        record(&self.device, self.command_buffer);
        // SAFETY: Recording above was well-formed by construction of the callers.
        unsafe { self.device.end_command_buffer(self.command_buffer) }
            .map_err(|result| Error::vulkan("end_command_buffer(transfer)", result))?;
        // SAFETY: The fence is signalled (initial state, or waited below), so
        // resetting it is valid.
        unsafe { self.device.reset_fences(&[self.fence]) }
            .map_err(|result| Error::vulkan("reset_fences(transfer)", result))?;
        let submit_info = vk::SubmitInfo::default().command_buffers(&[self.command_buffer]);
        // SAFETY: Submitting a finished buffer with our fence on a live queue.
        unsafe { self.device.queue_submit(queue, &[submit_info], self.fence) }
            .map_err(|result| Error::vulkan("queue_submit(transfer)", result))?;
        // SAFETY: Waiting on the fence just submitted with.
        unsafe { self.device.wait_for_fences(&[self.fence], true, u64::MAX) }
            .map_err(|result| Error::vulkan("wait_for_fences(transfer)", result))?;
        Ok(())
    }

    fn destroy(&mut self) {
        if self.pool != vk::CommandPool::null() {
            // SAFETY: The renderer waited for idle; handles are destroyed once.
            unsafe {
                self.device.destroy_fence(self.fence, None);
                self.device
                    .free_command_buffers(self.pool, &[self.command_buffer]);
                self.device.destroy_command_pool(self.pool, None);
            }
            self.pool = vk::CommandPool::null();
        }
    }
}

impl Drop for OneTimeSubmitter {
    fn drop(&mut self) {
        self.destroy();
    }
}

/// Destroys partially assembled state in the right order when startup fails
/// partway. Disarmed once the `Renderer` exists (its own `Drop` takes over).
struct AssemblyCleanup {
    device: Option<ash::Device>,
    surface_loader: Option<ash::khr::surface::Instance>,
    surface: Option<vk::SurfaceKHR>,
    instance: Option<Instance>,
}

impl AssemblyCleanup {
    /// Releases ownership of everything to the finished renderer.
    fn disarm(&mut self) {
        self.device = None;
        self.surface_loader = None;
        self.surface = None;
        self.instance = None;
    }
}

impl Drop for AssemblyCleanup {
    fn drop(&mut self) {
        if let Some(device) = self.device.take() {
            // SAFETY: Startup failed before any submission; destroying in this
            // order (device, surface, instance) is the contract.
            unsafe { device.destroy_device(None) };
        }
        if let (Some(loader), Some(surface)) = (self.surface_loader.take(), self.surface.take()) {
            // SAFETY: The surface was created from this instance above.
            unsafe { loader.destroy_surface(surface, None) };
        }
        if let Some(instance) = self.instance.take() {
            // SAFETY: The instance is destroyed exactly once, here.
            unsafe { instance.destroy_instance(None) };
        }
    }
}

/// The native Vulkan renderer. See the module docs for ownership rules.
pub struct Renderer {
    entry: Entry,
    instance: Instance,
    device: ash::Device,
    graphics_queue: vk::Queue,
    caps: DeviceCaps,
    profile: VendorProfile,
    allocator: Allocator,
    pipeline_cache: vk::PipelineCache,
    compile_lock: Mutex<()>,
    frames: FrameSet,
    transfer: OneTimeSubmitter,
    surface_loader: Option<ash::khr::surface::Instance>,
    surface: Option<vk::SurfaceKHR>,
    swapchain: Option<Swapchain>,
    live_buffers: Vec<vk::Buffer>,
    live_images: Vec<(vk::Image, vk::ImageView)>,
}

impl Renderer {
    /// Creates a renderer from `config`. Headless (no surface) unless
    /// `config.surface` is set, in which case a swapchain is created too.
    pub fn new(config: &RendererConfig) -> Result<Self> {
        // SAFETY: `Entry::load` dlopens the system Vulkan loader; the returned
        // entry keeps the library resident for as long as the renderer lives.
        let entry = unsafe { Entry::load() }.map_err(|_| Error::LoaderUnavailable)?;
        // Instance extensions: surface extensions depend on the window platform.
        let mut owned_extension_names: Vec<CString> = Vec::new();
        let mut extension_refs: Vec<&CStr> = Vec::new();
        if let Some(handles) = &config.surface {
            let platform = surface_instance_extension(&handles.window)?;
            owned_extension_names
                .push(CString::new(platform).expect("a static extension name has no NUL"));
            // SAFETY: A static literal, NUL-terminated.
            extension_refs
                .push(unsafe { CStr::from_bytes_with_nul_unchecked(b"VK_KHR_surface\0") });
        }
        #[cfg(any(target_os = "macos", target_os = "ios"))]
        {
            // SAFETY: A static literal, NUL-terminated.
            extension_refs.push(unsafe {
                CStr::from_bytes_with_nul_unchecked(b"VK_KHR_portability_enumeration\0")
            });
        }
        for name in &owned_extension_names {
            extension_refs.push(name.as_c_str());
        }
        let (instance, _requested_api) =
            create_instance(&entry, &extension_refs, config.validation)?;
        Self::assemble(entry, instance, config)
    }

    fn assemble(entry: Entry, instance: Instance, config: &RendererConfig) -> Result<Self> {
        let mut cleanup = AssemblyCleanup {
            device: None,
            surface_loader: None,
            surface: None,
            instance: Some(instance),
        };
        let instance_ref = cleanup.instance.as_ref().expect("just set");
        // Surface first: device selection must know the presentable queues.
        let (surface_loader, surface) = match &config.surface {
            Some(handles) => {
                let loader = ash::khr::surface::Instance::new(&entry, instance_ref);
                let surface = create_surface(&entry, instance_ref, handles)?;
                cleanup.surface_loader = Some(loader);
                cleanup.surface = Some(surface);
                (cleanup.surface_loader.as_ref(), cleanup.surface)
            }
            None => (None, None),
        };
        let caps = select_device(instance_ref, surface, surface_loader)?;
        let logical = create_logical_device(instance_ref, &caps, surface.is_some())?;
        cleanup.device = Some(logical.device.clone());
        let device = logical.device;
        let profile = VendorProfile::for_device(
            caps.vendor_id,
            &caps.driver_name,
            &caps.device_name,
            caps.api_version,
        );
        let allocator = Allocator::new(device.clone(), &caps.memory_types);
        let cache_info = match &config.pipeline_cache_data {
            Some(data) => vk::PipelineCacheCreateInfo::default().initial_data(data),
            None => vk::PipelineCacheCreateInfo::default(),
        };
        // SAFETY: Plain pipeline-cache creation on the new logical device.
        let pipeline_cache = wrap("create_pipeline_cache", unsafe {
            device.create_pipeline_cache(&cache_info, None)
        })?;
        let frames = FrameSet::new(&device, caps.graphics_queue_family, config.frames_in_flight)?;
        let transfer = OneTimeSubmitter::new(&device, caps.graphics_queue_family)?;
        let swapchain = match (surface, surface_loader) {
            (Some(surface), Some(loader)) => Some(Swapchain::create(
                &device,
                instance_ref,
                caps.physical_device,
                surface,
                loader,
                caps.graphics_queue_family,
                caps.present_queue_family,
                config.desired_extent,
                config.present_preference,
            )?),
            _ => None,
        };
        // Ownership of the instance, surface loader and surface moves into the
        // renderer; the guard keeps only its (now disarmed) device copy, which
        // `Drop` on the finished renderer supersedes through its own field.
        let instance = cleanup.instance.take().expect("instance owned by cleanup");
        let surface_loader = cleanup.surface_loader.take();
        let surface = cleanup.surface.take();
        cleanup.disarm();
        Ok(Self {
            entry,
            instance,
            device,
            graphics_queue: logical.graphics_queue,
            caps,
            profile,
            allocator,
            pipeline_cache,
            compile_lock: Mutex::new(()),
            frames,
            transfer,
            surface_loader,
            surface,
            swapchain,
            live_buffers: Vec::new(),
            live_images: Vec::new(),
        })
    }

    /// The chosen device's capabilities.
    #[must_use]
    pub fn caps(&self) -> &DeviceCaps {
        &self.caps
    }

    /// The vendor profile derived for the chosen device.
    #[must_use]
    pub fn profile(&self) -> &VendorProfile {
        &self.profile
    }

    /// The logical device. Backend-internal consumers (later phases) record
    /// commands with it between `begin_frame` and `submit_frame`.
    #[must_use]
    pub fn device(&self) -> &ash::Device {
        &self.device
    }

    /// The swapchain, when windowed.
    #[must_use]
    pub fn swapchain(&self) -> Option<&Swapchain> {
        self.swapchain.as_ref()
    }

    /// Frames in flight (rotation slots).
    #[must_use]
    pub fn frames_in_flight(&self) -> usize {
        self.frames.len()
    }

    /// Allocator use snapshot, for budget/benchmark reporting.
    #[must_use]
    pub fn allocator_stats(&self) -> AllocatorStats {
        self.allocator.stats()
    }

    /// Waits until all submitted GPU work is complete.
    pub fn wait_idle(&self) -> Result<()> {
        // SAFETY: Waiting on an idle-capable live device.
        wrap("device_wait_idle", unsafe {
            self.device.device_wait_idle()
        })
    }

    /// Creates one suballocated buffer.
    pub fn create_buffer(
        &mut self,
        size: u64,
        usage: vk::BufferUsageFlags,
        class: MemoryClass,
    ) -> Result<Buffer> {
        let create_info = vk::BufferCreateInfo {
            size,
            usage,
            sharing_mode: vk::SharingMode::EXCLUSIVE,
            ..Default::default()
        };
        // SAFETY: Plain buffer creation on a live device.
        let handle = wrap("create_buffer", unsafe {
            self.device.create_buffer(&create_info, None)
        })?;
        // SAFETY: The buffer was just created.
        let requirements = unsafe { self.device.get_buffer_memory_requirements(handle) };
        let (required, preferred) = match class {
            MemoryClass::DeviceLocal => (
                vk::MemoryPropertyFlags::empty(),
                vk::MemoryPropertyFlags::DEVICE_LOCAL,
            ),
            MemoryClass::HostVisible => (
                vk::MemoryPropertyFlags::HOST_VISIBLE | vk::MemoryPropertyFlags::HOST_COHERENT,
                vk::MemoryPropertyFlags::DEVICE_LOCAL,
            ),
        };
        let allocation = match self.allocator.allocate(
            requirements.size,
            requirements.alignment.max(1),
            requirements.memory_type_bits,
            required,
            preferred,
        ) {
            Ok(allocation) => allocation,
            Err(error) => {
                // SAFETY: The buffer exists, is unbound, and is destroyed once.
                unsafe { self.device.destroy_buffer(handle, None) };
                return Err(error);
            }
        };
        let (memory, offset) = self
            .allocator
            .bind_target(allocation)
            .expect("fresh allocation binds");
        // SAFETY: Binding our own allocation at its sub-offset; requirements
        // (size/alignment/type bits) came from this buffer.
        if let Err(result) = unsafe { self.device.bind_buffer_memory(handle, memory, offset) } {
            self.allocator.free(allocation);
            // SAFETY: The buffer is unbound and destroyed exactly once here.
            unsafe { self.device.destroy_buffer(handle, None) };
            return Err(Error::vulkan("bind_buffer_memory", result));
        }
        self.live_buffers.push(handle);
        Ok(Buffer {
            handle,
            allocation,
            size,
        })
    }

    /// Destroys a buffer and returns its range to the allocator. The caller must
    /// have waited for the frame fence that retired its last use.
    pub fn destroy_buffer(&mut self, buffer: Buffer) {
        // SAFETY: The buffer belongs to this renderer and is destroyed once.
        unsafe { self.device.destroy_buffer(buffer.handle, None) };
        self.allocator.free(buffer.allocation);
        self.live_buffers.retain(|&handle| handle != buffer.handle);
    }

    /// Creates one suballocated 2D image with a view. Layout starts `UNDEFINED`;
    /// the first render-pass attachment use or an explicit barrier transitions it.
    pub fn create_texture(
        &mut self,
        width: u32,
        height: u32,
        format: vk::Format,
        usage: vk::ImageUsageFlags,
        samples: vk::SampleCountFlags,
    ) -> Result<Texture> {
        let create_info = vk::ImageCreateInfo {
            image_type: vk::ImageType::TYPE_2D,
            format,
            extent: vk::Extent3D {
                width,
                height,
                depth: 1,
            },
            mip_levels: 1,
            array_layers: 1,
            samples,
            tiling: vk::ImageTiling::OPTIMAL,
            usage,
            sharing_mode: vk::SharingMode::EXCLUSIVE,
            initial_layout: vk::ImageLayout::UNDEFINED,
            ..Default::default()
        };
        // SAFETY: Plain image creation on a live device.
        let handle = wrap("create_image", unsafe {
            self.device.create_image(&create_info, None)
        })?;
        // SAFETY: The image was just created.
        let requirements = unsafe { self.device.get_image_memory_requirements(handle) };
        let allocation = match self.allocator.allocate(
            requirements.size,
            requirements.alignment.max(1),
            requirements.memory_type_bits,
            vk::MemoryPropertyFlags::empty(),
            vk::MemoryPropertyFlags::DEVICE_LOCAL,
        ) {
            Ok(allocation) => allocation,
            Err(error) => {
                // SAFETY: The image is unbound and destroyed exactly once here.
                unsafe { self.device.destroy_image(handle, None) };
                return Err(error);
            }
        };
        let (memory, offset) = self
            .allocator
            .bind_target(allocation)
            .expect("fresh allocation binds");
        // SAFETY: Binding our own allocation; requirements came from this image.
        if let Err(result) = unsafe { self.device.bind_image_memory(handle, memory, offset) } {
            self.allocator.free(allocation);
            // SAFETY: The image is unbound and destroyed exactly once here.
            unsafe { self.device.destroy_image(handle, None) };
            return Err(Error::vulkan("bind_image_memory", result));
        }
        let view_info = vk::ImageViewCreateInfo::default()
            .image(handle)
            .view_type(vk::ImageViewType::TYPE_2D)
            .format(format)
            .subresource_range(vk::ImageSubresourceRange {
                aspect_mask: vk::ImageAspectFlags::COLOR,
                base_mip_level: 0,
                level_count: 1,
                base_array_layer: 0,
                layer_count: 1,
            });
        // SAFETY: Plain view creation on a live device.
        let view = match unsafe { self.device.create_image_view(&view_info, None) } {
            Ok(view) => view,
            Err(result) => {
                self.allocator.free(allocation);
                // SAFETY: The image is bound but unused; destroyed exactly once.
                unsafe { self.device.destroy_image(handle, None) };
                return Err(Error::vulkan("create_image_view", result));
            }
        };
        self.live_images.push((handle, view));
        Ok(Texture {
            handle,
            view,
            allocation,
            width,
            height,
            format,
        })
    }

    /// Destroys a texture and returns its range to the allocator. Same fence
    /// requirement as [`Renderer::destroy_buffer`].
    pub fn destroy_texture(&mut self, texture: Texture) {
        // SAFETY: The view and image belong to this renderer, destroyed once.
        unsafe {
            self.device.destroy_image_view(texture.view, None);
            self.device.destroy_image(texture.handle, None);
        }
        self.allocator.free(texture.allocation);
        self.live_images
            .retain(|&(image, _)| image != texture.handle);
    }

    /// Maps `buffer` at `offset` and copies `data` in. The buffer must be
    /// host-visible (staging/readback classes).
    fn write_mapped(&mut self, buffer: &Buffer, offset: u64, data: &[u8]) -> Result<()> {
        let (memory, base) = self
            .allocator
            .bind_target(buffer.allocation)
            .expect("live buffer binds");
        // SAFETY: The allocation is host-visible; mapping our own sub-range.
        let ptr = wrap("map_memory", unsafe {
            self.device.map_memory(
                memory,
                base + offset,
                data.len() as u64,
                vk::MemoryMapFlags::empty(),
            )
        })?;
        // SAFETY: `ptr` covers `data.len()` bytes of our host-visible allocation
        // at `offset`, and nothing else accesses the range concurrently.
        unsafe {
            std::ptr::copy_nonoverlapping(data.as_ptr(), ptr.cast::<u8>(), data.len());
        }
        // SAFETY: The mapping came from the matching `map_memory` above.
        unsafe { self.device.unmap_memory(memory) };
        Ok(())
    }

    /// Uploads `data` into `buffer` at `offset`, staging through a host-visible
    /// buffer and one synchronous copy when the destination is device-local.
    pub fn upload_buffer(&mut self, buffer: &Buffer, offset: u64, data: &[u8]) -> Result<()> {
        if self.allocator.is_host_visible(buffer.allocation) {
            return self.write_mapped(buffer, offset, data);
        }
        let staging = self.create_buffer(
            data.len() as u64,
            vk::BufferUsageFlags::TRANSFER_SRC,
            MemoryClass::HostVisible,
        )?;
        let staged = self.write_mapped(&staging, 0, data);
        let copied = staged.and_then(|()| {
            let queue = self.graphics_queue;
            let src = staging.handle;
            let dst = buffer.handle;
            self.transfer.run(queue, |device, cmd| {
                let region = vk::BufferCopy {
                    src_offset: 0,
                    dst_offset: offset,
                    size: data.len() as u64,
                };
                // SAFETY: Both buffers are live, sized for the copy, and the
                // staging contents were written before submission.
                unsafe { device.cmd_copy_buffer(cmd, src, dst, &[region]) };
            })
        });
        self.destroy_buffer(staging);
        copied
    }

    /// Reads back an `R8G8B8A8` texture as packed RGBA8. The texture must be in
    /// `TRANSFER_SRC_OPTIMAL` (e.g. the render pass final layout) when called.
    pub fn read_texture_rgba(&mut self, texture: &Texture) -> Result<Vec<u8>> {
        let bytes = u64::from(texture.width) * u64::from(texture.height) * 4;
        let staging = self.create_buffer(
            bytes,
            vk::BufferUsageFlags::TRANSFER_DST,
            MemoryClass::HostVisible,
        )?;
        let queue = self.graphics_queue;
        let src = texture.handle;
        let dst = staging.handle;
        let copied = self.transfer.run(queue, |device, cmd| {
            let region = vk::BufferImageCopy {
                buffer_offset: 0,
                buffer_row_length: 0,
                buffer_image_height: 0,
                image_subresource: vk::ImageSubresourceLayers {
                    aspect_mask: vk::ImageAspectFlags::COLOR,
                    mip_level: 0,
                    base_array_layer: 0,
                    layer_count: 1,
                },
                image_offset: vk::Offset3D { x: 0, y: 0, z: 0 },
                image_extent: vk::Extent3D {
                    width: texture.width,
                    height: texture.height,
                    depth: 1,
                },
            };
            // SAFETY: The image is documented to be in TRANSFER_SRC_OPTIMAL and
            // the staging buffer is sized for the copy.
            unsafe {
                device.cmd_copy_image_to_buffer(
                    cmd,
                    src,
                    vk::ImageLayout::TRANSFER_SRC_OPTIMAL,
                    dst,
                    &[region],
                )
            };
        });
        let result = copied.and_then(|()| {
            let (memory, base) = self
                .allocator
                .bind_target(staging.allocation)
                .expect("live staging buffer binds");
            // SAFETY: Reading back our own completed staging copy.
            let ptr = wrap("map_memory(readback)", unsafe {
                self.device
                    .map_memory(memory, base, bytes, vk::MemoryMapFlags::empty())
            })?;
            // SAFETY: `ptr` covers exactly `bytes` of the staging allocation.
            let data =
                unsafe { std::slice::from_raw_parts(ptr.cast::<u8>(), bytes as usize) }.to_vec();
            // SAFETY: The mapping came from the matching `map_memory` above.
            unsafe { self.device.unmap_memory(memory) };
            Ok(data)
        });
        self.destroy_buffer(staging);
        result
    }

    /// Begins recording the current frame slot's command buffer: waits its fence,
    /// resets it, and begins. Record with [`Renderer::device`] between here and
    /// [`Renderer::submit_frame`].
    pub fn begin_frame(&mut self) -> Result<vk::CommandBuffer> {
        self.frames.begin(&self.device)?;
        let command_buffer = self.frames.current().command_buffer;
        // SAFETY: The slot waited and reset its buffer; recording starts fresh.
        wrap("begin_command_buffer", unsafe {
            self.device
                .begin_command_buffer(command_buffer, &vk::CommandBufferBeginInfo::default())
        })?;
        Ok(command_buffer)
    }

    /// Ends and submits the current slot's command buffer, signalling its fence,
    /// then advances the rotation. No semaphores: headless/offscreen submission.
    /// Windowed presentation adds swapchain acquire/present around this in the
    /// integration phase.
    pub fn submit_frame(&mut self) -> Result<()> {
        let slot = self.frames.current();
        // SAFETY: The buffer was begun and recorded by the caller.
        wrap("end_command_buffer", unsafe {
            self.device.end_command_buffer(slot.command_buffer)
        })?;
        let submit_info = vk::SubmitInfo::default().command_buffers(&[slot.command_buffer]);
        // SAFETY: Submitting a finished buffer with the slot's fence.
        wrap("queue_submit", unsafe {
            self.device
                .queue_submit(self.graphics_queue, &[submit_info], slot.fence)
        })?;
        self.frames.advance();
        Ok(())
    }

    /// Creates a pipeline layout (see `pipeline::create_pipeline_layout`).
    pub fn create_pipeline_layout(
        &self,
        set_layouts: &[vk::DescriptorSetLayout],
    ) -> Result<vk::PipelineLayout> {
        pipeline::create_pipeline_layout(&self.device, set_layouts)
    }

    /// Creates a one-colour render pass (see `pipeline::create_color_render_pass`).
    pub fn create_color_render_pass(
        &self,
        format: vk::Format,
        samples: vk::SampleCountFlags,
        final_layout: vk::ImageLayout,
    ) -> Result<vk::RenderPass> {
        pipeline::create_color_render_pass(&self.device, format, samples, final_layout)
    }

    /// Creates a graphics pipeline, serializing creation when the vendor profile
    /// requires it (drives that compile one pipeline per device at a time).
    pub fn create_graphics_pipeline(
        &mut self,
        desc: &GraphicsPipelineDesc<'_>,
    ) -> Result<vk::Pipeline> {
        let _serialization = self.profile.serialize_pipeline_creation.then(|| {
            self.compile_lock
                .lock()
                .unwrap_or_else(|poison| poison.into_inner())
        });
        pipeline::create_graphics_pipeline(&self.device, self.pipeline_cache, desc)
    }

    /// Creates a framebuffer (see `pipeline::create_framebuffer`).
    pub fn create_framebuffer(
        &self,
        render_pass: vk::RenderPass,
        view: vk::ImageView,
        width: u32,
        height: u32,
    ) -> Result<vk::Framebuffer> {
        pipeline::create_framebuffer(&self.device, render_pass, view, width, height)
    }

    /// Destroys a pipeline created by this renderer (callers own the lifetime).
    pub fn destroy_pipeline(&self, pipeline: vk::Pipeline) {
        // SAFETY: The pipeline was created by this renderer and is retired.
        unsafe { self.device.destroy_pipeline(pipeline, None) };
    }

    /// Destroys a pipeline layout created by this renderer.
    pub fn destroy_pipeline_layout(&self, layout: vk::PipelineLayout) {
        // SAFETY: The layout was created by this renderer and is retired.
        unsafe { self.device.destroy_pipeline_layout(layout, None) };
    }

    /// Destroys a render pass created by this renderer.
    pub fn destroy_render_pass(&self, render_pass: vk::RenderPass) {
        // SAFETY: The render pass was created by this renderer and is retired.
        unsafe { self.device.destroy_render_pass(render_pass, None) };
    }

    /// Destroys a framebuffer created by this renderer.
    pub fn destroy_framebuffer(&self, framebuffer: vk::Framebuffer) {
        // SAFETY: The framebuffer was created by this renderer and is retired.
        unsafe { self.device.destroy_framebuffer(framebuffer, None) };
    }

    /// Serializes the persistent pipeline cache for the next run.
    pub fn pipeline_cache_data(&self) -> Result<Vec<u8>> {
        // SAFETY: Plain cache-data query on a live device.
        wrap("get_pipeline_cache_data", unsafe {
            self.device.get_pipeline_cache_data(self.pipeline_cache)
        })
    }
}

impl Drop for Renderer {
    fn drop(&mut self) {
        // SAFETY: Waiting for idle is always safe on a live device; the result
        // only matters during active use, and teardown proceeds regardless.
        let _ = unsafe { self.device.device_wait_idle() };
        if let Some(mut swapchain) = self.swapchain.take() {
            swapchain.destroy();
        }
        // SAFETY: The cache was created by `new` and is destroyed exactly once,
        // after idle, before the device.
        unsafe {
            self.device
                .destroy_pipeline_cache(self.pipeline_cache, None)
        };
        for (image, view) in self.live_images.drain(..) {
            // SAFETY: Tracked images/views belong to this renderer.
            unsafe {
                self.device.destroy_image_view(view, None);
                self.device.destroy_image(image, None);
            }
        }
        for buffer in self.live_buffers.drain(..) {
            // SAFETY: Tracked buffers belong to this renderer.
            unsafe { self.device.destroy_buffer(buffer, None) };
        }
        self.frames.destroy(&self.device);
        self.transfer.destroy();
        self.allocator.destroy();
        // SAFETY: Every object above was destroyed after idle; device, surface
        // and instance now go away in dependency order.
        unsafe {
            self.device.destroy_device(None);
            if let (Some(loader), Some(surface)) = (self.surface_loader.take(), self.surface.take())
            {
                loader.destroy_surface(surface, None);
            }
            self.instance.destroy_instance(None);
        }
    }
}

#[cfg(test)]
mod tests;
