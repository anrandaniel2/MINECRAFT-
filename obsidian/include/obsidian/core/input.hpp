#pragma once

#include <array>
#include <cstdint>
#include <unordered_map>

#include "obsidian/core/math.hpp"

namespace obsidian::core {

enum class Key : std::uint16_t {
  unknown = 0,
  w, a, s, d, space, shift, control, escape, enter, tab,
  up, down, left, right, f1, f2, f3, f10,
  mouse_left, mouse_right, mouse_middle,
  count
};

enum class InputAction : std::uint8_t {
  forward, back, left, right, jump, sneak, sprint, fly,
  attack, use, pick_block, inventory, chat, pause,
  look_left, look_right, look_up, look_down,
  count
};

struct TouchPointer {
  std::int32_t id = -1;
  Vec2 position{};
  Vec2 previous_position{};
  Vec2 delta{};
  bool down = false;
  bool pressed = false;
  bool released = false;
};

struct GamepadState {
  std::array<float, 4> axes{}; // left X/Y and right X/Y, normalized to [-1, 1].
  std::array<bool, 16> buttons{};
};

class InputFrame {
 public:
  void begin_frame();
  void key(Key key, bool down);
  bool key_down(Key key) const;
  bool key_pressed(Key key) const;
  bool key_released(Key key) const;
  bool action_down(InputAction action) const;
  bool action_pressed(InputAction action) const;
  void set_action(InputAction action, bool down);
  void clear_actions();

  void touch(std::int32_t id, Vec2 position, bool down);
  void touch_end(std::int32_t id);
  const TouchPointer* touch_pointer(std::int32_t id) const;
  const std::unordered_map<std::int32_t, TouchPointer>& touches() const { return touches_; }
  void end_frame();

  void set_gamepad(const GamepadState& state) { gamepad_ = state; }
  const GamepadState& gamepad() const { return gamepad_; }

  // UI owns the pointer while a screen captures it. Gameplay never consumes those events.
  void set_ui_capture(bool captured) { ui_capture_ = captured; }
  bool ui_capture() const { return ui_capture_; }

 private:
  std::array<bool, static_cast<std::size_t>(Key::count)> keys_{};
  std::array<bool, static_cast<std::size_t>(Key::count)> previous_keys_{};
  std::array<bool, static_cast<std::size_t>(InputAction::count)> actions_{};
  std::array<bool, static_cast<std::size_t>(InputAction::count)> previous_actions_{};
  std::unordered_map<std::int32_t, TouchPointer> touches_;
  GamepadState gamepad_{};
  bool ui_capture_ = false;
};

}  // namespace obsidian::core
