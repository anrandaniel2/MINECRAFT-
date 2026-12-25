#include <obsidian/core/json.hpp>

#include <charconv>
#include <cmath>
#include <limits>
#include <locale>
#include <sstream>
#include <utility>

namespace obsidian::core {
namespace {

class Parser {
  public:
    explicit Parser(std::string_view input) : input_(input) {}
    Json parse() {
        auto result = value(0);
        whitespace();
        if (at_ != input_.size())
            fail("trailing data");
        return result;
    }

  private:
    [[noreturn]] void fail(const char* message) const {
        throw JsonError(std::string(message) + " at byte " + std::to_string(at_));
    }
    void whitespace() {
        while (at_ < input_.size() && (input_[at_] == ' ' || input_[at_] == '\t' ||
                                       input_[at_] == '\n' || input_[at_] == '\r'))
            ++at_;
    }
    bool take(char c) {
        if (at_ < input_.size() && input_[at_] == c) {
            ++at_;
            return true;
        }
        return false;
    }
    void expect(char c) {
        if (!take(c))
            fail("unexpected token");
    }
    bool digit() const {
        return at_ < input_.size() && input_[at_] >= '0' && input_[at_] <= '9';
    }
    unsigned hex() {
        if (at_ == input_.size())
            fail("incomplete Unicode escape");
        const char c = input_[at_++];
        if (c >= '0' && c <= '9')
            return c - '0';
        if (c >= 'a' && c <= 'f')
            return c - 'a' + 10;
        if (c >= 'A' && c <= 'F')
            return c - 'A' + 10;
        fail("invalid Unicode escape");
    }
    static void utf8(std::string& out, unsigned cp) {
        if (cp <= 0x7f)
            out += static_cast<char>(cp);
        else if (cp <= 0x7ff) {
            out += static_cast<char>(0xc0 | (cp >> 6));
            out += static_cast<char>(0x80 | (cp & 0x3f));
        } else if (cp <= 0xffff) {
            out += static_cast<char>(0xe0 | (cp >> 12));
            out += static_cast<char>(0x80 | ((cp >> 6) & 0x3f));
            out += static_cast<char>(0x80 | (cp & 0x3f));
        } else {
            out += static_cast<char>(0xf0 | (cp >> 18));
            out += static_cast<char>(0x80 | ((cp >> 12) & 0x3f));
            out += static_cast<char>(0x80 | ((cp >> 6) & 0x3f));
            out += static_cast<char>(0x80 | (cp & 0x3f));
        }
    }
    std::string string() {
        expect('"');
        std::string out;
        while (at_ < input_.size()) {
            unsigned char c = static_cast<unsigned char>(input_[at_++]);
            if (c == '"')
                return out;
            if (c < 0x20)
                fail("unescaped control character");
            if (c != '\\') {
                out += static_cast<char>(c);
                continue;
            }
            if (at_ == input_.size())
                fail("incomplete escape");
            switch (input_[at_++]) {
            case '"':
                out += '"';
                break;
            case '\\':
                out += '\\';
                break;
            case '/':
                out += '/';
                break;
            case 'b':
                out += '\b';
                break;
            case 'f':
                out += '\f';
                break;
            case 'n':
                out += '\n';
                break;
            case 'r':
                out += '\r';
                break;
            case 't':
                out += '\t';
                break;
            case 'u': {
                unsigned cp = 0;
                for (int i = 0; i < 4; ++i)
                    cp = (cp << 4) | hex();
                if (cp >= 0xd800 && cp <= 0xdbff) {
                    if (!take('\\') || !take('u'))
                        fail("missing low surrogate");
                    unsigned low = 0;
                    for (int i = 0; i < 4; ++i)
                        low = (low << 4) | hex();
                    if (low < 0xdc00 || low > 0xdfff)
                        fail("invalid low surrogate");
                    cp = 0x10000 + ((cp - 0xd800) << 10) + low - 0xdc00;
                } else if (cp >= 0xdc00 && cp <= 0xdfff)
                    fail("unexpected low surrogate");
                utf8(out, cp);
                break;
            }
            default:
                fail("invalid escape");
            }
        }
        fail("unterminated string");
    }
    Json::Number number() {
        const auto start = at_;
        take('-');
        if (take('0')) {
            if (digit())
                fail("leading zero");
        } else {
            if (!digit())
                fail("invalid number");
            while (digit())
                ++at_;
        }
        if (take('.')) {
            if (!digit())
                fail("invalid fraction");
            while (digit())
                ++at_;
        }
        if (take('e') || take('E')) {
            if (!take('+'))
                take('-');
            if (!digit())
                fail("invalid exponent");
            while (digit())
                ++at_;
        }
        return Json::Number{std::string(input_.substr(start, at_ - start))};
    }
    Json value(unsigned depth) {
        if (depth > 128)
            fail("nesting exceeds 128");
        whitespace();
        if (at_ == input_.size())
            fail("expected value");
        if (input_[at_] == '"')
            return Json(string());
        if (take('{')) {
            Json::Object object;
            whitespace();
            if (take('}'))
                return Json(std::move(object));
            do {
                whitespace();
                if (at_ == input_.size() || input_[at_] != '"')
                    fail("expected object key");
                auto key = string();
                for (const auto& entry : object)
                    if (entry.first == key)
                        fail("duplicate object key");
                whitespace();
                expect(':');
                auto member = value(depth + 1);
                object.emplace_back(std::move(key), std::move(member));
                whitespace();
                if (take('}'))
                    return Json(std::move(object));
                expect(',');
            } while (true);
        }
        if (take('[')) {
            Json::Array array;
            whitespace();
            if (take(']'))
                return Json(std::move(array));
            do {
                array.push_back(value(depth + 1));
                whitespace();
                if (take(']'))
                    return Json(std::move(array));
                expect(',');
            } while (true);
        }
        if (input_.substr(at_, 4) == "null") {
            at_ += 4;
            return Json(nullptr);
        }
        if (input_.substr(at_, 4) == "true") {
            at_ += 4;
            return Json(true);
        }
        if (input_.substr(at_, 5) == "false") {
            at_ += 5;
            return Json(false);
        }
        if (input_[at_] == '-' || digit()) {
            Json out;
            out.value = number();
            return out;
        }
        fail("invalid value");
    }
    std::string_view input_;
    std::size_t at_{};
};

void append_string(std::string& out, std::string_view value) {
    constexpr char hex[] = "0123456789abcdef";
    out += '"';
    for (unsigned char c : value) {
        switch (c) {
        case '"':
            out += "\\\"";
            break;
        case '\\':
            out += "\\\\";
            break;
        case '\b':
            out += "\\b";
            break;
        case '\f':
            out += "\\f";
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
            if (c < 0x20) {
                out += "\\u00";
                out += hex[c >> 4];
                out += hex[c & 15];
            } else
                out += static_cast<char>(c);
        }
    }
    out += '"';
}
void dump(const Json& value, std::string& out) {
    if (value.is_null()) {
        out += "null";
        return;
    }
    if (auto p = std::get_if<bool>(&value.value)) {
        out += *p ? "true" : "false";
        return;
    }
    if (auto p = std::get_if<Json::Number>(&value.value)) {
        out += p->text;
        return;
    }
    if (auto p = std::get_if<std::string>(&value.value)) {
        append_string(out, *p);
        return;
    }
    if (auto p = std::get_if<Json::Array>(&value.value)) {
        out += '[';
        bool first = true;
        for (const auto& v : *p) {
            if (!first)
                out += ',';
            first = false;
            dump(v, out);
        }
        out += ']';
        return;
    }
    const auto& object = std::get<Json::Object>(value.value);
    out += '{';
    bool first = true;
    for (const auto& [key, v] : object) {
        if (!first)
            out += ',';
        first = false;
        append_string(out, key);
        out += ':';
        dump(v, out);
    }
    out += '}';
}
} // namespace

Json::Json(double v) {
    if (!std::isfinite(v))
        throw JsonError("non-finite JSON number");
    value = Number{std::to_string(v)};
}
Json Json::object() {
    return Json(Object{});
}
Json Json::array() {
    return Json(Array{});
}
Json Json::parse(std::string_view text) {
    return Parser(text).parse();
}
std::string Json::dump() const {
    std::string output;
    core::dump(*this, output);
    return output;
}
const Json* Json::find(std::string_view key) const {
    if (auto p = std::get_if<Object>(&value))
        for (const auto& [k, v] : *p)
            if (k == key)
                return &v;
    return nullptr;
}
Json* Json::find(std::string_view key) {
    if (auto p = std::get_if<Object>(&value))
        for (auto& [k, v] : *p)
            if (k == key)
                return &v;
    return nullptr;
}
const Json& Json::at(std::string_view key) const {
    if (auto p = find(key))
        return *p;
    throw JsonError("missing field: " + std::string(key));
}
Json& Json::at(std::string_view key) {
    if (auto p = find(key))
        return *p;
    throw JsonError("missing field: " + std::string(key));
}
Json& Json::set(std::string key, Json v) {
    if (auto p = find(key)) {
        *p = std::move(v);
        return *p;
    }
    if (auto p = std::get_if<Object>(&value)) {
        p->emplace_back(std::move(key), std::move(v));
        return p->back().second;
    }
    throw JsonError("set on non-object");
}
void Json::push(Json v) {
    if (auto p = std::get_if<Array>(&value))
        p->push_back(std::move(v));
    else
        throw JsonError("push on non-array");
}
bool Json::is_null() const {
    return std::holds_alternative<std::nullptr_t>(value);
}
bool Json::is_object() const {
    return std::holds_alternative<Object>(value);
}
bool Json::is_array() const {
    return std::holds_alternative<Array>(value);
}
bool Json::is_string() const {
    return std::holds_alternative<std::string>(value);
}
bool Json::is_number() const {
    return std::holds_alternative<Number>(value);
}
std::string_view Json::string(std::string_view fallback) const {
    if (auto p = std::get_if<std::string>(&value))
        return *p;
    return fallback;
}
std::optional<std::int64_t> Json::integer() const {
    if (auto p = std::get_if<Number>(&value)) {
        std::int64_t n{};
        auto r = std::from_chars(p->text.data(), p->text.data() + p->text.size(), n);
        if (r.ec == std::errc{} && r.ptr == p->text.data() + p->text.size())
            return n;
    }
    return {};
}
std::optional<std::uint64_t> Json::unsigned_integer() const {
    if (auto p = std::get_if<Number>(&value)) {
        std::uint64_t n{};
        auto r = std::from_chars(p->text.data(), p->text.data() + p->text.size(), n);
        if (r.ec == std::errc{} && r.ptr == p->text.data() + p->text.size())
            return n;
    }
    return {};
}
std::optional<double> Json::real() const {
    if (auto p = std::get_if<Number>(&value)) {
        std::istringstream stream(p->text);
        stream.imbue(std::locale::classic());
        double n{};
        if (stream >> n && stream.eof())
            return n;
    }
    return {};
}
bool Json::boolean(bool fallback) const {
    if (auto p = std::get_if<bool>(&value))
        return *p;
    return fallback;
}
const Json::Array& Json::array_value() const {
    return std::get<Array>(value);
}
const Json::Object& Json::object_value() const {
    return std::get<Object>(value);
}
bool Json::operator==(const Json& other) const {
    return value == other.value;
}

} // namespace obsidian::core
