#include "obsidian/sim/player.hpp"

#include <algorithm>
#include <cmath>

namespace obsidian::sim {
namespace {

// Horizontal input mapped through the yaw so "forward" is where the camera looks.
math::Vec3 wish_direction(float forward, float strafe, float yaw_degrees) {
    const float yaw = yaw_degrees * math::kDegToRad;
    const math::Vec3 forward_axis{-std::sin(yaw), 0.0f, std::cos(yaw)};
    const math::Vec3 right_axis{std::cos(yaw), 0.0f, std::sin(yaw)};
    math::Vec3 wish = forward_axis * forward + right_axis * strafe;
    const float magnitude = math::length(wish);
    if (magnitude > 1.0f) {
        wish = wish / magnitude;
    }
    return wish;
}

bool sample_water(const world::World& world, const math::Vec3& feet, float height) {
    const math::Vec3i lower{static_cast<std::int32_t>(std::floor(feet.x)),
                            static_cast<std::int32_t>(std::floor(feet.y + 0.1f)),
                            static_cast<std::int32_t>(std::floor(feet.z))};
    const math::Vec3i upper{lower.x, static_cast<std::int32_t>(std::floor(feet.y + height * 0.5f)),
                            lower.z};
    return world.registry().find(world.block(lower).id).liquid ||
           world.registry().find(world.block(upper).id).liquid;
}

}  // namespace

void PlayerController::step(const world::World& world, PlayerState& state,
                             const PlayerInput& input) const {
    state.previous_position = state.position;
    state.yaw = input.yaw;
    state.pitch = std::clamp(input.pitch, -90.0f, 90.0f);
    state.sneaking = input.sneak && !input.fly_up && !input.fly_down;
    state.flying = state.flying || input.fly_up || input.fly_down;
    state.in_water = sample_water(world, state.position, state.height());
    state.mode = state.flying ? MoveMode::Flying
                              : (state.in_water ? MoveMode::Swimming : MoveMode::Walking);

    // Sprinting needs forward intent and either no sneak or water; vanilla drops sprint while
    // sneaking.
    state.sprinting = input.sprint && input.forward > 0.05f && !state.sneaking;

    const math::Vec3 wish = wish_direction(input.forward, input.strafe, state.yaw);
    float target_speed = kWalkSpeed;
    if (state.mode == MoveMode::Flying) {
        target_speed = kFlySpeed * (state.sprinting ? 2.0f : 1.0f);
    } else if (state.mode == MoveMode::Swimming) {
        target_speed = kSwimSpeed;
    } else if (state.sneaking) {
        target_speed = kSneakSpeed;
    } else if (state.sprinting) {
        target_speed = kSprintSpeed;
    }

    // Acceleration: on the ground the player reaches target speed in ~4 ticks, in the air control
    // is limited so a jump keeps its momentum (Bedrock's air control is deliberately weak).
    const float friction = state.on_ground || state.mode == MoveMode::Flying
                               ? kGroundFriction
                               : kAirFriction;
    const float control = state.on_ground || state.mode == MoveMode::Flying ? 1.0f : kAirControl;
    const float acceleration =
        (target_speed - (state.velocity.x * wish.x + state.velocity.z * wish.z)) * control;
    state.velocity.x += wish.x * acceleration;
    state.velocity.z += wish.z * acceleration;
    state.velocity.x *= friction;
    state.velocity.z *= friction;

    if (state.mode == MoveMode::Flying) {
        float vertical = 0.0f;
        if (input.fly_up) {
            vertical += kFlySpeed;
        }
        if (input.fly_down) {
            vertical -= kFlySpeed;
        }
        state.velocity.y = vertical;
    } else if (state.mode == MoveMode::Swimming) {
        state.velocity.y -= kGravity * 0.25f;
        if (input.jump) {
            state.velocity.y = std::min(state.velocity.y + 0.04f, 0.11f);
        }
        state.velocity.y *= 0.8f;
    } else {
        state.velocity.y -= kGravity;
        if (state.velocity.y < -kTerminalVelocity) {
            state.velocity.y = -kTerminalVelocity;
        }
        if (input.jump && state.on_ground) {
            state.velocity.y = kJumpVelocity;
            state.on_ground = false;
        }
    }

    const MoveResult moved =
        move_box(world, state.position, state.velocity, state.height());
    state.position = moved.position;
    state.on_ground = moved.on_ground;

    if (moved.hit_x) {
        state.velocity.x = 0.0f;
    }
    if (moved.hit_z) {
        state.velocity.z = 0.0f;
    }
    if (moved.hit_y) {
        state.velocity.y = 0.0f;
    }

    // Bedrock's step-up: a blocked horizontal move onto a one-block ledge lifts the player
    // instead of stopping, as long as the destination is clear.
    if (moved.step_blocked && state.on_ground && !state.sneaking) {
        const math::Vec3 raised{state.position.x, state.position.y + 0.6f, state.position.z};
        const math::Aabb box{raised, raised + math::Vec3{kPlayerWidth, state.height(), kPlayerWidth}};
        if (solid_boxes(world, box).empty()) {
            state.position.y += 0.6f;
        }
    }

    ++state.tick;
}

void PlayerController::place_on_surface(const world::World& world, PlayerState& state, float x,
                                       float z) const {
    const std::int32_t block_x = static_cast<std::int32_t>(std::floor(x));
    const std::int32_t block_z = static_cast<std::int32_t>(std::floor(z));
    const std::int32_t surface = world.highest_block(block_x, block_z);
    state.position = math::Vec3{x, static_cast<float>(surface + 1), z};
    state.previous_position = state.position;
    state.velocity = math::Vec3{};
    state.on_ground = surface >= world::kMinWorldY;
}

}  // namespace obsidian::sim
