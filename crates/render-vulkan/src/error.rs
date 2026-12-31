//! Errors returned by the Vulkan backend. Driver failures keep the operation that
//! produced them; nothing in this crate swallows a `VkResult` silently.

use ash::vk;
use std::fmt;

/// Result alias for backend operations.
pub type Result<T> = std::result::Result<T, Error>;

/// A backend failure with enough context to diagnose a driver problem.
#[derive(Debug)]
pub enum Error {
    /// A Vulkan call returned a failure code.
    Vulkan {
        /// The call that failed, e.g. `create_device`.
        op: &'static str,
        /// The code the driver returned.
        result: vk::Result,
    },
    /// The system Vulkan loader library could not be loaded.
    LoaderUnavailable,
    /// No physical device was enumerated.
    NoPhysicalDevice,
    /// No enumerated device has a graphics queue (or a present queue when windowed).
    NoSuitableDevice,
    /// The validation layer was requested but is not installed.
    ValidationLayerMissing,
    /// A windowed renderer needs `VK_KHR_surface` support the instance lacks.
    SurfaceUnsupported,
    /// The window handle names a platform this backend cannot create a surface for.
    UnsupportedSurfacePlatform,
    /// The swapchain creation reported `VK_ERROR_OUT_OF_DATE_KHR`.
    SwapchainOutOfDate,
    /// No memory type satisfies an allocation's type bits and property flags.
    MemoryTypeNotFound,
    /// A zero-sized allocation was requested.
    ZeroAllocation,
    /// An allocation id did not refer to a live block range.
    InvalidAllocation,
    /// Shader translation to SPIR-V failed, with the translator's message.
    Shader(String),
}

impl Error {
    /// Wraps a failed Vulkan call.
    pub fn vulkan(op: &'static str, result: vk::Result) -> Self {
        Self::Vulkan { op, result }
    }
}

/// Converts an `ash` call result into a backend result tagged with the operation.
pub(crate) fn wrap<T>(op: &'static str, result: std::result::Result<T, vk::Result>) -> Result<T> {
    result.map_err(|code| Error::vulkan(op, code))
}

impl fmt::Display for Error {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        match self {
            Self::Vulkan { op, result } => write!(f, "Vulkan {op} failed: {result:?}"),
            Self::LoaderUnavailable => write!(f, "could not load the Vulkan loader library"),
            Self::NoPhysicalDevice => write!(f, "no Vulkan physical devices enumerated"),
            Self::NoSuitableDevice => {
                write!(f, "no Vulkan device with a required queue family")
            }
            Self::ValidationLayerMissing => {
                write!(f, "VK_LAYER_KHRONOS_validation is not installed")
            }
            Self::SurfaceUnsupported => write!(f, "VK_KHR_surface is unavailable"),
            Self::UnsupportedSurfacePlatform => {
                write!(f, "no surface creation for this window platform")
            }
            Self::SwapchainOutOfDate => write!(f, "swapchain is out of date"),
            Self::MemoryTypeNotFound => write!(f, "no suitable Vulkan memory type"),
            Self::ZeroAllocation => write!(f, "zero-sized GPU allocation requested"),
            Self::InvalidAllocation => write!(f, "allocation does not refer to a live range"),
            Self::Shader(message) => write!(f, "shader compilation failed: {message}"),
        }
    }
}

impl std::error::Error for Error {}
