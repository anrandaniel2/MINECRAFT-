// OreUI theme: the colours, metrics and typography the client draws with.
//
// Values come from the pack when it ships an OreUI theme (the reference client reads the same
// theme definitions); otherwise the defaults below reproduce OreUI's dark surface palette and the
// documented design size. Nothing in the UI layer invents a colour at a call site.
#pragma once

#include <cstdint>
#include <string>

#include "obsidian/base/json.hpp"
#include "obsidian/render/draw_list.hpp"

namespace obsidian::ui {

struct Theme {
    // OreUI surface palette.
    render::Color background = render::Color::from_hex(0x1e1e1f);
    render::Color surface = render::Color::from_hex(0x2b2b2d);
    render::Color surface_raised = render::Color::from_hex(0x3a3a3d);
    render::Color surface_pressed = render::Color::from_hex(0x4a4a4e);
    render::Color border = render::Color::from_hex(0x6d6d70);
    render::Color accent = render::Color::from_hex(0x6fb31f);
    render::Color accent_pressed = render::Color::from_hex(0x8cc63f);
    render::Color text = render::Color::from_hex(0xf0f0f0);
    render::Color text_muted = render::Color::from_hex(0xa8a8a8);
    render::Color text_on_accent = render::Color::from_hex(0x101010);
    render::Color destructive = render::Color::from_hex(0xd6432c);
    render::Color shadow = render::Color::rgba(0, 0, 0, 110);

    // Metrics, in design-space units. OreUI's design size is 854x480 with a 0.5 minimum scale.
    float design_width = 854.0f;
    float design_height = 480.0f;
    float button_height = 30.0f;
    float button_spacing = 6.0f;
    float button_corner = 2.0f;
    float panel_padding = 12.0f;
    float slot_size = 20.0f;
    float hotbar_slot = 22.0f;
    float text_scale = 1.0f;

    // Loads the colours and metrics a pack provides; fields absent from the JSON keep defaults.
    void apply_json(const base::JsonValue& root);
    // The built-in theme, equivalent to the pack's own defaults when no pack is installed.
    [[nodiscard]] static Theme builtin();
};

}  // namespace obsidian::ui
