// Frame timing: averages, percentiles and the benchmark report.
//
// Benchmarks must be measurements, so this records every frame time (not just an average), reports
// p50/p95/p99 and 1% lows, and prints the hardware, backend, resolution and settings the numbers were
// taken with. The benchmark tool and the in-game overlay read the same recorder.
#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace obsidian::core {

struct FrameSummary {
    std::uint64_t frames = 0;
    double average_ms = 0.0;
    double average_fps = 0.0;
    double median_ms = 0.0;
    double p95_ms = 0.0;
    double p99_ms = 0.0;
    // Mean of the slowest 1% of frames, the stutter metric.
    double one_percent_low_ms = 0.0;
    double one_percent_low_fps = 0.0;
    double min_ms = 0.0;
    double max_ms = 0.0;
};

class FrameHistory {
public:
    explicit FrameHistory(std::size_t capacity = 36000) { samples_.reserve(capacity); }

    void record(double frame_ms);
    void reset();
    [[nodiscard]] FrameSummary summary() const;
    [[nodiscard]] const std::vector<double>& samples() const noexcept { return samples_; }
    [[nodiscard]] std::size_t size() const noexcept { return samples_.size(); }
    [[nodiscard]] double last_ms() const noexcept { return samples_.empty() ? 0.0 : samples_.back(); }

private:
    std::vector<double> samples_;
};

// Exponential moving average used by the on-screen counter so the number does not flicker.
class SmoothedValue {
public:
    explicit SmoothedValue(double alpha = 0.05) : alpha_(alpha) {}
    void push(double value) { value_ = value_ + (value - value_) * alpha_; }
    [[nodiscard]] double value() const noexcept { return value_; }

private:
    double alpha_;
    double value_ = 0.0;
};

// One line per benchmark run, in a stable format so two runs can be diffed.
[[nodiscard]] std::string format_summary(const FrameSummary& summary);

}  // namespace obsidian::core
