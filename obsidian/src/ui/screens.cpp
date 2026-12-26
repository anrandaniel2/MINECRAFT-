#include "obsidian/ui/screens.hpp"

#include <algorithm>
#include <cmath>

namespace obsidian::ui {
namespace {

render::Rect2 centred(float width, float height, float top, const ScreenOptions& options) {
    return render::Rect2{(options.width - width) * 0.5f, top, width, height};
}


}  // namespace

const char* to_string(ScreenId id) noexcept {
    switch (id) {
        case ScreenId::Startup: return "startup";
        case ScreenId::Title: return "title";
        case ScreenId::Playing: return "playing";
        case ScreenId::Pause: return "pause";
        case ScreenId::Inventory: return "inventory";
        case ScreenId::Settings: return "settings";
        case ScreenId::Chat: return "chat";
        case ScreenId::Disconnected: return "disconnected";
        default: return "unknown";
    }
}

ScreenRenderer::ScreenRenderer(const assets::AssetManager& assets, Theme theme)
    : assets_(assets), theme_(std::move(theme)) {}

void ScreenRenderer::draw_button(ScreenOutput& output, const Button& button, float ui_scale) {
    const float ui = std::max(ui_scale, 0.1f);
    const render::Color fill = button.primary ? theme_.accent : theme_.surface_raised;
    const render::Color text_colour = button.primary ? theme_.text_on_accent : theme_.text;
    output.draw.rect(button.rect, fill);
    output.draw.outline(button.rect, theme_.border, 1.0f * ui);
    if (!button.enabled) {
        output.draw.rect(button.rect, theme_.background.with_alpha(140));
    }
    if (button.slider >= 0.0f) {
        const render::Rect2 track{button.rect.x + 8.0f * ui,
                                  button.rect.y + button.rect.height * 0.5f - 2.0f * ui,
                                  button.rect.width - 16.0f * ui, 4.0f * ui};
        output.draw.rect(track, theme_.surface);
        output.draw.rect(render::Rect2{track.x, track.y, track.width * std::clamp(button.slider, 0.0f, 1.0f), track.height},
                         theme_.accent);
    }
    if (button.toggle) {
        const render::Rect2 switch_rect{button.rect.right() - 34.0f * ui,
                                        button.rect.y + 6.0f * ui, 26.0f * ui,
                                        button.rect.height - 12.0f * ui};
        output.draw.rect(switch_rect, button.toggled ? theme_.accent : theme_.surface_pressed);
    }
    // The label used to be drawn at a fixed 1.6 regardless of the GUI scale, so on a tablet every
    // button was a large rectangle with a few pixels of text in the middle.
    const float scale = 1.6f * ui;
    const float text_width = static_cast<float>(button.label.size()) * 6.0f * scale;
    output.draw.text(button.rect.x + (button.rect.width - text_width) * 0.5f,
                     button.rect.y + (button.rect.height - 7.0f * scale) * 0.5f, button.label,
                     button.enabled ? text_colour : theme_.text_muted, scale, true);
}

void ScreenRenderer::build_hud(ScreenOutput& output, const HudState& hud,
                               const ScreenOptions& options) {
    const float ui = options.ui_scale;
    // Hotbar: bottom-centre, nine slots. On touch devices it sits above the thumb zone.
    const float slot = theme_.hotbar_slot * ui;
    const float hotbar_width = slot * 9.0f + 2.0f * ui;
    const float bottom_margin = hud.touch_controls ? 56.0f * ui : 12.0f * ui;
    const render::Rect2 hotbar{(options.width - hotbar_width) * 0.5f,
                               options.height - bottom_margin - slot, hotbar_width, slot + 2.0f * ui};
    output.draw.rect(hotbar.inset(-2.0f * ui), theme_.background.with_alpha(150));
    for (int index = 0; index < 9; ++index) {
        const render::Rect2 cell{hotbar.x + 1.0f * ui + static_cast<float>(index) * slot, hotbar.y + 1.0f * ui,
                                 slot - 2.0f * ui, slot - 2.0f * ui};
        const bool selected = hud.selected_slot == static_cast<std::uint8_t>(index);
        output.draw.rect(cell, selected ? theme_.surface_pressed : theme_.surface.with_alpha(200));
        output.draw.outline(cell, selected ? theme_.accent : theme_.border.with_alpha(140),
                            selected ? 2.0f * ui : 1.0f * ui);
        const HotbarSlot& content = hud.hotbar[static_cast<std::size_t>(index)];
        if (content.tile >= 0) {
            // Slot icons come from the terrain atlas; the atlas layout is uniform so the texel rect
            // is derived from the tile index.
            const auto& atlas = assets_.atlas();
            const float tiles = static_cast<float>(atlas.tiles_per_row);
            const auto tile_index = static_cast<std::uint32_t>(content.tile);
            const float column = static_cast<float>(tile_index % atlas.tiles_per_row);
            const float row = static_cast<float>(tile_index / atlas.tiles_per_row);
            output.draw.sprite(cell.inset(2.0f * ui),
                               render::SpriteRect{column / tiles, row / tiles,
                                                  (column + 1.0f) / tiles, (row + 1.0f) / tiles},
                               render::Color::rgba(255, 255, 255, 255));
        }
        if (!content.count.empty()) {
            output.draw.text(cell.right() - 7.0f * ui, cell.bottom() - 9.0f * ui, content.count,
                             theme_.text, 1.0f * ui, true);
        }
    }

    // Health and hunger bars above the hotbar, vanilla order (hearts left, hunger right).
    const float bar_y = hotbar.y - 12.0f * ui;
    const float bar_width = slot * 9.0f;
    const float heart_size = 8.0f * ui;
    for (int index = 0; index < 10; ++index) {
        const float fraction = std::clamp(hud.health - static_cast<float>(index) * 2.0f, 0.0f, 2.0f);
        const render::Rect2 heart{hotbar.x + static_cast<float>(index) * (heart_size + 1.0f * ui), bar_y,
                                  heart_size, heart_size};
        output.draw.rect(heart, theme_.background.with_alpha(170));
        if (fraction > 0.0f) {
            output.draw.rect(render::Rect2{heart.x, heart.y, heart.width,
                                           heart.height * (fraction * 0.5f)},
                             render::Color::from_hex(0xd63b3b));
        }
    }
    for (int index = 0; index < 10; ++index) {
        const float fraction = std::clamp(hud.food - static_cast<float>(index) * 2.0f, 0.0f, 2.0f);
        const render::Rect2 drumstick{hotbar.right() - static_cast<float>(index + 1) * (heart_size + 1.0f * ui),
                                      bar_y, heart_size, heart_size};
        output.draw.rect(drumstick, theme_.background.with_alpha(170));
        if (fraction > 0.0f) {
            output.draw.rect(render::Rect2{drumstick.x, drumstick.y, drumstick.width,
                                           drumstick.height * (fraction * 0.5f)},
                             render::Color::from_hex(0xb9772f));
        }
    }
    if (hud.air < 300.0f) {
        for (int index = 0; index < 10; ++index) {
            const render::Rect2 bubble{hotbar.x + static_cast<float>(index) * (heart_size + 1.0f * ui),
                                       bar_y - 10.0f * ui, heart_size, heart_size};
            if (hud.air > static_cast<float>(index) * 30.0f) {
                output.draw.rect(bubble, render::Color::from_hex(0x5aa8d8).with_alpha(200));
            }
        }
    }
    (void)bar_width;

    if (hud.show_crosshair) {
        const float centre_x = options.width * 0.5f;
        const float centre_y = options.height * 0.5f;
        const float arm = 5.0f * ui;
        const render::Color crosshair = render::Color::rgba(255, 255, 255, 190);
        output.draw.rect(render::Rect2{centre_x - arm, centre_y - 0.5f * ui, arm * 2.0f, 1.0f * ui},
                         crosshair);
        output.draw.rect(render::Rect2{centre_x - 0.5f * ui, centre_y - arm, 1.0f * ui, arm * 2.0f},
                         crosshair);
    }

    // Chat: bottom-left, last eight lines, above the hotbar.
    const float chat_y = hotbar.y - 26.0f * ui;
    const std::size_t visible_lines = std::min<std::size_t>(hud.chat_lines.size(), 8);
    for (std::size_t index = 0; index < visible_lines; ++index) {
        const std::string& line = hud.chat_lines[hud.chat_lines.size() - 1 - index];
        output.draw.text(8.0f * ui, chat_y - static_cast<float>(index) * 10.0f * ui, line,
                         theme_.text, 1.0f * ui, true);
    }

    if (!hud.title.empty()) {
        const float scale = 3.0f * ui;
        const float width = static_cast<float>(hud.title.size()) * 6.0f * scale;
        output.draw.text((options.width - width) * 0.5f, options.height * 0.24f, hud.title,
                         theme_.text, scale, true);
    }
    if (!hud.subtitle.empty()) {
        const float scale = 2.0f * ui;
        const float width = static_cast<float>(hud.subtitle.size()) * 6.0f * scale;
        output.draw.text((options.width - width) * 0.5f, options.height * 0.24f + 26.0f * ui,
                         hud.subtitle, theme_.text, scale, true);
    }
    if (!hud.action_bar.empty()) {
        const float scale = 1.5f * ui;
        const float width = static_cast<float>(hud.action_bar.size()) * 6.0f * scale;
        output.draw.text((options.width - width) * 0.5f, hotbar.y - 24.0f * ui, hud.action_bar,
                         theme_.text, scale, true);
    }

    if (hud.show_debug) {
        float y = 6.0f * ui;
        for (const std::string& line : hud.debug_lines) {
            output.draw.text(6.0f * ui, y, line, theme_.text, 1.0f * ui, true);
            y += 10.0f * ui;
        }
    }
    if (!hud.server_text.empty()) {
        output.draw.text(6.0f * ui, 6.0f * ui, hud.server_text, theme_.text_muted, 1.0f * ui, true);
    }
}

void ScreenRenderer::build_startup(ScreenOutput& output, const ScreenOptions& options) {
    output.draw.rect(render::Rect2{0.0f, 0.0f, options.width, options.height}, theme_.background);
    // Startup colours and layout come from the pack's startup-screen document when present.
    const base::JsonValue* document = assets_.ui_json("startup-screen");
    float logo_center_y = 0.44f;
    float label_top = 0.63f;
    if (document != nullptr) {
        if (const base::JsonValue* layout = document->find("layout"); layout != nullptr) {
            logo_center_y = layout->number_or("logo_center_y", logo_center_y);
            label_top = layout->number_or("label_top", label_top);
        }
    }
    const float logo_width = 320.0f * options.ui_scale;
    const render::Rect2 logo{(options.width - logo_width) * 0.5f,
                             options.height * logo_center_y - 40.0f * options.ui_scale, logo_width,
                             80.0f * options.ui_scale};
    output.draw.rect(logo, theme_.surface);
    output.draw.outline(logo, theme_.border, 2.0f);
    const float title_scale = 4.0f * options.ui_scale;
    const float title_width = 8.0f * 6.0f * title_scale;
    output.draw.text((options.width - title_width) * 0.5f, logo.y + logo.height * 0.3f, "OBSIDIAN",
                     theme_.text, title_scale, true);

    const std::string message = options.loading_message;
    const float message_scale = 2.0f * options.ui_scale;
    const float message_width = static_cast<float>(message.size()) * 6.0f * message_scale;
    output.draw.text((options.width - message_width) * 0.5f, options.height * label_top, message,
                     theme_.text_muted, message_scale, true);

    const render::Rect2 bar{(options.width - 260.0f * options.ui_scale) * 0.5f,
                            options.height * 0.73f, 260.0f * options.ui_scale,
                            6.0f * options.ui_scale};
    output.draw.rect(bar, theme_.surface);
    output.draw.rect(render::Rect2{bar.x, bar.y, bar.width * std::clamp(options.loading_progress, 0.0f, 1.0f),
                                   bar.height},
                     theme_.accent);
    output.draw.text(8.0f * options.ui_scale, options.height - 16.0f * options.ui_scale,
                     options.version_label, theme_.text_muted, 1.0f * options.ui_scale, true);
}

void ScreenRenderer::build_title(ScreenOutput& output, const ScreenOptions& options) {
    output.draw.rect(render::Rect2{0.0f, 0.0f, options.width, options.height}, theme_.background);
    // The panel is sized by the rows it holds and centred in the space under the title: a fixed
    // fraction of the screen height left it hanging off the bottom of a tablet panel.
    const float ui = options.ui_scale;
    const float panel_width = 260.0f * ui;
    const float row = (theme_.button_height + theme_.button_spacing) * ui;
    const float panel_height = 3.0f * row + theme_.panel_padding * ui;
    const float panel_top = options.height * 0.32f;
    const render::Rect2 panel{(options.width - panel_width) * 0.5f, panel_top, panel_width,
                              panel_height};
    output.draw.rect(panel, theme_.surface.with_alpha(230));
    float y = panel.y + theme_.panel_padding * options.ui_scale;
    auto add = [&](const char* id, const std::string& label, bool primary, bool enabled) {
        Button button;
        button.id = id;
        button.label = label;
        button.primary = primary;
        button.enabled = enabled;
        button.rect = render::Rect2{panel.x + 10.0f * options.ui_scale, y,
                                    panel.width - 20.0f * options.ui_scale,
                                    theme_.button_height * options.ui_scale};
        y += (theme_.button_height + theme_.button_spacing) * options.ui_scale;
        output.buttons.push_back(button);
    };
    add("play", "PLAY", true, true);
    add("settings", "SETTINGS", false, true);
    add("quit", "QUIT", false, true);
    for (const Button& button : output.buttons) {
        draw_button(output, button, options.ui_scale);
    }
    const float title_scale = 5.0f * options.ui_scale;
    const float width = 10.0f * 6.0f * title_scale;
    output.draw.text((options.width - width) * 0.5f, options.height * 0.16f, "MINECRAFT",
                     theme_.text, title_scale, true);
}

void ScreenRenderer::build_pause(ScreenOutput& output, const ScreenOptions& options) {
    output.draw.rect(render::Rect2{0.0f, 0.0f, options.width, options.height},
                     theme_.background.with_alpha(170));
    const float panel_width = 240.0f * options.ui_scale;
    const float button_height = theme_.button_height * options.ui_scale;
    const float spacing = theme_.button_spacing * options.ui_scale;
    const render::Rect2 panel{(options.width - panel_width) * 0.5f,
                              (options.height - (4.0f * (button_height + spacing) + 40.0f)) * 0.5f,
                              panel_width, 4.0f * (button_height + spacing) + 40.0f};
    output.draw.rect(panel, theme_.surface);
    output.draw.outline(panel, theme_.border, 1.0f);
    float y = panel.y + 10.0f * options.ui_scale;
    const float header_scale = 2.0f * options.ui_scale;
    output.draw.text(panel.x + 12.0f * options.ui_scale, y, "GAME PAUSED", theme_.text, header_scale,
                     true);
    y += 26.0f * options.ui_scale;
    auto add = [&](const char* id, const std::string& label) {
        Button button;
        button.id = id;
        button.label = label;
        button.rect = render::Rect2{panel.x + 12.0f * options.ui_scale, y,
                                    panel.width - 24.0f * options.ui_scale, button_height};
        y += button_height + spacing;
        output.buttons.push_back(button);
    };
    add("resume", "BACK TO GAME");
    add("settings", "SETTINGS");
    add("quit", "SAVE & QUIT");
    for (const Button& button : output.buttons) {
        draw_button(output, button, options.ui_scale);
    }
}

void ScreenRenderer::build_inventory(ScreenOutput& output, const HudState& hud,
                                     const ScreenOptions& options) {
    output.draw.rect(render::Rect2{0.0f, 0.0f, options.width, options.height},
                     theme_.background.with_alpha(190));
    const float slot = theme_.slot_size * options.ui_scale * 2.0f;
    const float spacing = 2.0f * options.ui_scale;
    const float grid_width = 9.0f * (slot + spacing);
    const float grid_height = 3.0f * (slot + spacing) + 8.0f * options.ui_scale +
                              slot + spacing;
    const render::Rect2 panel{(options.width - grid_width) * 0.5f - 10.0f * options.ui_scale,
                              (options.height - grid_height) * 0.5f - 20.0f * options.ui_scale,
                              grid_width + 20.0f * options.ui_scale,
                              grid_height + 40.0f * options.ui_scale};
    output.draw.rect(panel, theme_.surface);
    output.draw.outline(panel, theme_.border, 1.0f);
    output.draw.text(panel.x + 10.0f * options.ui_scale, panel.y + 8.0f * options.ui_scale,
                     "INVENTORY", theme_.text, 2.0f * options.ui_scale, true);

    output.item_grid = render::Rect2{panel.x + 10.0f * options.ui_scale,
                                     panel.y + 28.0f * options.ui_scale, grid_width,
                                     3.0f * (slot + spacing)};
    for (int row = 0; row < 3; ++row) {
        for (int column = 0; column < 9; ++column) {
            const render::Rect2 cell{output.item_grid.x + static_cast<float>(column) * (slot + spacing),
                                     output.item_grid.y + static_cast<float>(row) * (slot + spacing),
                                     slot, slot};
            output.draw.rect(cell, theme_.surface_raised);
            output.draw.outline(cell, theme_.border.with_alpha(150), 1.0f);
            const int index = row * 9 + column;
            if (index < 9 && hud.hotbar[static_cast<std::size_t>(index)].tile >= 0) {
                const auto& atlas = assets_.atlas();
                const float tiles = static_cast<float>(atlas.tiles_per_row);
                const auto tile = static_cast<std::uint32_t>(hud.hotbar[static_cast<std::size_t>(index)].tile);
                const float tile_x = static_cast<float>(tile % atlas.tiles_per_row);
                const float tile_y = static_cast<float>(tile / atlas.tiles_per_row);
                output.draw.sprite(cell.inset(2.0f * options.ui_scale),
                                   render::SpriteRect{tile_x / tiles, tile_y / tiles,
                                                      (tile_x + 1.0f) / tiles,
                                                      (tile_y + 1.0f) / tiles});
            }
        }
    }
    // Hotbar row inside the inventory, matching the HUD order.
    const float hotbar_y = output.item_grid.bottom() + 8.0f * options.ui_scale;
    for (int column = 0; column < 9; ++column) {
        const render::Rect2 cell{output.item_grid.x + static_cast<float>(column) * (slot + spacing),
                                 hotbar_y, slot, slot};
        const bool selected = hud.selected_slot == static_cast<std::uint8_t>(column);
        output.draw.rect(cell, selected ? theme_.surface_pressed : theme_.surface_raised);
        output.draw.outline(cell, selected ? theme_.accent : theme_.border.with_alpha(150),
                            selected ? 2.0f : 1.0f);
    }

    Button close;
    close.id = "close";
    close.label = "CLOSE";
    close.rect = render::Rect2{panel.right() - 90.0f * options.ui_scale,
                               panel.bottom() - 26.0f * options.ui_scale,
                               80.0f * options.ui_scale, 20.0f * options.ui_scale};
    output.buttons.push_back(close);
    draw_button(output, close, options.ui_scale);
}

void ScreenRenderer::build_settings(ScreenOutput& output, const ScreenOptions& options) {
    output.draw.rect(render::Rect2{0.0f, 0.0f, options.width, options.height}, theme_.background);
    const float panel_width = std::min(options.width - 40.0f, 420.0f * options.ui_scale);
    const render::Rect2 panel{(options.width - panel_width) * 0.5f, 40.0f * options.ui_scale,
                              panel_width, options.height - 100.0f * options.ui_scale};
    output.draw.rect(panel, theme_.surface);
    output.draw.outline(panel, theme_.border, 1.0f);
    output.draw.text(panel.x + 12.0f * options.ui_scale, panel.y + 10.0f * options.ui_scale,
                     "SETTINGS", theme_.text, 2.0f * options.ui_scale, true);

    struct Row {
        const char* id;
        const char* label;
        bool toggle;
        bool toggled;
        float slider;
    };
    const Row rows[] = {
        {"fov", "FIELD OF VIEW", false, false, 0.5f},
        {"render_distance", "RENDER DISTANCE", false, false, 0.6f},
        {"smooth_lighting", "SMOOTH LIGHTING", true, true, -1.0f},
        {"show_fps", "SHOW FRAME RATE", true, true, -1.0f},
        {"touch_controls", "TOUCH CONTROLS", true, false, -1.0f},
        {"vibration", "VIBRATION", true, true, -1.0f},
        {"pack", "RESOURCE PACK", false, false, -1.0f},
    };
    float y = panel.y + 36.0f * options.ui_scale;
    for (const Row& row : rows) {
        Button button;
        button.id = row.id;
        button.label = row.label;
        button.toggle = row.toggle;
        button.toggled = row.toggled;
        button.slider = row.slider;
        button.rect = render::Rect2{panel.x + 12.0f * options.ui_scale, y,
                                    panel.width - 24.0f * options.ui_scale,
                                    theme_.button_height * options.ui_scale};
        y += (theme_.button_height + theme_.button_spacing) * options.ui_scale;
        output.buttons.push_back(button);
        draw_button(output, button, options.ui_scale);
    }
    Button back;
    back.id = "back";
    back.label = "DONE";
    back.primary = true;
    back.rect = render::Rect2{panel.x + panel.width * 0.5f - 60.0f * options.ui_scale,
                              panel.bottom() - 34.0f * options.ui_scale,
                              120.0f * options.ui_scale, 24.0f * options.ui_scale};
    output.buttons.push_back(back);
    draw_button(output, back, options.ui_scale);
}

void ScreenRenderer::build_chat(ScreenOutput& output, const HudState& hud,
                                const ScreenOptions& options) {
    build_hud(output, hud, options);
    const float input_y = options.height - 70.0f * options.ui_scale;
    const render::Rect2 input{8.0f * options.ui_scale, input_y, options.width - 16.0f * options.ui_scale,
                              20.0f * options.ui_scale};
    output.draw.rect(input, theme_.background.with_alpha(200));
    output.draw.outline(input, theme_.border, 1.0f);
    output.draw.text(input.x + 4.0f * options.ui_scale, input.y + 6.0f * options.ui_scale,
                     "SAY SOMETHING...", theme_.text_muted, 1.0f * options.ui_scale, false);
}

void ScreenRenderer::build_disconnected(ScreenOutput& output, const ScreenOptions& options) {
    output.draw.rect(render::Rect2{0.0f, 0.0f, options.width, options.height}, theme_.background);
    const float scale = 2.0f * options.ui_scale;
    const std::string& reason = options.disconnect_reason;
    const float width = static_cast<float>(reason.size()) * 6.0f * scale;
    output.draw.text((options.width - width) * 0.5f, options.height * 0.4f, reason, theme_.text,
                     scale, true);
    Button back;
    back.id = "back_to_title";
    back.label = "BACK TO TITLE";
    back.primary = true;
    back.rect = centred(160.0f * options.ui_scale, theme_.button_height * options.ui_scale,
                        options.height * 0.55f, options);
    output.buttons.push_back(back);
    draw_button(output, back, options.ui_scale);
}

ScreenOutput ScreenRenderer::build(ScreenId id, const HudState& hud, const ScreenOptions& options) {
    ScreenOutput output;
    output.id = id;
    output.draw.reference_width = options.width;
    output.draw.reference_height = options.height;
    output.draw.scale = options.ui_scale;
    switch (id) {
        case ScreenId::Startup: build_startup(output, options); break;
        case ScreenId::Title: build_title(output, options); break;
        case ScreenId::Playing: build_hud(output, hud, options); break;
        case ScreenId::Pause:
            build_hud(output, hud, options);
            build_pause(output, options);
            break;
        case ScreenId::Inventory:
            build_hud(output, hud, options);
            build_inventory(output, hud, options);
            break;
        case ScreenId::Settings: build_settings(output, options); break;
        case ScreenId::Chat: build_chat(output, hud, options); break;
        case ScreenId::Disconnected: build_disconnected(output, options); break;
        default: break;
    }
    return output;
}

}  // namespace obsidian::ui
