#pragma once

#include <cstdint>

#include "obsidian/core/math.hpp"
#include "obsidian/core/world.hpp"

namespace obsidian::core {

inline constexpr float kPlayerWidth = 0.6f;
inline constexpr float kPlayerHeight = 1.8f;
inline constexpr float kSneakingHeight = 1.5f;
inline constexpr float kPlayerNetworkOffset = 1.62001f;
inline constexpr float kTickSeconds = 0.05f;
inline constexpr float kNormalGravity = 0.08f;
inline constexpr float kDefaultMovementSpeed = 0.1f;
inline constexpr float kSprintSpeedMultiplier = 1.3f;
inline constexpr float kDefaultAirFriction = 0.91f;
inline constexpr float kJumpHeight = 0.42f;

class CollisionWorld {
 public:
  virtual ~CollisionWorld() = default;
  virtual bool solid(int x, int y, int z) const = 0;
  virtual bool liquid(int x, int y, int z) const = 0;
};

class WorldCollisionAdapter final : public CollisionWorld {
 public:
  explicit WorldCollisionAdapter(const World& world) : world_(world) {}
  bool solid(int x, int y, int z) const override { return world_.is_solid(x, y, z); }
  bool liquid(int x, int y, int z) const override {
    const auto lookup = world_.get_block(x, y, z);
    return lookup.loaded && block_is_liquid(lookup.state.id);
  }
 private:
  const World& world_;
};

struct MovementInput {
  float strafe = 0.0f;  // left positive, normalized by the simulation.
  float forward = 0.0f; // forward positive.
  float yaw_degrees = 0.0f;
  float pitch_degrees = 0.0f;
  bool jumping = false;
  bool sneaking = false;
  bool sprinting = false;
  bool flying = false;
  bool swimming = false;
  bool ascend = false;
  bool descend = false;
  bool using_item = false;
};

struct PlayerState {
  Vec3 position{}; // feet centre, not the network eye position.
  Vec3 velocity{}; // blocks per 20 Hz tick.
  std::uint64_t tick = 0;
  bool on_ground = false;
  bool flying = false;
  bool in_water = false;
  float fall_distance = 0.0f;
};

struct TickResult {
  Vec3 requested_movement{};
  Vec3 resolved_movement{};
  bool collided_x = false;
  bool collided_y = false;
  bool collided_z = false;
};

class PhysicsController {
 public:
  TickResult tick(PlayerState& state, const MovementInput& input, const CollisionWorld& world);
  void advance(PlayerState& state, const MovementInput& input, const CollisionWorld& world,
               float elapsed_seconds);
  static Aabb player_box(const PlayerState& state, bool sneaking = false);
  static Vec3 eye_position(const PlayerState& state, bool sneaking = false);

 private:
  float accumulator_ = 0.0f;
};

}  // namespace obsidian::core
