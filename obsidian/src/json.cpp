#include "obsidian/json.hpp"

#include <cmath>
#include <cstdlib>

namespace obsidian::json {
namespace {

struct Parser {
    std::string_view text;
    size_t pos = 0;
    ParseError* error = nullptr;
    int depth = 0;

    bool fail(const char* message) {
        if (error != nullptr) { error->offset = pos; error->message = message; }
        return false;
    }
    void skipWs() {
        while (pos < text.size() && (text[pos] == ' ' || text[pos] == '\t' ||
                                     text[pos] == '\n' || text[pos] == '\r'))
            ++pos;
    }
    [[nodiscard]] bool consume(char c) {
        skipWs();
        if (pos < text.size() && text[pos] == c) { ++pos; return true; }
        return false;
    }

    std::optional<Value> parseValue() {
        if (++depth > 128) { --depth; fail("JSON nesting too deep"); return std::nullopt; }
        struct Guard { Parser& p; ~Guard() { --p.depth; } } guard{*this};
        skipWs();
        if (pos >= text.size()) { fail("unexpected end of JSON"); return std::nullopt; }
        char c = text[pos];
        if (c == '{') return parseObject();
        if (c == '[') return parseArray();
        if (c == '"') {
            auto s = parseString();
            if (!s) return std::nullopt;
            return Value::makeString(std::move(*s));
        }
        if (c == 't') return parseLiteral("true", Value::makeBool(true));
        if (c == 'f') return parseLiteral("false", Value::makeBool(false));
        if (c == 'n') return parseLiteral("null", Value{});
        return parseNumber();
    }

    std::optional<Value> parseLiteral(std::string_view lit, Value v) {
        if (text.substr(pos, lit.size()) == lit) { pos += lit.size(); return v; }
        fail("invalid literal");
        return std::nullopt;
    }

    std::optional<Value> parseNumber() {
        size_t start = pos;
        if (pos < text.size() && text[pos] == '-') ++pos;
        bool any = false;
        while (pos < text.size()) {
            char c = text[pos];
            if ((c >= '0' && c <= '9') || c == '.' || c == 'e' || c == 'E' || c == '+' || c == '-') {
                ++pos; any = true;
            } else break;
        }
        if (!any) { fail("invalid number"); return std::nullopt; }
        std::string slice(text.substr(start, pos - start));
        char* end = nullptr;
        double v = std::strtod(slice.c_str(), &end);
        if (end != slice.c_str() + slice.size() || !std::isfinite(v)) {
            pos = start; fail("invalid number"); return std::nullopt;
        }
        return Value::makeNumber(v);
    }

    void appendUtf8(std::string& out, uint32_t cp) {
        if (cp < 0x80) out += char(cp);
        else if (cp < 0x800) {
            out += char(0xC0 | (cp >> 6));
            out += char(0x80 | (cp & 0x3F));
        } else if (cp < 0x10000) {
            out += char(0xE0 | (cp >> 12));
            out += char(0x80 | ((cp >> 6) & 0x3F));
            out += char(0x80 | (cp & 0x3F));
        } else {
            out += char(0xF0 | (cp >> 18));
            out += char(0x80 | ((cp >> 12) & 0x3F));
            out += char(0x80 | ((cp >> 6) & 0x3F));
            out += char(0x80 | (cp & 0x3F));
        }
    }

    std::optional<uint32_t> parseHex4() {
        if (pos + 4 > text.size()) return std::nullopt;
        uint32_t v = 0;
        for (int i = 0; i < 4; ++i) {
            char c = text[pos++];
            v <<= 4;
            if (c >= '0' && c <= '9') v |= uint32_t(c - '0');
            else if (c >= 'a' && c <= 'f') v |= uint32_t(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') v |= uint32_t(c - 'A' + 10);
            else return std::nullopt;
        }
        return v;
    }

    std::optional<std::string> parseString() {
        if (pos >= text.size() || text[pos] != '"') { fail("expected string"); return std::nullopt; }
        ++pos;
        std::string out;
        while (pos < text.size()) {
            char c = text[pos++];
            if (c == '"') return out;
            if (c == '\\') {
                if (pos >= text.size()) break;
                char e = text[pos++];
                switch (e) {
                    case '"': out += '"'; break;
                    case '\\': out += '\\'; break;
                    case '/': out += '/'; break;
                    case 'b': out += '\b'; break;
                    case 'f': out += '\f'; break;
                    case 'n': out += '\n'; break;
                    case 'r': out += '\r'; break;
                    case 't': out += '\t'; break;
                    case 'u': {
                        auto first = parseHex4();
                        if (!first) { fail("invalid unicode escape"); return std::nullopt; }
                        uint32_t cp = *first;
                        if (cp >= 0xD800 && cp <= 0xDBFF) {
                            if (pos + 1 < text.size() && text[pos] == '\\' && text[pos + 1] == 'u') {
                                pos += 2;
                                auto second = parseHex4();
                                if (!second || *second < 0xDC00 || *second > 0xDFFF) {
                                    fail("invalid surrogate pair"); return std::nullopt;
                                }
                                cp = 0x10000 + ((cp - 0xD800) << 10) + (*second - 0xDC00);
                            } else {
                                fail("unpaired surrogate"); return std::nullopt;
                            }
                        }
                        appendUtf8(out, cp);
                        break;
                    }
                    default: fail("invalid escape"); return std::nullopt;
                }
            } else if (uint8_t(c) < 0x20) {
                fail("control character in string"); return std::nullopt;
            } else {
                out += c;
            }
        }
        fail("unterminated string");
        return std::nullopt;
    }

    std::optional<Value> parseArray() {
        ++pos; // '['
        Value v = Value::makeArray();
        if (consume(']')) return v;
        for (;;) {
            auto item = parseValue();
            if (!item) return std::nullopt;
            v.array.push_back(std::move(*item));
            if (consume(']')) return v;
            if (!consume(',')) { fail("expected ',' or ']' in array"); return std::nullopt; }
        }
    }

    std::optional<Value> parseObject() {
        ++pos; // '{'
        Value v = Value::makeObject();
        if (consume('}')) return v;
        for (;;) {
            skipWs();
            auto key = parseString();
            if (!key) return std::nullopt;
            if (!consume(':')) { fail("expected ':' in object"); return std::nullopt; }
            auto item = parseValue();
            if (!item) return std::nullopt;
            v.object.emplace_back(std::move(*key), std::move(*item));
            if (consume('}')) return v;
            if (!consume(',')) { fail("expected ',' or '}' in object"); return std::nullopt; }
        }
    }
};

void dumpInto(const Value& v, std::string& out); // fwd for escape() reuse below

void dumpString(std::string_view s, std::string& out) {
    out += escape(s);
}

void dumpInto(const Value& v, std::string& out) {
    using Type = Value::Type;
    switch (v.type) {
        case Type::Null: out += "null"; break;
        case Type::Bool: out += v.boolean ? "true" : "false"; break;
        case Type::Number: {
            if (std::isfinite(v.number) && v.number == std::floor(v.number) &&
                std::abs(v.number) < 9.0e15) {
                out += std::to_string(int64_t(v.number));
            } else {
                char buf[40];
                std::snprintf(buf, sizeof(buf), "%.17g", v.number);
                out += buf;
            }
            break;
        }
        case Type::String: dumpString(v.str, out); break;
        case Type::Array: {
            out += '[';
            bool first = true;
            for (const auto& item : v.array) {
                if (!first) out += ',';
                first = false;
                dumpInto(item, out);
            }
            out += ']';
            break;
        }
        case Type::Object: {
            out += '{';
            bool first = true;
            for (const auto& [k, item] : v.object) {
                if (!first) out += ',';
                first = false;
                dumpString(k, out);
                out += ':';
                dumpInto(item, out);
            }
            out += '}';
            break;
        }
    }
}

} // namespace

std::string Value::dump() const {
    std::string out;
    dumpInto(*this, out);
    return out;
}

std::string escape(std::string_view text) {
    std::string out;
    out += '"';
    static constexpr char hex[] = "0123456789abcdef";
    for (unsigned char c : text) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    out += "\\u00";
                    out += hex[c >> 4];
                    out += hex[c & 0x0F];
                } else {
                    out += char(c);
                }
        }
    }
    out += '"';
    return out;
}

std::optional<Value> parse(std::string_view text, ParseError* error) {
    Parser p{text, 0, error, 0};
    auto v = p.parseValue();
    if (!v) return std::nullopt;
    p.skipWs();
    if (p.pos != text.size()) {
        if (error != nullptr) { error->offset = p.pos; error->message = "trailing data after JSON value"; }
        return std::nullopt;
    }
    return v;
}

} // namespace obsidian::json
