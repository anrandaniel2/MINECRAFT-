// Minimal strict JSON value parser/serializer for the bridge contract,
// control RPC and resource-pack manifests. Deliberately dependency-free:
// the Go core owns the authoritative schemas, Obsidian only needs faithful
// round-tripping of the documented fields.
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace obsidian::json {

struct Value {
    enum class Type { Null, Bool, Number, String, Array, Object };
    Type type = Type::Null;
    bool boolean = false;
    double number = 0.0;
    std::string str;
    std::vector<Value> array;
    std::vector<std::pair<std::string, Value>> object;

    static Value makeBool(bool b) { Value v; v.type = Type::Bool; v.boolean = b; return v; }
    static Value makeNumber(double n) { Value v; v.type = Type::Number; v.number = n; return v; }
    static Value makeString(std::string s) { Value v; v.type = Type::String; v.str = std::move(s); return v; }
    static Value makeArray() { Value v; v.type = Type::Array; return v; }
    static Value makeObject() { Value v; v.type = Type::Object; return v; }

    [[nodiscard]] bool isNull() const { return type == Type::Null; }
    [[nodiscard]] const Value* find(std::string_view key) const {
        if (type != Type::Object) return nullptr;
        for (const auto& [k, v] : object) if (k == key) return &v;
        return nullptr;
    }
    [[nodiscard]] std::string getString(std::string_view key, std::string fallback = {}) const {
        const Value* v = find(key);
        return (v != nullptr && v->type == Type::String) ? v->str : std::move(fallback);
    }
    [[nodiscard]] double getNumber(std::string_view key, double fallback = 0.0) const {
        const Value* v = find(key);
        return (v != nullptr && v->type == Type::Number) ? v->number : fallback;
    }
    [[nodiscard]] int64_t getInt(std::string_view key, int64_t fallback = 0) const {
        return int64_t(getNumber(key, double(fallback)));
    }
    [[nodiscard]] bool getBool(std::string_view key, bool fallback = false) const {
        const Value* v = find(key);
        return (v != nullptr && v->type == Type::Bool) ? v->boolean : fallback;
    }
    void set(std::string key, Value v) {
        if (type != Type::Object) { type = Type::Object; object.clear(); }
        for (auto& [k, existing] : object) if (k == key) { existing = std::move(v); return; }
        object.emplace_back(std::move(key), std::move(v));
    }
    [[nodiscard]] std::string dump() const;
};

struct ParseError {
    size_t offset = 0;
    std::string message;
};

// Parses one complete JSON document. Trailing non-whitespace is rejected.
[[nodiscard]] std::optional<Value> parse(std::string_view text, ParseError* error = nullptr);
[[nodiscard]] std::string escape(std::string_view text);

} // namespace obsidian::json
