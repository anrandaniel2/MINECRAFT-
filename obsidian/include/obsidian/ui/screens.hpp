// Screens: HUD, pause, inventory, chat, title, settings, loading.
//
// Each screen draws into a DrawList and reports its interactive rectangles, so the runtime routes a
// touch or click without duplicating layout maths. The layout mirrors OreUI's structure (top-right
// pause button, centred panels, hotbar above the thumb zone) rather than inventing a mobile layout,
// because the requirement is that screens look and behave like the reference client.
#pragma once

#include <array>
#include <string>
#include <vector>

#include "obsidian/assets/asset_manager.hpp"
#include "obsidian/render/draw_list.hpp"
#include "obsidian/ui/layout.hpp"
#include "obsidian/ui/theme.hpp"

namespace obsidian::ui {

enum class ScreenId : std::uint8_t {
    Startup = 0,
    Title,
    Playing,
    Pause,
    Inventory,
    Settings,
    Chat,
    Disconnected,
    Count,
};

[[nodiscard]] const char* to_string(ScreenId id) noexcept;

struct HotbarSlot {
    std::string label;
    std::string count;
    // Atlas tile index drawn as the slot's icon; -1 draws an empty slot.
    std::int16_t tile = -1;
    bool selected = false;
};

struct HudState {
    float health = 20.0f;
    float max_health = 20.0f;
    float absorption = 0.0f;
    float food = 20.0f;
    float air = 300.0f;
    float armor = 0.0f;
    float experience = 0.0f;
    std::array<HotbarSlot, 9> hotbar{};
    std::uint8_t selected_slot = 0;
    std::vector<std::string> chat_lines;
    std::string title;
    std::string subtitle;
    std::string action_bar;
    std::vector<std::string> debug_lines;
    bool show_debug = false;
    bool show_crosshair = true;
    bool touch_controls = false;
    float fps = 0.0f;
    float frame_ms = 0.0f;
    std::string position_text;
    std::string biome;
    std::string server_text;
};

struct Button {
    std::string id;
    std::string label;
    render::Rect2 rect;
    bool enabled = true;
    bool primary = false;
    bool toggle = false;
    bool toggled = false;
    float slider = -1.0f;  // >= 0 draws a slider with this fraction
};

struct ScreenOutput {
    render::DrawList draw;
    std::vector<Button> buttons;
    ScreenId id = ScreenId::Playing;
    // Rect of the inventory's item grid, so drag/drop can be wired to it without recomputing.
    render::Rect2 item_grid;
};

struct ScreenOptions {
    float width = 1280.0f;
    float height = 720.0f;
    float ui_scale = 1.0f;
    float loading_progress = 0.0f;
    std::string loading_message = "Building terrain";
    std::string disconnect_reason;
    std::string version_label = "Obsidian 0.1.0";
    bool multiplayer_allowed = true;
};

class ScreenRenderer {
public:
    ScreenRenderer(const assets::AssetManager& assets, Theme theme);
    [[nodiscard]] ScreenOutput build(ScreenId id, const HudState& hud, const ScreenOptions& options);
    [[nodiscard]] const Theme& theme() const noexcept { return theme_; }
    void set_theme(Theme theme) { theme_ = std::move(theme); }

private:
    void build_hud(ScreenOutput& output, const HudState& hud, const ScreenOptions& options);
    void build_startup(ScreenOutput& output, const ScreenOptions& options);
    void build_title(ScreenOutput& output, const ScreenOptions& options);
    void build_pause(ScreenOutput& output, const ScreenOptions& options);
    void build_inventory(ScreenOutput& output, const HudState& hud, const ScreenOptions& options);
    void build_settings(ScreenOutput& output, const ScreenOptions& options);
    void build_chat(ScreenOutput& output, const HudState& hud, const ScreenOptions& options);
    void build_disconnected(ScreenOutput& output, const ScreenOptions& options);
    // `ui_scale` comes from the screen options: button geometry is authored in unscaled pixels, so
    // labels and insets have to follow the same scale as the rect they sit in.
    void draw_button(ScreenOutput& output, const Button& button, float ui_scale);

    const assets::AssetManager& assets_;
    Theme theme_;
};

}  // namespace obsidian::ui
