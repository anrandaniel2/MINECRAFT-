// Bounds-checked byte cursors and the integer encodings the Bedrock protocol uses.
//
// The Go core owns the network transports; Obsidian owns the packet batch framing it exchanges
// with that core, so it needs one strict reader/writer pair. Every read validates the remaining
// length and reports `ProtocolViolation` instead of reading past the frame: malformed framing is
// rejected, odd-but-well-formed data is skipped by the caller.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

#include "obsidian/base/result.hpp"

namespace obsidian::base {

using Byte = std::uint8_t;
using ByteSpan = std::span<const Byte>;
using MutableByteSpan = std::span<Byte>;
using ByteBuffer = std::vector<Byte>;

[[nodiscard]] inline ByteSpan as_bytes(std::string_view text) noexcept {
    return ByteSpan{reinterpret_cast<const Byte*>(text.data()), text.size()};
}

// Largest payload the bridge admits. Mirrors `MAX_FRAME_LEN` in the shared bridge contract
// (crates/bridge/data/contract.json): a frame that exceeds it is refused before allocation.
inline constexpr std::size_t kMaxFrameLength = 64u * 1024u * 1024u;
inline constexpr std::size_t kControlMaxFrameLength = 64u * 1024u;

// Sequential reader over a borrowed span. Copying a Reader is cheap and is how consumers fork a
// parse (for example, peeking a packet ID before decoding the body).
class Reader {
public:
    explicit Reader(ByteSpan data) noexcept : data_(data) {}

    [[nodiscard]] std::size_t remaining() const noexcept { return data_.size() - offset_; }
    [[nodiscard]] std::size_t offset() const noexcept { return offset_; }
    [[nodiscard]] bool empty() const noexcept { return remaining() == 0; }
    [[nodiscard]] ByteSpan rest() const noexcept { return data_.subspan(offset_); }

    [[nodiscard]] Result<Byte> u8() noexcept;
    [[nodiscard]] Result<std::uint16_t> u16_be() noexcept;
    [[nodiscard]] Result<std::uint16_t> u16_le() noexcept;
    [[nodiscard]] Result<std::uint32_t> u32_be() noexcept;
    [[nodiscard]] Result<std::uint32_t> u32_le() noexcept;
    [[nodiscard]] Result<std::uint64_t> u64_be() noexcept;
    [[nodiscard]] Result<std::uint64_t> u64_le() noexcept;

    // Bedrock's unsigned LEB128 varint, used for packet IDs, batch lengths and string sizes.
    [[nodiscard]] Result<std::uint32_t> varuint32() noexcept;
    [[nodiscard]] Result<std::uint64_t> varuint64() noexcept;
    // Zigzag-mapped signed varint (`(n << 1) ^ (n >> 63)`), used by Bedrock coordinates.
    [[nodiscard]] Result<std::int32_t> zigzag32() noexcept;
    [[nodiscard]] Result<std::int64_t> zigzag64() noexcept;

    // A varuint32-prefixed UTF-8 string.
    [[nodiscard]] Result<std::string> string() noexcept;

    // A length-prefixed byte run; the returned span borrows this reader's buffer.
    [[nodiscard]] Result<ByteSpan> bytes(std::size_t length) noexcept;
    [[nodiscard]] Result<ByteSpan> remaining_bytes() noexcept;

    // Consumes `length` bytes without producing a span.
    Status skip(std::size_t length) noexcept;

private:
    [[nodiscard]] Status need(std::size_t count) const noexcept;

    ByteSpan data_;
    std::size_t offset_ = 0;
};

// Append-only writer. Growth is amortised, and the caller reserves when it knows the size.
class Writer {
public:
    Writer() = default;
    explicit Writer(std::size_t reserve_bytes) { bytes_.reserve(reserve_bytes); }

    void u8(Byte value);
    void u16_be(std::uint16_t value);
    void u16_le(std::uint16_t value);
    void u32_be(std::uint32_t value);
    void u32_le(std::uint32_t value);
    void u64_be(std::uint64_t value);
    void u64_le(std::uint64_t value);
    void varuint32(std::uint32_t value);
    void varuint64(std::uint64_t value);
    void zigzag32(std::int32_t value);
    void zigzag64(std::int64_t value);
    void string(std::string_view text);
    void bytes(ByteSpan data);
    void fill(Byte value, std::size_t count);

    // Reserves room for a length prefix, returns its offset; `patch_u32_be` fills it once the
    // payload length is known. The handoff message needs exactly this.
    [[nodiscard]] std::size_t reserve_u32_be();
    void patch_u32_be(std::size_t offset, std::uint32_t value);

    [[nodiscard]] std::size_t size() const noexcept { return bytes_.size(); }
    [[nodiscard]] ByteSpan span() const noexcept { return ByteSpan{bytes_.data(), bytes_.size()}; }
    [[nodiscard]] const ByteBuffer& buffer() const noexcept { return bytes_; }
    [[nodiscard]] ByteBuffer take() { return std::move(bytes_); }
    void clear() noexcept { bytes_.clear(); }

private:
    ByteBuffer bytes_;
};

// Number of bytes a varuint32 encoding occupies; batch writers size frames with it.
[[nodiscard]] constexpr std::size_t varuint32_size(std::uint32_t value) noexcept {
    std::size_t size = 1;
    while (value >= 0x80u) {
        value >>= 7u;
        ++size;
    }
    return size;
}

}  // namespace obsidian::base
