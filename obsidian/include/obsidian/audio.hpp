// Procedural audio mixer: the reference client synthesizes UI/game sounds
// from pack definitions; Obsidian keeps the same playback contract (named
// clips with pitch/volume curves) over a device-independent PCM ring.
// Platforms provide a sink: on Android OpenSL ES, on desktop the default
// backend selected by the app (null sink in headless builds).
#pragma once

#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

namespace obsidian::audio {

struct Clip {
    std::string name;
    std::vector<float> samples; // mono float PCM
    float volume = 1.0F;
    float pitch = 1.0F;
};

class Mixer {
public:
    explicit Mixer(int sampleRate = 48000) : sampleRate_(sampleRate) {}
    void addClip(Clip clip);
    // Schedules a clip starting now (name must match an added clip).
    void play(std::string_view name, float volume = 1.0F, float pitch = 1.0F);
    // Built-in synthesized UI sounds (click, hover, place, break).
    void playUiClick();
    void playPlace();
    // Mixes `frames` stereo frames into out (always writes every frame).
    void render(float* interleavedStereo, size_t frames);
    [[nodiscard]] size_t activeVoices() const;
    [[nodiscard]] int sampleRate() const { return sampleRate_; }

private:
    struct Voice {
        size_t clipIndex = 0;
        double position = 0.0;
        double step = 1.0;
        float volume = 1.0F;
    };
    int sampleRate_;
    std::vector<Clip> clips_;
    std::vector<Voice> voices_;
    mutable std::mutex mutex_;
};

// Generates a short decaying sine/noise blip used for UI feedback.
[[nodiscard]] Clip synthesizedBlip(std::string name, float frequencyHz, float durationSeconds,
                                   int sampleRate, bool noisy);

} // namespace obsidian::audio
