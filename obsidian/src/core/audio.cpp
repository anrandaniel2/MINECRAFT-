#include "obsidian/core/audio.hpp"

#include <algorithm>
#include <cstring>

namespace obsidian::core {
namespace {

std::uint16_t u16(const std::uint8_t* p) {
  return static_cast<std::uint16_t>(p[0]) | (static_cast<std::uint16_t>(p[1]) << 8);
}
std::uint32_t u32(const std::uint8_t* p) {
  return static_cast<std::uint32_t>(p[0]) | (static_cast<std::uint32_t>(p[1]) << 8) |
         (static_cast<std::uint32_t>(p[2]) << 16) | (static_cast<std::uint32_t>(p[3]) << 24);
}

}  // namespace

AudioBuffer decode_wav(const std::vector<std::uint8_t>& encoded) {
  // This is the server-sound WAV contract used by the reference client: 16-bit
  // PCM, mono/stereo, and a playable rate. Other audio formats belong to their
  // own decoders and must not be silently accepted here.
  if (encoded.size() < 12 || std::memcmp(encoded.data(), "RIFF", 4) != 0 ||
      std::memcmp(encoded.data() + 8, "WAVE", 4) != 0) return {};
  bool have_format = false;
  std::uint16_t format = 0, channels = 0, bits = 0;
  std::uint32_t sample_rate = 0;
  const std::uint8_t* data = nullptr;
  std::size_t data_size = 0;
  std::size_t offset = 12;
  while (offset + 8 <= encoded.size()) {
    const std::uint32_t declared_size = u32(encoded.data() + offset + 4);
    const std::size_t body = offset + 8;
    // Match the reference's lenient chunk walk: a truncated final chunk is
    // clamped to the available bytes, then the walk ends.
    const std::size_t available = encoded.size() - body;
    const std::size_t size = std::min<std::size_t>(declared_size, available);
    const std::uint8_t* chunk = encoded.data() + body;
    if (std::memcmp(encoded.data() + offset, "fmt ", 4) == 0 && size >= 16) {
      format = u16(chunk);
      channels = u16(chunk + 2);
      sample_rate = u32(chunk + 4);
      bits = u16(chunk + 14);
      have_format = true;
    } else if (std::memcmp(encoded.data() + offset, "data", 4) == 0) {
      data = chunk;
      data_size = size;
    }
    const std::size_t advance = 8 + static_cast<std::size_t>(declared_size) + (declared_size & 1U);
    if (advance > encoded.size() - offset) break;
    offset += advance;
  }
  if (!have_format || data == nullptr || (channels != 1 && channels != 2) ||
      sample_rate < 1000 || sample_rate > 192000 || format != 1 || bits != 16) return {};
  const std::size_t frame_size = 2 * static_cast<std::size_t>(channels);
  const std::size_t whole_bytes = data_size / frame_size * frame_size;
  if (whole_bytes == 0) return {};
  AudioBuffer result;
  result.sample_rate = sample_rate;
  result.channels = channels;
  result.samples.resize(whole_bytes / 2);
  for (std::size_t i = 0; i < result.samples.size(); ++i) {
    const auto sample = static_cast<std::int16_t>(u16(data + i * 2));
    result.samples[i] = static_cast<float>(sample) / 32768.0f;
  }
  return result.valid() ? result : AudioBuffer{};
}

AudioEngine::AudioEngine(std::shared_ptr<AudioSink> sink) : sink_(std::move(sink)) {}

bool AudioEngine::play(const AudioBuffer& buffer) {
  if (!buffer.valid() || !sink_ || queued_ >= kMaxQueued) return false;
  const std::size_t frames = buffer.samples.size() / buffer.channels;
  ++queued_;
  if (!sink_->write(buffer.samples.data(), frames, buffer.channels, buffer.sample_rate)) {
    --queued_;
    return false;
  }
  return true;
}

void AudioEngine::complete(std::size_t buffers) {
  queued_ = buffers >= queued_ ? 0 : queued_ - buffers;
}

void AudioEngine::clear() { queued_ = 0; }

}  // namespace obsidian::core
