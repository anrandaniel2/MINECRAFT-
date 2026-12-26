#include "obsidian/core/physics.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace obsidian::core {
namespace {

constexpr float kHalfWidth = kPlayerWidth * 0.5f;
constexpr float kCollisionEpsilon = 1.0e-5f;

Aabb box_at(Vec3 feet, float height) {
  return {{feet.x - kHalfWidth, feet.y, feet.z - kHalfWidth},
          {feet.x + kHalfWidth, feet.y + height, feet.z + kHalfWidth}};
}

bool overlaps_other_axes(const Aabb& a, const Aabb& b, int axis) {
  for (int other = 0; other < 3; ++other) {
    if (other == axis) continue;
    if (a.max[other] <= b.min[other] + kCollisionEpsilon ||
        a.min[other] >= b.max[other] - kCollisionEpsilon) return false;
  }
  return true;
}

bool solid(const CollisionWorld& world, int x, int y, int z) { return world.solid(x, y, z); }

Vec3 move_axis(PlayerState& state, float height, Vec3 delta, int axis,
               const CollisionWorld& world, bool& collided) {
  collided = false;
  if (std::abs(delta[axis]) <= kCollisionEpsilon) return delta;
  const Aabb start = box_at(state.position, height);
  const Aabb end = start.translated(delta);
  Aabb sweep{start.min, start.max};
  for (int i = 0; i < 3; ++i) {
    sweep.min[i] = std::min(start.min[i], end.min[i]);
    sweep.max[i] = std::max(start.max[i], end.max[i]);
  }
  const int min_x = static_cast<int>(std::floor(sweep.min.x)) - 1;
  const int max_x = static_cast<int>(std::floor(sweep.max.x)) + 1;
  const int min_y = static_cast<int>(std::floor(sweep.min.y)) - 1;
  const int max_y = static_cast<int>(std::floor(sweep.max.y)) + 1;
  const int min_z = static_cast<int>(std::floor(sweep.min.z)) - 1;
  const int max_z = static_cast<int>(std::floor(sweep.max.z)) + 1;
  const float direction = delta[axis] > 0.0f ? 1.0f : -1.0f;
  float best_delta = delta[axis];
  bool found = false;
  for (int x = min_x; x <= max_x; ++x) {
    for (int y = min_y; y <= max_y; ++y) {
      for (int z = min_z; z <= max_z; ++z) {
        if (!solid(world, x, y, z)) continue;
        const Aabb block{{static_cast<float>(x), static_cast<float>(y), static_cast<float>(z)},
                         {static_cast<float>(x + 1), static_cast<float>(y + 1), static_cast<float>(z + 1)}};
        if (!overlaps_other_axes(sweep, block, axis)) continue;
        float candidate = 0.0f;
        if (axis == 0) {
          if (direction > 0.0f) {
            if (start.max.x > block.min.x + kCollisionEpsilon || end.max.x <= block.min.x) continue;
            candidate = block.min.x - kHalfWidth;
          } else {
            if (start.min.x < block.max.x - kCollisionEpsilon || end.min.x >= block.max.x) continue;
            candidate = block.max.x + kHalfWidth;
          }
        } else if (axis == 1) {
          if (direction > 0.0f) {
            if (start.max.y > block.min.y + kCollisionEpsilon || end.max.y <= block.min.y) continue;
            candidate = block.min.y - height;
          } else {
            if (start.min.y < block.max.y - kCollisionEpsilon || end.min.y >= block.max.y) continue;
            candidate = block.max.y;
          }
        } else {
          if (direction > 0.0f) {
            if (start.max.z > block.min.z + kCollisionEpsilon || end.max.z <= block.min.z) continue;
            candidate = block.min.z - kHalfWidth;
          } else {
            if (start.min.z < block.max.z - kCollisionEpsilon || end.min.z >= block.max.z) continue;
            candidate = block.max.z + kHalfWidth;
          }
        }
        const float candidate_delta = candidate - state.position[axis];
        if (candidate_delta * direction < -kCollisionEpsilon ||
            std::abs(candidate_delta) > std::abs(delta[axis]) + kCollisionEpsilon) continue;
        if (!found || (direction > 0.0f ? candidate_delta < best_delta : candidate_delta > best_delta)) {
          best_delta = candidate_delta;
          found = true;
        }
      }
    }
  }
  if (found) {
    state.position[axis] += best_delta;
    state.velocity[axis] = 0.0f;
    collided = true;
    return {axis == 0 ? best_delta : 0.0f, axis == 1 ? best_delta : 0.0f, axis == 2 ? best_delta : 0.0f};
  }
  state.position += delta;
  return delta;
}

bool grounded(const PlayerState& state, float height, const CollisionWorld& world) {
  const Aabb box = box_at(state.position, height);
  const float y = state.position.y - 0.05f;
  const int block_y = static_cast<int>(std::floor(y));
  const int min_x = static_cast<int>(std::floor(box.min.x + 0.001f));
  const int max_x = static_cast<int>(std::floor(box.max.x - 0.001f));
  const int min_z = static_cast<int>(std::floor(box.min.z + 0.001f));
  const int max_z = static_cast<int>(std::floor(box.max.z - 0.001f));
  for (int x = min_x; x <= max_x; ++x) {
    for (int z = min_z; z <= max_z; ++z) if (solid(world, x, block_y, z)) return true;
  }
  return false;
}

Vec3 relative_impulse(float strafe, float forward, float yaw_degrees, float speed) {
  const float force_squared = forward * forward + strafe * strafe;
  if (force_squared < 1.0e-4f) return {};
  const float force = speed / std::sqrt(std::max(force_squared, 1.0e-4f));
  const float s = std::sin(radians(yaw_degrees));
  const float c = std::cos(radians(yaw_degrees));
  const float scaled_strafe = strafe * force * 0.98f;
  const float scaled_forward = forward * force * 0.98f;
  return {scaled_strafe * c - scaled_forward * s, 0.0f,
          scaled_strafe * s + scaled_forward * c};
}

}  // namespace

Aabb PhysicsController::player_box(const PlayerState& state, bool sneaking) {
  return box_at(state.position, sneaking ? kSneakingHeight : kPlayerHeight);
}

Vec3 PhysicsController::eye_position(const PlayerState& state, bool sneaking) {
  return state.position + Vec3{0.0f, sneaking ? 1.27f : kPlayerNetworkOffset, 0.0f};
}

TickResult PhysicsController::tick(PlayerState& state, const MovementInput& input,
                                   const CollisionWorld& world) {
  const float height = input.sneaking && !state.flying ? kSneakingHeight : kPlayerHeight;
  const Vec3 eye = eye_position(state, input.sneaking);
  const auto eye_cell = world.liquid(static_cast<int>(std::floor(eye.x)),
                                     static_cast<int>(std::floor(eye.y)),
                                     static_cast<int>(std::floor(eye.z)));
  state.in_water = eye_cell || world.liquid(static_cast<int>(std::floor(state.position.x)),
                                             static_cast<int>(std::floor(state.position.y + 0.2f)),
                                             static_cast<int>(std::floor(state.position.z)));
  state.flying = input.flying || state.flying;
  const bool swimming = !state.flying && (input.swimming || state.in_water);
  const bool grounded_at_start = grounded(state, height, world);
  state.on_ground = grounded_at_start;
  ++state.tick;

  Vec3 requested{};
  if (state.flying) {
    const float speed = 0.05f * (input.sprinting ? 2.0f : 1.0f);
    const Vec3 impulse = relative_impulse(input.strafe, input.forward, input.yaw_degrees, speed);
    state.velocity.x += impulse.x;
    state.velocity.z += impulse.z;
    float vertical = 0.0f;
    if (input.jumping && !input.descend) vertical += 0.15f;
    if (input.descend && !input.jumping) vertical -= 0.22f;
    state.velocity.y = state.velocity.y * 0.6f + vertical;
    state.fall_distance = 0.0f;
  } else if (swimming && state.in_water) {
    const Vec3 impulse = relative_impulse(input.strafe, input.forward, input.yaw_degrees, 0.02f);
    state.velocity.x += impulse.x;
    state.velocity.z += impulse.z;
    if (input.jumping) state.velocity.y += 0.04f;
    if (input.descend || input.sneaking) state.velocity.y -= 0.04f;
    state.velocity.y -= 0.005f;
    state.velocity.x *= input.sprinting ? 0.9f : 0.8f;
    state.velocity.y *= 0.8f;
    state.velocity.z *= input.sprinting ? 0.9f : 0.8f;
  } else {
    float speed = kDefaultMovementSpeed * (input.sprinting ? kSprintSpeedMultiplier : 1.0f);
    if (input.sneaking) speed *= 0.3f;
    if (input.using_item) speed *= 0.1225f;
    const Vec3 impulse = relative_impulse(input.strafe, input.forward, input.yaw_degrees, speed);
    if (grounded_at_start) {
      // Ground acceleration uses the reference's 0.98 input impulse and air drag.
      state.velocity.x = state.velocity.x * 0.91f + impulse.x;
      state.velocity.z = state.velocity.z * 0.91f + impulse.z;
    } else {
      state.velocity.x += impulse.x * 0.02f / std::max(kDefaultMovementSpeed, 0.0001f);
      state.velocity.z += impulse.z * 0.02f / std::max(kDefaultMovementSpeed, 0.0001f);
    }
    if (input.jumping && grounded_at_start && !state.in_water) {
      state.velocity.y = std::max(state.velocity.y, kJumpHeight);
      if (input.sprinting) {
        state.velocity.x -= std::sin(radians(input.yaw_degrees)) * 0.2f;
        state.velocity.z += std::cos(radians(input.yaw_degrees)) * 0.2f;
      }
    }
    state.velocity.y = (state.velocity.y - kNormalGravity) * 0.98f;
    state.velocity.x *= kDefaultAirFriction;
    state.velocity.z *= kDefaultAirFriction;
  }

  // Keep motion finite even after a malformed network correction.
  for (int axis = 0; axis < 3; ++axis) {
    if (!std::isfinite(state.velocity[axis])) state.velocity[axis] = 0.0f;
    state.velocity[axis] = std::clamp(state.velocity[axis], -1.0e6f, 1.0e6f);
  }
  requested = state.velocity;
  TickResult result;
  result.requested_movement = requested;
  const Vec3 dx{requested.x, 0.0f, 0.0f};
  const Vec3 dy{0.0f, requested.y, 0.0f};
  const Vec3 dz{0.0f, 0.0f, requested.z};
  result.resolved_movement = result.resolved_movement + move_axis(state, height, dx, 0, world, result.collided_x);
  result.resolved_movement = result.resolved_movement + move_axis(state, height, dy, 1, world, result.collided_y);
  result.resolved_movement = result.resolved_movement + move_axis(state, height, dz, 2, world, result.collided_z);
  state.on_ground = grounded(state, height, world) || (result.collided_y && requested.y <= 0.0f);
  if (state.on_ground && state.velocity.y < 0.0f) state.velocity.y = 0.0f;
  if (!state.on_ground && !state.flying && !state.in_water && requested.y < 0.0f) {
    state.fall_distance += -result.resolved_movement.y;
  } else if (state.on_ground) {
    state.fall_distance = 0.0f;
  }
  return result;
}

void PhysicsController::advance(PlayerState& state, const MovementInput& input,
                                const CollisionWorld& world, float elapsed_seconds) {
  if (!std::isfinite(elapsed_seconds) || elapsed_seconds <= 0.0f) return;
  // Do not spiral after a suspended mobile app. The simulation remains deterministic;
  // excess wall time is explicitly discarded rather than executed in a burst.
  accumulator_ += std::min(elapsed_seconds, 0.25f);
  while (accumulator_ + 1.0e-6f >= kTickSeconds) {
    tick(state, input, world);
    accumulator_ -= kTickSeconds;
  }
}

}  // namespace obsidian::core
