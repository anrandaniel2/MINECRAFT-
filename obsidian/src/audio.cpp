#include "obsidian/audio.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace obsidian::audio {
namespace {

constexpr double kTwoPi = 6.283185307179586;

class Rng {
public:
    explicit Rng(uint32_t seed) : state_(seed == 0 ? 1 : seed) {}
    float next() {
        state_ = state_ * 1664525u + 1013904223u;
        return float(int32_t(state_)) / float(std::numeric_limits<int32_t>::max());
    }
private:
    uint32_t state_;
};

} // namespace

Clip synthesizedBlip(std::string name, float frequencyHz, float durationSeconds, int sampleRate, bool noisy) {
    Clip clip;
    clip.name = std::move(name);
    size_t frames = size_t(std::max(1.0F, durationSeconds) * float(sampleRate));
    clip.samples.resize(frames);
    Rng rng(0xC0FFEEu + uint32_t(frequencyHz * 10.0F));
    float phase = 0.0F;
    for (size_t i = 0; i < frames; ++i) {
        float t = float(i) / float(frames);
        float envelope = std::exp(-3.0F * t) * (1.0F - t);
        phase += float(kTwoPi) * frequencyHz / float(sampleRate);
        float tone = std::sin(phase);
        float sample = noisy ? (0.6F * tone + 0.4F * rng.next()) : tone;
        clip.samples[i] = sample * envelope;
    }
    return clip;
}

void Mixer::addClip(Clip clip) {
    std::lock_guard lock(mutex_);
    clips_.push_back(std::move(clip));
}

void Mixer::play(std::string_view name, float volume, float pitch) {
    std::lock_guard lock(mutex_);
    for (size_t i = 0; i < clips_.size(); ++i) {
        if (clips_[i].name == name) {
            voices_.push_back({i, 0.0, std::max(0.05, double(pitch)), volume});
            return;
        }
    }
}

void Mixer::playUiClick() {
    if (clips_.empty() || clips_.front().name != "ui.click") {
        addClip(synthesizedBlip("ui.click", 880.0F, 0.07F, sampleRate_, false));
    }
    play("ui.click", 0.5F, 1.0F);
}

void Mixer::playPlace() {
    if (clips_.empty() || clips_.front().name != "block.place") {
        addClip(synthesizedBlip("block.place", 220.0F, 0.09F, sampleRate_, true));
    }
    play("block.place", 0.7F, 1.0F);
}

void Mixer::render(float* interleavedStereo, size_t frames) {
    std::lock_guard lock(mutex_);
    for (size_t i = 0; i < frames * 2; ++i) interleavedStereo[i] = 0.0F;
    for (size_t v = 0; v < voices_.size();) {
        Voice& voice = voices_[v];
        const Clip& clip = clips_[voice.clipIndex];
        double step = voice.step;
        float gain = voice.volume * clip.volume;
        size_t cursor = size_t(voice.position);
        bool alive = cursor < clip.samples.size();
        for (size_t i = 0; i < frames && alive; ++i) {
            size_t index = size_t(voice.position);
            if (index >= clip.samples.size()) { alive = false; break; }
            float sample = clip.samples[index] * gain;
            interleavedStereo[i * 2] += sample;
            interleavedStereo[i * 2 + 1] += sample;
            voice.position += step;
        }
        if (!alive || voice.position >= double(clip.samples.size())) {
            voices_[v] = voices_.back();
            voices_.pop_back();
        } else {
            ++v;
        }
    }
    for (size_t i = 0; i < frames * 2; ++i)
        interleavedStereo[i] = std::clamp(interleavedStereo[i], -1.0F, 1.0F);
}

size_t Mixer::activeVoices() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return voices_.size();
}

} // namespace obsidian::audio
