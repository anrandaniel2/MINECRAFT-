#include "obsidian/base/bytes.hpp"

namespace obsidian::base {
namespace {

Error truncated(std::size_t needed, std::size_t remaining) {
    return Error{ErrorCode::ProtocolViolation,
                 "frame ended early: needed " + std::to_string(needed) + " bytes, " +
                     std::to_string(remaining) + " available"};
}

}  // namespace

Status Reader::need(std::size_t count) const noexcept {
    if (remaining() < count) {
        return Error{ErrorCode::ProtocolViolation,
                     "frame ended early: needed " + std::to_string(count) + " bytes, " +
                         std::to_string(remaining()) + " available"};
    }
    return {};
}

Result<Byte> Reader::u8() noexcept {
    if (auto status = need(1); !status.ok()) {
        return status.error();
    }
    return data_[offset_++];
}

Result<std::uint16_t> Reader::u16_be() noexcept {
    if (auto status = need(2); !status.ok()) {
        return status.error();
    }
    const std::uint16_t value = static_cast<std::uint16_t>(
        (static_cast<std::uint16_t>(data_[offset_]) << 8u) |
        static_cast<std::uint16_t>(data_[offset_ + 1]));
    offset_ += 2;
    return value;
}

Result<std::uint16_t> Reader::u16_le() noexcept {
    if (auto status = need(2); !status.ok()) {
        return status.error();
    }
    const std::uint16_t value = static_cast<std::uint16_t>(
        static_cast<std::uint16_t>(data_[offset_]) |
        (static_cast<std::uint16_t>(data_[offset_ + 1]) << 8u));
    offset_ += 2;
    return value;
}

Result<std::uint32_t> Reader::u32_be() noexcept {
    if (auto status = need(4); !status.ok()) {
        return status.error();
    }
    std::uint32_t value = 0;
    for (int index = 0; index < 4; ++index) {
        value = (value << 8u) | static_cast<std::uint32_t>(data_[offset_ + static_cast<std::size_t>(index)]);
    }
    offset_ += 4;
    return value;
}

Result<std::uint32_t> Reader::u32_le() noexcept {
    if (auto status = need(4); !status.ok()) {
        return status.error();
    }
    std::uint32_t value = 0;
    for (int index = 3; index >= 0; --index) {
        value = (value << 8u) | static_cast<std::uint32_t>(data_[offset_ + static_cast<std::size_t>(index)]);
    }
    offset_ += 4;
    return value;
}

Result<std::uint64_t> Reader::u64_be() noexcept {
    if (auto status = need(8); !status.ok()) {
        return status.error();
    }
    std::uint64_t value = 0;
    for (int index = 0; index < 8; ++index) {
        value = (value << 8u) | static_cast<std::uint64_t>(data_[offset_ + static_cast<std::size_t>(index)]);
    }
    offset_ += 8;
    return value;
}

Result<std::uint64_t> Reader::u64_le() noexcept {
    if (auto status = need(8); !status.ok()) {
        return status.error();
    }
    std::uint64_t value = 0;
    for (int index = 7; index >= 0; --index) {
        value = (value << 8u) | static_cast<std::uint64_t>(data_[offset_ + static_cast<std::size_t>(index)]);
    }
    offset_ += 8;
    return value;
}

Result<std::uint32_t> Reader::varuint32() noexcept {
    std::uint32_t value = 0;
    for (int shift = 0; shift < 35; shift += 7) {
        const auto byte = u8();
        if (!byte.ok()) {
            return byte.error();
        }
        value |= static_cast<std::uint32_t>(byte.value() & 0x7fu) << static_cast<unsigned>(shift);
        if ((byte.value() & 0x80u) == 0u) {
            return value;
        }
    }
    return Error{ErrorCode::ProtocolViolation, "varuint32 exceeds five bytes"};
}

Result<std::uint64_t> Reader::varuint64() noexcept {
    std::uint64_t value = 0;
    for (int shift = 0; shift < 70; shift += 7) {
        const auto byte = u8();
        if (!byte.ok()) {
            return byte.error();
        }
        value |= static_cast<std::uint64_t>(byte.value() & 0x7fu) << static_cast<unsigned>(shift);
        if ((byte.value() & 0x80u) == 0u) {
            return value;
        }
    }
    return Error{ErrorCode::ProtocolViolation, "varuint64 exceeds ten bytes"};
}

Result<std::int32_t> Reader::zigzag32() noexcept {
    const auto raw = varuint32();
    if (!raw.ok()) {
        return raw.error();
    }
    const std::uint32_t value = raw.value();
    return static_cast<std::int32_t>((value >> 1u) ^ (~(value & 1u) + 1u));
}

Result<std::int64_t> Reader::zigzag64() noexcept {
    const auto raw = varuint64();
    if (!raw.ok()) {
        return raw.error();
    }
    const std::uint64_t value = raw.value();
    return static_cast<std::int64_t>((value >> 1u) ^ (~(value & 1u) + 1u));
}

Result<std::string> Reader::string() noexcept {
    const auto length = varuint32();
    if (!length.ok()) {
        return length.error();
    }
    if (static_cast<std::size_t>(length.value()) > remaining()) {
        return truncated(length.value(), remaining());
    }
    const ByteSpan slice = data_.subspan(offset_, length.value());
    offset_ += length.value();
    return std::string{reinterpret_cast<const char*>(slice.data()), slice.size()};
}

Result<ByteSpan> Reader::bytes(std::size_t length) noexcept {
    if (auto status = need(length); !status.ok()) {
        return status.error();
    }
    const ByteSpan slice = data_.subspan(offset_, length);
    offset_ += length;
    return slice;
}

Result<ByteSpan> Reader::remaining_bytes() noexcept { return bytes(remaining()); }

Status Reader::skip(std::size_t length) noexcept {
    if (auto status = need(length); !status.ok()) {
        return status;
    }
    offset_ += length;
    return {};
}

void Writer::u8(Byte value) { bytes_.push_back(value); }

void Writer::u16_be(std::uint16_t value) {
    bytes_.push_back(static_cast<Byte>(value >> 8u));
    bytes_.push_back(static_cast<Byte>(value & 0xffu));
}

void Writer::u16_le(std::uint16_t value) {
    bytes_.push_back(static_cast<Byte>(value & 0xffu));
    bytes_.push_back(static_cast<Byte>(value >> 8u));
}

void Writer::u32_be(std::uint32_t value) {
    bytes_.push_back(static_cast<Byte>((value >> 24u) & 0xffu));
    bytes_.push_back(static_cast<Byte>((value >> 16u) & 0xffu));
    bytes_.push_back(static_cast<Byte>((value >> 8u) & 0xffu));
    bytes_.push_back(static_cast<Byte>(value & 0xffu));
}

void Writer::u32_le(std::uint32_t value) {
    bytes_.push_back(static_cast<Byte>(value & 0xffu));
    bytes_.push_back(static_cast<Byte>((value >> 8u) & 0xffu));
    bytes_.push_back(static_cast<Byte>((value >> 16u) & 0xffu));
    bytes_.push_back(static_cast<Byte>((value >> 24u) & 0xffu));
}

void Writer::u64_be(std::uint64_t value) {
    for (int shift = 56; shift >= 0; shift -= 8) {
        bytes_.push_back(static_cast<Byte>((value >> static_cast<unsigned>(shift)) & 0xffu));
    }
}

void Writer::u64_le(std::uint64_t value) {
    for (int shift = 0; shift <= 56; shift += 8) {
        bytes_.push_back(static_cast<Byte>((value >> static_cast<unsigned>(shift)) & 0xffu));
    }
}

void Writer::varuint32(std::uint32_t value) {
    while (value >= 0x80u) {
        bytes_.push_back(static_cast<Byte>((value & 0x7fu) | 0x80u));
        value >>= 7u;
    }
    bytes_.push_back(static_cast<Byte>(value));
}

void Writer::varuint64(std::uint64_t value) {
    while (value >= 0x80u) {
        bytes_.push_back(static_cast<Byte>((value & 0x7fu) | 0x80u));
        value >>= 7u;
    }
    bytes_.push_back(static_cast<Byte>(value));
}

void Writer::zigzag32(std::int32_t value) {
    const auto raw = static_cast<std::uint32_t>((value << 1) ^ (value >> 31));
    varuint32(raw);
}

void Writer::zigzag64(std::int64_t value) {
    const auto raw = static_cast<std::uint64_t>((value << 1) ^ (value >> 63));
    varuint64(raw);
}

void Writer::string(std::string_view text) {
    varuint32(static_cast<std::uint32_t>(text.size()));
    bytes(as_bytes(text));
}

void Writer::bytes(ByteSpan data) { bytes_.insert(bytes_.end(), data.begin(), data.end()); }

void Writer::fill(Byte value, std::size_t count) { bytes_.insert(bytes_.end(), count, value); }

std::size_t Writer::reserve_u32_be() {
    const std::size_t offset = bytes_.size();
    bytes_.insert(bytes_.end(), 4, Byte{0});
    return offset;
}

void Writer::patch_u32_be(std::size_t offset, std::uint32_t value) {
    if (offset + 4 > bytes_.size()) {
        return;
    }
    bytes_[offset] = static_cast<Byte>((value >> 24u) & 0xffu);
    bytes_[offset + 1] = static_cast<Byte>((value >> 16u) & 0xffu);
    bytes_[offset + 2] = static_cast<Byte>((value >> 8u) & 0xffu);
    bytes_[offset + 3] = static_cast<Byte>(value & 0xffu);
}

}  // namespace obsidian::base
