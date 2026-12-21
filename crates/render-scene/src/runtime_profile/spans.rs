//! Cross-system runtime stage spans and the profiler's per-stage timer handle.
use std::time::Duration;

use bevy::prelude::{Res, ResMut, Resource};
use web_time::Instant;

use super::record_elapsed;
use super::thread_cpu::{ThreadCpuProfiler, ThreadCpuStart};
use super::{RuntimeStage, RuntimeStageProfileState, RuntimeStageProfiler};

/// Open spans timed across several systems, indexed by [`RuntimeStage`].
#[derive(Resource, Debug)]
pub struct RuntimeStageSpans {
    pub(super) open: [Option<(Instant, u64)>; RuntimeStage::ALL.len()],
    /// Each stage's most recently closed span.
    pub(super) last: [Duration; RuntimeStage::ALL.len()],
    pub(super) cpu_open: [Option<ThreadCpuStart>; RuntimeStage::ALL.len()],
    pub(super) cpu_last: [Option<(std::thread::ThreadId, Duration)>; RuntimeStage::ALL.len()],
    #[cfg(any(test, feature = "alloc-stats"))]
    pub(super) allocations: [Option<test_alloc::Allocations>; RuntimeStage::ALL.len()],
}

#[cfg(any(test, feature = "publication-test-support"))]
impl RuntimeStageSpans {
    /// Reports whether a stage has started but has not yet closed.
    pub fn is_open(&self, stage: RuntimeStage) -> bool {
        self.open[stage as usize].is_some()
    }
}

impl Default for RuntimeStageSpans {
    fn default() -> Self {
        Self {
            open: [None; RuntimeStage::ALL.len()],
            last: [Duration::ZERO; RuntimeStage::ALL.len()],
            cpu_open: [None; RuntimeStage::ALL.len()],
            cpu_last: [None; RuntimeStage::ALL.len()],
            #[cfg(any(test, feature = "alloc-stats"))]
            allocations: [None; RuntimeStage::ALL.len()],
        }
    }
}

/// Opens the span of stage `S` (a `RuntimeStage as usize`); pair with [`end_stage_span`].
pub fn begin_stage_span<const S: usize>(
    spans: Option<ResMut<RuntimeStageSpans>>,
    profiler: Option<Res<RuntimeStageProfiler>>,
) {
    if let Some(mut spans) = spans {
        spans.open[S] = Some((
            Instant::now(),
            profiler.as_ref().map_or(0, |profiler| profiler.frame_id()),
        ));
        // The clock is installed for the whole session so the debug overlay can start sampling
        // later, but only a sampling profiler reads it.
        spans.cpu_open[S] = profiler
            .as_ref()
            .filter(|profiler| profiler.enabled())
            .and_then(|profiler| profiler.state.thread_cpu.get())
            .and_then(ThreadCpuProfiler::start);
        #[cfg(any(test, feature = "alloc-stats"))]
        {
            spans.allocations[S] = Some(test_alloc::global_allocations());
        }
    }
}

/// Closes the span of stage `S` and records its wall time.
pub fn end_stage_span<const S: usize>(
    profiler: Option<Res<RuntimeStageProfiler>>,
    spans: Option<ResMut<RuntimeStageSpans>>,
) {
    let Some(mut spans) = spans else {
        return;
    };
    let Some((started, frame_id)) = spans.open[S].take() else {
        return;
    };
    let elapsed = started.elapsed();
    spans.last[S] = elapsed;
    let cpu = spans.cpu_open[S]
        .take()
        .and_then(|start| profiler.as_ref()?.state.thread_cpu.get()?.elapsed(start));
    spans.cpu_last[S] = cpu.map(|cpu| (std::thread::current().id(), cpu));
    if let Some(profiler) = profiler
        && profiler.active()
    {
        #[cfg(any(test, feature = "alloc-stats"))]
        if let Some(before) = spans.allocations[S].take() {
            profiler
                .state
                .allocations
                .record_global_since(RuntimeStage::ALL[S], before);
        }
        record_elapsed(
            &profiler.state,
            frame_id,
            RuntimeStage::ALL[S],
            started,
            elapsed,
            cpu,
        );
    }
}

/// Closes the render-frame span, excluding the drawable-acquisition wait inside it.
pub fn end_render_frame_span(
    profiler: Option<Res<RuntimeStageProfiler>>,
    spans: Option<ResMut<RuntimeStageSpans>>,
) {
    const FRAME: usize = RuntimeStage::RenderFrame as usize;
    const SURFACE: usize = RuntimeStage::SurfacePreparation as usize;
    let Some(mut spans) = spans else {
        return;
    };
    let Some((started, _)) = spans.open[FRAME].take() else {
        return;
    };
    let wait = std::mem::take(&mut spans.last[SURFACE]);
    let elapsed = render_frame_elapsed(started, Instant::now(), wait);
    spans.last[FRAME] = elapsed;
    let cpu = spans.cpu_open[FRAME].take().and_then(|start| {
        let total = profiler.as_ref()?.state.thread_cpu.get()?.elapsed(start)?;
        super::thread_cpu::excluding_wait(total, wait, spans.cpu_last[SURFACE].take())
    });
    if let Some(profiler) = profiler
        && profiler.active()
    {
        #[cfg(any(test, feature = "alloc-stats"))]
        if let Some(before) = spans.allocations[FRAME].take() {
            profiler
                .state
                .allocations
                .record_global_since(RuntimeStage::RenderFrame, before);
        }
        record_elapsed(
            &profiler.state,
            profiler.frame_id(),
            RuntimeStage::RenderFrame,
            started,
            elapsed,
            cpu,
        );
    }
}

#[must_use]
pub struct RuntimeStageTimer<'a> {
    pub(super) state: Option<&'a RuntimeStageProfileState>,
    pub(super) stage: RuntimeStage,
    pub(super) frame_id: u64,
    pub(super) started: Option<Instant>,
    pub(super) cpu_started: Option<ThreadCpuStart>,
    #[cfg(any(test, feature = "alloc-stats"))]
    pub(super) allocations: Option<crate::runtime_profile_alloc::ThreadSnapshot>,
}

impl Drop for RuntimeStageTimer<'_> {
    fn drop(&mut self) {
        if let (Some(state), Some(started)) = (self.state, self.started) {
            #[cfg(any(test, feature = "alloc-stats"))]
            if let Some(before) = self.allocations {
                state.allocations.record_since(self.stage, before);
            }
            let elapsed = started.elapsed();
            let cpu = self
                .cpu_started
                .and_then(|start| state.thread_cpu.get()?.elapsed(start));
            record_elapsed(state, self.frame_id, self.stage, started, elapsed, cpu);
        }
    }
}

/// Time from `started` to `now`, less the acquisition wait measured inside it.
pub(super) fn render_frame_elapsed(started: Instant, now: Instant, wait: Duration) -> Duration {
    now.saturating_duration_since(started).saturating_sub(wait)
}
