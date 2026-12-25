#include "bridge/frame_codec.h"

#include <cstddef>
#include <string>

namespace obsidian::bridge {
namespace {

constexpr std::size_t kHeaderBytes = 4;

std::string describe(FrameError kind, std::size_t length, std::size_t maximum) {
    switch (kind) {
        case FrameError::ZeroLength:
            return "bridge frame has zero length";
        case FrameError::TooLarge:
            return "bridge frame of " + std::to_string(length) + " bytes exceeds maximum " +
                   std::to_string(maximum);
    }
    return "bridge frame error";
}

void validate(std::size_t length, std::size_t maximum) {
    if (length == 0) {
        throw FrameProtocolError(FrameError::ZeroLength, length, maximum);
    }
    if (length > maximum) {
        throw FrameProtocolError(FrameError::TooLarge, length, maximum);
    }
}

}  // namespace

FrameProtocolError::FrameProtocolError(FrameError kind, std::size_t length, std::size_t maximum)
    : std::runtime_error(describe(kind, length, maximum)), kind_(kind) {}

std::vector<std::byte> encode_frame(std::span<const std::byte> payload, std::size_t maximum) {
    validate(payload.size(), maximum);
    if (payload.size() > UINT32_MAX) {
        throw FrameProtocolError(FrameError::TooLarge, payload.size(), UINT32_MAX);
    }
    const auto length = static_cast<std::uint32_t>(payload.size());
    std::vector<std::byte> out;
    out.reserve(kHeaderBytes + payload.size());
    out.push_back(static_cast<std::byte>(length >> 24));
    out.push_back(static_cast<std::byte>(length >> 16));
    out.push_back(static_cast<std::byte>(length >> 8));
    out.push_back(static_cast<std::byte>(length));
    out.insert(out.end(), payload.begin(), payload.end());
    return out;
}

FrameDecoder::FrameDecoder(std::size_t maximum) noexcept : maximum_(maximum) {}

void FrameDecoder::feed(std::span<const std::byte> bytes) {
    // Compact consumed bytes before growing, so the buffer tracks unread data only.
    if (offset_ > 0 && offset_ >= buffer_.size() / 2) {
        buffer_.erase(buffer_.begin(), buffer_.begin() + static_cast<std::ptrdiff_t>(offset_));
        offset_ = 0;
    }
    buffer_.insert(buffer_.end(), bytes.begin(), bytes.end());
}

std::optional<std::vector<std::byte>> FrameDecoder::next() {
    if (poisoned_) {
        throw std::logic_error("FrameDecoder used after a protocol error");
    }
    try {
        if (!expected_payload_) {
            if (buffered() < kHeaderBytes) {
                return std::nullopt;
            }
            const std::byte* p = buffer_.data() + offset_;
            const auto length = (static_cast<std::uint32_t>(p[0]) << 24) |
                                (static_cast<std::uint32_t>(p[1]) << 16) |
                                (static_cast<std::uint32_t>(p[2]) << 8) |
                                static_cast<std::uint32_t>(p[3]);
            validate(length, maximum_);
            expected_payload_ = length;
            offset_ += kHeaderBytes;
        }
        const std::size_t length = *expected_payload_;
        if (buffered() < length) {
            return std::nullopt;
        }
        const auto first = buffer_.begin() + static_cast<std::ptrdiff_t>(offset_);
        std::vector<std::byte> payload(first, first + static_cast<std::ptrdiff_t>(length));
        offset_ += length;
        expected_payload_.reset();
        return payload;
    } catch (...) {
        poisoned_ = true;
        throw;
    }
}

}  // namespace obsidian::bridge
