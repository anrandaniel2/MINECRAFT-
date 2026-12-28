use std::cell::OnceCell;

use assets::{BlockFlags, MAX_TEXTURE_PAGES};

use crate::{
    CubeQuadLayout, DiagnosticGeometryCount, DiagnosticGeometrySummary, Face, PackedQuad,
    PackedQuadLighting, SIDE,
    contributors::{PaletteFacts, PaletteSource, ResolvedPaletteEntry},
};

use super::cube_materials::CubeMaterialResolver;
use super::models::PaletteResolutionContext;

#[derive(Default)]
pub(crate) struct DiagnosticGeometryAccumulator {
    counts: std::collections::BTreeMap<(Option<u32>, u32), u32>,
    omitted_identity_count: u32,
    omitted_quad_count: u64,
}

impl DiagnosticGeometryAccumulator {
    fn record(&mut self, entry: ResolvedPaletteEntry) {
        let key = (entry.sequential_id, entry.network_value);
        if let Some(count) = self.counts.get_mut(&key) {
            *count = count.saturating_add(1);
        } else if self.counts.len() < world::MAX_PALETTE_ENTRIES {
            self.counts.insert(key, 1);
        } else {
            self.omitted_identity_count = self.omitted_identity_count.saturating_add(1);
            self.omitted_quad_count = self.omitted_quad_count.saturating_add(1);
        }
    }

    pub(crate) fn finish(self) -> DiagnosticGeometrySummary {
        let mut summary = DiagnosticGeometrySummary::from_counts(self.counts.into_iter().map(
            |((sequential_id, network_id), quad_count)| {
                DiagnosticGeometryCount::new(sequential_id, network_id, quad_count)
            },
        ));
        summary.add_omitted(self.omitted_identity_count, self.omitted_quad_count);
        summary
    }
}

/// Cube quads split by draw path, each kept in emission order.
#[derive(Default)]
pub(crate) struct CubeQuadStreams {
    solid: Vec<PackedQuad>,
    solid_lighting: Vec<PackedQuadLighting>,
    /// Texture page of each solid quad, parallel to `solid`; the page becomes draw state.
    solid_pages: Vec<u8>,
    solid_counts: [u32; 6],
    two_sided: Vec<PackedQuad>,
    two_sided_lighting: Vec<PackedQuadLighting>,
}

impl CubeQuadStreams {
    /// Counts temporary quad and lighting storage, excluding result-owned streams.
    pub(crate) fn retained_bytes(&self) -> usize {
        (self.solid.capacity() + self.two_sided.capacity()) * size_of::<PackedQuad>()
            + self.solid_pages.capacity()
            + (self.solid_lighting.capacity() + self.two_sided_lighting.capacity())
                * size_of::<PackedQuadLighting>()
    }

    /// Solid quads must arrive grouped by face in `Face::ALL` order.
    fn push(&mut self, quad: PackedQuad, lighting: PackedQuadLighting, solid: bool, page: u8) {
        if solid {
            self.solid_counts[quad.face().index()] += 1;
            self.solid.push(quad);
            self.solid_lighting.push(lighting);
            self.solid_pages.push(page);
        } else {
            self.two_sided.push(quad);
            self.two_sided_lighting.push(lighting);
        }
    }

    /// Copies the final streams into result-owned storage, retaining temporary capacities.
    ///
    /// Each solid face run is also grouped by texture page, so one indirect command can bind a
    /// single page array instead of every draw carrying all of them. A run's quads are opaque
    /// and depth-tested, so grouping them differently cannot change a pixel.
    pub(crate) fn finish(&self) -> (Vec<PackedQuad>, Vec<PackedQuadLighting>, CubeQuadLayout) {
        let len = self.solid.len() + self.two_sided.len();
        let mut quads = Vec::with_capacity(len);
        let mut lighting = Vec::with_capacity(len);
        let mut order = vec![0_u32; self.solid.len()];
        let mut page_counts = [[0_u32; MAX_TEXTURE_PAGES]; 6];
        for face in CubeQuadLayout::SOLID_FACE_ORDER {
            let start = self.solid_counts[..face.index()].iter().sum::<u32>() as usize;
            let range = start..start + self.solid_counts[face.index()] as usize;
            let pages = &self.solid_pages[range.clone()];
            let mut per_page = [0_u32; MAX_TEXTURE_PAGES];
            for &page in pages {
                per_page[(page as usize).min(MAX_TEXTURE_PAGES - 1)] += 1;
            }
            let mut cursor = [0_u32; MAX_TEXTURE_PAGES];
            let mut running = 0_u32;
            for (page, count) in per_page.into_iter().enumerate() {
                cursor[page] = running;
                running += count;
            }
            for (offset, &page) in pages.iter().enumerate() {
                let bucket = (page as usize).min(MAX_TEXTURE_PAGES - 1);
                order[start + cursor[bucket] as usize] = (start + offset) as u32;
                cursor[bucket] += 1;
            }
            page_counts[face.index()] = per_page;
        }
        for &index in &order {
            let index = index as usize;
            quads.push(self.solid[index]);
            lighting.push(self.solid_lighting[index]);
        }
        quads.extend_from_slice(&self.two_sided);
        lighting.extend_from_slice(&self.two_sided_lighting);
        (quads, lighting, CubeQuadLayout::from_page_counts(page_counts))
    }

    /// Resets ordering metadata and retains only ordinary-sized working buffers.
    pub(crate) fn reset(&mut self) {
        use crate::scratch::{RETAIN_MULTIPLIER, reset_buffer};
        let limit = Face::ALL.len() * SIDE * SIDE * RETAIN_MULTIPLIER;
        reset_buffer(&mut self.solid, limit);
        reset_buffer(&mut self.solid_lighting, limit);
        reset_buffer(&mut self.solid_pages, limit);
        reset_buffer(&mut self.two_sided, limit);
        reset_buffer(&mut self.two_sided_lighting, limit);
        self.solid_counts.fill(0);
    }
}

pub(crate) struct CubeMeshOutput<'a> {
    streams: &'a mut CubeQuadStreams,
    diagnostic_geometry: &'a mut DiagnosticGeometryAccumulator,
    materials: &'a [assets::Material],
    split_tinted_faces: bool,
}

impl<'a> CubeMeshOutput<'a> {
    pub(crate) fn new(
        streams: &'a mut CubeQuadStreams,
        diagnostic_geometry: &'a mut DiagnosticGeometryAccumulator,
        materials: &'a [assets::Material],
        split_tinted_faces: bool,
    ) -> Self {
        Self {
            streams,
            diagnostic_geometry,
            materials,
            split_tinted_faces,
        }
    }
}

type Columns = [[u64; SIDE]; SIDE];
const FULL_COLUMN: u64 = (1_u64 << SIDE) - 1;

struct AxisColumns {
    x: Columns,
    y: Columns,
    z: Columns,
}

impl AxisColumns {
    const fn empty() -> Self {
        Self {
            x: [[0; SIDE]; SIDE],
            y: [[0; SIDE]; SIDE],
            z: [[0; SIDE]; SIDE],
        }
    }

    const fn full() -> Self {
        Self {
            x: [[FULL_COLUMN; SIDE]; SIDE],
            y: [[FULL_COLUMN; SIDE]; SIDE],
            z: [[FULL_COLUMN; SIDE]; SIDE],
        }
    }

    fn set(&mut self, x: usize, y: usize, z: usize) {
        self.x[y][z] |= 1 << x;
        self.y[x][z] |= 1 << y;
        self.z[x][y] |= 1 << z;
    }

    const fn contains(&self, x: usize, y: usize, z: usize) -> bool {
        self.x[y][z] & (1 << x) != 0
    }

    const fn column(&self, face: Face, u: usize, v: usize) -> u64 {
        match face {
            Face::NegativeX | Face::PositiveX => self.x[v][u],
            Face::NegativeY | Face::PositiveY => self.y[u][v],
            Face::NegativeZ | Face::PositiveZ => self.z[u][v],
        }
    }
}

pub(crate) struct VisibilityMasks {
    geometry: AxisColumns,
    occluders: AxisColumns,
}

impl VisibilityMasks {
    pub(crate) fn from_facts(facts: &PaletteFacts<'_>) -> Self {
        match &facts.source {
            PaletteSource::Air => Self {
                geometry: AxisColumns::empty(),
                occluders: AxisColumns::empty(),
            },
            PaletteSource::Uniform(contributors) => {
                let entry = contributors.geometry_entry();
                Self {
                    geometry: if entry.emits_cube_geometry() {
                        AxisColumns::full()
                    } else {
                        AxisColumns::empty()
                    },
                    occluders: if entry.flags.contains(BlockFlags::OCCLUDES_FULL_FACE) {
                        AxisColumns::full()
                    } else {
                        AxisColumns::empty()
                    },
                }
            }
            PaletteSource::Mixed(_) => {
                let mut masks = Self {
                    geometry: AxisColumns::empty(),
                    occluders: AxisColumns::empty(),
                };
                facts.for_each_voxel_class(
                    |entry| {
                        (
                            entry.emits_cube_geometry(),
                            entry.flags.contains(BlockFlags::OCCLUDES_FULL_FACE),
                        )
                    },
                    |x, y, z, (geometry, occluder)| {
                        if geometry {
                            masks.geometry.set(x, y, z);
                        }
                        if occluder {
                            masks.occluders.set(x, y, z);
                        }
                    },
                );
                masks
            }
        }
    }

    /// Whether every voxel that draws also fully occludes: the section holds no models, liquids,
    /// markers or cutout material, so its only geometry is solid cubes.
    pub(crate) fn is_fully_occluding(&self) -> bool {
        self.geometry.x == self.occluders.x
            && self.geometry.y == self.occluders.y
            && self.geometry.z == self.occluders.z
    }

    /// Whether the voxel fully occludes its faces; cave connectivity walks the voxels that don't.
    pub(crate) const fn occludes(&self, x: usize, y: usize, z: usize) -> bool {
        self.occluders.contains(x, y, z)
    }
}

pub(crate) fn exposed_columns<'a>(
    context: PaletteResolutionContext<'_, 'a>,
    face: Face,
    masks: &VisibilityMasks,
    neighbour_facts: &[OnceCell<PaletteFacts<'a>>; Face::ALL.len()],
    leaves: &super::leaves::LeafOcclusion<'_, 'a>,
) -> Columns {
    let neighbour = context
        .neighbourhood
        .sub_chunk(face_offset(face))
        .map(|sub_chunk| {
            neighbour_facts[face.index()].get_or_init(|| {
                PaletteFacts::new(
                    context.classifier,
                    context.visuals,
                    context.network_id_mode,
                    sub_chunk,
                )
            })
        });
    let boundary_bit = if face.is_negative() {
        1_u64
    } else {
        1_u64 << (SIDE - 1)
    };
    let mut exposed = [[0_u64; SIDE]; SIDE];

    for (v, exposed_row) in exposed.iter_mut().enumerate() {
        for (u, exposed_cell) in exposed_row.iter_mut().enumerate() {
            let geometry_column = masks.geometry.column(face, u, v);
            let occluder_column = masks.occluders.column(face, u, v);
            let neighbour_occluders = if face.is_negative() {
                occluder_column << 1
            } else {
                occluder_column >> 1
            };
            let mut faces = geometry_column & !neighbour_occluders & FULL_COLUMN;

            if faces & boundary_bit != 0 {
                let neighbour = neighbour
                    .as_ref()
                    .map_or(ResolvedPaletteEntry::AIR, |facts| {
                        let [x, y, z] = neighbour_boundary_coordinate(face, u, v);
                        facts.at(x, y, z)
                    });
                if culls_face(neighbour.flags) {
                    faces &= !boundary_bit;
                }
            }
            // Native leaf adjacency is directional, not the full-solid mask.
            // Do not emit both coincident planes when cutout material is two-sided.
            let mut candidates = faces;
            while candidates != 0 {
                let slice = candidates.trailing_zeros() as usize;
                candidates &= candidates - 1;
                if leaves.culls_face(block_coordinate(face, slice, u, v), face) {
                    faces &= !(1_u64 << slice);
                }
            }
            *exposed_cell = faces;
        }
    }
    exposed
}

pub(crate) const fn face_offset(face: Face) -> [i8; 3] {
    match face {
        Face::NegativeX => [-1, 0, 0],
        Face::PositiveX => [1, 0, 0],
        Face::NegativeY => [0, -1, 0],
        Face::PositiveY => [0, 1, 0],
        Face::NegativeZ => [0, 0, -1],
        Face::PositiveZ => [0, 0, 1],
    }
}

const fn culls_face(neighbour: BlockFlags) -> bool {
    neighbour.contains(BlockFlags::OCCLUDES_FULL_FACE)
}

const fn neighbour_boundary_coordinate(face: Face, u: usize, v: usize) -> [usize; 3] {
    match face {
        Face::NegativeX => [SIDE - 1, v, u],
        Face::PositiveX => [0, v, u],
        Face::NegativeY => [u, SIDE - 1, v],
        Face::PositiveY => [u, 0, v],
        Face::NegativeZ => [u, v, SIDE - 1],
        Face::PositiveZ => [u, v, 0],
    }
}

/// The part of a cell's face lighting that a merged quad has to share: block and sky level, and
/// whether the block emits, per corner. Nine bits a corner, packed so a whole face compares in
/// one word.
///
/// Face shading and ambient occlusion stay out. Shading is constant across a plane, so it never
/// blocked a merge, and AO varies with every neighbour that rises or falls — the exact thing a
/// merged face is allowed to smooth over. A quad keeps the lighting of the cell it was claimed
/// from, so its corners still carry a real AO pattern; the merge only stops insisting that every
/// cell under it agree on one.
fn merge_key(lighting: PackedQuadLighting) -> u64 {
    let mut key = 0_u64;
    for (corner, word) in lighting.samples().into_iter().enumerate() {
        let levels = (word & 0x00ff) | (((word >> 11) & 1) << 8);
        key |= u64::from(levels) << (corner * 9);
    }
    key
}

pub(crate) fn greedy_slice(
    resolver: &CubeMaterialResolver<'_, '_, '_>,
    materials: &[[u32; SIDE]; SIDE],
    face: Face,
    slice: usize,
    rows: &mut [u64; SIDE],
    lighting_scratch: &[PackedQuadLighting; SIDE * SIDE],
    output: &mut CubeMeshOutput<'_>,
) {
    let facts = resolver.facts;
    // Keys compared once per cell, as masks, instead of once per merge candidate.
    //
    // `run` holds bit `u` where `(u, v)` and `(u + 1, v)` share a material and lighting key, and
    // `below` holds bit `u` where `(u, v)` and `(u, v + 1)` do. Merging then reads both widths and
    // every height step out of those words with `trailing_zeros`: no candidate cell is compared
    // again for each row of a slab, which is what made a merged 16x16 face cost 256 comparisons
    // instead of the 32 the masks take.
    let mut run = [0_u64; SIDE];
    let mut below = [0_u64; SIDE];
    for v in 0..SIDE {
        let mut runs = 0_u64;
        let mut belows = 0_u64;
        for u in 0..SIDE {
            // Ambient occlusion is deliberately absent from the key: `merge_key` compares the
            // levels a merged face keeps, not the corner darkening. AO differs at every height
            // step, so requiring it stopped each run at the first bump and left most faces at a
            // handful of cells.
            let time = (materials[v][u], merge_key(lighting_scratch[v * SIDE + u]));
            if u + 1 < SIDE
                && (
                    materials[v][u + 1],
                    merge_key(lighting_scratch[v * SIDE + u + 1]),
                ) == time
            {
                runs |= 1_u64 << u;
            }
            if v + 1 < SIDE
                && (
                    materials[v + 1][u],
                    merge_key(lighting_scratch[(v + 1) * SIDE + u]),
                ) == time
            {
                belows |= 1_u64 << u;
            }
        }
        run[v] = runs;
        below[v] = belows;
    }
    for v in 0..SIDE {
        while rows[v] != 0 {
            let u = rows[v].trailing_zeros() as usize;
            let origin = block_coordinate(face, slice, u, v);
            // Resolved once per cell by the caller. The merge below compares these ids, so a
            // candidate costs one array read instead of another material resolution: the
            // width and height scans visit a cell of a merged slab once per row otherwise.
            let material_id = materials[v][u];
            let lighting = lighting_scratch[v * SIDE + u];
            let material = output.materials[material_id as usize];
            // Native leaf faces have block-local rotations and clamped
            // atlas edges. A merged quad would stretch/clamp its mask.
            let positional = material.flags & assets::MATERIAL_FLAG_NATIVE_LEAF_COLOUR != 0
                // Mixed biomes vary tint per block; one-block faces let the renderer blend
                // it once per face rather than once per pixel.
                || (output.split_tinted_faces
                    && material.flags & assets::MATERIAL_FLAG_TINT_MASK != 0)
                // The diagnostic material merges only when two cells are the same block and the
                // same palette entry, which a material id cannot express, so it never merges.
                || material_id == assets::DIAGNOSTIC_MATERIAL;
            // Weighted texture variants and isotropic quarter-turns are deliberately not
            // positional: the renderer resolves both from the quad's first block and repeats
            // that choice across the run, so merging trades per-cell variation for quads.
            // The atlas still tiles once per block across a merged quad.

            // Contiguous exposed cells and contiguous equal keys, both as word widths.
            let exposed = (!(rows[v] >> u)).trailing_zeros() as usize;
            let equal = (!(run[v] >> u)).trailing_zeros() as usize;
            let width = if positional {
                1
            } else {
                (1 + equal.min(SIDE - u - 1)).min(exposed).min(SIDE - u)
            };

            let span = ((1_u64 << width) - 1) << u;
            let mut height = 1;
            while !positional
                && v + height < SIDE
                && rows[v + height] & span == span
                && below[v + height - 1] & span == span
            {
                height += 1;
            }

            for row in &mut rows[v..v + height] {
                *row &= !span;
            }
            output.streams.push(
                PackedQuad::new(
                    origin.map(|coordinate| coordinate as u8),
                    face,
                    width as u8,
                    height as u8,
                    material_id,
                ),
                lighting,
                crate::is_single_sided_opaque(output.materials, material_id),
                material.texture.page() as u8,
            );
            if material_id == assets::DIAGNOSTIC_MATERIAL {
                output
                    .diagnostic_geometry
                    .record(facts.at(origin[0], origin[1], origin[2]));
            }
        }
    }
}

pub(crate) const fn block_coordinate(face: Face, slice: usize, u: usize, v: usize) -> [usize; 3] {
    match face {
        Face::NegativeX | Face::PositiveX => [slice, v, u],
        Face::NegativeY | Face::PositiveY => [u, slice, v],
        Face::NegativeZ | Face::PositiveZ => [u, v, slice],
    }
}

#[cfg(test)]
mod scratch_tests {
    use super::*;

    #[test]
    fn cube_scratch_retains_warm_buffers_and_discards_oversized_streams() {
        let limit = Face::ALL.len() * SIDE * SIDE * crate::scratch::RETAIN_MULTIPLIER;
        let mut streams = CubeQuadStreams::default();
        let quad = PackedQuad::new([1, 2, 3], Face::PositiveY, 1, 1, 0);
        let light = PackedQuadLighting::default();
        for _ in 0..SIDE * SIDE {
            streams.push(quad, light, true, 0);
            streams.push(quad, light, false, 0);
        }
        let output = streams.finish();
        let retained = streams.retained_bytes();
        streams.reset();
        assert_eq!(streams.retained_bytes(), retained);
        assert_eq!(streams.solid_counts, [0; 6]);
        assert!(streams.finish().0.is_empty());
        for _ in 0..SIDE * SIDE {
            streams.push(quad, light, true, 0);
            streams.push(quad, light, false, 0);
        }
        assert_eq!(streams.retained_bytes(), retained);
        assert_eq!(streams.finish(), output);
        for _ in 0..=limit {
            streams.push(quad, light, true, 0);
            streams.push(quad, light, false, 0);
        }
        streams.reset();
        assert_eq!(streams.retained_bytes(), 0);
        assert_eq!(output.0.len(), SIDE * SIDE * 2);
    }
}
