#include "obsidian/core/frame_stats.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace obsidian::core {
namespace {

double percentile(const std::vector<double>& sorted, double fraction) {
    if (sorted.empty()) {
        return 0.0;
    }
    const double index = fraction * static_cast<double>(sorted.size() - 1);
    const auto lower = static_cast<std::size_t>(std::floor(index));
    const auto upper = static_cast<std::size_t>(std::ceil(index));
    const double weight = index - static_cast<double>(lower);
    return sorted[lower] * (1.0 - weight) + sorted[upper] * weight;
}

}  // namespace

void FrameHistory::record(double frame_ms) {
    if (frame_ms <= 0.0) {
        return;
    }
    samples_.push_back(frame_ms);
}

void FrameHistory::reset() { samples_.clear(); }

FrameSummary FrameHistory::summary() const {
    FrameSummary summary;
    if (samples_.empty()) {
        return summary;
    }
    std::vector<double> sorted = samples_;
    std::sort(sorted.begin(), sorted.end());
    summary.frames = sorted.size();
    double total = 0.0;
    for (const double value : sorted) {
        total += value;
    }
    summary.average_ms = total / static_cast<double>(sorted.size());
    summary.average_fps = summary.average_ms > 0.0 ? 1000.0 / summary.average_ms : 0.0;
    summary.median_ms = percentile(sorted, 0.5);
    summary.p95_ms = percentile(sorted, 0.95);
    summary.p99_ms = percentile(sorted, 0.99);
    const auto slow_count =
        std::max<std::size_t>(1, static_cast<std::size_t>(std::ceil(static_cast<double>(sorted.size()) * 0.01)));
    double slow_total = 0.0;
    for (std::size_t index = sorted.size() - slow_count; index < sorted.size(); ++index) {
        slow_total += sorted[index];
    }
    summary.one_percent_low_ms = slow_total / static_cast<double>(slow_count);
    summary.one_percent_low_fps =
        summary.one_percent_low_ms > 0.0 ? 1000.0 / summary.one_percent_low_ms : 0.0;
    summary.min_ms = sorted.front();
    summary.max_ms = sorted.back();
    return summary;
}

std::string format_summary(const FrameSummary& summary) {
    char buffer[320];
    std::snprintf(buffer, sizeof(buffer),
                  "frames=%llu avg=%.2fms (%.1f fps) p50=%.2f p95=%.2f p99=%.2f 1%%low=%.2fms "
                  "(%.1f fps) min=%.2f max=%.2f",
                  static_cast<unsigned long long>(summary.frames), summary.average_ms,
                  summary.average_fps, summary.median_ms, summary.p95_ms, summary.p99_ms,
                  summary.one_percent_low_ms, summary.one_percent_low_fps, summary.min_ms,
                  summary.max_ms);
    return buffer;
}

}  // namespace obsidian::core
