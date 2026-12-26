#pragma once

#include "obsidian/core/math.hpp"

namespace obsidian::core {

struct Camera {
  Vec3 position{};
  float yaw_degrees = 0.0f;    // Bedrock yaw: zero looks toward negative Z.
  float pitch_degrees = 0.0f;  // Positive looks down.
  float vertical_fov_degrees = 70.0f;
  float aspect = 16.0f / 9.0f;
  float near_plane = kNearPlane;
  float far_plane = 1024.0f;

  Vec3 forward() const {
    const float yaw = radians(yaw_degrees);
    const float pitch = radians(pitch_degrees);
    const float horizontal = std::cos(pitch);
    return normalize(Vec3{-std::sin(yaw) * horizontal, -std::sin(pitch), -std::cos(yaw) * horizontal});
  }
  Vec3 eye_position() const { return position; }
  Mat4 view() const { return look_at(eye_position(), eye_position() + forward()); }
  Mat4 projection() const { return perspective(radians(vertical_fov_degrees), aspect, near_plane, far_plane); }
  Mat4 view_projection() const { return projection() * view(); }
};

}  // namespace obsidian::core
