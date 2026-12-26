// Deterministic fixed-tick (20 Hz) player physics.
//
// Constants carry over from the reference simulator (crates/sim):
// gravity 0.08, jump velocity 0.42, normal gravity multiplier 0.98,
// air friction 0.91, ground base friction 0.54600006, input impulse
// multiplier 0.98, sprint air speed 0.026, sneak input multiplier 0.3,
// jump-delay gate 10 ticks, auto-step 0.5625, water drag 0.8.
// Movement integrates axis-by-axis against voxel AABBs sampled through
// CollisionWorld, so the mesher/game layers share one collision model.
#pragma once

#include "obsidian/core.hpp"

namespace obsidian::sim {

inline constexpr double kTickSeconds = 0.05; // 20 Hz
inline constexpr double kGravity = 0.08;
inline constexpr double kJumpVelocity = 0.42;
inline constexpr double kAirDragY = 0.98;
inline constexpr double kAirFriction = 0.91;
inline constexpr double kGroundBaseFriction = 0.54600006;
inline constexpr double kStepHeight = 0.5625;
inline constexpr double kWalkSpeed = 0.215;
inline constexpr double kSprintMultiplier = 1.3;
inline constexpr double kSneakMultiplier = 0.3;
inline constexpr double kWaterDrag = 0.8;
inline constexpr uint8_t kJumpDelayTicks = 10;
inline constexpr double kInputImpulseMultiplierConst = 0.98;

struct CollisionWorld {
    virtual ~CollisionWorld() = default;
    [[nodiscard]] virtual bool solid(int x, int y, int z) const = 0;
    [[nodiscard]] virtual bool liquid(int x, int y, int z) const { (void)x; (void)y; (void)z; return false; }
    [[nodiscard]] virtual bool climbable(int x, int y, int z) const { (void)x; (void)y; (void)z; return false; }
    [[nodiscard]] virtual float slipperiness(int x, int y, int z) const { (void)x; (void)y; (void)z; return 0.6F; }
};

struct Body {
    DVec3 position;      // feet position
    DVec3 velocity;      // blocks per tick
    float width = 0.6F;
    float height = 1.8F;
    bool onGround = false;
    uint8_t jumpDelay = 0;
    bool sprinting = false;
};

struct Input {
    float forward = 0.0F;  // -1..1 (strafe-relative)
    float strafe = 0.0F;   // -1..1
    float yawRad = 0.0F;   // facing direction; forward is +Z rotated by yaw
    bool jump = false;
    bool sprint = false;
    bool sneak = false;
    bool flying = false;
};

struct TickResult {
    bool moved = false;
    bool landed = false;     // became grounded this tick
    bool jumped = false;
    bool hitHorizontal = false;
    double fallDistance = 0.0;
};

class Simulator {
public:
    // Advances exactly one fixed tick. Transactional: non-finite velocity
    // components saturate to rest, matching the reference behaviour.
    TickResult tick(Body& body, const Input& input, const CollisionWorld& world) const;
    // Advances n fixed ticks.
    void tickN(Body& body, const Input& input, const CollisionWorld& world, int ticks) const;
    [[nodiscard]] bool inLiquid(const Body& body, const CollisionWorld& world) const;
    [[nodiscard]] bool headInLiquid(const Body& body, const CollisionWorld& world) const;
};

} // namespace obsidian::sim
