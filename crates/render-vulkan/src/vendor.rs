//! GPU vendor classification and the driver quirks that follow from it.
//!
//! The facts encoded here were learned the hard way by the wgpu backend and are
//! recorded in `crates/render/src/chunk/gpu/types.rs`,
//! `crates/render/src/chunk/gpu_cull/mod.rs` and the workspace `Cargo.toml` patch
//! notes. Centralizing them in the backend keeps draw code free of vendor branches:
//! a `VendorProfile` is computed once per physical device.

/// The GPU vendor behind a physical device, from its Vulkan vendor id.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum GpuVendor {
    /// Qualcomm Adreno (`0x5143`).
    Qualcomm,
    /// ARM Mali (`0x13B5`).
    Arm,
    /// Imagination PowerVR (`0x1010`).
    Imagination,
    /// Intel (`0x8086`).
    Intel,
    /// NVIDIA (`0x10DE`).
    Nvidia,
    /// AMD (`0x1002`).
    Amd,
    /// Apple silicon (`0x106B`, also recognised through driver/name below).
    Apple,
    /// Anything else, including software adapters.
    Unknown,
}

impl GpuVendor {
    /// Classifies a Vulkan vendor id.
    #[must_use]
    pub const fn from_vendor_id(vendor_id: u32) -> Self {
        match vendor_id {
            0x5143 => Self::Qualcomm,
            0x13B5 => Self::Arm,
            0x1010 => Self::Imagination,
            0x8086 => Self::Intel,
            0x10DE => Self::Nvidia,
            0x1002 => Self::Amd,
            0x106B => Self::Apple,
            _ => Self::Unknown,
        }
    }
}

/// The proprietary Adreno Vulkan driver whose indirect terrain draws come back empty
/// on tested hardware (see `direct_draws_required` in the wgpu backend).
const PROPRIETARY_ADRENO_DRIVER: &str = "Qualcomm Technologies Inc. Adreno Vulkan Driver";

/// Driver behavior that changes backend decisions for one physical device.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct VendorProfile {
    /// The classified vendor.
    pub vendor: GpuVendor,
    /// SPIR-V `(major, minor)` to generate for this device.
    pub spirv_version: (u8, u8),
    /// Whether generated SPIR-V may label varyings. Proprietary Adreno vertex
    /// shaders must not, per the existing SPIR-V safety tests.
    pub label_varyings: bool,
    /// Whether pipeline creation must be serialized: Mali, affected PowerVR and
    /// proprietary Adreno drivers compile one shader or pipeline per device at a
    /// time, so parallel compilation faults or stalls there.
    pub serialize_pipeline_creation: bool,
    /// Whether terrain must stay on CPU culling: Mali and PowerVR drivers fault in
    /// the GPU terrain-cull compute path.
    pub terrain_cpu_culling_required: bool,
    /// Whether terrain must use direct draws: the proprietary Adreno Vulkan driver
    /// returns empty indirect draws. (When the driver name is unknown the safe
    /// choice is taken, since direct draws are correct on every driver.)
    pub terrain_direct_draws_required: bool,
}

impl VendorProfile {
    /// Derives the profile for a physical device from its properties.
    ///
    /// `driver_name` comes from `VK_KHR_driver_properties` when the device offers
    /// it; an empty name means "unknown", which the Adreno rule above treats
    /// conservatively.
    #[must_use]
    pub fn for_device(
        vendor_id: u32,
        driver_name: &str,
        device_name: &str,
        api_version: u32,
    ) -> Self {
        let vendor = if render_api::apple_gpu_identity(vendor_id, driver_name, device_name) {
            GpuVendor::Apple
        } else {
            GpuVendor::from_vendor_id(vendor_id)
        };
        let generic_spirv = if api_version >= vk_api(1, 3) {
            (1, 6)
        } else if api_version >= vk_api(1, 1) {
            (1, 3)
        } else {
            (1, 0)
        };
        match vendor {
            GpuVendor::Qualcomm => Self {
                vendor,
                // Adreno tops out at SPIR-V 1.3 in the incumbent backend matrix.
                spirv_version: generic_spirv.min((1, 3)),
                label_varyings: false,
                serialize_pipeline_creation: true,
                terrain_cpu_culling_required: false,
                terrain_direct_draws_required: driver_name == PROPRIETARY_ADRENO_DRIVER
                    || driver_name.is_empty(),
            },
            GpuVendor::Arm => Self {
                vendor,
                spirv_version: (1, 3),
                label_varyings: true,
                serialize_pipeline_creation: true,
                terrain_cpu_culling_required: true,
                terrain_direct_draws_required: false,
            },
            GpuVendor::Imagination => Self {
                vendor,
                spirv_version: (1, 3),
                label_varyings: true,
                serialize_pipeline_creation: true,
                terrain_cpu_culling_required: true,
                terrain_direct_draws_required: false,
            },
            _ => Self {
                vendor,
                spirv_version: generic_spirv,
                label_varyings: true,
                serialize_pipeline_creation: false,
                terrain_cpu_culling_required: false,
                terrain_direct_draws_required: false,
            },
        }
    }
}

/// Packs a Vulkan API version the way `vk::make_api_version` does.
const fn vk_api(major: u32, minor: u32) -> u32 {
    (major << 22) | (minor << 12)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn vendor_ids_classify() {
        for (id, expected) in [
            (0x5143, GpuVendor::Qualcomm),
            (0x13B5, GpuVendor::Arm),
            (0x1010, GpuVendor::Imagination),
            (0x8086, GpuVendor::Intel),
            (0x10DE, GpuVendor::Nvidia),
            (0x1002, GpuVendor::Amd),
            (0x106B, GpuVendor::Apple),
            (0x1234, GpuVendor::Unknown),
        ] {
            assert_eq!(GpuVendor::from_vendor_id(id), expected, "{id:#x}");
        }
    }

    #[test]
    fn mali_and_powervr_keep_cpu_culling_and_serial_compiles() {
        for id in [0x13B5, 0x1010] {
            let profile = VendorProfile::for_device(id, "driver", "GPU", vk_api(1, 3));
            assert!(profile.terrain_cpu_culling_required, "{id:#x}");
            assert!(profile.serialize_pipeline_creation, "{id:#x}");
            assert_eq!(profile.spirv_version, (1, 3), "{id:#x}");
        }
    }

    #[test]
    fn proprietary_adreno_forces_direct_draws_others_do_not() {
        let proprietary =
            VendorProfile::for_device(0x5143, PROPRIETARY_ADRENO_DRIVER, "Adreno", vk_api(1, 3));
        assert!(proprietary.terrain_direct_draws_required);
        assert!(!proprietary.label_varyings);
        assert!(proprietary.serialize_pipeline_creation);

        let turnip = VendorProfile::for_device(0x5143, "Mesa Turnip", "Adreno", vk_api(1, 3));
        assert!(!turnip.terrain_direct_draws_required);
        // Labelling stays off for the vendor as a whole; the safety tests cover both.
        assert!(!turnip.label_varyings);
    }

    #[test]
    fn unknown_driver_name_on_adreno_is_conservative() {
        let profile = VendorProfile::for_device(0x5143, "", "Adreno", vk_api(1, 1));
        assert!(profile.terrain_direct_draws_required);
    }

    #[test]
    fn generic_profile_tracks_api_version() {
        assert_eq!(
            VendorProfile::for_device(0x10DE, "NVIDIA", "GPU", vk_api(1, 0)).spirv_version,
            (1, 0)
        );
        assert_eq!(
            VendorProfile::for_device(0x10DE, "NVIDIA", "GPU", vk_api(1, 2)).spirv_version,
            (1, 3)
        );
        assert_eq!(
            VendorProfile::for_device(0x10DE, "NVIDIA", "GPU", vk_api(1, 3)).spirv_version,
            (1, 6)
        );
        let desktop = VendorProfile::for_device(0x10DE, "NVIDIA", "GPU", vk_api(1, 3));
        assert!(desktop.label_varyings);
        assert!(!desktop.serialize_pipeline_creation);
        assert!(!desktop.terrain_cpu_culling_required);
    }

    #[test]
    fn apple_identity_wins_by_name() {
        let profile = VendorProfile::for_device(0x9999, "Honeykrisp", "Apple M1", vk_api(1, 3));
        assert_eq!(profile.vendor, GpuVendor::Apple);
    }
}
