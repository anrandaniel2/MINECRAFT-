#include "obsidian/ui/ui_runtime.hpp"

#include <algorithm>
#include <cmath>

namespace obsidian::ui {
namespace {

// Touch-control layout, in design units relative to the bottom corners. These match the reference
// client's thumb-stick placement closely enough that muscle memory carries over.
constexpr float kJoystickRadius = 56.0f;
constexpr float kJoystickDeadZone = 0.18f;

float clamp_unit(float value) { return std::clamp(value, -1.0f, 1.0f); }

}  // namespace

UiRuntime::UiRuntime() {
    options_.ui_scale = 1.0f;
}

void UiRuntime::set_screen(ScreenId screen) {
    stack_.clear();
    if (screen != ScreenId::Playing) {
        stack_.push_back(screen);
    }
}

void UiRuntime::push_screen(ScreenId screen) {
    if (active_screen() == screen) {
        return;
    }
    stack_.push_back(screen);
}

void UiRuntime::pop_screen() {
    if (!stack_.empty()) {
        stack_.pop_back();
    }
}

const Button* UiRuntime::hit_test(const ScreenOutput& layout, float x, float y) const {
    for (auto iterator = layout.buttons.rbegin(); iterator != layout.buttons.rend(); ++iterator) {
        if (iterator->enabled && iterator->rect.contains(x, y)) {
            return &(*iterator);
        }
    }
    return nullptr;
}

UiEvent UiRuntime::press_button(const Button& button) {
    UiEvent event;
    event.button_id = button.id;
    if (button.id == "resume") {
        event.action = UiAction::Resume;
        pop_screen();
    } else if (button.id == "settings") {
        event.action = UiAction::OpenSettings;
        push_screen(ScreenId::Settings);
    } else if (button.id == "quit") {
        event.action = UiAction::Quit;
    } else if (button.id == "close") {
        event.action = UiAction::CloseInventory;
        pop_screen();
    } else if (button.id == "back") {
        event.action = UiAction::CloseSettings;
        if (!stack_.empty()) {
            stack_.pop_back();
        }
    } else if (button.id == "play") {
        event.action = UiAction::StartGame;
    } else if (button.id == "back_to_title") {
        event.action = UiAction::BackToTitle;
        set_screen(ScreenId::Title);
    } else if (button.toggle) {
        event.action = UiAction::SettingsChanged;
        event.value = button.toggled ? 0.0f : 1.0f;
    } else {
        event.action = UiAction::SettingsChanged;
        event.value = button.slider;
    }
    return event;
}

UiEvent UiRuntime::handle_event(const platform::InputEvent& event, const ScreenOutput& layout) {
    UiEvent result;
    // Escape closes whatever is on top of the gameplay screen, which is what the reference client's
    // Android back button does.
    if (event.type == platform::InputEventType::Back ||
        (event.type == platform::InputEventType::KeyDown && event.key == platform::Key::Escape)) {
        if (!stack_.empty()) {
            const ScreenId top = active_screen();
            pop_screen();
            result.action = top == ScreenId::Settings ? UiAction::CloseSettings
                                                      : UiAction::Resume;
            return result;
        }
        result.action = UiAction::OpenPause;
        push_screen(ScreenId::Pause);
        return result;
    }

    if (event.type == platform::InputEventType::PointerDown) {
        touch_active_ = event.pointer != 0 || touch_active_;
        pressed_pointer_ = event.pointer;
        last_x_ = event.x;
        last_y_ = event.y;
        // Buttons first: a UI panel that covers the screen swallows the press.
        if (const Button* button = hit_test(layout, event.x, event.y); button != nullptr) {
            return press_button(*button);
        }
        if (is_playing()) {
            // Right side of the screen is the look area; a drag there rotates the camera.
            dragging_ = event.x > options_.width * 0.4f;
        }
        return result;
    }
    if (event.type == platform::InputEventType::PointerMove) {
        if (event.pointer != pressed_pointer_) {
            return result;
        }
        const float dx = event.x - last_x_;
        const float dy = event.y - last_y_;
        last_x_ = event.x;
        last_y_ = event.y;
        if (dragging_ && is_playing()) {
            touch_.look_dx += dx * 0.0035f;
            touch_.look_dy += dy * 0.0035f;
        }
        return result;
    }
    if (event.type == platform::InputEventType::PointerUp) {
        if (event.pointer == pressed_pointer_) {
            dragging_ = false;
            pressed_pointer_ = 255;
        }
        return result;
    }
    if (event.type == platform::InputEventType::Wheel) {
        if (is_playing()) {
            const int direction = event.delta > 0.0f ? 1 : -1;
            result.action = UiAction::HotbarSelect;
            result.index = static_cast<std::uint32_t>((static_cast<int>(options_.width > 0 ? 0 : 0) +
                                                       direction + 9) %
                                                      9);
        }
        return result;
    }
    if (event.type == platform::InputEventType::KeyDown) {
        switch (event.key) {
            case platform::Key::Escape:
                break;
            case platform::Key::E:
                if (active_screen() == ScreenId::Inventory) {
                    pop_screen();
                    result.action = UiAction::CloseInventory;
                } else if (is_playing()) {
                    push_screen(ScreenId::Inventory);
                    result.action = UiAction::OpenInventory;
                }
                break;
            case platform::Key::F3:
                result.action = UiAction::ToggleDebug;
                break;
            case platform::Key::T:
                if (is_playing()) {
                    push_screen(ScreenId::Chat);
                    result.action = UiAction::OpenChat;
                }
                break;
            case platform::Key::Enter:
                if (active_screen() == ScreenId::Chat) {
                    result.action = UiAction::SendChat;
                    result.text = chat_input_;
                    chat_input_.clear();
                    pop_screen();
                }
                break;
            case platform::Key::Backspace:
                if (active_screen() == ScreenId::Chat) {
                    backspace_chat();
                }
                break;
            case platform::Key::Digit1:
            case platform::Key::Digit2:
            case platform::Key::Digit3:
            case platform::Key::Digit4:
            case platform::Key::Digit5:
            case platform::Key::Digit6:
            case platform::Key::Digit7:
            case platform::Key::Digit8:
            case platform::Key::Digit9:
                if (is_playing()) {
                    result.action = UiAction::HotbarSelect;
                    result.index = static_cast<std::uint32_t>(
                        static_cast<int>(event.key) - static_cast<int>(platform::Key::Digit1));
                }
                break;
            default:
                break;
        }
        return result;
    }
    return result;
}

void UiRuntime::update_touch(const ScreenOutput& layout, float viewport_width,
                             float viewport_height) {
    (void)layout;
    (void)viewport_width;
    touch_.move_x = 0.0f;
    touch_.move_y = 0.0f;
    touch_.jump = false;
    touch_.sneak = false;
    touch_.attack = false;
    touch_.place = false;
    if (!is_playing() || !touch_active_) {
        touch_.look_dx = 0.0f;
        touch_.look_dy = 0.0f;
        return;
    }

    // Virtual joystick in the bottom-left: the stick origin is fixed so a player can find it
    // without looking, which is how the reference client's touch controls behave.
    const float origin_x = kJoystickRadius + 18.0f * ui_scale_;
    const float origin_y = viewport_height - kJoystickRadius - 18.0f * ui_scale_;
    touch_.move_x = 0.0f;
    touch_.move_y = 0.0f;
    const float dx = last_x_ - origin_x;
    const float dy = last_y_ - origin_y;
    const float radius = kJoystickRadius * ui_scale_;
    const float distance = std::sqrt(dx * dx + dy * dy);
    if (dragging_ && distance > kJoystickDeadZone * radius && distance < radius * 1.8f) {
        touch_.move_x = clamp_unit(dx / radius);
        touch_.move_y = clamp_unit(-dy / radius);
    }
    touch_.sneak = false;
}

void UiRuntime::append_chat_character(char c) {
    if (chat_input_.size() < 240) {
        chat_input_.push_back(c);
    }
}

void UiRuntime::backspace_chat() {
    if (!chat_input_.empty()) {
        chat_input_.pop_back();
    }
}

}  // namespace obsidian::ui
