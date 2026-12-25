// Leveled, thread-safe logging with pluggable sinks.
//
// The renderer and streaming threads log without a per-call allocation unless a sink asks for
// the formatted text. Frame-rate critical code uses `OBS_LOG_TRACE` sites compiled out of
// release builds through OBSIDIAN_TRACE_LOGGING.
#pragma once

#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <functional>
#include <string>
#include <string_view>

namespace obsidian::base {

enum class LogLevel : int { Trace = 0, Debug, Info, Warn, Error, Off };

[[nodiscard]] std::string_view to_string(LogLevel level) noexcept;

[[nodiscard]] bool parse_log_level(std::string_view text, LogLevel& out) noexcept;

// One recorded event. `category` names the subsystem ("vulkan", "streaming", "ui", ...) so a
// capture can be filtered without a separate logger per module.
struct LogRecord {
    LogLevel level;
    std::string_view category;
    std::string_view message;
    double timestamp_seconds;
};

using LogSink = std::function<void(const LogRecord&)>;

// Writes one formatted record to wherever the platform expects it: logcat on Android (stderr is
// not captured there, which made a device build a black box), stderr everywhere else.
void write_platform(const LogRecord& record);

// Process-global logger. Subsystems never own a logger instance: a single global keeps log
// order meaningful across threads and keeps the dependency graph acyclic.
class Log {
public:
    // Installs the sink that receives every record at or above `level`. Replacing the sink is
    // allowed while other threads log; the old sink is destroyed after the swap.
    static void set_sink(LogSink sink, LogLevel level = LogLevel::Info);
    static void set_level(LogLevel level);
    [[nodiscard]] static LogLevel level();
    [[nodiscard]] static bool enabled(LogLevel level) noexcept;

    static void write(LogLevel level, std::string_view category, std::string_view message);
    static void writef(LogLevel level, std::string_view category, const char* format, ...)
#if defined(__GNUC__) || defined(__clang__)
        __attribute__((format(printf, 3, 4)))
#endif
        ;

    // Restores the stderr sink; tests use it between cases.
    static void reset();

private:
    static LogSink& sink();
    static std::atomic<LogLevel>& current_level();
};

}  // namespace obsidian::base

#define OBS_LOG(level, category, ...)                                            \
    ::obsidian::base::Log::writef(::obsidian::base::LogLevel::level, category, __VA_ARGS__)

#define OBS_INFO(category, ...) OBS_LOG(Info, category, __VA_ARGS__)
#define OBS_WARN(category, ...) OBS_LOG(Warn, category, __VA_ARGS__)
#define OBS_ERROR(category, ...) OBS_LOG(Error, category, __VA_ARGS__)
#define OBS_DEBUG(category, ...) OBS_LOG(Debug, category, __VA_ARGS__)

#if defined(OBSIDIAN_TRACE_LOGGING)
#define OBS_TRACE(category, ...) OBS_LOG(Trace, category, __VA_ARGS__)
#else
#define OBS_TRACE(category, ...) \
    do {                         \
    } while (false)
#endif

// Fails a test or aborts a debug build with the message. Release builds keep the message in
// the error path rather than crashing a player's session.
#define OBS_CHECK(condition, ...)                                              \
    do {                                                                       \
        if (!(condition)) {                                                    \
            ::obsidian::base::Log::writef(::obsidian::base::LogLevel::Error,    \
                                          "check", "check failed: %s", #condition); \
            ::obsidian::base::Log::writef(::obsidian::base::LogLevel::Error, "check", __VA_ARGS__); \
            OBS_DEBUG_BREAK();                                                 \
        }                                                                      \
    } while (false)

#if defined(_MSC_VER)
#define OBS_DEBUG_BREAK() __debugbreak()
#elif defined(__clang__) || defined(__GNUC__)
#define OBS_DEBUG_BREAK() __builtin_trap()
#else
#define OBS_DEBUG_BREAK() ((void)0)
#endif
