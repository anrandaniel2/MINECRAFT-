use super::frame_budget::{
    FrameBudget, MAX_ROWS, ROW_CHOICES, per_frame, sampled_window, share,
};
use super::lines::Column;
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
    assert_eq!(rows.len(), 6);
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
    // The header, one row per retained stage, the limiter and the hitch counters.
    let rows = rows(&budget);
    assert_eq!(rows.len(), MAX_ROWS + 3);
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
        sampled_window(Duration::from_secs(300), Duration::from_millis(100_500), since),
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
    assert_eq!(rows.len(), 5);
    assert!(rows[0].starts_with("Frame CPU: 1.00 s, 50 frames"));
    assert!(rows[1].starts_with(" main_frame"));
    assert!(rows[1].contains("8.00 ms/f"));
    assert!(rows[1].contains("40%"));
    assert!(rows[2].starts_with(" main_update"));
    assert!(rows[3].starts_with("Limiter: "));
    assert!(rows[4].starts_with("Hitches: "));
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
    assert!(rows(&budget)[3].contains("waiting 15.00 ms/f"));

    budget.record_gpu(Duration::from_millis(40));
    budget.rank(&profile(
        Duration::from_secs(1),
        &[
            (RuntimeStage::MainFrame, sample(60, 120.0)),
            (RuntimeStage::MainUpdate, sample(60, 120.0)),
        ],
    ));
    assert!(rows(&budget)[3].contains("GPU 40.00 ms/f over CPU 2.00 ms/f"));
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

/// A hidden or profiler-less section draws nothing rather than a stale interval.
#[test]
fn a_hidden_section_draws_no_rows() {
    assert!(rows(&FrameBudget::default()).is_empty());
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
