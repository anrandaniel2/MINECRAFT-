// Length-prefixed frame codec for the local stream to the Go core.
//
// Wire format matches crates/bridge/src/framed.rs (BridgeCodec): each frame is a
// 4-byte big-endian unsigned payload length followed by the payload. Zero-length
// frames are rejected, as are payloads above the configured maximum. The limit is
// checked before the payload is buffered, so a hostile length cannot force a
// large allocation.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <stdexcept>
#include <vector>

namespace obsidian::bridge {

// Largest session frame payload; equals MAX_FRAME_LEN in crates/bridge/src/contract.rs.
inline constexpr std::size_t kMaxSessionFrameBytes = 67108864;

enum class FrameError {
    ZeroLength,
    TooLarge,
};

class FrameProtocolError : public std::runtime_error {
public:
    FrameProtocolError(FrameError kind, std::size_t length, std::size_t maximum);
    [[nodiscard]] FrameError kind() const noexcept { return kind_; }

private:
    FrameError kind_;
};

// Encodes one payload into a new buffer. Throws FrameProtocolError when the
// payload is empty or exceeds `maximum`.
[[nodiscard]] std::vector<std::byte> encode_frame(std::span<const std::byte> payload,
                                                  std::size_t maximum = kMaxSessionFrameBytes);

// Incremental decoder. Feed bytes as they arrive; drain complete frames with next().
class FrameDecoder {
public:
    explicit FrameDecoder(std::size_t maximum = kMaxSessionFrameBytes) noexcept;

    void feed(std::span<const std::byte> bytes);

    // Returns the next complete payload, or std::nullopt when more bytes are needed.
    // Throws FrameProtocolError on an invalid header; the decoder is then unusable.
    [[nodiscard]] std::optional<std::vector<std::byte>> next();

    // Bytes buffered but not yet returned as frames.
    [[nodiscard]] std::size_t buffered() const noexcept { return buffer_.size() - offset_; }

private:
    std::vector<std::byte> buffer_;
    std::size_t offset_ = 0;
    std::size_t maximum_;
    std::optional<std::size_t> expected_payload_;
    bool poisoned_ = false;
};

}  // namespace obsidian::bridge
