// Minimal value-or-error type for toolchains without std::expected (GCC 12, older
// libc++). Errors are plain enums; there is no exception path.
#pragma once

#include <utility>
#include <variant>

namespace obsidian::support {

template <class E>
struct Failure {
    E error;
};

// Wraps an error for return from a function returning Result<T, E>.
template <class E>
[[nodiscard]] Failure<E> fail(E error) {
    return Failure<E>{std::move(error)};
}

// Holds either a T or an E. Access to the wrong alternative is a programmer error
// and is not checked beyond std::get's own exception.
template <class T, class E>
class Result {
public:
    Result(T value) : storage_(std::in_place_index<0>, std::move(value)) {}  // NOLINT: implicit by design
    Result(Failure<E> failure) : storage_(std::in_place_index<1>, std::move(failure.error)) {}  // NOLINT

    [[nodiscard]] bool has_value() const noexcept { return storage_.index() == 0; }
    explicit operator bool() const noexcept { return has_value(); }

    T& operator*() & { return std::get<0>(storage_); }
    const T& operator*() const& { return std::get<0>(storage_); }
    T&& operator*() && { return std::get<0>(std::move(storage_)); }
    T* operator->() { return &std::get<0>(storage_); }
    const T* operator->() const { return &std::get<0>(storage_); }

    [[nodiscard]] const E& error() const& { return std::get<1>(storage_); }

private:
    std::variant<T, E> storage_;
};

}  // namespace obsidian::support
