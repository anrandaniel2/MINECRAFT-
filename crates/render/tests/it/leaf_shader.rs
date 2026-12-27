use crate::material_shader;
use crate::shader_source;

#[test]
fn native_leaf_face_policy_uses_the_carrier_flag_in_both_colour_and_depth() {
    let material = material_shader::source(include_str!("../../src/material.wesl"));
    assert!(material.contains(&format!(
        "const TWO_SIDED: u32 = {}u;",
        assets::MATERIAL_FLAG_TWO_SIDED
    )));
    assert!(material.contains("return front || (flags & TWO_SIDED) != 0u;"));
    let chunk = include_str!("../../src/chunk.wesl");
    assert_eq!(
        chunk.matches("@builtin(front_facing) front: bool").count(),
        2
    );
    assert_eq!(
        chunk
            .matches("if (!material_face_is_visible(in.material_flags, front)) { discard; }")
            .count(),
        2
    );
    // Installed native RenderChunk AlphaTest passes (1.26.51.01 Metal) test
    // alpha at .5. SeasonsOn writes opaque alpha; SeasonsOff preserves the
    // sampled alpha. This test does not claim native MSAA/A2C coverage parity.
    // Deep leaves have no cutout flag.
    for definitions in [&[][..], &["ENHANCED_SHADOW"][..]] {
        let source = shader_source::standalone(chunk, definitions);
        assert_eq!(
            shader_source::alpha_discard_threshold(&source, "fragment"),
            Some(0.5)
        );
        if definitions.contains(&"ENHANCED_SHADOW") {
            assert_eq!(
                shader_source::alpha_discard_threshold(&source, "fragment_shadow"),
                Some(0.5)
            );
        }
        let module = naga::front::wgsl::parse_str(&source).unwrap();
        naga::valid::Validator::new(
            naga::valid::ValidationFlags::all(),
            naga::valid::Capabilities::all(),
        )
        .validate(&module)
        .unwrap();
    }
}

#[test]
fn native_leaf_colour_is_world_material_gated_and_enhanced_keeps_its_existing_path() {
    let material = material_shader::source(include_str!("../../src/material.wesl"));
    assert!(material.contains(&format!(
        "const NATIVE_LEAF_COLOUR: u32 = {}u;",
        assets::MATERIAL_FLAG_NATIVE_LEAF_COLOUR
    )));
    assert!(material.contains("return (flags & NATIVE_LEAF_COLOUR) != 0u;"));
    let chunk = include_str!("../../src/chunk.wesl");
    let ordinary = shader_source::preprocess(chunk, &[]);
    let enhanced = shader_source::preprocess(chunk, &["ENHANCED"]);
    assert!(ordinary.contains("if (in.masks.x == 0u && in.masks.y == 0u)"));
    assert!(ordinary.contains("return native_cube_colour("));
    assert!(ordinary.contains("return native_masked_cube_colour("));
    assert!(ordinary.contains("out.native_light_levels = terrain_light_levels(light_sample);"));
    assert!(ordinary.contains("if (tint_kind != 0u)"));
    assert!(!enhanced.contains("return native_masked_cube_colour("));
    assert!(!enhanced.contains("return native_cube_colour("));
    assert!(!enhanced.contains("out.native_light_levels ="));
    assert!(enhanced.contains("let shaded = shade_surface("));
    assert!(ordinary.contains("textureSampleGrad(native_leaf_textures_page_0"));
    assert!(ordinary.contains("textureSampleGrad(native_leaf_textures_page_1"));
    assert!(!enhanced.contains("textureSampleGrad(native_leaf_textures_page_"));
    assert!(!ordinary.contains("tint_to_gamma(vec4(texture_gamma"));
}

#[test]
fn alternate_atlas_views_and_native_sampler_fit_baseline_limits() {
    let baseline = wgpu::Limits::default();
    assert!(material_shader::chunk_atlas_views_fit(&baseline));
    let required = material_shader::CHUNK_SAMPLED_TEXTURE_BINDINGS;
    let mut limits = baseline;
    limits.max_sampled_textures_per_shader_stage = required - 1;
    assert!(!material_shader::chunk_atlas_views_fit(&limits));
    limits.max_sampled_textures_per_shader_stage = required;
    assert!(material_shader::chunk_atlas_views_fit(&limits));
    limits.max_bindings_per_bind_group = material_shader::BIOME_QUERY_TABLES_BINDING;
    assert!(!material_shader::chunk_atlas_views_fit(&limits));
    limits.max_bindings_per_bind_group += 1;
    assert!(material_shader::chunk_atlas_views_fit(&limits));
    limits.max_samplers_per_shader_stage = material_shader::CHUNK_SAMPLER_COUNT - 1;
    assert!(!material_shader::chunk_atlas_views_fit(&limits));
    let sampler = material_shader::native_leaf_sampler_descriptor();
    assert_eq!(sampler.min_filter, wgpu::FilterMode::Nearest);
    assert_eq!(sampler.mag_filter, wgpu::FilterMode::Nearest);
    assert_eq!(sampler.mipmap_filter, wgpu::MipmapFilterMode::Linear);
    assert_eq!(sampler.address_mode_u, wgpu::AddressMode::ClampToEdge);
    assert_eq!(sampler.address_mode_v, wgpu::AddressMode::ClampToEdge);
    assert_eq!(sampler.address_mode_w, wgpu::AddressMode::ClampToEdge);
}

/// The opaque terrain host binds one page and the fragment samples it directly, so the page
/// branch disappears from the solid path while masks keep the all-pages arrays.
#[test]
fn page_draw_state_samples_the_bound_page_without_a_page_branch() {
    let chunk = include_str!("../../src/chunk.wesl");
    let source = shader_source::standalone(chunk, &["PAGE_DRAW_STATE"]);
    let module = naga::front::wgsl::parse_str(&source).expect("the page variant parses");
    naga::valid::Validator::new(
        naga::valid::ValidationFlags::all(),
        naga::valid::Capabilities::all(),
    )
    .validate(&module)
    .expect("the page variant validates");

    let binding_of = |name: &str| -> u32 {
        let head = &source[..source
            .find(&format!("var {name}:"))
            .unwrap_or_else(|| panic!("{name} is declared"))];
        let at = head.rfind("@binding(").expect("a binding decoration");
        head[at + "@binding(".len()..]
            .split(')')
            .next()
            .expect("a binding number")
            .trim()
            .parse()
            .expect("a numeric binding")
    };
    let page = binding_of("page_block_texture");
    let leaf = binding_of("page_leaf_texture");
    assert_ne!(page, leaf, "the two page arrays use distinct bindings");
    let bindings = module
        .global_variables
        .iter()
        .filter_map(|(_, variable)| variable.binding.as_ref())
        .filter(|binding| binding.group == 0)
        .map(|binding| binding.binding)
        .collect::<Vec<_>>();
    let mut unique = bindings.clone();
    unique.sort_unstable();
    unique.dedup();
    assert_eq!(unique.len(), bindings.len(), "page bindings never alias");

    // One page fetch per branch, and no per-fragment page comparison left in the solid path.
    let solid = &source[source
        .find("fn bound_page_sample(")
        .expect("the bound-page sampler")..];
    let solid = &solid[..solid.find("\n}").expect("the sampler body ends")];
    assert_eq!(
        solid.matches("textureSampleGrad(page_block_texture").count(),
        1
    );
    assert_eq!(
        solid.matches("textureSampleGrad(page_leaf_texture").count(),
        1
    );
    assert!(
        !solid.contains("page == "),
        "the page is draw state, not fragment state"
    );
}
