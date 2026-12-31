//! Shader translation to SPIR-V through `naga`.
//!
//! The client composes WESL to WGSL and the `shaderpack` crate translates Java
//! shader packs to validated `naga` modules; both already end at a `naga::Module`,
//! which is the same place wgpu's SPIR-V backend starts. This module is the Vulkan
//! backend's equivalent of wgpu-hal's SPIR-V writer, with the mobile-driver options
//! the existing SPIR-V safety tests proved out — SPIR-V version and varying
//! labelling from the [`VendorProfile`], and `Restrict` bounds checks — selected
//! from the physical device instead of a test matrix.

use crate::error::{Error, Result};
use crate::vendor::VendorProfile;

/// Compiles WGSL source for one entry point to SPIR-V words under `profile`.
pub fn compile_wgsl(source: &str, entry_point: &str, profile: &VendorProfile) -> Result<Vec<u32>> {
    let module = naga::front::wgsl::parse_str(source)
        .map_err(|error| Error::Shader(format!("WGSL parse: {error:?}")))?;
    let info = validate(&module)?;
    spirv_from_module(&module, &info, entry_point, profile)
}

/// Validates a module the way the existing shader-safety tests do.
pub fn validate(module: &naga::Module) -> Result<naga::valid::ModuleInfo> {
    naga::valid::Validator::new(
        naga::valid::ValidationFlags::all(),
        naga::valid::Capabilities::all(),
    )
    .validate(module)
    .map_err(|error| Error::Shader(format!("validation: {error:?}")))
}

/// Emits SPIR-V for one entry point of an already-validated module.
///
/// Shader-pack modules arrive validated by the `shaderpack` crate; direct WGSL
/// goes through [`compile_wgsl`], which validates first.
pub fn spirv_from_module(
    module: &naga::Module,
    info: &naga::valid::ModuleInfo,
    entry_point: &str,
    profile: &VendorProfile,
) -> Result<Vec<u32>> {
    let stage = module
        .entry_points
        .iter()
        .find(|entry| entry.name == entry_point)
        .map(|entry| entry.stage)
        .ok_or_else(|| Error::Shader(format!("no entry point `{entry_point}`")))?;
    let mut flags = naga::back::spv::WriterFlags::FORCE_POINT_SIZE;
    flags.set(
        naga::back::spv::WriterFlags::LABEL_VARYINGS,
        profile.label_varyings,
    );
    let options = naga::back::spv::Options {
        lang_version: profile.spirv_version,
        flags,
        bounds_check_policies: naga::proc::BoundsCheckPolicies {
            index: naga::proc::BoundsCheckPolicy::Restrict,
            buffer: naga::proc::BoundsCheckPolicy::Restrict,
            image_load: naga::proc::BoundsCheckPolicy::Restrict,
            binding_array: naga::proc::BoundsCheckPolicy::Unchecked,
        },
        ..Default::default()
    };
    let pipeline = naga::back::spv::PipelineOptions {
        shader_stage: stage,
        entry_point: entry_point.to_owned(),
    };
    naga::back::spv::write_vec(module, info, &options, Some(&pipeline))
        .map_err(|error| Error::Shader(format!("SPIR-V generation: {error:?}")))
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::vendor::GpuVendor;

    const TRIANGLE_WGSL: &str = r#"
        @vertex
        fn vs_main(@builtin(vertex_index) index: u32) -> @builtin(position) vec4<f32> {
            var positions = array<vec2<f32>, 3>(
                vec2<f32>(0.0, -0.8),
                vec2<f32>(-0.8, 0.8),
                vec2<f32>(0.8, 0.8),
            );
            let position = positions[index];
            return vec4<f32>(position, 0.0, 1.0);
        }

        @fragment
        fn fs_main() -> @location(0) vec4<f32> {
            return vec4<f32>(0.2, 0.6, 1.0, 1.0);
        }
    "#;

    fn profile_for(vendor: GpuVendor) -> VendorProfile {
        let id = match vendor {
            GpuVendor::Qualcomm => 0x5143,
            GpuVendor::Arm => 0x13B5,
            _ => 0x10DE,
        };
        VendorProfile::for_device(id, "driver", "GPU", 0x0040_3000)
    }

    #[test]
    fn triangle_compiles_to_spirv_for_each_mobile_vendor() {
        for vendor in [GpuVendor::Qualcomm, GpuVendor::Arm, GpuVendor::Unknown] {
            let profile = profile_for(vendor);
            for entry in ["vs_main", "fs_main"] {
                let words = compile_wgsl(TRIANGLE_WGSL, entry, &profile)
                    .unwrap_or_else(|e| panic!("{entry} for {vendor:?}: {e}"));
                assert_eq!(words.first(), Some(&0x0723_0203), "SPIR-V magic");
                assert!(words.len() > 64, "non-trivial module for {entry}");
            }
        }
    }

    #[test]
    fn missing_entry_point_is_an_error_not_empty_output() {
        let profile = profile_for(GpuVendor::Unknown);
        let error = compile_wgsl(TRIANGLE_WGSL, "nope", &profile).unwrap_err();
        assert!(matches!(error, Error::Shader(_)), "{error}");
    }

    #[test]
    fn invalid_wgsl_is_an_error() {
        let profile = profile_for(GpuVendor::Unknown);
        let error = compile_wgsl("fn broken( {", "main", &profile).unwrap_err();
        assert!(matches!(error, Error::Shader(_)), "{error}");
    }
}
