//! CPU stage attribution for the debug overlay: which pipeline stages own the frame budget.
//!
//! The overlay is the reader of the profiler's one-second interval while it shows these
//! rows, so a player can find the bottleneck on their own hardware without relaunching the
//! client with `CINNABAR_STAGE_PROFILE=1`.

use std::{
    fmt::{self, Write},
    time::Duration,
};

use render_scene::{
    RuntimeStage, RuntimeStageProfileSnapshot, RuntimeStageProfiler, RuntimeStageSample,
    SlowFrameCounts,
};

use super::{Column, FRAME_TIMING_WINDOW};

/// One sample per [`RuntimeStage`], indexed by the stage's discriminant.
type Samples = [RuntimeStageSample; RuntimeStage::ALL.len()];

/// Most stages ranked from one interval; the chord shows a prefix of this list.
pub(super) const MAX_ROWS: usize = 16;

/// Row counts the overlay's chord cycles through, cheapest first.
pub(super) const ROW_CHOICES: [usize; 3] = [6, 10, MAX_ROWS];

const MAIN_FRAME: usize = RuntimeStage::MainFrame as usize;
const PACING_WAIT: usize = RuntimeStage::InputPacingWait as usize;
const RENDER_FRAME: usize = RuntimeStage::RenderFrame as usize;

/// The last claimed sampling interval, ranked by wall time, and the rows it formats.
pub(super) struct FrameBudget {
    samples: Samples,
    /// Indices into [`RuntimeStage::ALL`], slowest first.
    ranked: [Option<usize>; MAX_ROWS],
    interval: Duration,
    frames: u64,
    /// The newest GPU frame's own span, which usually trails the CPU stages by a few frames.
    gpu: Option<Duration>,
    hitches: Option<SlowFrameCounts>,
    rows: usize,
    shown: bool,
    /// Whether a profiler was offered since the overlay opened.
    profiler: bool,
    /// Whether an interval has been claimed since sampling started.
    claimed: bool,
    /// Whether this overlay turned sampling on, and what the session ran with before.
    sampling: bool,
    restore: bool,
    /// Session time at which this overlay started sampling, when the session was not already.
    since: Option<Duration>,
}

impl Default for FrameBudget {
    /// Starts shown, because finding the bottleneck is the reason to open the overlay.
    fn default() -> Self {
        Self {
            samples: std::array::from_fn(|_| RuntimeStageSample::default()),
            ranked: [None; MAX_ROWS],
            interval: Duration::ZERO,
            frames: 0,
            gpu: None,
            hitches: None,
            rows: ROW_CHOICES[0],
            shown: true,
            profiler: false,
            claimed: false,
            sampling: false,
            restore: false,
            since: None,
        }
    }
}

impl FrameBudget {
    /// Whether the overlay draws these rows.
    pub(super) const fn is_shown(&self) -> bool {
        self.shown
    }

    /// Shows or hides the rows and reports the new state.
    pub(super) fn toggle(&mut self) -> bool {
        self.shown = !self.shown;
        self.shown
    }

    /// Advances the displayed row count through [`ROW_CHOICES`] and returns the new count.
    pub(super) fn cycle_rows(&mut self) -> usize {
        let next = ROW_CHOICES
            .iter()
            .position(|choice| *choice > self.rows)
            .unwrap_or(0);
        self.rows = ROW_CHOICES[next];
        self.rows
    }

    /// Starts or stops aggregate sampling, restoring what the session ran with.
    ///
    /// Sampling costs a clock read and one short lock per timed stage, so it runs only while
    /// these rows are on screen.
    pub(super) fn request_sampling(
        &mut self,
        profiler: Option<&RuntimeStageProfiler>,
        wanted: bool,
        elapsed: Duration,
    ) {
        let Some(profiler) = profiler else {
            self.profiler = false;
            return;
        };
        self.profiler = true;
        if wanted == self.sampling {
            return;
        }
        if wanted {
            self.restore = profiler.enabled();
            self.since = (!self.restore).then_some(elapsed);
            profiler.set_enabled(true);
        } else {
            profiler.set_enabled(self.restore);
            self.claimed = false;
            self.since = None;
        }
        self.sampling = wanted;
    }

    /// Claims the profiler's reporting interval; the previous rows stand until one is due.
    pub(super) fn claim(&mut self, profiler: &RuntimeStageProfiler, elapsed: Duration) {
        self.hitches = profiler.slow_frame_counts();
        self.gpu = profiler
            .latest_pass_frame()
            .and_then(|frame| frame.get(RuntimeStage::GpuFrame));
        let Some(mut snapshot) = profiler.take_snapshot_if_due(FRAME_TIMING_WINDOW) else {
            return;
        };
        // The profiler measures its first interval from startup, but sampling began only when
        // these rows appeared, so that shorter window is the one the samples cover.
        if let Some(since) = self.since.take() {
            let Some(window) = sampled_window(snapshot.interval, elapsed, since) else {
                return;
            };
            snapshot.interval = window;
        }
        self.rank(&snapshot);
    }

    /// Orders the interval's CPU stages by wall time and keeps its frame count.
    pub(super) fn rank(&mut self, snapshot: &RuntimeStageProfileSnapshot) {
        self.samples = snapshot.samples;
        self.ranked = [None; MAX_ROWS];
        self.interval = snapshot.interval;
        self.frames = snapshot.samples[MAIN_FRAME].count;
        for (stage, sample) in RuntimeStage::ALL
            .into_iter()
            .zip(snapshot.samples.iter().copied())
        {
            // GPU passes are measured as pass latency; the overlay reports them separately.
            if sample.count == 0 || stage.gpu_index().is_some() {
                continue;
            }
            self.insert(stage, sample.total);
        }
        self.claimed = true;
    }

    /// Keeps the slowest stages in descending order, dropping the cheapest.
    fn insert(&mut self, stage: RuntimeStage, total: Duration) {
        let samples = &self.samples;
        let mut position = None;
        for (index, kept) in self.ranked.iter().enumerate() {
            if kept.is_none_or(|kept| total > samples[kept].total) {
                position = Some(index);
                break;
            }
        }
        let Some(position) = position else {
            return;
        };
        for next in (position + 1..MAX_ROWS).rev() {
            self.ranked[next] = self.ranked[next - 1];
        }
        self.ranked[position] = Some(stage as usize);
    }

    /// Appends the ranking, the limiter verdict and the session's hitch counters.
    ///
    /// Nothing is drawn while the rows are hidden or no profiler was offered, so a stale
    /// interval never outlives the sampling it came from.
    pub(super) fn append(&self, column: &mut Column<'_>) {
        if !self.shown || !self.profiler {
            return;
        }
        if !self.claimed {
            column.push("Frame CPU: sampling 1 s interval...");
            return;
        }
        column.push_with(|row| {
            write!(row, "Frame CPU: {:.2} s", self.interval.as_secs_f64())?;
            if self.frames == 0 {
                row.push_str(", frames unavailable");
                Ok(())
            } else {
                write!(row, ", {} frames", self.frames)
            }
        });
        for index in self.ranked.iter().flatten().take(self.rows) {
            let stage = RuntimeStage::ALL[*index];
            let sample = self.samples[*index];
            column.push_with(|row| {
                write!(
                    row,
                    " {:<20} {:>5.2} ms/f {:>3.0}%",
                    stage.name(),
                    per_frame(sample.total, self.frames),
                    share(sample.total, self.interval),
                )?;
                if sample.thread_cpu_count != 0 {
                    write!(row, " cpu {:>5.2}", per_frame(sample.thread_cpu_total, self.frames))?;
                }
                Ok(())
            });
        }
        column.push_with(|row| self.write_limiter(row));
        column.push_with(|row| self.write_hitches(row));
    }

    /// Reports the newest GPU frame for tests that need a verdict without a renderer.
    #[cfg(test)]
    pub(super) fn record_gpu(&mut self, gpu: Duration) {
        self.gpu = Some(gpu);
    }

    /// Names the resource the interval waited on, from the stages it measured.
    ///
    /// The CPU side is the longer of the main world's frame without its deliberate wait and
    /// the render world's frame, because either can hold up the next one.
    fn write_limiter(&self, row: &mut String) -> fmt::Result {
        let wait = per_frame(self.samples[PACING_WAIT].total, self.frames);
        let main = per_frame(self.samples[MAIN_FRAME].total, self.frames);
        let render = per_frame(self.samples[RENDER_FRAME].total, self.frames);
        let cpu = (main - wait).max(0.0).max(render);
        let gpu = self.gpu.map_or(0.0, |gpu| gpu.as_secs_f64() * 1_000.0);
        row.push_str("Limiter: ");
        if wait > 0.5 && wait >= cpu {
            write!(row, "waiting {wait:.2} ms/f (vsync or cap)")
        } else if gpu > 1.0 && gpu > cpu * 1.15 {
            write!(row, "GPU {gpu:.2} ms/f over CPU {cpu:.2} ms/f")
        } else if let Some(stage) = self
            .ranked
            .iter()
            .flatten()
            .map(|index| RuntimeStage::ALL[*index])
            .find(|stage| *stage != RuntimeStage::MainFrame)
        {
            write!(row, "CPU {cpu:.2} ms/f, mostly {}", stage.name())
        } else {
            write!(row, "CPU {cpu:.2} ms/f")
        }
    }

    /// Reports cumulative attribution counts, which the profiler keeps without sampling.
    fn write_hitches(&self, row: &mut String) -> fmt::Result {
        match &self.hitches {
            Some(hitches) => write!(
                row,
                "Hitches: {} slow / {} hitch / {} hard (session)",
                hitches.slow, hitches.hitches, hitches.hard_hitches
            ),
            None => {
                row.push_str("Hitches: unavailable");
                Ok(())
            }
        }
    }
}

/// The window a claimed interval covers, or `None` while this overlay has not sampled a full one.
///
/// The profiler measures its first interval from startup; sampling that this overlay started
/// itself covers only the time since it did, and samples drawn before then would understate
/// every share.
pub(super) fn sampled_window(
    interval: Duration,
    elapsed: Duration,
    since: Duration,
) -> Option<Duration> {
    let sampled = elapsed.saturating_sub(since);
    (sampled >= FRAME_TIMING_WINDOW).then(|| interval.min(sampled))
}

/// Milliseconds of one stage per rendered frame.
pub(super) fn per_frame(total: Duration, frames: u64) -> f64 {
    total.as_secs_f64() * 1_000.0 / frames.max(1) as f64
}

/// Percentage of the reported interval spent inside one stage, including nested spans.
pub(super) fn share(total: Duration, interval: Duration) -> f64 {
    let interval = interval.as_secs_f64();
    if interval <= 0.0 {
        return 0.0;
    }
    total.as_secs_f64() / interval * 100.0
}
