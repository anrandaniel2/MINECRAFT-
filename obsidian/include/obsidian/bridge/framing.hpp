#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace obsidian::bridge {

inline constexpr std::size_t kMaxFrameLength = 67108864;
inline constexpr std::size_t kMaxControlFrameLength = 65536;
inline constexpr std::size_t kMaxPingTargets = 64;
inline constexpr std::size_t kPackChunkBytes = 4194304;
inline constexpr std::uint8_t kSessionConnect = 1;
inline constexpr std::uint8_t kSessionBatch = 2;
inline constexpr std::uint8_t kSessionHandoff = 3;
inline constexpr std::uint8_t kSessionPackData = 4;
inline constexpr std::uint8_t kSessionTransfer = 5;
inline constexpr std::uint8_t kSessionDisconnect = 6;

class BridgeError : public std::runtime_error {
 public:
  explicit BridgeError(const std::string& message) : std::runtime_error(message) {}
};

std::vector<std::uint8_t> encode_frame(std::span<const std::uint8_t> payload,
                                       std::size_t maximum = kMaxFrameLength);

class FrameDecoder {
 public:
  explicit FrameDecoder(std::size_t maximum = kMaxFrameLength) : maximum_(maximum) {}
  // Feeds arbitrary stream fragments. Complete frames are appended in wire order.
  void consume(std::span<const std::uint8_t> bytes, std::vector<std::vector<std::uint8_t>>& output);
  void finish() const;
  void reset();

 private:
  std::size_t maximum_;
  std::vector<std::uint8_t> buffered_;
  std::size_t expected_ = 0; // zero means reading the four-byte header.
};

std::vector<std::uint8_t> encode_varuint32(std::uint32_t value);
std::pair<std::uint32_t, std::size_t> decode_varuint32(std::span<const std::uint8_t> bytes);

std::vector<std::uint8_t> encode_batch(const std::vector<std::vector<std::uint8_t>>& packets);
std::vector<std::vector<std::uint8_t>> decode_batch(std::span<const std::uint8_t> body);

}  // namespace obsidian::bridge
