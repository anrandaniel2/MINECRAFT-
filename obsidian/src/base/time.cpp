#include "obsidian/base/time.hpp"

#include <algorithm>
#include <array>
#include <chrono>

namespace obsidian::base {

double monotonic_seconds() noexcept {
    using Clock = std::chrono::steady_clock;
    static const Clock::time_point origin = Clock::now();
    const auto elapsed = Clock::now() - origin;
    return std::chrono::duration<double>(elapsed).count();
}

std::uint64_t monotonic_nanoseconds() noexcept {
    using Clock = std::chrono::steady_clock;
    static const Clock::time_point origin = Clock::now();
    const auto elapsed = Clock::now() - origin;
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(elapsed).count());
}

std::uint64_t wall_clock_unix_seconds() noexcept {
    using Clock = std::chrono::system_clock;
    const auto now = Clock::now().time_since_epoch();
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::seconds>(now).count());
}

double Stopwatch::elapsed_seconds() const noexcept {
    return static_cast<double>(elapsed_nanoseconds()) * 1e-9;
}

std::uint64_t Stopwatch::elapsed_nanoseconds() const noexcept {
    return monotonic_nanoseconds() - start_;
}

double Stopwatch::restart_seconds() noexcept {
    const std::uint64_t now = monotonic_nanoseconds();
    const std::uint64_t elapsed = now - start_;
    start_ = now;
    return static_cast<double>(elapsed) * 1e-9;
}

double FrameDeltaSmoother::push(std::uint64_t elapsed_nanoseconds) noexcept {
    samples_[next_] = elapsed_nanoseconds;
    next_ = (next_ + 1) % kSampleCount;
    if (count_ < kSampleCount) {
        ++count_;
    }
    // Median of the retained window: robust against a single compositor hitch without hiding a
    // sustained regression across frames.
    std::array<std::uint64_t, kSampleCount> sorted{};
    std::copy(samples_, samples_ + count_, sorted.begin());
    const auto middle = sorted.begin() + count_ / 2;
    std::nth_element(sorted.begin(), middle, sorted.begin() + count_);
    double seconds = static_cast<double>(*middle) * 1e-9;
    seconds = std::clamp(seconds, 0.0, kMaxStepSeconds);
    smoothed_ = seconds;
    return smoothed_;
}

void FrameDeltaSmoother::reset() noexcept {
    samples_[0] = 0;
    for (std::uint64_t& sample : samples_) {
        sample = 0;
    }
    count_ = 0;
    next_ = 0;
    smoothed_ = 1.0 / 60.0;
}

}  // namespace obsidian::base
