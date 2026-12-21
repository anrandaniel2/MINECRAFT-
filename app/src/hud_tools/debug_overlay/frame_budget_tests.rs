use super::frame_budget::{FrameBudget, MAX_ROWS, ROW_CHOICES, per_frame, sampled_window, share};
use super::lines::Column;
use render::FramePacing;
use render_model::FrameRate;
use render_scene::{
    RuntimeStage, RuntimeStageProfileSnapshot, RuntimeStageProfiler, RuntimeStageSample,
};
use std::time::Duration;

/// One stage sample as the profiler accumulates it.
fn sample(count: u64, millis: f64) -> RuntimeStageSample {
    RuntimeStageSample {
        count,
        total: Duration::from_secs_f64(millis / 1_000.0),
        maximum: Duration::from_secs_f64(millis / 1_000.0),
        thread_cpu_count: 0,
        thread_cpu_total: Duration::ZERO,
        thread_cpu_maximum: Duration::ZERO,
    }
}

/// An interval holding only the stages a test supplies.
fn profile(
    interval: Duration,
    stages: &[(RuntimeStage, RuntimeStageSample)],
) -> RuntimeStageProfileSnapshot {
    let mut samples = std::array::from_fn(|_| RuntimeStageSample::default());
    for (stage, sample) in stages {
        samples[*stage as usize] = *sample;
    }
    RuntimeStageProfileSnapshot { interval, samples }
}

/// A shown budget that believes a profiler is present, as the running client's always is.
fn enabled_budget() -> FrameBudget {
    let profiler = RuntimeStageProfiler::for_gameplay(false, None);
    let mut budget = FrameBudget::default();
    budget.request_sampling(Some(&profiler), true, Duration::ZERO);
    budget
}

/// The rows the budget formats into the overlay's right column.
fn rows(budget: &FrameBudget) -> Vec<String> {
    let mut spare = Vec::new();
    let mut column = Column::new(Vec::new(), &mut spare);
    budget.append(&mut column);
    column.finish()
}

/// The one row a test expects, so row order stays free to change.
fn row_with<'a>(rows: &'a [String], prefix: &str) -> &'a str {
    rows.iter()
        .find(|row| row.starts_with(prefix))
        .unwrap_or_else(|| panic!("no row starts with {prefix:?} in {rows:?}"))
}

/// CPU stages rank by wall time, while GPU passes stay in the separate GPU row.
#[test]
fn the_budget_ranks_cpu_stages_and_skips_gpu_passes() {
    let mut budget = enabled_budget();
    budget.rank(&profile(
        Duration::from_secs(1),
        &[
            (RuntimeStage::MainFrame, sample(60, 60.0)),
            (RuntimeStage::MainUpdate, sample(60, 30.0)),
            (RuntimeStage::UiPreparation, sample(60, 12.0)),
            (RuntimeStage::GpuOpaque, sample(60, 90.0)),
        ],
    ));
    let rows = rows(&budget);
    // The header, three stages, the cycle, handoff and threads splits, the limiter, the
    // hitches and the pacing policy.
    assert_eq!(rows.len(), 10);
    assert!(rows[1].starts_with(" main_frame"));
    assert!(rows[2].starts_with(" main_update"));
    assert!(rows[3].starts_with(" ui_preparation"));
    assert!(rows.iter().all(|row| !row.contains("gpu_opaque")));
}

/// A crowded interval keeps the slowest rows and drops the rest.
#[test]
fn the_ranking_keeps_only_the_slowest_rows() {
    let mut budget = enabled_budget();
    let stages: Vec<(RuntimeStage, RuntimeStageSample)> = RuntimeStage::ALL
        .into_iter()
        .filter(|stage| stage.gpu_index().is_none())
        .take(MAX_ROWS + 4)
        .enumerate()
        .map(|(index, stage)| (stage, sample(10, index as f64 + 1.0)))
        .collect();
    budget.rank(&profile(Duration::from_secs(1), &stages));
    // The header, one row per retained stage and the six summary rows.
    let rows = rows(&budget);
    assert_eq!(rows.len(), MAX_ROWS + 7);
    let slowest = stages[stages.len() - 1].0.name();
    assert!(rows[1].starts_with(&format!(" {slowest}")));
    // Totals rise by one millisecond per stage, so the last kept row holds the fifth.
    let cheapest_kept = stages[4].0.name();
    assert!(rows[MAX_ROWS].starts_with(&format!(" {cheapest_kept}")));
}

/// The first claimed interval is narrowed to the time this overlay sampled itself.
#[test]
fn the_first_interval_covers_only_the_measured_window() {
    let since = Duration::from_secs(100);
    assert_eq!(
        sampled_window(Duration::from_secs(300), Duration::from_secs(101), since),
        Some(Duration::from_secs(1))
    );
    assert_eq!(
        sampled_window(Duration::from_secs(1), Duration::from_secs(140), since),
        Some(Duration::from_secs(1))
    );
    assert_eq!(
        sampled_window(
            Duration::from_secs(300),
            Duration::from_millis(100_500),
            since
        ),
        None
    );
}

/// Per-frame cost divides by the interval's frame count and the share covers its wall time.
#[test]
fn per_frame_cost_and_share_normalize_one_interval() {
    assert!((per_frame(Duration::from_millis(800), 50) - 16.0).abs() < 1e-9);
    assert!((per_frame(Duration::ZERO, 0) - 0.0).abs() < 1e-9);
    assert!((share(Duration::from_millis(800), Duration::from_secs(1)) - 80.0).abs() < 1e-9);
    assert!((share(Duration::from_millis(800), Duration::ZERO) - 0.0).abs() < 1e-9);
}

/// The section formats a header, the ranked stages, the limiter and the hitch counters.
#[test]
fn rows_report_the_ranking_and_the_limiter() {
    let mut budget = enabled_budget();
    budget.rank(&profile(
        Duration::from_secs(1),
        &[
            (RuntimeStage::MainFrame, sample(50, 400.0)),
            (RuntimeStage::MainUpdate, sample(50, 200.0)),
        ],
    ));
    let rows = rows(&budget);
    assert_eq!(rows.len(), 9);
    assert!(rows[0].starts_with("Frame CPU: 1.00 s, 50 frames"));
    assert!(rows[1].starts_with(" main_frame"));
    assert!(rows[1].contains("8.00 ms/f"));
    assert!(rows[1].contains("40%"));
    assert!(rows[2].starts_with(" main_update"));
    assert!(row_with(&rows, "Limiter: ").contains("CPU "));
}

/// Waiting for the display outranks a cheap CPU frame in the limiter verdict.
#[test]
fn a_display_wait_is_named_instead_of_the_cpu_work() {
    let mut budget = enabled_budget();
    budget.rank(&profile(
        Duration::from_secs(1),
        &[
            (RuntimeStage::MainFrame, sample(60, 1_000.0)),
            (RuntimeStage::InputPacingWait, sample(60, 900.0)),
        ],
    ));
    assert!(row_with(&rows(&budget), "Limiter: ").contains("waiting 15.00 ms/f"));

    budget.record_gpu(Duration::from_millis(40));
    budget.rank(&profile(
        Duration::from_secs(1),
        &[
            (RuntimeStage::MainFrame, sample(60, 120.0)),
            (RuntimeStage::MainUpdate, sample(60, 120.0)),
        ],
    ));
    let limiter = rows(&budget);
    let limiter = row_with(&limiter, "Limiter: ");
    assert!(
        limiter.contains("GPU 40.00 ms/f over CPU 2.00 ms/f"),
        "{limiter}"
    );
}

/// The cycle row splits the interval's average frame into its measured spans and the rest.
#[test]
fn the_cycle_row_splits_the_average_frame() {
    let mut budget = enabled_budget();
    // Twenty frames in a second are 50 ms each: 30 ms waiting, 15 ms of frame, 5 ms elsewhere.
    budget.rank(&profile(
        Duration::from_secs(1),
        &[
            (RuntimeStage::MainFrame, sample(20, 300.0)),
            (RuntimeStage::InputPacingWait, sample(20, 600.0)),
        ],
    ));
    let rows = rows(&budget);
    let cycle = row_with(&rows, "Cycle: ");
    assert!(cycle.contains("50.00 ms (20.0 fps)"), "{cycle}");
    assert!(cycle.contains("wait 30.00"), "{cycle}");
    assert!(cycle.contains("main 15.00"), "{cycle}");
    assert!(cycle.contains("other 5.00"), "{cycle}");
}

/// The handoff row splits the input's age into the frame itself and the window after `Last`.
#[test]
fn the_handoff_row_names_the_window_after_last() {
    let mut budget = enabled_budget();
    // 4 ms of frame and 13 ms of input age leave 9 ms between `Last` and the handoff.
    budget.rank(&profile(
        Duration::from_secs(1),
        &[
            (RuntimeStage::MainFrame, sample(50, 200.0)),
            (RuntimeStage::InputAge, sample(50, 650.0)),
            (RuntimeStage::RenderFrame, sample(50, 300.0)),
            (RuntimeStage::SurfacePreparation, sample(50, 50.0)),
        ],
    ));
    let rows = rows(&budget);
    let handoff = row_with(&rows, "Handoff: ");
    assert!(handoff.contains("9.00 ms after Last"), "{handoff}");
    assert!(handoff.contains("render busy 7.00"), "{handoff}");
}

/// The left column's summary row carries the split even when the ranked rows are absent.
#[test]
fn the_left_summary_reports_the_frame_and_the_window_after_last() {
    let mut budget = enabled_budget();
    let mut row = String::new();
    assert!(
        budget.summary(&mut row) && row.starts_with("CPU: sampling"),
        "{row:?}"
    );
    budget.rank(&profile(
        Duration::from_secs(1),
        &[
            (RuntimeStage::MainFrame, sample(50, 200.0)),
            (RuntimeStage::InputAge, sample(50, 650.0)),
            (RuntimeStage::RenderFrame, sample(50, 400.0)),
        ],
    ));
    assert!(budget.summary(&mut row));
    assert!(row.contains("frame 4.00"), "{row}");
    assert!(row.contains("after Last 9.00"), "{row}");
    assert!(row.contains("render 8.00"), "{row}");
    let hidden = FrameBudget::default();
    assert!(
        !hidden.summary(&mut row),
        "no profiler offered means no summary"
    );
}

/// The threads row reports the helpers per frame and how long reclaim blocked the frame.
#[test]
fn the_threads_row_reports_the_worker_and_the_reclaim() {
    let mut budget = enabled_budget();
    budget.rank(&profile(
        Duration::from_secs(1),
        &[
            (RuntimeStage::MainFrame, sample(50, 500.0)),
            (RuntimeStage::RenderFrame, sample(50, 400.0)),
            (RuntimeStage::WorldService, sample(50, 150.0)),
            (RuntimeStage::WorldServiceReclaim, sample(50, 50.0)),
        ],
    ));
    let rows = rows(&budget);
    let threads = row_with(&rows, "Threads: ");
    assert!(threads.contains("render 8.00"), "{threads}");
    assert!(threads.contains("service 3.00"), "{threads}");
    assert!(threads.contains("reclaim 1.00"), "{threads}");
}

/// The pacing row names the policy the pacer applied, which explains a deliberate wait.
#[test]
fn the_pacing_row_names_the_policy_the_pacer_applied() {
    let mut budget = enabled_budget();
    budget.rank(&profile(
        Duration::from_secs(1),
        &[(RuntimeStage::MainFrame, sample(60, 60.0))],
    ));
    assert_eq!(row_with(&rows(&budget), "Pacing: "), "Pacing: unavailable");

    budget.set_pacing(Some(FramePacing {
        rate: FrameRate::from_hz(60),
        precise: true,
        display_sync: true,
    }));
    let capped = rows(&budget);
    let pacing = row_with(&capped, "Pacing: ");
    assert!(pacing.contains("cap 60.0 Hz"), "{pacing}");
    assert!(pacing.contains("display sync"), "{pacing}");
    assert!(pacing.contains("precise"), "{pacing}");

    budget.set_pacing(Some(FramePacing::default()));
    let uncapped = rows(&budget);
    let pacing = row_with(&uncapped, "Pacing: ");
    assert!(pacing.contains("cap none"), "{pacing}");
    assert!(pacing.contains("free running"), "{pacing}");
}

/// Hiding the rows stops sampling, and a session that sampled already keeps sampling.
#[test]
fn sampling_follows_the_frame_budget_rows() {
    let profiler = RuntimeStageProfiler::for_gameplay(false, None);
    let mut budget = FrameBudget::default();
    assert!(budget.is_shown());
    budget.request_sampling(Some(&profiler), true, Duration::ZERO);
    assert!(profiler.enabled());
    budget.request_sampling(Some(&profiler), false, Duration::from_secs(1));
    assert!(!profiler.enabled());
    assert!(!profiler.claims_report_interval());

    let requested = RuntimeStageProfiler::for_gameplay(true, None);
    let mut budget = FrameBudget::default();
    budget.request_sampling(Some(&requested), true, Duration::ZERO);
    budget.request_sampling(Some(&requested), false, Duration::from_secs(1));
    assert!(requested.enabled());
}

/// A hidden section draws nothing; a profiler-less one names why it cannot draw.
#[test]
fn a_hidden_section_draws_no_rows() {
    assert_eq!(
        rows(&FrameBudget::default()),
        ["Frame CPU: profiler unavailable"]
    );
    let mut budget = enabled_budget();
    budget.rank(&profile(
        Duration::from_secs(1),
        &[(RuntimeStage::MainFrame, sample(60, 60.0))],
    ));
    assert!(!rows(&budget).is_empty());
    assert!(!budget.toggle());
    assert!(rows(&budget).is_empty());
}

/// The row chord cycles the visible prefix through every choice and wraps.
#[test]
fn the_rows_chord_cycles_the_row_budget() {
    let mut budget = FrameBudget::default();
    assert_eq!(budget.cycle_rows(), ROW_CHOICES[1]);
    assert_eq!(budget.cycle_rows(), ROW_CHOICES[2]);
    assert_eq!(budget.cycle_rows(), ROW_CHOICES[0]);
}
