#include "obsidian/ui/theme.hpp"

namespace obsidian::ui {
namespace {

render::Color colour_from(const base::JsonValue& value, render::Color fallback) {
    if (value.is_array() && value.size() >= 3) {
        const auto clamp_channel = [](const base::JsonValue& item) {
            const int raw = item.as_int(255);
            return static_cast<std::uint8_t>(raw < 0 ? 0 : (raw > 255 ? 255 : raw));
        };
        const std::uint8_t alpha =
            value.size() >= 4 ? clamp_channel(value[3]) : static_cast<std::uint8_t>(255);
        return render::Color{clamp_channel(value[0]), clamp_channel(value[1]),
                             clamp_channel(value[2]), alpha};
    }
    if (value.is_string()) {
        const std::string text = value.as_string();
        if (text.size() == 7 && text[0] == '#') {
            return render::Color::from_hex(static_cast<std::uint32_t>(std::stoul(text.substr(1), nullptr, 16)));
        }
    }
    return fallback;
}

void read_colour(const base::JsonValue& root, const char* key, render::Color& target) {
    if (const base::JsonValue* value = root.find(key); value != nullptr) {
        target = colour_from(*value, target);
    }
}

void read_float(const base::JsonValue& root, const char* key, float& target) {
    if (const base::JsonValue* value = root.find(key); value != nullptr && value->is_number()) {
        target = value->as_float(target);
    }
}

}  // namespace

Theme Theme::builtin() { return Theme{}; }

void Theme::apply_json(const base::JsonValue& root) {
    read_colour(root, "background", background);
    read_colour(root, "surface", surface);
    read_colour(root, "surface_raised", surface_raised);
    read_colour(root, "surface_pressed", surface_pressed);
    read_colour(root, "border", border);
    read_colour(root, "accent", accent);
    read_colour(root, "accent_pressed", accent_pressed);
    read_colour(root, "text", text);
    read_colour(root, "text_muted", text_muted);
    read_colour(root, "text_on_accent", text_on_accent);
    read_colour(root, "destructive", destructive);
    read_float(root, "design_width", design_width);
    read_float(root, "design_height", design_height);
    read_float(root, "button_height", button_height);
    read_float(root, "button_spacing", button_spacing);
    read_float(root, "panel_padding", panel_padding);
    read_float(root, "slot_size", slot_size);
    read_float(root, "hotbar_slot", hotbar_slot);
    read_float(root, "text_scale", text_scale);
}

}  // namespace obsidian::ui
