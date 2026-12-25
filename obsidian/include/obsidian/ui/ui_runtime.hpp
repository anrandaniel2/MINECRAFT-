// UI runtime: screen stack, input routing and touch-control state.
//
// The runtime owns which screen is active, turns pointer and key events into UI actions, and
// exposes the touch-control layout the game maps to movement. It does not know about rendering or
// game rules: screens come from `ScreenRenderer`, actions go to the game as strings.
#pragma once

#include <string>
#include <vector>

#include "obsidian/platform/platform.hpp"
#include "obsidian/ui/screens.hpp"

namespace obsidian::ui {

enum class UiAction : std::uint8_t {
    None = 0,
    Resume,
    OpenPause,
    OpenInventory,
    CloseInventory,
    OpenSettings,
    CloseSettings,
    OpenChat,
    SendChat,
    Quit,
    BackToTitle,
    StartGame,
    ToggleDebug,
    HotbarSelect,
    SettingsChanged,
};

struct UiEvent {
    UiAction action = UiAction::None;
    std::string button_id;
    std::string text;
    std::uint32_t index = 0;
    float value = 0.0f;
};

// Analog output of the on-screen touch controls.
struct TouchControls {
    float move_x = 0.0f;  // -1..1, right positive
    float move_y = 0.0f;  // -1..1, forward positive
    bool jump = false;
    bool sneak = false;
    bool sprint = false;
    bool attack = false;
    bool place = false;
    float look_dx = 0.0f;  // radians this frame
    float look_dy = 0.0f;
};

class UiRuntime {
public:
    UiRuntime();

    void set_ui_scale(float scale) noexcept { ui_scale_ = scale; }
    [[nodiscard]] float ui_scale() const noexcept { return ui_scale_; }
    [[nodiscard]] ScreenId active_screen() const noexcept { return stack_.empty() ? ScreenId::Playing : stack_.back(); }
    [[nodiscard]] bool is_playing() const noexcept { return stack_.empty(); }
    void set_screen(ScreenId screen);
    void push_screen(ScreenId screen);
    void pop_screen();
    void reset() { stack_.clear(); }

    // Screen options fed to the renderer (loading progress, disconnect reason).
    [[nodiscard]] ScreenOptions& options() noexcept { return options_; }
    [[nodiscard]] const ScreenOptions& options() const noexcept { return options_; }

    // Routes one platform event. Returns the action the game should handle, if any.
    UiEvent handle_event(const platform::InputEvent& event, const ScreenOutput& layout);
    // Advances touch-control state; call once per frame with the frame's events already routed.
    void update_touch(const ScreenOutput& layout, float viewport_width, float viewport_height);
    [[nodiscard]] const TouchControls& touch_controls() const noexcept { return touch_; }
    [[nodiscard]] bool touch_active() const noexcept { return touch_active_; }

    void set_chat_input(std::string text) { chat_input_ = std::move(text); }
    [[nodiscard]] const std::string& chat_input() const noexcept { return chat_input_; }
    void append_chat_character(char c);
    void backspace_chat();

private:
    const Button* hit_test(const ScreenOutput& layout, float x, float y) const;
    UiEvent press_button(const Button& button);

    std::vector<ScreenId> stack_;
    ScreenOptions options_;
    TouchControls touch_;
    std::string chat_input_;
    float ui_scale_ = 1.0f;
    bool touch_active_ = false;
    std::uint8_t pressed_pointer_ = 255;
    bool dragging_ = false;
    float last_x_ = 0.0f;
    float last_y_ = 0.0f;
};

}  // namespace obsidian::ui
