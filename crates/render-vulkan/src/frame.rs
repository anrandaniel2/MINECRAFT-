//! Frames in flight: one command pool/buffer, two semaphores and one fence per
//! slot. This is the backend's only recurring synchronization: a slot's fence is
//! waited on when the slot comes around again, which is also the moment its
//! retired uploads become safe to overwrite.
//!
//! Two slots is the default (see `vulkan-plan.md`): a third slot only earns its
//! latency if a target device measures faster with it.

use crate::error::{Error, Result};
use ash::vk;

/// Everything one frame in flight records and signals with.
pub struct FrameSlot {
    /// Command pool owned exclusively by this slot (reset per frame).
    pub command_pool: vk::CommandPool,
    /// The slot's primary command buffer.
    pub command_buffer: vk::CommandBuffer,
    /// Signalled when the swapchain image is available.
    pub image_available: vk::Semaphore,
    /// Signalled when rendering into the acquired image completes.
    pub render_finished: vk::Semaphore,
    /// Signalled when this slot's submitted work completes.
    pub fence: vk::Fence,
}

/// The rotating set of frame slots.
///
/// Dropping the set destroys its resources, so the owning device must outlive it
/// (the renderer guarantees this) and the GPU must be idle (the renderer's drop
/// waits first; an explicit [`FrameSet::destroy`] after waiting does the same
/// earlier).
pub struct FrameSet {
    device: ash::Device,
    slots: Vec<FrameSlot>,
    current: usize,
}

impl FrameSet {
    /// Creates `count` slots on `queue_family`. Fences start signalled so the
    /// first frame never waits.
    pub fn new(device: &ash::Device, queue_family: u32, count: usize) -> Result<Self> {
        let count = count.max(1);
        let mut slots = Vec::with_capacity(count);
        for _ in 0..count {
            let pool_info = vk::CommandPoolCreateInfo {
                flags: vk::CommandPoolCreateFlags::RESET_COMMAND_BUFFER,
                queue_family_index: queue_family,
                ..Default::default()
            };
            // SAFETY: Creating a pool on the device's own graphics family.
            let command_pool = unsafe { device.create_command_pool(&pool_info, None) }
                .map_err(|result| Error::vulkan("create_command_pool", result))?;
            let alloc_info = vk::CommandBufferAllocateInfo {
                command_pool,
                level: vk::CommandBufferLevel::PRIMARY,
                command_buffer_count: 1,
                ..Default::default()
            };
            // SAFETY: One primary buffer from the pool just created.
            let command_buffers = unsafe { device.allocate_command_buffers(&alloc_info) }
                .map_err(|result| Error::vulkan("allocate_command_buffers", result))?;
            // SAFETY: Plain semaphore creation on a live device.
            let image_available =
                unsafe { device.create_semaphore(&vk::SemaphoreCreateInfo::default(), None) }
                    .map_err(|result| Error::vulkan("create_semaphore", result))?;
            // SAFETY: Plain semaphore creation on a live device.
            let render_finished =
                unsafe { device.create_semaphore(&vk::SemaphoreCreateInfo::default(), None) }
                    .map_err(|result| Error::vulkan("create_semaphore", result))?;
            let fence_info = vk::FenceCreateInfo::default().flags(vk::FenceCreateFlags::SIGNALED);
            // SAFETY: Plain fence creation on a live device.
            let fence = unsafe { device.create_fence(&fence_info, None) }
                .map_err(|result| Error::vulkan("create_fence", result))?;
            slots.push(FrameSlot {
                command_pool,
                command_buffer: command_buffers[0],
                image_available,
                render_finished,
                fence,
            });
        }
        Ok(Self {
            device: device.clone(),
            slots,
            current: 0,
        })
    }

    /// Number of slots (frames in flight).
    #[must_use]
    pub fn len(&self) -> usize {
        self.slots.len()
    }

    /// Whether the set is empty (never, by construction).
    #[must_use]
    pub fn is_empty(&self) -> bool {
        self.slots.is_empty()
    }

    /// The slot the next frame records into.
    #[must_use]
    pub fn current(&self) -> &FrameSlot {
        &self.slots[self.current]
    }

    /// Index of the slot the next frame records into.
    #[must_use]
    pub fn current_index(&self) -> usize {
        self.current
    }

    /// Waits for the current slot's fence and resets its fence and command buffer,
    /// ready for recording. This is the moment the slot's previous frame — and the
    /// uploads it retired — is known complete.
    pub fn begin(&mut self, device: &ash::Device) -> Result<()> {
        let slot = self.current();
        // SAFETY: The fence belongs to this slot and was signalled at creation or
        // by the submit that used it two frames ago.
        unsafe { device.wait_for_fences(&[slot.fence], true, u64::MAX) }
            .map_err(|result| Error::vulkan("wait_for_fences", result))?;
        // SAFETY: The fence has just been waited on, so resetting it is valid.
        unsafe { device.reset_fences(&[slot.fence]) }
            .map_err(|result| Error::vulkan("reset_fences", result))?;
        // SAFETY: The pool was created with RESET_COMMAND_BUFFER and the previous
        // submission using this buffer is complete (fence above).
        unsafe {
            device.reset_command_buffer(slot.command_buffer, vk::CommandBufferResetFlags::empty())
        }
        .map_err(|result| Error::vulkan("reset_command_buffer", result))?;
        Ok(())
    }

    /// Advances to the next slot after submitting the current frame.
    pub fn advance(&mut self) {
        self.current = (self.current + 1) % self.slots.len();
    }

    /// Destroys every slot resource. Call after waiting for device idle.
    pub fn destroy(&mut self, device: &ash::Device) {
        self.destroy_slots(device);
    }

    fn destroy_slots(&mut self, device: &ash::Device) {
        while let Some(slot) = self.slots.pop() {
            // SAFETY: The renderer waited for idle; each handle is destroyed once.
            unsafe {
                device.destroy_semaphore(slot.image_available, None);
                device.destroy_semaphore(slot.render_finished, None);
                device.destroy_fence(slot.fence, None);
                device.free_command_buffers(slot.command_pool, &[slot.command_buffer]);
                device.destroy_command_pool(slot.command_pool, None);
            }
        }
    }
}

impl Drop for FrameSet {
    fn drop(&mut self) {
        self.destroy_slots(&self.device.clone());
    }
}
