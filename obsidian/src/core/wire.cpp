#include <obsidian/core/wire.hpp>

#include <cstring>
#include <limits>
#include <string>

namespace obsidian::core {
namespace {
template <typename To, typename From> To bits(From value) {
    static_assert(sizeof(To) == sizeof(From));
    To result;
    std::memcpy(&result, &value, sizeof(result));
    return result;
}
} // namespace

std::optional<VarUint> varuint(std::span<const std::uint8_t> data) {
    std::uint32_t value = 0;
    for (std::size_t i = 0; i < 5 && i < data.size(); ++i) {
        const auto byte = data[i];
        const auto bits = std::uint32_t(byte & 0x7f);
        if (i == 4 && bits > 0x0f)
            return {};
        value |= bits << (7 * i);
        if (!(byte & 0x80))
            return VarUint{value, i + 1};
    }
    return {};
}
void append_varuint(Bytes& out, std::uint32_t value) {
    while (value >= 0x80) {
        out.push_back(static_cast<std::uint8_t>((value & 0x7f) | 0x80));
        value >>= 7;
    }
    out.push_back(static_cast<std::uint8_t>(value));
}
std::uint32_t big32(std::span<const std::uint8_t> data) {
    if (data.size() < 4)
        throw WireError("short big-endian integer");
    return (std::uint32_t(data[0]) << 24) | (std::uint32_t(data[1]) << 16) |
           (std::uint32_t(data[2]) << 8) | data[3];
}
std::uint32_t little32(std::span<const std::uint8_t> data) {
    if (data.size() < 4)
        throw WireError("short little-endian integer");
    return std::uint32_t(data[0]) | (std::uint32_t(data[1]) << 8) | (std::uint32_t(data[2]) << 16) |
           (std::uint32_t(data[3]) << 24);
}
void append_big32(Bytes& out, std::uint32_t value) {
    out.push_back(static_cast<std::uint8_t>(value >> 24));
    out.push_back(static_cast<std::uint8_t>(value >> 16));
    out.push_back(static_cast<std::uint8_t>(value >> 8));
    out.push_back(static_cast<std::uint8_t>(value));
}
void append_little32(Bytes& out, std::uint32_t value) {
    out.push_back(static_cast<std::uint8_t>(value));
    out.push_back(static_cast<std::uint8_t>(value >> 8));
    out.push_back(static_cast<std::uint8_t>(value >> 16));
    out.push_back(static_cast<std::uint8_t>(value >> 24));
}
std::size_t frame_length(std::span<const std::uint8_t> header, std::size_t maximum) {
    const auto n = big32(header);
    if (!n)
        throw WireError("zero length frame");
    if (n > maximum)
        throw WireError("frame exceeds limit: " + std::to_string(n));
    return n;
}
Bytes frame(std::span<const std::uint8_t> payload, std::size_t maximum) {
    if (payload.empty())
        throw WireError("zero length frame");
    if (payload.size() > maximum || payload.size() > std::numeric_limits<std::uint32_t>::max())
        throw WireError("frame exceeds limit");
    Bytes out;
    out.reserve(payload.size() + 4);
    append_big32(out, static_cast<std::uint32_t>(payload.size()));
    out.insert(out.end(), payload.begin(), payload.end());
    return out;
}
std::string_view as_text(std::span<const std::uint8_t> bytes) {
    return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
}

std::uint8_t Reader::byte() {
    if (offset_ == bytes_.size())
        throw WireError("unexpected end of packet");
    return bytes_[offset_++];
}
std::uint16_t Reader::u16() {
    const auto a = byte();
    return static_cast<std::uint16_t>(a | (std::uint16_t(byte()) << 8));
}
std::uint32_t Reader::u32() {
    auto bytes = take(4);
    return little32(bytes);
}
std::uint64_t Reader::u64() {
    auto lo = u32();
    return lo | (std::uint64_t(u32()) << 32);
}
float Reader::f32() {
    return bits<float>(u32());
}
double Reader::f64() {
    return bits<double>(u64());
}
std::uint32_t Reader::var32() {
    auto n = varuint(rest());
    if (!n)
        throw WireError("invalid varuint32");
    offset_ += n->size;
    return n->value;
}
std::int32_t Reader::zigzag32() {
    const auto v = var32();
    return static_cast<std::int32_t>(v >> 1) ^ -static_cast<std::int32_t>(v & 1);
}
std::uint64_t Reader::var64() {
    std::uint64_t out = 0;
    for (unsigned i = 0; i < 10; ++i) {
        const auto b = byte();
        if (i == 9 && (b & 0xfe))
            throw WireError("varuint64 overflow");
        out |= std::uint64_t(b & 0x7f) << (7 * i);
        if (!(b & 0x80))
            return out;
    }
    throw WireError("invalid varuint64");
}
std::int64_t Reader::zigzag64() {
    const auto v = var64();
    return static_cast<std::int64_t>(v >> 1) ^ -static_cast<std::int64_t>(v & 1);
}
std::span<const std::uint8_t> Reader::take(std::size_t count) {
    if (count > remaining())
        throw WireError("truncated packet");
    auto out = bytes_.subspan(offset_, count);
    offset_ += count;
    return out;
}
std::string_view Reader::string() {
    return as_text(take(var32()));
}
void Reader::skip(std::size_t count) {
    (void)take(count);
}

} // namespace obsidian::core
