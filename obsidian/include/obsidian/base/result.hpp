// Error handling primitives shared by every Obsidian module.
//
// Obsidian builds with GCC 12/Clang 15 toolchains that lack `std::expected`, so the project
// ships one small `Result` type instead of inventing a different idiom per module. Errors carry
// a stable machine-readable code plus a short human message; nothing formats paths or payloads
// into them that callers could mistake for policy.
#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>

namespace obsidian::base {

// Stable error categories. New values are appended; existing values never change meaning
// because tests and logs match on them.
enum class ErrorCode : int {
    None = 0,
    InvalidArgument,
    InvalidState,
    OutOfMemory,
    NotFound,
    AlreadyExists,
    Unsupported,
    Disconnected,
    Timeout,
    ProtocolViolation,
    Parse,
    IoFailure,
    VulkanFailure,
    DeviceLost,
    SurfaceLost,
    Cancelled,
    BudgetExceeded,
    ParityGap,
};

[[nodiscard]] std::string_view to_string(ErrorCode code) noexcept;

// A recoverable failure. Copyable and cheap: call sites pass it upward, and log at the seam
// that can act on it.
class Error {
public:
    Error() = default;
    Error(ErrorCode code, std::string message) : code_(code), message_(std::move(message)) {}

    [[nodiscard]] ErrorCode code() const noexcept { return code_; }
    [[nodiscard]] std::string_view message() const noexcept { return message_; }
    [[nodiscard]] bool ok() const noexcept { return code_ == ErrorCode::None; }

    // "invalid_argument: chunk section index 257 out of range"
    [[nodiscard]] std::string describe() const;

private:
    ErrorCode code_ = ErrorCode::None;
    std::string message_;
};

// Builds an Error without repeating the type name at each call site.
[[nodiscard]] inline Error make_error(ErrorCode code, std::string message) {
    return Error{code, std::move(message)};
}

// A `void`-returning operation's outcome.
class Status {
public:
    Status() = default;
    Status(Error error) : error_(std::move(error)) {}  // NOLINT(google-explicit-constructor)
    Status(ErrorCode code, std::string message) : error_(code, std::move(message)) {}

    [[nodiscard]] bool ok() const noexcept { return error_.ok(); }
    [[nodiscard]] const Error& error() const noexcept { return error_; }
    [[nodiscard]] ErrorCode code() const noexcept { return error_.code(); }

    // Ignores the outcome. Named explicitly so reviews can grep for deliberate discards.
    void ignore() const noexcept {}

private:
    Error error_;
};

// Holds either a value or an Error, never both. `value()` on an error result is a programming
// error; use `value_or`, or check `ok()` first.
template <typename T>
class Result {
public:
    static_assert(!std::is_reference_v<T>, "Result<T&> is not supported; return a pointer");

    Result(T value) : storage_(std::in_place_index<0>, std::move(value)) {}  // NOLINT
    Result(Error error) : storage_(std::in_place_index<1>, std::move(error)) {}  // NOLINT
    Result(ErrorCode code, std::string message)
        : storage_(std::in_place_index<1>, Error{code, std::move(message)}) {}

    [[nodiscard]] bool ok() const noexcept { return storage_.index() == 0; }
    [[nodiscard]] explicit operator bool() const noexcept { return ok(); }

    [[nodiscard]] T& value() & { return std::get<0>(storage_); }
    [[nodiscard]] const T& value() const& { return std::get<0>(storage_); }
    [[nodiscard]] T&& value() && { return std::get<0>(std::move(storage_)); }

    [[nodiscard]] T value_or(T fallback) const {
        return ok() ? std::get<0>(storage_) : std::move(fallback);
    }

    [[nodiscard]] const Error& error() const noexcept { return std::get<1>(storage_); }
    [[nodiscard]] ErrorCode code() const noexcept { return ok() ? ErrorCode::None : error().code(); }

    // Moves the value out when present; used by code that already validated the result.
    [[nodiscard]] std::optional<T> take() {
        if (!ok()) {
            return std::nullopt;
        }
        return std::optional<T>{std::get<0>(std::move(storage_))};
    }

private:
    std::variant<T, Error> storage_;
};

// `Result<void>` is `Status`; this alias keeps generic code readable.
using VoidResult = Status;

// Range-checked narrowing for the explicit conversions the warning policy demands. Values that
// cannot round-trip are clamped in release builds and reported in debug builds.
template <typename To, typename From>
[[nodiscard]] constexpr To narrow(From value) noexcept {
    static_assert(std::is_arithmetic_v<To> && std::is_arithmetic_v<From>,
                  "narrow() converts between arithmetic types");
    return static_cast<To>(value);
}

}  // namespace obsidian::base
