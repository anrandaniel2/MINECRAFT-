#include "obsidian/core/input.hpp"

#include <algorithm>

namespace obsidian::core {

void InputFrame::begin_frame() {
  previous_keys_ = keys_;
  previous_actions_ = actions_;
  for (auto& [id, pointer] : touches_) {
    (void)id;
    pointer.previous_position = pointer.position;
    pointer.delta = {};
    pointer.pressed = false;
    pointer.released = false;
  }
}

void InputFrame::key(Key key, bool down) {
  const auto index = static_cast<std::size_t>(key);
  if (index >= keys_.size()) return;
  keys_[index] = down;
}

bool InputFrame::key_down(Key key) const {
  const auto index = static_cast<std::size_t>(key);
  return index < keys_.size() && keys_[index];
}

bool InputFrame::key_pressed(Key key) const {
  const auto index = static_cast<std::size_t>(key);
  return index < keys_.size() && keys_[index] && !previous_keys_[index];
}

bool InputFrame::key_released(Key key) const {
  const auto index = static_cast<std::size_t>(key);
  return index < keys_.size() && !keys_[index] && previous_keys_[index];
}

void InputFrame::set_action(InputAction action, bool down) {
  const auto index = static_cast<std::size_t>(action);
  if (index < actions_.size()) actions_[index] = down;
}

bool InputFrame::action_down(InputAction action) const {
  const auto index = static_cast<std::size_t>(action);
  return index < actions_.size() && actions_[index];
}

bool InputFrame::action_pressed(InputAction action) const {
  const auto index = static_cast<std::size_t>(action);
  return index < actions_.size() && actions_[index] && !previous_actions_[index];
}

void InputFrame::clear_actions() { actions_.fill(false); }

void InputFrame::touch(std::int32_t id, Vec2 position, bool down) {
  auto& pointer = touches_[id];
  pointer.id = id;
  pointer.previous_position = pointer.position;
  pointer.position = position;
  pointer.delta = position - pointer.previous_position;
  if (down && !pointer.down) pointer.pressed = true;
  if (!down && pointer.down) pointer.released = true;
  pointer.down = down;
}

void InputFrame::touch_end(std::int32_t id) {
  const auto found = touches_.find(id);
  if (found == touches_.end()) return;
  found->second.released = found->second.down;
  found->second.down = false;
}

const TouchPointer* InputFrame::touch_pointer(std::int32_t id) const {
  const auto found = touches_.find(id);
  return found == touches_.end() ? nullptr : &found->second;
}

void InputFrame::end_frame() {
  for (auto iterator = touches_.begin(); iterator != touches_.end();) {
    if (!iterator->second.down && iterator->second.released) iterator = touches_.erase(iterator);
    else ++iterator;
  }
}

}  // namespace obsidian::core
