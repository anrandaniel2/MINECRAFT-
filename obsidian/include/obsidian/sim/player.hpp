// Local player movement and camera state.
//
// The simulation runs at Bedrock's fixed 20 ticks per second and the renderer interpolates between
// ticks. Movement constants are Bedrock's; they live in one place so a parity fix touches one file.
// Anything not yet verified against the retail client is listed as provisional in docs/parity.md
// rather than silently assumed correct.
#pragma once

#include <cstdint>

#include "obsidian/math/vec.hpp"
#include "obsidian/sim/collision.hpp"
#include "obsidian/world/world.hpp"

namespace obsidian::sim {

inline constexpr float kTickSeconds = 1.0f / 20.0f;
inline constexpr float kGravity = 0.08f;
inline constexpr float kTerminalVelocity = 3.92f;
inline constexpr float kJumpVelocity = 0.42f;
inline constexpr float kWalkSpeed = 0.1f;
inline constexpr float kSprintSpeed = 0.13f;
inline constexpr float kSneakSpeed = 0.03f;
inline constexpr float kAirControl = 0.02f;
inline constexpr float kGroundFriction = 0.6f;
inline constexpr float kAirFriction = 0.91f;
inline constexpr float kFlySpeed = 0.15f;
inline constexpr float kSwimSpeed = 0.06f;

// Raw intent for one tick, as produced by a touch, keyboard or gamepad adapter.
struct PlayerInput {
    float forward = 0.0f;  // -1..1
    float strafe = 0.0f;   // -1..1
    bool jump = false;
    bool sneak = false;
    bool sprint = false;
    bool fly_up = false;
    bool fly_down = false;
    float yaw = 0.0f;    // absolute look angles, degrees
    float pitch = 0.0f;
};

enum class MoveMode : std::uint8_t { Walking = 0, Flying, Swimming };

struct PlayerState {
    math::Vec3 position{0.5f, 80.0f, 0.5f};
    math::Vec3 previous_position{0.5f, 80.0f, 0.5f};
    math::Vec3 velocity{};
    float yaw = 0.0f;
    float pitch = 0.0f;
    bool on_ground = false;
    bool sneaking = false;
    bool sprinting = false;
    bool flying = false;
    bool in_water = false;
    MoveMode mode = MoveMode::Walking;
    std::uint64_t tick = 0;

    [[nodiscard]] float eye_height() const noexcept {
        return sneaking ? kPlayerSneakEyeHeight : kPlayerEyeHeight;
    }
    [[nodiscard]] float height() const noexcept {
        return sneaking ? kPlayerSneakHeight : kPlayerHeight;
    }
    [[nodiscard]] math::Vec3 eye_position() const noexcept {
        return {position.x, position.y + eye_height(), position.z};
    }
    [[nodiscard]] math::Vec3 render_position(float alpha) const noexcept {
        return math::lerp(previous_position, position, alpha);
    }
    [[nodiscard]] math::Vec3 look_direction() const noexcept {
        return math::direction_from_angles(yaw, pitch);
    }
};

class PlayerController {
public:
    // Advances one fixed tick.
    void step(const world::World& world, PlayerState& state, const PlayerInput& input) const;

    // Places the player on the highest solid surface at (x, z).
    void place_on_surface(const world::World& world, PlayerState& state, float x, float z) const;
};

}  // namespace obsidian::sim
