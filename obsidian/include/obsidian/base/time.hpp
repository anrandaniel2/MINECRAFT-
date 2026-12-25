// Monotonic clocks and the frame-delta smoothing mobile pacing needs.
//
// Domain code never reads the clock: simulation steps take `now` from their caller, exactly as
// the reference implementation does, so tests can drive time without sleeping.
#pragma once

#include <cstdint>

namespace obsidian::base {

// Seconds since an unspecified monotonic origin. Only differences are meaningful.
[[nodiscard]] double monotonic_seconds() noexcept;
// Nanoseconds since the same origin; the renderer's frame pacing works in integer nanoseconds.
[[nodiscard]] std::uint64_t monotonic_nanoseconds() noexcept;

// Unwinds to a wall-clock UTC timestamp for logs and telemetry rows.
[[nodiscard]] std::uint64_t wall_clock_unix_seconds() noexcept;

// A monotonic stopwatch. `restart` returns the elapsed interval since the previous mark.
class Stopwatch {
public:
    Stopwatch() noexcept : start_(monotonic_nanoseconds()) {}

    [[nodiscard]] double elapsed_seconds() const noexcept;
    [[nodiscard]] std::uint64_t elapsed_nanoseconds() const noexcept;
    [[nodiscard]] double restart_seconds() noexcept;

private:
    std::uint64_t start_;
};

// Median-of-N frame delta with a hard clamp. Mobile compositors hand back irregular vertical
// blank intervals (thermal throttling, surface recreation); the engine plans chunks and
// meshing from this smoothed delta so a single stalled frame cannot queue a burst of work.
class FrameDeltaSmoother {
public:
    static constexpr int kSampleCount = 9;
    // Longest step the simulation accepts, in seconds. Matches the reference client's cap.
    static constexpr double kMaxStepSeconds = 0.25;

    [[nodiscard]] double push(std::uint64_t elapsed_nanoseconds) noexcept;
    void reset() noexcept;
    [[nodiscard]] double smoothed_seconds() const noexcept { return smoothed_; }

private:
    std::uint64_t samples_[kSampleCount]{};
    int count_ = 0;
    int next_ = 0;
    double smoothed_ = 1.0 / 60.0;
};

}  // namespace obsidian::base
