#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace obsidian::core {

struct Json {
    using Array = std::vector<Json>;
    using Object = std::vector<std::pair<std::string, Json>>;
    struct Number {
        std::string text;
        bool operator==(const Number&) const = default;
    };
    using Storage = std::variant<std::nullptr_t, bool, Number, std::string, Array, Object>;
    Storage value{};

    Json() = default;
    Json(std::nullptr_t) : value(nullptr) {}
    Json(bool v) : value(v) {}
    Json(std::string v) : value(std::move(v)) {}
    Json(const char* v) : value(std::string(v)) {}
    Json(std::string_view v) : value(std::string(v)) {}
    Json(Array v) : value(std::move(v)) {}
    Json(Object v) : value(std::move(v)) {}
    Json(std::int64_t v) : value(Number{std::to_string(v)}) {}
    Json(std::uint64_t v) : value(Number{std::to_string(v)}) {}
    Json(int v) : Json(static_cast<std::int64_t>(v)) {}
    Json(unsigned v) : Json(static_cast<std::uint64_t>(v)) {}
    Json(double v);

    static Json object();
    static Json array();
    static Json parse(std::string_view text);
    [[nodiscard]] std::string dump() const;
    [[nodiscard]] const Json* find(std::string_view key) const;
    [[nodiscard]] Json* find(std::string_view key);
    [[nodiscard]] const Json& at(std::string_view key) const;
    [[nodiscard]] Json& at(std::string_view key);
    Json& set(std::string key, Json value);
    void push(Json value);
    [[nodiscard]] bool is_null() const;
    [[nodiscard]] bool is_object() const;
    [[nodiscard]] bool is_array() const;
    [[nodiscard]] bool is_string() const;
    [[nodiscard]] bool is_number() const;
    [[nodiscard]] std::string_view string(std::string_view fallback = {}) const;
    [[nodiscard]] std::optional<std::int64_t> integer() const;
    [[nodiscard]] std::optional<std::uint64_t> unsigned_integer() const;
    [[nodiscard]] std::optional<double> real() const;
    [[nodiscard]] bool boolean(bool fallback = false) const;
    [[nodiscard]] const Array& array_value() const;
    [[nodiscard]] const Object& object_value() const;
    bool operator==(const Json& other) const;
};

struct JsonError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

} // namespace obsidian::core
