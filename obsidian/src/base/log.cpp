#include "obsidian/base/log.hpp"

#include <array>
#include <cstdarg>
#include <algorithm>
#include <cstring>
#include <mutex>
#include <vector>

#include "obsidian/base/time.hpp"

#if defined(__ANDROID__)
#include <android/log.h>
#endif

namespace obsidian::base {
namespace {

std::mutex& sink_mutex() {
    static std::mutex mutex;
    return mutex;
}

LogSink& default_sink() {
    static LogSink sink = [](const LogRecord& record) { write_platform(record); };
    return sink;
}

}  // namespace

void write_platform(const LogRecord& record) {
#if defined(__ANDROID__)
    int priority = ANDROID_LOG_INFO;
    switch (record.level) {
        case LogLevel::Trace: priority = ANDROID_LOG_VERBOSE; break;
        case LogLevel::Debug: priority = ANDROID_LOG_DEBUG; break;
        case LogLevel::Info: priority = ANDROID_LOG_INFO; break;
        case LogLevel::Warn: priority = ANDROID_LOG_WARN; break;
        case LogLevel::Error: priority = ANDROID_LOG_ERROR; break;
        case LogLevel::Off: return;
    }
    // Lets the whole engine log at trace level; the tag keeps one grep useful on device.
    __android_log_print(priority, "obsidian", "%s: %.*s", std::string(record.category).c_str(),
                        static_cast<int>(record.message.size()), record.message.data());
#else
    std::fprintf(stderr, "[%8.3f] %-5s %-11s %.*s\n", record.timestamp_seconds,
                 std::string(to_string(record.level)).c_str(),
                 std::string(record.category).c_str(),
                 static_cast<int>(record.message.size()), record.message.data());
#endif
}

std::string_view to_string(LogLevel level) noexcept {
    switch (level) {
        case LogLevel::Trace:
            return "trace";
        case LogLevel::Debug:
            return "debug";
        case LogLevel::Info:
            return "info";
        case LogLevel::Warn:
            return "warn";
        case LogLevel::Error:
            return "error";
        case LogLevel::Off:
            return "off";
    }
    return "unknown";
}

bool parse_log_level(std::string_view text, LogLevel& out) noexcept {
    struct Entry {
        std::string_view name;
        LogLevel level;
    };
    static constexpr std::array<Entry, 6> entries{{
        {"trace", LogLevel::Trace},
        {"debug", LogLevel::Debug},
        {"info", LogLevel::Info},
        {"warn", LogLevel::Warn},
        {"error", LogLevel::Error},
        {"off", LogLevel::Off},
    }};
    for (const Entry& entry : entries) {
        if (entry.name == text) {
            out = entry.level;
            return true;
        }
    }
    return false;
}

void Log::set_sink(LogSink new_sink, LogLevel level) {
    {
        std::lock_guard<std::mutex> guard(sink_mutex());
        Log::sink() = new_sink ? std::move(new_sink) : default_sink();
    }
    current_level().store(level, std::memory_order_relaxed);
}

void Log::set_level(LogLevel level) {
    current_level().store(level, std::memory_order_relaxed);
}

LogLevel Log::level() { return current_level().load(std::memory_order_relaxed); }

bool Log::enabled(LogLevel level) noexcept {
    return static_cast<int>(level) >=
           static_cast<int>(current_level().load(std::memory_order_relaxed));
}

void Log::write(LogLevel level, std::string_view category, std::string_view message) {
    if (!enabled(level)) {
        return;
    }
    LogRecord record{level, category, message, monotonic_seconds()};
    std::lock_guard<std::mutex> guard(sink_mutex());
    if (sink()) {
        sink()(record);
    }
}

void Log::writef(LogLevel level, std::string_view category, const char* format, ...) {
    if (!enabled(level)) {
        return;
    }
    // 512 bytes covers every diagnostic in the codebase; longer messages are truncated, never
    // dropped, because a truncated line still names the failing subsystem.
    std::array<char, 512> buffer{};
    std::va_list args;
    va_start(args, format);
    const int written = std::vsnprintf(buffer.data(), buffer.size(), format, args);
    va_end(args);
    const std::size_t length =
        written < 0 ? 0 : std::min<std::size_t>(static_cast<std::size_t>(written), buffer.size() - 1u);
    write(level, category, std::string_view{buffer.data(), length});
}

void Log::reset() {
    std::lock_guard<std::mutex> guard(sink_mutex());
    sink() = default_sink();
    current_level().store(LogLevel::Info, std::memory_order_relaxed);
}

LogSink& Log::sink() {
    static LogSink instance = default_sink();
    return instance;
}

std::atomic<LogLevel>& Log::current_level() {
    static std::atomic<LogLevel> instance{LogLevel::Info};
    return instance;
}

}  // namespace obsidian::base
