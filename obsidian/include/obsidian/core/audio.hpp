#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace obsidian::core {

struct AudioBuffer {
  std::uint32_t sample_rate = 0;
  std::uint16_t channels = 0;
  std::vector<float> samples; // interleaved, normalized to [-1, 1].
  bool valid() const { return sample_rate > 0 && channels > 0 && !samples.empty() && samples.size() % channels == 0; }
};

AudioBuffer decode_wav(const std::vector<std::uint8_t>& encoded);

class AudioSink {
 public:
  virtual ~AudioSink() = default;
  // Copies or consumes the samples before returning. Asynchronous backends report
  // retired playback through AudioEngine::complete().
  virtual bool write(const float* samples, std::size_t frames, std::uint16_t channels,
                     std::uint32_t sample_rate) = 0;
};

class AudioEngine {
 public:
  explicit AudioEngine(std::shared_ptr<AudioSink> sink = {});
  void set_sink(std::shared_ptr<AudioSink> sink) { sink_ = std::move(sink); }
  bool play(const AudioBuffer& buffer);
  std::size_t queued() const { return queued_; }
  // Retires accepted buffers after their backend has finished with them.
  void complete(std::size_t buffers = 1);
  void clear();

 private:
  std::shared_ptr<AudioSink> sink_;
  std::size_t queued_ = 0;
  static constexpr std::size_t kMaxQueued = 16;
};

}  // namespace obsidian::core
