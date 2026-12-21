//! Native dimension switching and destination terrain presentation are separate waits.

use crate::runtime::network::resource_packs::PackApplication;
use client_runtime::network::NetworkHandle;
use std::time::Duration;

use client_ui::ui_runtime::presentation::startup::StartupReadinessInput;
use render_model::VisibilityDiagnosticSnapshot;

use super::*;
use client_session::PacketSendError;

pub(super) struct LoadingObservation {
    pub restart: bool,
    pub menu_visible: bool,
    pub snapshot: VisibilityDiagnosticSnapshot,
    pub visible_rendered: usize,
    pub cohort: Option<chunk_pipeline::CohortProgress>,
    pub render_work_drained: bool,
    pub pipelines_ready: bool,
    pub now: Duration,
}

/// How long a still-streaming spawn view may hold the entry before the player is let in anyway,
/// so a server that never completes one cannot strand the loading screen.
const SPAWN_VIEW_HOLD_MILLIS: u64 = 20_000;

/// Whether a spawn view that is still streaming holds the entry.
///
/// Entering while the view streams drops the player onto the few columns already loaded, where
/// movement is blocked until the rest arrives. Holding the entry instead means they can move the
/// moment they arrive. The hold expires after [`SPAWN_VIEW_HOLD_MILLIS`], and a world that
/// reports no cohort at all (a local world, whose spawn streams after initialization) never
/// holds.
fn holds_for_spawn_view(
    cohort_target_complete: Option<bool>,
    loading_wait_millis: Option<u64>,
    transferring: bool,
) -> bool {
    !transferring
        && loading_wait_millis.is_some_and(|waited| waited < SPAWN_VIEW_HOLD_MILLIS)
        && cohort_target_complete == Some(false)
}

#[expect(
    clippy::print_stderr,
    reason = "the CINNABAR_LOADING_MILESTONE marker line is emitted on stderr"
)]
pub(super) fn prepare_loading(
    client_world: &mut ClientWorld,
    fatal_error: &mut Option<String>,
    presentation: &mut UiPresentationRuntime,
    runtime: &UiRuntime,
    diagnostics: &mut VisibilityDiagnosticsInput,
    network: &NetworkHandle<PackApplication>,
    observation: LoadingObservation,
) {
    if observation.restart {
        presentation.startup_mut().restart(
            diagnostics
                .frame_generation()
                .max(observation.snapshot.frame_generation),
        );
    }
    if observation.menu_visible && !client_world.dimension_transfer.active() {
        presentation.set_loading_stage(None);
        diagnostics.set_startup_probe_enabled(false);
        return;
    }
    let (connected, stream_work_drained) =
        client_world
            .stream
            .as_ref()
            .map_or((false, false), |stream| {
                let stats = stream.stats();
                let drained = stats.queued_decode_jobs == 0
                    && stats.in_flight_decode_jobs == 0
                    && stats.pending_light_jobs == 0
                    && stats.in_flight_light_jobs == 0
                    && stats.pending_mesh_jobs == 0
                    && stats.in_flight_mesh_jobs == 0
                    && stats.pending_retry_requests == 0
                    && stats.awaiting_sub_chunk_responses == 0
                    && stats.admitted_world_events == 0
                    && stats.admitted_heavy_events == 0
                    && stream.pending_request_work_count() == 0
                    && stream.outstanding_sub_chunk_count() == 0
                    && stream.pending_mesh_change_count() == 0
                    && stream.unacknowledged_mesh_count() == 0;
                (true, drained)
            });
    let loading = presentation.startup_mut().probe_enabled(connected);
    let transferring = client_world.dimension_transfer.active();
    let spawn_view_streaming = holds_for_spawn_view(
        observation
            .cohort
            .map(chunk_pipeline::CohortProgress::target_is_complete),
        presentation.startup().loading_wait_millis(),
        transferring,
    );
    let local_terrain_ready = loading
        && client_world.stream.as_ref().is_some_and(|stream| {
            if transferring {
                stream.dimension_transfer_presentable(stream.resolved_server_position().position)
            } else {
                stream.local_terrain_ready()
            }
        });
    // Release movement and loading End after the dimension handshake, presented
    // footing and a fresh GPU frame, without waiting for distant ticking columns.
    let (released, milestone) = presentation.startup_mut().observe_with_milestone(
        StartupReadinessInput {
            session_generation: runtime.session_id(),
            connected,
            diagnostics_frame_generation: diagnostics.frame_generation(),
            snapshot: observation.snapshot,
            visible_rendered: if transferring {
                0
            } else {
                observation.visible_rendered
            },
            local_terrain_ready,
            // Dragonfly's initial spawn streams after initialization, so startup
            // can release an empty drained view. A transfer instead waits for
            // destination footing before releasing local movement/loading End.
            cohort_target_complete: !transferring
                && observation.cohort.map_or_else(
                    || {
                        loading
                            && client_world
                                .stream
                                .as_ref()
                                .is_some_and(chunk_pipeline::WorldStream::startup_view_complete)
                    },
                    |status| status.target_is_complete(),
                ),
            stream_work_drained,
            render_work_drained: observation.render_work_drained,
            world_entry_held: {
                #[cfg(not(target_arch = "wasm32"))]
                {
                    runtime.session.experiences.holds_world_entry()
                }
                #[cfg(target_arch = "wasm32")]
                {
                    false
                }
            } || spawn_view_streaming
                || !observation.pipelines_ready
                || client_world.dimension_transfer.waiting_for_switch()
                || (client_world.dimension_transfer.active() && !local_terrain_ready),
        },
        u64::try_from(observation.now.as_millis()).unwrap_or(u64::MAX),
    );
    if let Some(milestone) = milestone {
        eprintln!("{milestone}");
    }
    // Spawn-first ordering outlives release only until the local columns have terrain.
    if released && let Some(stream) = client_world.stream.as_mut() {
        stream.finish_startup_priority();
    }
    if released && !presentation.startup_mut().completion_queued {
        let transfer_finished = if client_world.dimension_transfer.active() {
            match client_world.dimension_transfer.finish_presentation(network) {
                Ok(queued) => queued,
                Err(error) => {
                    record_transfer_send_error(fatal_error, error);
                    false
                }
            }
        } else {
            true
        };
        // An early transfer still owes the session its one-shot initialization.
        // Keep completion pending if either readiness command needs queue capacity.
        presentation.startup_mut().completion_queued =
            transfer_finished && network.finish_loading();
    }
    if released
        && presentation.startup_mut().completion_queued
        && !client_world.dimension_transfer.active()
    {
        bridge::join_profile::JoinProfile::current().ready_for_presentation();
    }
    diagnostics.set_startup_probe_enabled(presentation.startup_mut().probe_enabled(connected));
    presentation.set_loading_stage(if !connected {
        Some(LoadingStage::Connecting)
    } else if released && !client_world.dimension_transfer.active() {
        None
    } else if client_world.dimension_transfer.active() {
        Some(LoadingStage::ChangingDimension)
    } else {
        Some(LoadingStage::BuildingTerrain)
    });
}

fn record_transfer_send_error(fatal_error: &mut Option<String>, error: PacketSendError) {
    if error.is_closed() {
        record_fatal_error(fatal_error, format!("dimension transfer: {error}"));
    }
}

#[cfg(test)]
mod tests;

#[cfg(test)]
mod spawn_view_tests {
    use super::{SPAWN_VIEW_HOLD_MILLIS, holds_for_spawn_view};

    /// A server whose spawn view is still streaming holds entry, so the player arrives able to
    /// move, but the hold expires rather than stranding a server that never finishes.
    #[test]
    fn a_streaming_spawn_view_holds_the_entry_until_it_expires() {
        assert!(holds_for_spawn_view(Some(false), Some(0), false));
        assert!(!holds_for_spawn_view(
            Some(false),
            Some(SPAWN_VIEW_HOLD_MILLIS),
            false
        ));
        assert!(!holds_for_spawn_view(Some(true), Some(0), false));
        assert!(
            !holds_for_spawn_view(Some(false), Some(1_500), true),
            "a dimension transfer streams its own destination"
        );
        assert!(
            !holds_for_spawn_view(None, Some(0), false),
            "a local world's spawn streams after initialization"
        );
        assert!(
            !holds_for_spawn_view(Some(false), None, false),
            "nothing is held before the loading screen starts"
        );
    }
}
