#include "obsidian/base/json.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace obsidian::base {
namespace {

constexpr int kMaxDepth = 128;

class Parser {
public:
    explicit Parser(std::string_view text) : text_(text) {}

    Result<JsonValue> parse() {
        skip_whitespace();
        if (!parse_value(root_, 0)) {
            return Result<JsonValue>{ErrorCode::Parse, error_};
        }
        skip_whitespace();
        if (position_ != text_.size()) {
            return Result<JsonValue>{ErrorCode::Parse, "trailing characters after value"};
        }
        return Result<JsonValue>{std::move(root_)};
    }

private:
    void skip_whitespace() {
        while (position_ < text_.size()) {
            const char c = text_[position_];
            if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
                ++position_;
            } else {
                break;
            }
        }
    }

    bool fail(std::string message) {
        std::size_t line = 1;
        std::size_t column = 1;
        for (std::size_t i = 0; i < position_ && i < text_.size(); ++i) {
            if (text_[i] == '\n') {
                ++line;
                column = 1;
            } else {
                ++column;
            }
        }
        error_ = std::move(message) + " at line " + std::to_string(line) + ", column " +
                 std::to_string(column);
        return false;
    }

    bool parse_value(JsonValue& out, int depth) {
        if (depth > kMaxDepth) {
            return fail("nesting too deep");
        }
        skip_whitespace();
        if (position_ >= text_.size()) {
            return fail("unexpected end of input");
        }
        switch (text_[position_]) {
            case '{':
                return parse_object(out, depth);
            case '[':
                return parse_array(out, depth);
            case '"': {
                std::string value;
                if (!parse_string(value)) {
                    return false;
                }
                out = JsonValue(std::move(value));
                return true;
            }
            case 't':
                if (!consume("true")) {
                    return false;
                }
                out = JsonValue(true);
                return true;
            case 'f':
                if (!consume("false")) {
                    return false;
                }
                out = JsonValue(false);
                return true;
            case 'n':
                if (!consume("null")) {
                    return false;
                }
                out = JsonValue();
                return true;
            default:
                return parse_number(out);
        }
    }

    bool consume(std::string_view literal) {
        if (text_.substr(position_, literal.size()) != literal) {
            return fail("invalid literal");
        }
        position_ += literal.size();
        return true;
    }

    bool parse_number(JsonValue& out) {
        const std::size_t start = position_;
        if (position_ < text_.size() && (text_[position_] == '-' || text_[position_] == '+')) {
            ++position_;
        }
        bool digits = false;
        while (position_ < text_.size() &&
               ((text_[position_] >= '0' && text_[position_] <= '9') || text_[position_] == '.' ||
                text_[position_] == 'e' || text_[position_] == 'E' || text_[position_] == '-' ||
                text_[position_] == '+')) {
            digits = true;
            ++position_;
        }
        if (!digits) {
            return fail("invalid number");
        }
        const std::string slice(text_.substr(start, position_ - start));
        char* end = nullptr;
        const double value = std::strtod(slice.c_str(), &end);
        if (end == nullptr || *end != '\0') {
            return fail("invalid number");
        }
        out = JsonValue(value);
        return true;
    }

    bool parse_string(std::string& out) {
        if (position_ >= text_.size() || text_[position_] != '"') {
            return fail("expected string");
        }
        ++position_;
        while (position_ < text_.size()) {
            const char c = text_[position_++];
            if (c == '"') {
                return true;
            }
            if (c != '\\') {
                out.push_back(c);
                continue;
            }
            if (position_ >= text_.size()) {
                return fail("unterminated escape");
            }
            const char escape = text_[position_++];
            switch (escape) {
                case '"':
                    out.push_back('"');
                    break;
                case '\\':
                    out.push_back('\\');
                    break;
                case '/':
                    out.push_back('/');
                    break;
                case 'b':
                    out.push_back('\b');
                    break;
                case 'f':
                    out.push_back('\f');
                    break;
                case 'n':
                    out.push_back('\n');
                    break;
                case 'r':
                    out.push_back('\r');
                    break;
                case 't':
                    out.push_back('\t');
                    break;
                case 'u': {
                    if (position_ + 4 > text_.size()) {
                        return fail("truncated unicode escape");
                    }
                    std::uint32_t code = 0;
                    for (int i = 0; i < 4; ++i) {
                        const char digit = text_[position_++];
                        code <<= 4;
                        if (digit >= '0' && digit <= '9') {
                            code |= static_cast<std::uint32_t>(digit - '0');
                        } else if (digit >= 'a' && digit <= 'f') {
                            code |= static_cast<std::uint32_t>(digit - 'a' + 10);
                        } else if (digit >= 'A' && digit <= 'F') {
                            code |= static_cast<std::uint32_t>(digit - 'A' + 10);
                        } else {
                            return fail("invalid unicode escape");
                        }
                    }
                    // UTF-8 encode one BMP code point; surrogates are passed through as-is.
                    if (code < 0x80) {
                        out.push_back(static_cast<char>(code));
                    } else if (code < 0x800) {
                        out.push_back(static_cast<char>(0xc0u | (code >> 6u)));
                        out.push_back(static_cast<char>(0x80u | (code & 0x3fu)));
                    } else {
                        out.push_back(static_cast<char>(0xe0u | (code >> 12u)));
                        out.push_back(static_cast<char>(0x80u | ((code >> 6u) & 0x3fu)));
                        out.push_back(static_cast<char>(0x80u | (code & 0x3fu)));
                    }
                    break;
                }
                default:
                    return fail("invalid escape");
            }
        }
        return fail("unterminated string");
    }

    bool parse_array(JsonValue& out, int depth) {
        ++position_;  // '['
        out = JsonValue::array();
        skip_whitespace();
        if (position_ < text_.size() && text_[position_] == ']') {
            ++position_;
            return true;
        }
        for (;;) {
            JsonValue element;
            if (!parse_value(element, depth + 1)) {
                return false;
            }
            out.push(std::move(element));
            skip_whitespace();
            if (position_ >= text_.size()) {
                return fail("unterminated array");
            }
            if (text_[position_] == ',') {
                ++position_;
                continue;
            }
            if (text_[position_] == ']') {
                ++position_;
                return true;
            }
            return fail("expected ',' or ']'");
        }
    }

    bool parse_object(JsonValue& out, int depth) {
        ++position_;  // '{'
        out = JsonValue::object();
        skip_whitespace();
        if (position_ < text_.size() && text_[position_] == '}') {
            ++position_;
            return true;
        }
        for (;;) {
            skip_whitespace();
            std::string key;
            if (!parse_string(key)) {
                return false;
            }
            skip_whitespace();
            if (position_ >= text_.size() || text_[position_] != ':') {
                return fail("expected ':'");
            }
            ++position_;
            JsonValue value;
            if (!parse_value(value, depth + 1)) {
                return false;
            }
            out[key] = std::move(value);
            skip_whitespace();
            if (position_ >= text_.size()) {
                return fail("unterminated object");
            }
            if (text_[position_] == ',') {
                ++position_;
                continue;
            }
            if (text_[position_] == '}') {
                ++position_;
                return true;
            }
            return fail("expected ',' or '}'");
        }
    }

    std::string_view text_;
    std::size_t position_ = 0;
    JsonValue root_;
    std::string error_;
};

void write_escaped(std::string& out, const std::string& value) {
    out.push_back('"');
    for (const char c : value) {
        switch (c) {
            case '"':
                out += "\\\"";
                break;
            case '\\':
                out += "\\\\";
                break;
            case '\n':
                out += "\\n";
                break;
            case '\r':
                out += "\\r";
                break;
            case '\t':
                out += "\\t";
                break;
            default:
                out.push_back(c);
                break;
        }
    }
    out.push_back('"');
}

void dump_value(std::string& out, const JsonValue& value, int indent, int depth) {
    const std::string pad(static_cast<std::size_t>(indent * depth), ' ');
    const std::string child_pad(static_cast<std::size_t>(indent * (depth + 1)), ' ');
    switch (value.type()) {
        case JsonValue::Type::Null:
            out += "null";
            break;
        case JsonValue::Type::Bool:
            out += value.as_bool() ? "true" : "false";
            break;
        case JsonValue::Type::Number: {
            char buffer[32];
            const double number = value.as_number();
            if (std::floor(number) == number && std::abs(number) < 1e15) {
                std::snprintf(buffer, sizeof(buffer), "%.0f", number);
            } else {
                std::snprintf(buffer, sizeof(buffer), "%.9g", number);
            }
            out += buffer;
            break;
        }
        case JsonValue::Type::String:
            write_escaped(out, value.as_string());
            break;
        case JsonValue::Type::Array: {
            out.push_back('[');
            const auto& items = value.items();
            for (std::size_t i = 0; i < items.size(); ++i) {
                if (i != 0) {
                    out.push_back(',');
                }
                if (indent > 0) {
                    out.push_back('\n');
                    out += child_pad;
                }
                dump_value(out, items[i], indent, depth + 1);
            }
            if (indent > 0 && !items.empty()) {
                out.push_back('\n');
                out += pad;
            }
            out.push_back(']');
            break;
        }
        case JsonValue::Type::Object: {
            out.push_back('{');
            bool first = true;
            for (const std::string& key : value.keys()) {
                if (!first) {
                    out.push_back(',');
                }
                first = false;
                if (indent > 0) {
                    out.push_back('\n');
                    out += child_pad;
                }
                write_escaped(out, key);
                out.push_back(':');
                if (indent > 0) {
                    out.push_back(' ');
                }
                dump_value(out, value.at(key), indent, depth + 1);
            }
            if (indent > 0 && !first) {
                out.push_back('\n');
                out += pad;
            }
            out.push_back('}');
            break;
        }
        default:
            break;
    }
}

}  // namespace

JsonValue JsonValue::array() {
    JsonValue value;
    value.type_ = Type::Array;
    return value;
}

JsonValue JsonValue::object() {
    JsonValue value;
    value.type_ = Type::Object;
    return value;
}

bool JsonValue::as_bool(bool fallback) const noexcept {
    if (type_ == Type::Bool) {
        return bool_;
    }
    if (type_ == Type::Number) {
        return number_ != 0.0;
    }
    return fallback;
}

double JsonValue::as_number(double fallback) const noexcept {
    if (type_ == Type::Number) {
        return number_;
    }
    if (type_ == Type::Bool) {
        return bool_ ? 1.0 : 0.0;
    }
    return fallback;
}

float JsonValue::as_float(float fallback) const noexcept {
    return type_ == Type::Number ? static_cast<float>(number_) : fallback;
}

std::int32_t JsonValue::as_int(std::int32_t fallback) const noexcept {
    return type_ == Type::Number ? static_cast<std::int32_t>(number_) : fallback;
}

const std::string& JsonValue::as_string() const noexcept {
    static const std::string empty;
    return type_ == Type::String ? string_ : empty;
}

std::string JsonValue::as_string_or(std::string_view fallback) const {
    return type_ == Type::String ? string_ : std::string(fallback);
}

const JsonValue* JsonValue::find(std::string_view key) const {
    if (type_ != Type::Object) {
        return nullptr;
    }
    const auto found = object_.find(key);
    return found == object_.end() ? nullptr : &found->second;
}

JsonValue* JsonValue::find(std::string_view key) {
    if (type_ != Type::Object) {
        return nullptr;
    }
    const auto found = object_.find(key);
    return found == object_.end() ? nullptr : &found->second;
}

JsonValue& JsonValue::operator[](std::string_view key) {
    if (type_ != Type::Object) {
        type_ = Type::Object;
        array_.clear();
    }
    return object_[std::string(key)];
}

const JsonValue& JsonValue::at(std::string_view key) const {
    static const JsonValue null_value;
    const JsonValue* found = find(key);
    return found == nullptr ? null_value : *found;
}

std::vector<std::string> JsonValue::keys() const {
    std::vector<std::string> result;
    result.reserve(object_.size());
    for (const auto& entry : object_) {
        result.push_back(entry.first);
    }
    return result;
}

std::size_t JsonValue::size() const noexcept {
    if (type_ == Type::Array) {
        return array_.size();
    }
    if (type_ == Type::Object) {
        return object_.size();
    }
    return 0;
}

void JsonValue::push(JsonValue value) {
    if (type_ != Type::Array) {
        type_ = Type::Array;
        object_.clear();
    }
    array_.push_back(std::move(value));
}

const JsonValue& JsonValue::operator[](std::size_t index) const {
    static const JsonValue null_value;
    return index < array_.size() ? array_[index] : null_value;
}

float JsonValue::number_or(std::string_view key, float fallback) const {
    const JsonValue* found = find(key);
    return found == nullptr ? fallback : found->as_float(fallback);
}

std::string JsonValue::string_or(std::string_view key, std::string_view fallback) const {
    const JsonValue* found = find(key);
    return found == nullptr ? std::string(fallback) : found->as_string_or(fallback);
}

bool JsonValue::bool_or(std::string_view key, bool fallback) const {
    const JsonValue* found = find(key);
    return found == nullptr ? fallback : found->as_bool(fallback);
}

std::string JsonValue::dump(int indent) const {
    std::string out;
    dump_value(out, *this, indent, 0);
    return out;
}

Result<JsonValue> parse_json(std::string_view text) {
    Parser parser(text);
    return parser.parse();
}

}  // namespace obsidian::base
