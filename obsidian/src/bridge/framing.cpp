#include "obsidian/bridge/framing.hpp"

#include <algorithm>
#include <limits>

namespace obsidian::bridge {
namespace {

void validate_length(std::size_t length, std::size_t maximum) {
  if (length == 0) throw BridgeError("zero-length bridge frame");
  if (length > maximum) throw BridgeError("bridge frame exceeds its configured limit");
}

}  // namespace

std::vector<std::uint8_t> encode_frame(std::span<const std::uint8_t> payload, std::size_t maximum) {
  validate_length(payload.size(), maximum);
  if (payload.size() > std::numeric_limits<std::uint32_t>::max()) throw BridgeError("bridge frame is too large");
  std::vector<std::uint8_t> result(4 + payload.size());
  const auto length = static_cast<std::uint32_t>(payload.size());
  result[0] = static_cast<std::uint8_t>(length >> 24);
  result[1] = static_cast<std::uint8_t>(length >> 16);
  result[2] = static_cast<std::uint8_t>(length >> 8);
  result[3] = static_cast<std::uint8_t>(length);
  std::copy(payload.begin(), payload.end(), result.begin() + 4);
  return result;
}

void FrameDecoder::consume(std::span<const std::uint8_t> bytes,
                           std::vector<std::vector<std::uint8_t>>& output) {
  buffered_.insert(buffered_.end(), bytes.begin(), bytes.end());
  std::size_t offset = 0;
  while (true) {
    if (expected_ == 0) {
      if (buffered_.size() - offset < 4) break;
      const std::uint32_t length = (static_cast<std::uint32_t>(buffered_[offset]) << 24) |
                                   (static_cast<std::uint32_t>(buffered_[offset + 1]) << 16) |
                                   (static_cast<std::uint32_t>(buffered_[offset + 2]) << 8) |
                                   static_cast<std::uint32_t>(buffered_[offset + 3]);
      validate_length(length, maximum_);
      expected_ = length;
      offset += 4;
    }
    if (buffered_.size() - offset < expected_) break;
    output.emplace_back(buffered_.begin() + static_cast<std::ptrdiff_t>(offset),
                        buffered_.begin() + static_cast<std::ptrdiff_t>(offset + expected_));
    offset += expected_;
    expected_ = 0;
  }
  if (offset != 0) buffered_.erase(buffered_.begin(), buffered_.begin() + static_cast<std::ptrdiff_t>(offset));
  // A malicious stream can otherwise grow an incomplete header/payload without bound.
  if (expected_ != 0 && buffered_.size() > expected_ + 4) throw BridgeError("invalid partial bridge frame");
}

void FrameDecoder::finish() const {
  if (expected_ != 0 || !buffered_.empty()) throw BridgeError("truncated bridge frame");
}

void FrameDecoder::reset() {
  buffered_.clear();
  expected_ = 0;
}

std::vector<std::uint8_t> encode_varuint32(std::uint32_t value) {
  std::vector<std::uint8_t> result;
  do {
    std::uint8_t byte = value & 0x7fU;
    value >>= 7;
    if (value != 0) byte |= 0x80U;
    result.push_back(byte);
  } while (value != 0);
  return result;
}

std::pair<std::uint32_t, std::size_t> decode_varuint32(std::span<const std::uint8_t> bytes) {
  std::uint32_t value = 0;
  for (std::size_t i = 0; i < std::min<std::size_t>(bytes.size(), 5); ++i) {
    const auto byte = bytes[i];
    if (i == 4 && (byte & 0xf0U) != 0) throw BridgeError("varuint32 overflow");
    value |= static_cast<std::uint32_t>(byte & 0x7fU) << (7 * i);
    if ((byte & 0x80U) == 0) return {value, i + 1};
  }
  throw BridgeError("truncated or oversized varuint32");
}

std::vector<std::uint8_t> encode_batch(const std::vector<std::vector<std::uint8_t>>& packets) {
  if (packets.empty()) throw BridgeError("empty Bedrock batch");
  std::vector<std::uint8_t> result;
  for (const auto& packet : packets) {
    if (packet.empty() || packet.size() > kMaxFrameLength) throw BridgeError("invalid Bedrock packet length");
    const auto length = encode_varuint32(static_cast<std::uint32_t>(packet.size()));
    result.insert(result.end(), length.begin(), length.end());
    result.insert(result.end(), packet.begin(), packet.end());
  }
  return result;
}

std::vector<std::vector<std::uint8_t>> decode_batch(std::span<const std::uint8_t> body) {
  if (body.empty()) throw BridgeError("empty Bedrock batch");
  std::vector<std::vector<std::uint8_t>> result;
  std::size_t offset = 0;
  while (offset < body.size()) {
    const auto [length, used] = decode_varuint32(body.subspan(offset));
    offset += used;
    if (length == 0 || length > body.size() - offset || length > kMaxFrameLength)
      throw BridgeError("invalid Bedrock batch packet length");
    result.emplace_back(body.begin() + static_cast<std::ptrdiff_t>(offset),
                        body.begin() + static_cast<std::ptrdiff_t>(offset + length));
    offset += length;
  }
  if (result.empty()) throw BridgeError("empty Bedrock batch");
  return result;
}

}  // namespace obsidian::bridge
