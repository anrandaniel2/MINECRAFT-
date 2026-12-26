//! Opt-in ablation of the terrain fragment program's feature costs.
//!
//! [`plan.md`] records that the opaque pass cannot time individual draws, so which shader feature
//! dominates Cinnabar's phone frame is unverified even though per-fragment shading is the measured
//! cost. Compiling the terrain program with one feature removed at a time makes that feature's
//! share the difference between two captures of the owner's existing pass profiler.
//!
//! `CINNABAR_TERRAIN_ABLATE` names the features, comma separated. Unset or empty, no definition is
//! added and every pipeline is the shipping one; ablated frames are diagnostics whose images do
//! not match the shipping renderer.
//!
//! [`plan.md`]: ../../../../plan.md

use std::sync::OnceLock;

/// Each accepted feature name and the definition its absence of cost is measured by.
///
/// The shader guards behind these names live beside the code they remove: `lightmap` and
/// `point_light` in `lighting.wesl`, `texture`, `tint` and `fog` in `chunk.wesl`, and `fog` again
/// in `model.wesl`.
const FEATURES: [(&str, &str); 5] = [
    ("lightmap", "ABLATE_LIGHTMAP"),
    ("texture", "ABLATE_TEXTURE"),
    ("tint", "ABLATE_TINT"),
    ("fog", "ABLATE_FOG"),
    ("point_light", "ABLATE_POINT_LIGHT"),
];

/// Every feature [`defs`] accepts, for error messages and tests.
pub(in crate::chunk) fn names() -> impl Iterator<Item = &'static str> {
    FEATURES.iter().map(|(name, _)| *name)
}

/// The shader definitions the current process selected, read once so a pipeline variant cannot
/// disagree with another about which features are off.
pub(in crate::chunk) fn defs() -> &'static [&'static str] {
    static DEFS: OnceLock<Vec<&'static str>> = OnceLock::new();
    DEFS.get_or_init(|| {
        let Ok(requested) = env_compat::var("CINNABAR_TERRAIN_ABLATE") else {
            return Vec::new();
        };
        let selected = select(&requested);
        if selected.is_empty() {
            return selected;
        }
        bevy::log::warn!(
            features = ?selected,
            "terrain shading is ablated for diagnostics; frame images do not match"
        );
        selected
    })
}

/// Maps `requested`'s comma-separated feature names to definitions, warning about unknown names.
fn select(requested: &str) -> Vec<&'static str> {
    let mut selected: Vec<&'static str> = Vec::new();
    for name in requested
        .split(',')
        .map(str::trim)
        .filter(|name| !name.is_empty())
    {
        match FEATURES.iter().find(|(feature, _)| *feature == name) {
            Some((_, definition)) if !selected.contains(definition) => selected.push(definition),
            Some(_) => {}
            None => bevy::log::warn!(
                name,
                known = ?names().collect::<Vec<_>>(),
                "ignoring unknown CINNABAR_TERRAIN_ABLATE feature"
            ),
        }
    }
    selected
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn no_request_selects_nothing() {
        assert!(select("").is_empty());
        assert!(select(" , ,").is_empty());
    }

    #[test]
    fn each_name_maps_to_its_definition() {
        assert_eq!(select("lightmap"), ["ABLATE_LIGHTMAP"]);
        assert_eq!(select("texture"), ["ABLATE_TEXTURE"]);
        assert_eq!(select("tint"), ["ABLATE_TINT"]);
        assert_eq!(select("fog"), ["ABLATE_FOG"]);
        assert_eq!(select("point_light"), ["ABLATE_POINT_LIGHT"]);
    }

    #[test]
    fn several_names_keep_request_order_without_repeats() {
        assert_eq!(
            select(" fog, tint ,fog,lightmap "),
            ["ABLATE_FOG", "ABLATE_TINT", "ABLATE_LIGHTMAP"]
        );
    }

    #[test]
    fn unknown_names_are_ignored() {
        assert!(select("masks").is_empty());
        assert_eq!(select("nope,fog"), ["ABLATE_FOG"]);
    }

    /// Every definition must leave a program the production composer and validator accept, so an
    /// ablation cannot turn into an uncompilable shader on the device it is meant to measure.
    #[test]
    fn every_ablated_terrain_program_composes_and_validates() {
        for (name, definition) in FEATURES {
            let composed = std::panic::catch_unwind(|| {
                crate::shader_source::composed(
                    include_str!("../../chunk.wesl"),
                    &[definition],
                )
            });
            assert!(composed.is_ok(), "ablating {name} must compose: {definition}");
        }
    }

    /// The shipping program composes without any definition, so the guards cost nothing when off.
    #[test]
    fn unablated_terrain_program_composes_and_validates() {
        crate::shader_source::composed(include_str!("../../chunk.wesl"), &[]);
    }
}
