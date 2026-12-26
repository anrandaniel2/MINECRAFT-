#include "obsidian/core/settings.hpp"

#include "obsidian/base/log.hpp"
#include "obsidian/platform/filesystem.hpp"

namespace obsidian::core {

base::JsonValue Settings::to_json() const {
    base::JsonValue root = base::JsonValue::object();
    root["field_of_view"] = base::JsonValue(static_cast<double>(field_of_view));
    root["render_distance_chunks"] = base::JsonValue(render_distance_chunks);
    root["vsync"] = base::JsonValue(vsync);
    root["smooth_lighting"] = base::JsonValue(smooth_lighting);
    root["fancy_graphics"] = base::JsonValue(fancy_graphics);
    root["show_fps"] = base::JsonValue(show_fps);
    root["show_debug"] = base::JsonValue(show_debug);
    root["touch_controls"] = base::JsonValue(touch_controls);
    root["vibration"] = base::JsonValue(vibration);
    root["invert_touch_y"] = base::JsonValue(invert_touch_y);
    root["touch_sensitivity"] = base::JsonValue(static_cast<double>(touch_sensitivity));
    root["ui_scale"] = base::JsonValue(static_cast<double>(ui_scale));
    root["resource_pack_path"] = base::JsonValue(resource_pack_path);
    root["last_server"] = base::JsonValue(last_server);
    root["display_name"] = base::JsonValue(display_name);
    root["music_volume"] = base::JsonValue(static_cast<double>(music_volume));
    root["sound_volume"] = base::JsonValue(static_cast<double>(sound_volume));
    root["backend"] = base::JsonValue(backend);
    root["benchmark_mode"] = base::JsonValue(benchmark_mode);
    root["benchmark_frames"] = base::JsonValue(benchmark_frames);
    root["screenshot_path"] = base::JsonValue(screenshot_path);
    return root;
}

Settings Settings::from_json(const base::JsonValue& root) {
    Settings settings;
    settings.field_of_view = root.number_or("field_of_view", settings.field_of_view);
    settings.render_distance_chunks = root.at("render_distance_chunks").as_int(settings.render_distance_chunks);
    settings.vsync = root.bool_or("vsync", settings.vsync);
    settings.smooth_lighting = root.bool_or("smooth_lighting", settings.smooth_lighting);
    settings.fancy_graphics = root.bool_or("fancy_graphics", settings.fancy_graphics);
    settings.show_fps = root.bool_or("show_fps", settings.show_fps);
    settings.show_debug = root.bool_or("show_debug", settings.show_debug);
    settings.touch_controls = root.bool_or("touch_controls", settings.touch_controls);
    settings.vibration = root.bool_or("vibration", settings.vibration);
    settings.invert_touch_y = root.bool_or("invert_touch_y", settings.invert_touch_y);
    settings.touch_sensitivity = root.number_or("touch_sensitivity", settings.touch_sensitivity);
    settings.ui_scale = root.number_or("ui_scale", settings.ui_scale);
    settings.resource_pack_path = root.string_or("resource_pack_path", settings.resource_pack_path);
    settings.last_server = root.string_or("last_server", settings.last_server);
    settings.display_name = root.string_or("display_name", settings.display_name);
    settings.music_volume = root.number_or("music_volume", settings.music_volume);
    settings.sound_volume = root.number_or("sound_volume", settings.sound_volume);
    settings.backend = root.string_or("backend", settings.backend);
    settings.benchmark_mode = root.bool_or("benchmark_mode", settings.benchmark_mode);
    settings.benchmark_frames = root.at("benchmark_frames").as_int(settings.benchmark_frames);
    settings.screenshot_path = root.string_or("screenshot_path", settings.screenshot_path);
    return settings;
}

base::Status Settings::load(const std::string& path) {
    auto text = platform::read_text_file(path);
    if (!text) {
        return base::Status{};  // first run: defaults are correct
    }
    auto parsed = base::parse_json(text.value());
    if (!parsed) {
        OBS_WARN("settings", "settings file is not valid JSON; keeping defaults");
        return base::Status{};
    }
    *this = from_json(parsed.value());
    return base::Status{};
}

base::Status Settings::save(const std::string& path) const {
    return platform::write_text_file(path, to_json().dump(2));
}

base::Status Settings::apply_override(const std::string& key, const std::string& value) {
    auto number = [&value]() { return std::stof(value); };
    auto flag = [&value]() { return value == "1" || value == "true" || value == "on"; };
    if (key == "fov") {
        field_of_view = number();
    } else if (key == "render-distance") {
        render_distance_chunks = std::max(2, std::stoi(value));
    } else if (key == "vsync") {
        vsync = flag();
    } else if (key == "smooth-lighting") {
        smooth_lighting = flag();
    } else if (key == "fancy") {
        fancy_graphics = flag();
    } else if (key == "touch") {
        touch_controls = flag();
    } else if (key == "ui-scale") {
        ui_scale = number();
    } else if (key == "backend") {
        backend = value;
    } else if (key == "pack") {
        resource_pack_path = value;
    } else if (key == "server") {
        last_server = value;
    } else if (key == "name") {
        display_name = value;
    } else if (key == "benchmark") {
        benchmark_mode = flag();
    } else if (key == "benchmark-frames") {
        benchmark_frames = std::stoi(value);
    } else if (key == "screenshot") {
        screenshot_path = value;
    } else if (key == "debug") {
        show_debug = flag();
    } else {
        return base::Status{base::ErrorCode::InvalidArgument, "unknown setting: " + key};
    }
    return base::Status{};
}

}  // namespace obsidian::core
