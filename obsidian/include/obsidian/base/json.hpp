// Minimal JSON value, parser and writer.
//
// Three parts of the client read JSON: JSON-UI screen definitions, resource-pack manifests, and the
// login claim payloads the Go core relays. One small parser serves all three so the client has a
// single, tested JSON behaviour (duplicate keys: last wins, numbers stay float64, no comments) and
// no third-party dependency.
#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "obsidian/base/result.hpp"

namespace obsidian::base {

class JsonValue {
public:
    enum class Type : std::uint8_t { Null, Bool, Number, String, Array, Object };

    JsonValue() = default;
    JsonValue(bool value) : type_(Type::Bool), bool_(value) {}
    JsonValue(double value) : type_(Type::Number), number_(value) {}
    JsonValue(int value) : type_(Type::Number), number_(static_cast<double>(value)) {}
    JsonValue(std::string value) : type_(Type::String), string_(std::move(value)) {}
    JsonValue(const char* value) : type_(Type::String), string_(value) {}

    static JsonValue array();
    static JsonValue object();

    [[nodiscard]] Type type() const noexcept { return type_; }
    [[nodiscard]] bool is_null() const noexcept { return type_ == Type::Null; }
    [[nodiscard]] bool is_bool() const noexcept { return type_ == Type::Bool; }
    [[nodiscard]] bool is_number() const noexcept { return type_ == Type::Number; }
    [[nodiscard]] bool is_string() const noexcept { return type_ == Type::String; }
    [[nodiscard]] bool is_array() const noexcept { return type_ == Type::Array; }
    [[nodiscard]] bool is_object() const noexcept { return type_ == Type::Object; }

    [[nodiscard]] bool as_bool(bool fallback = false) const noexcept;
    [[nodiscard]] double as_number(double fallback = 0.0) const noexcept;
    [[nodiscard]] float as_float(float fallback = 0.0f) const noexcept;
    [[nodiscard]] std::int32_t as_int(std::int32_t fallback = 0) const noexcept;
    [[nodiscard]] const std::string& as_string() const noexcept;
    [[nodiscard]] std::string as_string_or(std::string_view fallback) const;

    // Object access. `find` never inserts; `operator[]` converts a null/absent member to an object.
    [[nodiscard]] const JsonValue* find(std::string_view key) const;
    [[nodiscard]] JsonValue* find(std::string_view key);
    JsonValue& operator[](std::string_view key);
    [[nodiscard]] const JsonValue& at(std::string_view key) const;
    [[nodiscard]] std::vector<std::string> keys() const;

    // Array access.
    [[nodiscard]] const std::vector<JsonValue>& items() const noexcept { return array_; }
    [[nodiscard]] std::size_t size() const noexcept;
    void push(JsonValue value);
    const JsonValue& operator[](std::size_t index) const;

    // Convenience readers with fallbacks, used heavily by the UI layer.
    [[nodiscard]] float number_or(std::string_view key, float fallback) const;
    [[nodiscard]] std::string string_or(std::string_view key, std::string_view fallback) const;
    [[nodiscard]] bool bool_or(std::string_view key, bool fallback) const;

    [[nodiscard]] std::string dump(int indent = 0) const;

private:
    Type type_ = Type::Null;
    bool bool_ = false;
    double number_ = 0.0;
    std::string string_;
    std::vector<JsonValue> array_;
    std::map<std::string, JsonValue, std::less<>> object_;
};

// Parses `text`. Returns the value, or a Parse error carrying line/column in the message.
[[nodiscard]] Result<JsonValue> parse_json(std::string_view text);

}  // namespace obsidian::base
