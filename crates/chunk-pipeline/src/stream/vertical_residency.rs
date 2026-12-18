//! Vertical residency: block data outside the vertical render distance is dropped and
//! requested again when the camera comes back, so a loaded column costs only the sections
//! near the camera rather than its whole height.
//!
//! Meshing already follows the same window ([`meshing`]); this module bounds the storage the
//! mesh is built from. Dropping is budgeted per call and walks columns with a cursor, so a
//! large drop never stalls a frame. Every dropped section is remembered until it is resident
//! again, which is what makes the window safe to move: nothing is lost silently.

use super::*;

/// Sections kept beyond the meshing window before their data is dropped. The slack means
/// climbing or descending a few blocks does not re-request the sections just behind.
pub const RESIDENCY_MARGIN_SECTIONS: i32 = 2;

impl WorldStream {
    /// Drops block data below or above the vertical window and asks again for sections that
    /// came back inside it. Returns the number of sections this call dropped.
    pub fn maintain_vertical_residency(&mut self, budget: usize) -> usize {
        // Far-terrain summaries are built from whole columns, so data is kept while any summary
        // is still in flight. Between sweeps the window applies exactly as it does without far
        // terrain: previously this returned unconditionally whenever far terrain was enabled,
        // which is the default on a phone, so the vertical render distance never bounded memory
        // at all.
        if budget == 0 || (self.far_terrain_enabled() && !self.far_summaries_idle()) {
            return 0;
        }
        let window = self.vertical_mesh_window;
        if window == i32::MAX {
            return 0;
        }
        let anchor = self.authority.resolved_server_position().position;
        let camera_section_y = floor_to_i32(anchor[1]).div_euclid(16);
        // Sections only fall outside the window when the camera crosses a section boundary,
        // so a sweep is skipped on every frame spent inside one. That keeps walking free of
        // the whole-column scan, which allocated per column and ran every frame.
        let dropped = if camera_section_y == self.vertical_residency_section_y {
            0
        } else {
            let limit = window.saturating_add(RESIDENCY_MARGIN_SECTIONS);
            let (dropped, finished) = self.drop_sections_outside(camera_section_y, limit, budget);
            if finished {
                // An unfinished sweep keeps its section and cursor, so the next frame resumes
                // it rather than restarting a large drop from the first column.
                self.vertical_residency_section_y = camera_section_y;
                self.vertical_residency_cursor = None;
            }
            dropped
        };
        self.request_evicted_sections(camera_section_y, window, budget);
        dropped
    }

    /// Visits resident columns from the cursor, dropping up to `budget` sections outside the
    /// window. Columns keep their data while any of their sections is inside it. Returns the
    /// number dropped and whether the whole column set was visited.
    fn drop_sections_outside(
        &mut self,
        camera_section_y: i32,
        limit: i32,
        budget: usize,
    ) -> (usize, bool) {
        let mut dropped = 0;
        let mut evicted: Vec<SubChunkKey> = Vec::new();
        let column_count = self.resident.columns().count();
        let mut cursor = self.vertical_residency_cursor;
        let mut examined = 0;
        while dropped < budget && examined < column_count {
            examined += 1;
            let Some(column) = self.resident.next_column(cursor) else {
                cursor = None;
                continue;
            };
            cursor = Some(column);
            let victims = {
                self.resident
                    .column(column)
                    .filter(|key| outside_section(key.y, camera_section_y, limit))
                    .take(budget - dropped)
                    .copied()
                    .collect::<Vec<_>>()
            };
            for victim in victims {
                if self.drop_section(victim) {
                    dropped += 1;
                    evicted.push(victim);
                }
            }
        }
        self.vertical_residency_cursor = cursor;
        if !evicted.is_empty() {
            // Overlapping neighbourhoods make the union far smaller than the sum, which is the
            // same reason a column unload marks once instead of 27 times per section.
            self.mark_changed_sources(&evicted, Instant::now());
        }
        (dropped, dropped < budget)
    }

    /// Removes one section's block data and its mesh, remembering it for the return trip.
    fn drop_section(&mut self, key: SubChunkKey) -> bool {
        if !self.resident.contains(&key) {
            return false;
        }
        let Ok(removed) = self.authority.apply_request_mode_air(key) else {
            self.record_normalization_error(NormalizationErrorReason::BlockMutationFailure);
            return false;
        };
        self.reconcile_block_crack_column(key.chunk());
        self.resident.remove(&key);
        if removed.is_some() {
            self.refresh_block_entity_visuals_for_sub_chunk(key);
        }
        self.vertical_evicted.insert(key);
        // The caller marks the dependents of the whole sweep once. Marking here made every
        // evicted section invalidate its own 27-neighbourhood, so a sweep over a few hundred
        // sections became a five-figure remesh burst.
        true
    }

    /// Requests evicted sections that are inside the window again and not already expected.
    fn request_evicted_sections(&mut self, camera_section_y: i32, window: i32, budget: usize) {
        if self.vertical_evicted.is_empty() {
            return;
        }
        let mut asked = 0;
        let mut settled = Vec::new();
        for key in std::mem::take(&mut self.vertical_evicted) {
            if self.resident.contains(&key) {
                // The server sent it before the request: nothing left to ask for.
                continue;
            }
            if outside_section(key.y, camera_section_y, window.saturating_mul(4)) {
                // Far outside the window: forget it and re-evaluate if the camera returns.
                continue;
            }
            if asked < budget
                && !outside_section(key.y, camera_section_y, window)
                && !self.requests.is_expected(key)
            {
                self.enqueue_request(key.chunk(), key.y, 1, None);
                asked += 1;
            }
            settled.push(key);
        }
        self.vertical_evicted.extend(settled);
    }
}

/// Whether a section sits more than `limit` sections from the camera's section.
fn outside_section(section_y: i32, camera_section_y: i32, limit: i32) -> bool {
    (section_y as i64 - camera_section_y as i64).abs() > i64::from(limit)
}
