//! Cinnabar's native Vulkan rendering backend, built directly on `ash`.
//!
//! This crate owns the GPU: instance and device creation, queue selection, the
//! memory suballocator, shader translation (WGSL and validated `naga` modules to
//! SPIR-V under a per-vendor profile), pipeline creation through a persistent
//! `VkPipelineCache`, frame synchronization, and window surfaces/swapchains.
//! It consumes engine-free CPU render data (see `docs/architecture/vulkan-plan.md`)
//! and never depends on Bevy, wgpu or `render-scene`, so the boundary between the
//! client and the GPU stays one-directional.
//!
//! Status: foundation (Phase 3). Device/queue selection, memory management,
//! pipeline creation, frames and swapchain creation are implemented and the
//! offscreen triangle test renders a real frame where a Vulkan device exists.
//! Terrain, actors, UI and the remaining systems port in later phases behind the
//! same ownership rules; see `docs/architecture/vulkan-plan.md` for the order.

pub mod device;
pub mod error;
pub mod frame;
pub mod memory;
pub mod pipeline;
pub mod shader;
pub mod swapchain;
pub mod vendor;

mod renderer;

pub use device::DeviceCaps;
pub use error::{Error, Result};
pub use frame::{FrameSet, FrameSlot};
pub use memory::{Allocation, Allocator, AllocatorStats, FreeList};
pub use pipeline::GraphicsPipelineDesc;
pub use renderer::{Buffer, MemoryClass, Renderer, RendererConfig, Texture};
pub use swapchain::{PresentPreference, SurfaceHandles, Swapchain};
pub use vendor::{GpuVendor, VendorProfile};
