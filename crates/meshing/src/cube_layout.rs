//! Cube-quad stream order that lets the renderer cull back faces by whole direction.

use std::ops::Range;

use assets::{MATERIAL_FLAG_ALPHA_CUTOUT, MATERIAL_FLAG_TWO_SIDED, MAX_TEXTURE_PAGES, Material};

use crate::{Face, PackedQuad, SIDE};

/// A set of [`Face`]s, one bit per `Face as usize`.
#[derive(Debug, Clone, Copy, Default, PartialEq, Eq, Hash)]
pub struct FaceMask(u8);

impl FaceMask {
    pub const ALL: Self = Self(0b11_1111);

    #[must_use]
    pub const fn contains(self, face: Face) -> bool {
        self.0 & (1 << face as u8) != 0
    }

    #[must_use]
    pub const fn with(self, face: Face) -> Self {
        Self(self.0 | (1 << face as u8))
    }
}

/// Faces of which some quad in the sub-chunk at block `origin` can show its front to a
/// perspective eye at `camera`; a camera inside an axis slab keeps both faces of that axis.
#[must_use]
pub fn sub_chunk_facing_faces(origin: [i32; 3], camera: [f64; 3]) -> FaceMask {
    if !camera.iter().all(|value| value.is_finite()) {
        return FaceMask::ALL;
    }
    const AXES: [(Face, Face); 3] = [
        (Face::NegativeX, Face::PositiveX),
        (Face::NegativeY, Face::PositiveY),
        (Face::NegativeZ, Face::PositiveZ),
    ];
    let mut facing = FaceMask::default();
    for (axis, (negative, positive)) in AXES.into_iter().enumerate() {
        let min = f64::from(origin[axis]);
        // Negative faces lie on planes min..max-1 and positive faces on min+1..max.
        if camera[axis] < min + SIDE as f64 {
            facing = facing.with(negative);
        }
        if camera[axis] > min {
            facing = facing.with(positive);
        }
    }
    facing
}

/// Where `camera` sits among sub-chunk face planes, as `(plane index, on the plane)` per axis.
/// Equal cells give equal [`sub_chunk_facing_faces`] for every sub-chunk; `None` keeps every face.
#[must_use]
pub fn facing_cell(camera: [f64; 3]) -> Option<[(f64, bool); 3]> {
    if !camera.iter().all(|value| value.is_finite()) {
        return None;
    }
    let side = SIDE as f64;
    Some(camera.map(|value| {
        let mut plane = (value / side).floor();
        // Division can underflow across the zero plane; settle on the plane at or below.
        if plane * side > value {
            plane -= 1.0;
        } else if (plane + 1.0) * side <= value {
            plane += 1.0;
        }
        (plane, plane * side == value)
    }))
}

/// Whether every positional variant of material `id` is opaque and single-sided, so
/// back-face culling replaces both of its fragment discards.
#[must_use]
pub fn is_single_sided_opaque(materials: &[Material], id: u32) -> bool {
    let gated = |material: &Material| {
        material.flags & (MATERIAL_FLAG_ALPHA_CUTOUT | MATERIAL_FLAG_TWO_SIDED) != 0
    };
    let Some(base) = materials.get(id as usize) else {
        return false;
    };
    let start = base.variation_start as usize;
    let variants = start..start.saturating_add(base.variation_count as usize);
    !gated(base)
        && materials
            .get(variants)
            .is_some_and(|variants| !variants.iter().any(gated))
}

/// Partition of a sub-chunk's cube quads: single-sided opaque quads in one run per face,
/// ordered by [`CubeQuadLayout::SOLID_FACE_ORDER`], then every quad that keeps the
/// alpha-tested two-sided path. The default has no solid quads, which draws exactly as
/// a single two-sided stream.
#[derive(Debug, Clone, Copy, Default, PartialEq, Eq, Hash)]
pub struct CubeQuadLayout {
    solid_ends: [u32; 6],
    /// Cumulative local ends per `SOLID_FACE_ORDER` slot and page: every solid face run is also
    /// grouped by texture page, so a draw can bind one page for a whole command.
    page_ends: PageEnds,
}

/// Cumulative ends of the page sub-runs inside each solid face run, `[slot][page]`, with the
/// slot in [`CubeQuadLayout::SOLID_FACE_ORDER`]. Repeated values mark a page a face lacks.
pub type PageEnds = [[u32; MAX_TEXTURE_PAGES]; 6];

impl CubeQuadLayout {
    /// Half of the camera octants select one contiguous run in this order, none in `Face::ALL`.
    pub const SOLID_FACE_ORDER: [Face; 6] = [
        Face::NegativeX,
        Face::NegativeY,
        Face::NegativeZ,
        Face::PositiveX,
        Face::PositiveY,
        Face::PositiveZ,
    ];

    /// Layout for `counts` solid quads per face, indexed by `Face as usize`, every quad on page
    /// zero: the shape a page-less caller and a single-page face run share.
    #[must_use]
    pub fn from_solid_counts(counts: [u32; 6]) -> Self {
        let mut per_page = [[0_u32; MAX_TEXTURE_PAGES]; 6];
        for (face, count) in counts.into_iter().enumerate() {
            per_page[face][0] = count;
        }
        Self::from_page_counts(per_page)
    }

    /// Layout for `counts[face][page]` solid quads, grouped by page inside every face run, so
    /// [`Self::page_runs`] can hand each command a single page to bind.
    #[must_use]
    pub fn from_page_counts(counts: [[u32; MAX_TEXTURE_PAGES]; 6]) -> Self {
        let mut solid_ends = [0_u32; 6];
        let mut page_ends = [[0_u32; MAX_TEXTURE_PAGES]; 6];
        let mut end = 0_u32;
        for (slot, face) in Self::SOLID_FACE_ORDER.into_iter().enumerate() {
            for (page, count) in counts[face as usize].into_iter().enumerate() {
                end = end.saturating_add(count);
                page_ends[slot][page] = end;
            }
            solid_ends[slot] = end;
        }
        Self { solid_ends, page_ends }
    }

    /// Page sub-runs of the solid runs whose face is in `facing`, each `(page, local range)` in
    /// draw order.
    #[must_use]
    pub fn page_runs(self, facing: FaceMask) -> Vec<(u32, Range<u32>)> {
        let ends = self.page_ends;
        // Annotated because the merge below inspects `runs.last_mut()` before the first push, so
        // nothing else pins the element type.
        let mut runs: Vec<(u32, Range<u32>)> = Vec::new();
        for (slot, face) in Self::SOLID_FACE_ORDER.into_iter().enumerate() {
            if !facing.contains(face) {
                continue;
            }
            let mut start = if slot == 0 {
                0
            } else {
                self.solid_ends[slot - 1]
            };
            for (page, end) in ends[slot].into_iter().enumerate() {
                if end > start {
                    let page = page as u32;
                    // Contiguous quads of one page stay one command, just as face runs merge.
                    let merged = match runs.last_mut() {
                        Some((last_page, run)) if *last_page == page && run.end == start => {
                            run.end = end;
                            true
                        }
                        _ => false,
                    };
                    if !merged {
                        runs.push((page, start..end));
                    }
                }
                start = start.max(end);
            }
        }
        runs
    }

    #[must_use]
    pub const fn solid_len(self) -> u32 {
        self.solid_ends[5]
    }

    #[must_use]
    pub fn solid_range(self, face: Face) -> Range<u32> {
        let slot = Self::slot(face);
        let start = if slot == 0 {
            0
        } else {
            self.solid_ends[slot - 1]
        };
        start..self.solid_ends[slot]
    }

    /// Merged contiguous local ranges of the solid runs whose face is in `facing`.
    pub fn solid_runs(self, facing: FaceMask) -> impl Iterator<Item = Range<u32>> {
        let mut runs = Self::SOLID_FACE_ORDER
            .into_iter()
            .filter(move |&face| facing.contains(face))
            .map(move |face| self.solid_range(face))
            .filter(|range| !range.is_empty())
            .peekable();
        std::iter::from_fn(move || {
            let mut run = runs.next()?;
            while let Some(next) = runs.next_if(|next| next.start == run.end) {
                run.end = next.end;
            }
            Some(run)
        })
    }

    /// This layout when `quads` honour it under `materials`, otherwise the all-two-sided default.
    #[must_use]
    pub fn checked(self, quads: &[PackedQuad], materials: &[Material]) -> Self {
        let honoured = quads.len() >= self.solid_len() as usize
            && Self::SOLID_FACE_ORDER.into_iter().all(|face| {
                let range = self.solid_range(face);
                quads[range.start as usize..range.end as usize]
                    .iter()
                    .all(|quad| {
                        quad.face() == face && is_single_sided_opaque(materials, quad.material_id())
                    })
            });
        if honoured && self.pages_honoured(quads, materials) {
            self
        } else {
            Self::default()
        }
    }

    /// Whether every recorded page sub-run holds only quads of that page, so a draw that binds
    /// one array per command cannot sample the wrong page.
    fn pages_honoured(self, quads: &[PackedQuad], materials: &[Material]) -> bool {
        let ends = self.page_ends;
        Self::SOLID_FACE_ORDER
            .into_iter()
            .enumerate()
            .all(|(slot, _)| {
                let mut start = if slot == 0 {
                    0
                } else {
                    self.solid_ends[slot - 1]
                };
                ends[slot].into_iter().enumerate().all(|(page, end)| {
                    let pure = end <= start
                        || quads.get(start as usize..end as usize).is_some_and(|run| {
                            run.iter().all(|quad| {
                                materials.get(quad.material_id() as usize).is_some_and(
                                    |material| material.texture.page() as usize == page,
                                )
                            })
                        });
                    start = start.max(end);
                    pure
                })
            })
    }

    const fn slot(face: Face) -> usize {
        match face {
            Face::NegativeX => 0,
            Face::NegativeY => 1,
            Face::NegativeZ => 2,
            Face::PositiveX => 3,
            Face::PositiveY => 4,
            Face::PositiveZ => 5,
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn faces(mask: FaceMask) -> Vec<Face> {
        Face::ALL
            .into_iter()
            .filter(|&face| mask.contains(face))
            .collect()
    }

    #[test]
    fn camera_outside_the_bounds_selects_one_face_per_axis() {
        let facing = sub_chunk_facing_faces([16, -32, 0], [40.0, -50.0, 8.5]);
        assert_eq!(
            faces(facing),
            [
                Face::PositiveX,
                Face::NegativeY,
                Face::NegativeZ,
                Face::PositiveZ
            ]
        );
        let corner = sub_chunk_facing_faces([0, 0, 0], [-1.0, 17.0, -0.5]);
        assert_eq!(
            faces(corner),
            [Face::NegativeX, Face::PositiveY, Face::NegativeZ]
        );
    }

    #[test]
    fn camera_inside_the_bounds_keeps_every_face() {
        assert_eq!(
            sub_chunk_facing_faces([0, 64, 0], [3.25, 70.0, 15.9]),
            FaceMask::ALL
        );
    }

    #[test]
    fn camera_on_a_bounding_plane_drops_only_the_faces_it_cannot_see() {
        // On the max plane every negative face is behind or edge-on to the eye.
        let max = sub_chunk_facing_faces([0, 0, 0], [16.0, 8.0, 8.0]);
        assert!(!max.contains(Face::NegativeX) && max.contains(Face::PositiveX));
        let min = sub_chunk_facing_faces([0, 0, 0], [0.0, 8.0, 8.0]);
        assert!(min.contains(Face::NegativeX) && !min.contains(Face::PositiveX));
    }

    #[test]
    fn non_finite_camera_keeps_every_face() {
        assert_eq!(
            sub_chunk_facing_faces([0, 0, 0], [f64::NAN, 0.0, 0.0]),
            FaceMask::ALL
        );
    }

    /// A retained solid batch is reused only while its facing cell holds, so a cell must
    /// never merge cameras that select different faces.
    #[test]
    fn cameras_in_one_facing_cell_select_the_same_faces_for_every_sub_chunk() {
        let positions = [
            -32.0, -16.5, -16.0, -15.5, -0.25, -5.0e-324, -0.0, 0.0, 5.0e-324, 0.25, 7.0, 15.999,
            16.0, 16.5, 31.0, 32.0,
        ];
        let origins = (-3..=3).map(|plane| [plane * 16, 0, 0]).collect::<Vec<_>>();
        for left in positions {
            for right in positions {
                let (a, b) = ([left, 8.0, 8.0], [right, 8.0, 8.0]);
                if facing_cell(a) != facing_cell(b) {
                    continue;
                }
                for &origin in &origins {
                    assert_eq!(
                        sub_chunk_facing_faces(origin, a),
                        sub_chunk_facing_faces(origin, b),
                        "{left} and {right} share a cell but not the faces of {origin:?}"
                    );
                }
            }
        }
        let cell = |x: f64| facing_cell([x, 8.0, 8.0]);
        assert_ne!(cell(15.9), cell(16.0));
        assert_ne!(cell(16.0), cell(16.1));
        assert_eq!(cell(-5.0e-324), cell(-0.25));
        assert_eq!(cell(-0.0), cell(0.0));
        assert_eq!(facing_cell([f64::INFINITY, 0.0, 0.0]), None);
    }

    #[test]
    #[allow(clippy::single_range_in_vec_init)] // A one-element list of draw runs is the expectation.
    fn runs_merge_adjacent_slots_and_skip_empty_ones() {
        // Slots: -X 2, -Y 0, -Z 3, +X 1, +Y 4, +Z 0.
        let layout = CubeQuadLayout::from_solid_counts([2, 1, 0, 4, 3, 0]);
        assert_eq!(layout.solid_len(), 10);
        let all = layout.solid_runs(FaceMask::ALL).collect::<Vec<_>>();
        assert_eq!(all, [0..10]);
        let octant = FaceMask::default()
            .with(Face::NegativeX)
            .with(Face::PositiveY)
            .with(Face::NegativeZ);
        assert_eq!(layout.solid_runs(octant).collect::<Vec<_>>(), [0..5, 6..10]);
        assert_eq!(layout.solid_runs(FaceMask::default()).count(), 0);
    }

    #[test]
    fn any_gated_variant_keeps_the_material_two_sided() {
        let solid = Material::unvaried();
        let cutout = Material {
            flags: MATERIAL_FLAG_ALPHA_CUTOUT,
            ..solid
        };
        let varied = Material {
            variation_start: 1,
            variation_count: 2,
            ..solid
        };
        assert!(is_single_sided_opaque(&[varied, solid, solid], 0));
        assert!(!is_single_sided_opaque(&[varied, solid, cutout], 0));
        assert!(!is_single_sided_opaque(&[varied, solid], 0));
        assert!(!is_single_sided_opaque(&[solid], 1));
    }

    fn material_on_page(page: u32) -> Material {
        Material {
            texture: assets::TextureRef::new(page, 0).expect("page within the array limit"),
            ..Material::unvaried()
        }
    }

    #[test]
    #[allow(clippy::single_range_in_vec_init)] // A one-element list of draw runs is the expectation.
    fn page_runs_split_face_runs_without_moving_their_bounds() {
        // Slot -X carries page 0 then page 2; slot +Y keeps one page; the rest stay empty.
        let mut counts = [[0_u32; MAX_TEXTURE_PAGES]; 6];
        counts[Face::NegativeX as usize] = [2, 0, 3, 0, 0];
        counts[Face::PositiveY as usize] = [1, 0, 0, 0, 0];
        let layout = CubeQuadLayout::from_page_counts(counts);
        assert_eq!(layout.solid_len(), 6);
        assert_eq!(layout.solid_runs(FaceMask::ALL).collect::<Vec<_>>(), [0..6]);
        assert_eq!(
            layout.page_runs(FaceMask::ALL),
            vec![(0, 0..2), (2, 2..5), (0, 5..6)]
        );
        assert_eq!(
            layout.page_runs(FaceMask::default().with(Face::PositiveY)),
            vec![(0, 5..6)]
        );
        assert!(layout.page_runs(FaceMask::default()).is_empty());
    }

    #[test]
    fn face_counts_place_every_quad_on_page_zero() {
        let layout = CubeQuadLayout::from_solid_counts([1; 6]);
        // One page across every face is a single command, so page grouping costs nothing.
        assert_eq!(layout.page_runs(FaceMask::ALL), vec![(0, 0..6)]);
        assert!(CubeQuadLayout::default().page_runs(FaceMask::ALL).is_empty());
    }

    #[test]
    fn adjacent_pages_stay_separate_and_equal_pages_merge() {
        let mut counts = [[0_u32; MAX_TEXTURE_PAGES]; 6];
        counts[Face::NegativeX as usize] = [2, 0, 0, 0, 0];
        counts[Face::PositiveX as usize] = [1, 0, 0, 0, 0];
        counts[Face::PositiveZ as usize] = [0, 3, 0, 0, 0];
        // -X and +X share page zero and merge across faces; +Z keeps its own page.
        assert_eq!(
            CubeQuadLayout::from_page_counts(counts).page_runs(FaceMask::ALL),
            vec![(0, 0..3), (1, 3..6)]
        );
    }

    #[test]
    fn checked_rejects_a_page_partition_the_quads_do_not_honour() {
        let mut counts = [[0_u32; MAX_TEXTURE_PAGES]; 6];
        counts[Face::PositiveX as usize] = [1, 1, 0, 0, 0];
        let layout = CubeQuadLayout::from_page_counts(counts);
        let materials = [material_on_page(0), material_on_page(1)];
        let quad =
            |material_id: u32| PackedQuad::new([0, 0, 0], Face::PositiveX, 1, 1, material_id);
        assert_eq!(layout.checked(&[quad(0), quad(1)], &materials), layout);
        assert_eq!(
            layout.checked(&[quad(1), quad(0)], &materials),
            CubeQuadLayout::default()
        );
    }
}
