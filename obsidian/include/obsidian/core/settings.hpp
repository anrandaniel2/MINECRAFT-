// Player settings, persisted as JSON.
//
// Defaults follow the reference client's mobile defaults: 70 degree FOV, 12 chunk render distance,
// touch controls on when the platform reports touch, vsync on. Settings live in one struct so the
// renderer, streamer and UI read the same values, and the file format is stable enough to edit by
// hand.
#pragma once

#include <cstdint>
#include <string>

#include "obsidian/base/json.hpp"
#include "obsidian/base/result.hpp"

namespace obsidian::core {

struct Settings {
    float field_of_view = 70.0f;
    std::int32_t render_distance_chunks = 12;
    bool vsync = true;
    bool smooth_lighting = true;
    bool fancy_graphics = false;   // leaves cutout vs solid, fancy water
    bool show_fps = true;
    bool show_debug = false;
    bool touch_controls = true;
    bool vibration = true;
    bool invert_touch_y = false;
    float touch_sensitivity = 1.0f;
    float ui_scale = 1.0f;
    std::string resource_pack_path;
    std::string last_server;
    std::string display_name = "Obsidian";
    float music_volume = 0.5f;
    float sound_volume = 1.0f;
    // Graphics backend preference: "auto", "vulkan", "reference".
    std::string backend = "auto";
    bool benchmark_mode = false;
    std::int32_t benchmark_frames = 600;
    std::string screenshot_path;

    [[nodiscard]] float view_distance_blocks() const noexcept {
        return static_cast<float>(render_distance_chunks * 16);
    }
    [[nodiscard]] base::JsonValue to_json() const;
    [[nodiscard]] static Settings from_json(const base::JsonValue& root);

    [[nodiscard]] base::Status load(const std::string& path);
    [[nodiscard]] base::Status save(const std::string& path) const;
    // Parses `--key=value` style overrides used by the CLI, benchmark tool and tests.
    [[nodiscard]] base::Status apply_override(const std::string& key, const std::string& value);
};

}  // namespace obsidian::core
