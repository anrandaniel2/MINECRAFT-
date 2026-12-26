// Bedrock wire primitives: unsigned/signed varints, little-endian scalars,
// strings and batch splitting. Semantics match the Go core's session wire
// helpers and the Rust protocol codec contract used by the reference client.
#pragma once

#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace obsidian::wire {

// Bounds: varuint32 is at most five bytes / 32 bits (Go readSessionVaruint32).
[[nodiscard]] inline std::optional<std::pair<uint32_t, size_t>> readVarU32(std::span<const uint8_t> data) {
    uint64_t value = 0;
    size_t limit = data.size() < 5 ? data.size() : 5;
    for (size_t i = 0; i < limit; ++i) {
        uint8_t b = data[i];
        value |= uint64_t(b & 0x7F) << (i * 7);
        if ((b & 0x80) == 0) {
            if (value > 0xFFFF'FFFFULL) return std::nullopt;
            return std::pair<uint32_t, size_t>{uint32_t(value), i + 1};
        }
    }
    return std::nullopt;
}
inline void appendVarU32(std::vector<uint8_t>& out, uint32_t value) {
    do {
        uint8_t b = uint8_t(value & 0x7F);
        value >>= 7;
        if (value != 0) b |= 0x80;
        out.push_back(b);
    } while (value != 0);
}
[[nodiscard]] inline uint32_t zigzagEncode(int32_t v) {
    return uint32_t((v << 1) ^ (v >> 31));
}
[[nodiscard]] inline int32_t zigzagDecode(uint32_t v) {
    return int32_t((v >> 1) ^ uint32_t(-int32_t(v & 1)));
}

// Splits a batch body (after the kind byte) into packet payloads.
// Empty batches and zero-length packets are malformed.
[[nodiscard]] std::optional<std::vector<std::span<const uint8_t>>> splitBatch(std::span<const uint8_t> body);

// Packet header: varuint32 whose low 10 bits are the packet id.
[[nodiscard]] inline std::optional<uint32_t> packetId(std::span<const uint8_t> encodedPacket) {
    auto r = readVarU32(encodedPacket);
    if (!r) return std::nullopt;
    return r->first & 0x3FF;
}
[[nodiscard]] inline std::span<const uint8_t> packetBody(std::span<const uint8_t> encodedPacket) {
    auto r = readVarU32(encodedPacket);
    if (!r || r->second >= encodedPacket.size()) return {};
    return encodedPacket.subspan(r->second);
}
inline std::vector<uint8_t> encodePacket(uint32_t id, std::span<const uint8_t> body) {
    std::vector<uint8_t> out;
    appendVarU32(out, id);
    out.insert(out.end(), body.begin(), body.end());
    return out;
}

// Cursor reader with vanilla-style tolerance options: strict mode reports
// failure; the world layer uses its own zero-fill reader for sub-chunks.
class Reader {
public:
    explicit Reader(std::span<const uint8_t> data) : data_(data) {}
    [[nodiscard]] size_t remaining() const { return data_.size() - pos_; }
    [[nodiscard]] bool atEnd() const { return pos_ >= data_.size(); }
    [[nodiscard]] bool ok() const { return ok_; }
    [[nodiscard]] size_t position() const { return pos_; }

    uint8_t readU8() {
        if (pos_ >= data_.size()) { ok_ = false; return 0; }
        return data_[pos_++];
    }
    int8_t readI8() { return int8_t(readU8()); }
    bool readBool() { return readU8() != 0; }
    uint32_t readVarU32() {
        auto r = obsidian::wire::readVarU32(data_.subspan(pos_));
        if (!r) { ok_ = false; pos_ = data_.size(); return 0; }
        pos_ += r->second;
        return r->first;
    }
    int32_t readVarI32() { return zigzagDecode(readVarU32()); }
    uint16_t readLE16() {
        uint32_t a = readU8(), b = readU8();
        return uint16_t(a | (b << 8));
    }
    uint32_t readLE32() {
        uint32_t v = 0;
        for (int i = 0; i < 4; ++i) v |= uint32_t(readU8()) << (i * 8);
        return v;
    }
    uint64_t readLE64() {
        uint64_t v = 0;
        for (int i = 0; i < 8; ++i) v |= uint64_t(readU8()) << (i * 8);
        return v;
    }
    float readF32() {
        uint32_t bits = readLE32();
        float f;
        std::memcpy(&f, &bits, 4);
        return f;
    }
    std::span<const uint8_t> readBytes(size_t n) {
        std::span<const uint8_t> out;
        if (remaining() >= n) {
            out = data_.subspan(pos_, n);
            pos_ += n;
        } else {
            ok_ = false;
            pos_ = data_.size();
        }
        return out;
    }
    std::span<const uint8_t> readRest() {
        auto out = data_.subspan(pos_);
        pos_ = data_.size();
        return out;
    }
    std::string readString() {
        uint32_t len = readVarU32();
        if (!ok_ || len > remaining()) { ok_ = false; return {}; }
        std::string s(reinterpret_cast<const char*>(data_.data() + pos_), len);
        pos_ += len;
        return s;
    }
    void skip(size_t n) { (void)readBytes(n); }

private:
    std::span<const uint8_t> data_;
    size_t pos_ = 0;
    bool ok_ = true;
};

class Writer {
public:
    void varU32(uint32_t v) { appendVarU32(buf_, v); }
    void varI32(int32_t v) { appendVarU32(buf_, zigzagEncode(v)); }
    void u8(uint8_t v) { buf_.push_back(v); }
    void boolean(bool v) { buf_.push_back(v ? 1 : 0); }
    void le16(uint16_t v) { buf_.push_back(uint8_t(v)); buf_.push_back(uint8_t(v >> 8)); }
    void le32(uint32_t v) { for (int i = 0; i < 4; ++i) buf_.push_back(uint8_t(v >> (i * 8))); }
    void le64(uint64_t v) { for (int i = 0; i < 8; ++i) buf_.push_back(uint8_t(v >> (i * 8))); }
    void f32(float f) { uint32_t bits; std::memcpy(&bits, &f, 4); le32(bits); }
    void bytes(std::span<const uint8_t> b) { buf_.insert(buf_.end(), b.begin(), b.end()); }
    void string(std::string_view s) {
        varU32(uint32_t(s.size()));
        bytes(std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(s.data()), s.size()));
    }
    [[nodiscard]] const std::vector<uint8_t>& data() const { return buf_; }
    [[nodiscard]] std::vector<uint8_t> take() { return std::move(buf_); }

private:
    std::vector<uint8_t> buf_;
};

} // namespace obsidian::wire
